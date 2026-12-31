/* SPDX-License-Identifier: MIT */
/* Self-contained AArch64 Android ELF GOT/PLT hooker supporting:
 *   - DT_JMPREL (R_AARCH64_JUMP_SLOT)
 *   - DT_RELA   (R_AARCH64_GLOB_DAT, R_AARCH64_ABS64, R_AARCH64_JUMP_SLOT)
 *   - DT_ANDROID_RELA (APS2 SLEB128 compressed relocations used by Android 14 ART/runtime)
 * Uses pure mprotect RW -> atomic store -> restore orig prot (0 W^X / 0 ptrace). */
#include "elf_plt.h"

#include <elf.h>
#include <errno.h>
#include <inttypes.h>
#include <mutex>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <unordered_map>

#ifndef DT_ANDROID_RELA
#define DT_ANDROID_RELA   0x60000011
#define DT_ANDROID_RELASZ 0x60000012
#endif

#ifndef R_AARCH64_ABS64
#define R_AARCH64_ABS64     257
#endif
#ifndef R_AARCH64_GLOB_DAT
#define R_AARCH64_GLOB_DAT  1025
#endif
#ifndef R_AARCH64_JUMP_SLOT
#define R_AARCH64_JUMP_SLOT 1026
#endif

namespace svbox_plt {

namespace {

struct HookEntry {
    dev_t dev;
    ino_t inode;
    std::string symbol;
    void *callback;
    void **backup;
};

struct DevInoKey {
    dev_t dev;
    ino_t inode;
    bool operator==(const DevInoKey &o) const { return dev == o.dev && inode == o.inode; }
};

struct DevInoHash {
    size_t operator()(const DevInoKey &k) const {
        return std::hash<uint64_t>()(static_cast<uint64_t>(k.dev)) ^
               (std::hash<uint64_t>()(static_cast<uint64_t>(k.inode)) << 1);
    }
};

std::mutex g_hook_mu;
std::vector<HookEntry> g_pending;

class Sleb128Decoder {
public:
    Sleb128Decoder(const uint8_t *buf, size_t size) : cur_(buf), end_(buf + size) {}

    bool pop(int64_t *out) {
        int64_t val = 0;
        unsigned shift = 0;
        uint8_t byte = 0;
        do {
            if (cur_ >= end_) return false;
            byte = *cur_++;
            val |= static_cast<int64_t>(byte & 0x7fu) << shift;
            shift += 7;
        } while ((byte & 0x80u) != 0 && shift < 64);
        if (shift < 64 && (byte & 0x40u) != 0) {
            val |= -(1LL << shift);
        }
        *out = val;
        return true;
    }

    bool pop_u64(uint64_t *out) {
        int64_t v = 0;
        if (!pop(&v)) return false;
        *out = static_cast<uint64_t>(v);
        return true;
    }

private:
    const uint8_t *cur_;
    const uint8_t *end_;
};

static bool find_map_perms(const std::vector<MapInfo> &maps, uintptr_t addr, int *perms_out) {
    for (const auto &m : maps) {
        if (addr >= m.start && addr < m.end) {
            *perms_out = m.perms;
            return true;
        }
    }
    return false;
}

static bool patch_slot(const std::vector<MapInfo> &maps, uintptr_t slot_addr,
                       void *new_fn, void **backup_fn) {
    int orig_prot = 0;
    if (!find_map_perms(maps, slot_addr, &orig_prot)) return false;
    if (!(orig_prot & PROT_READ)) return false;

    const uintptr_t page_size = static_cast<uintptr_t>(sysconf(_SC_PAGESIZE));
    const uintptr_t page_start = slot_addr & ~(page_size - 1);
    bool changed_prot = false;
    if (!(orig_prot & PROT_WRITE)) {
        if (mprotect(reinterpret_cast<void *>(page_start), page_size,
                     orig_prot | PROT_WRITE) != 0) {
            return false;
        }
        changed_prot = true;
    }

    void **slot = reinterpret_cast<void **>(slot_addr);
    void *prev = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
    if (backup_fn && *backup_fn == nullptr) {
        *backup_fn = prev;
    }
    __atomic_store_n(slot, new_fn, __ATOMIC_RELEASE);

    if (changed_prot) {
        (void)mprotect(reinterpret_cast<void *>(page_start), page_size, orig_prot);
    }
    return true;
}

static inline bool is_hookable_reloc_type(uint32_t rtype) {
    return rtype == R_AARCH64_JUMP_SLOT ||
           rtype == R_AARCH64_GLOB_DAT ||
           rtype == R_AARCH64_ABS64;
}

struct ElfContext {
    uintptr_t load_bias = 0;
    uintptr_t min_addr = 0;
    uintptr_t max_addr = 0;
    const Elf64_Sym *symtab = nullptr;
    const char *strtab = nullptr;
    const Elf64_Rela *jmprel = nullptr;
    size_t jmprel_count = 0;
    const Elf64_Rela *rela = nullptr;
    size_t rela_count = 0;
    const uint8_t *android_rela = nullptr;
    size_t android_relasz = 0;
};

static bool parse_elf_from_maps(const std::vector<MapInfo> &maps, dev_t dev, ino_t inode,
                                ElfContext &ctx) {
    const MapInfo *hdr_map = nullptr;
    uintptr_t min_a = UINTPTR_MAX;
    uintptr_t max_a = 0;

    for (const auto &m : maps) {
        if (m.dev != dev || m.inode != inode) continue;
        if (m.start < min_a) min_a = m.start;
        if (m.end > max_a) max_a = m.end;
        if (m.offset == 0 && (m.perms & PROT_READ) && (m.end - m.start) >= sizeof(Elf64_Ehdr)) {
            const auto *eh = reinterpret_cast<const Elf64_Ehdr *>(m.start);
            if (memcmp(eh->e_ident, ELFMAG, SELFMAG) == 0 &&
                eh->e_ident[EI_CLASS] == ELFCLASS64 &&
                eh->e_machine == EM_AARCH64) {
                hdr_map = &m;
            }
        }
    }
    if (!hdr_map) return false;

    ctx.min_addr = min_a;
    ctx.max_addr = max_a;

    const auto *eh = reinterpret_cast<const Elf64_Ehdr *>(hdr_map->start);
    if (eh->e_phoff == 0 || eh->e_phnum == 0 || eh->e_phentsize < sizeof(Elf64_Phdr))
        return false;
    const uintptr_t ph_end = hdr_map->start + eh->e_phoff +
                             static_cast<uintptr_t>(eh->e_phnum) * eh->e_phentsize;
    if (ph_end > hdr_map->end) return false;

    uintptr_t first_load = UINTPTR_MAX;
    const Elf64_Phdr *dyn_phdr = nullptr;
    for (uint16_t i = 0; i < eh->e_phnum; ++i) {
        const auto *ph = reinterpret_cast<const Elf64_Phdr *>(
            hdr_map->start + eh->e_phoff + static_cast<uintptr_t>(i) * eh->e_phentsize);
        if (ph->p_type == PT_LOAD && ph->p_vaddr < first_load) {
            first_load = ph->p_vaddr;
        } else if (ph->p_type == PT_DYNAMIC) {
            dyn_phdr = ph;
        }
    }
    if (!dyn_phdr || first_load == UINTPTR_MAX) return false;

    const uintptr_t page_mask = ~static_cast<uintptr_t>(0xfff);
    ctx.load_bias = hdr_map->start - (first_load & page_mask);

    const uintptr_t dyn_addr = ctx.load_bias + dyn_phdr->p_vaddr;
    int dyn_prot = 0;
    if (!find_map_perms(maps, dyn_addr, &dyn_prot) || !(dyn_prot & PROT_READ)) return false;

    auto resolve_ptr = [&](uintptr_t val) -> uintptr_t {
        if (val == 0) return 0;
        if (val >= ctx.min_addr && val < ctx.max_addr) return val;
        return ctx.load_bias + val;
    };

    const auto *dyn = reinterpret_cast<const Elf64_Dyn *>(dyn_addr);
    const size_t max_dyn = dyn_phdr->p_memsz / sizeof(Elf64_Dyn);
    uintptr_t symtab_val = 0, strtab_val = 0;
    uintptr_t jmprel_val = 0, rela_val = 0, android_rela_val = 0;
    size_t pltrelsz = 0, relasz = 0, android_relasz = 0;
    Elf64_Sxword pltrel_type = DT_RELA;

    for (size_t i = 0; i < max_dyn && dyn[i].d_tag != DT_NULL; ++i) {
        switch (dyn[i].d_tag) {
            case DT_SYMTAB:         symtab_val = dyn[i].d_un.d_ptr; break;
            case DT_STRTAB:         strtab_val = dyn[i].d_un.d_ptr; break;
            case DT_JMPREL:         jmprel_val = dyn[i].d_un.d_ptr; break;
            case DT_PLTRELSZ:       pltrelsz = dyn[i].d_un.d_val; break;
            case DT_PLTREL:         pltrel_type = static_cast<Elf64_Sxword>(dyn[i].d_un.d_val); break;
            case DT_RELA:           rela_val = dyn[i].d_un.d_ptr; break;
            case DT_RELASZ:         relasz = dyn[i].d_un.d_val; break;
            case DT_ANDROID_RELA:   android_rela_val = dyn[i].d_un.d_ptr; break;
            case DT_ANDROID_RELASZ: android_relasz = dyn[i].d_un.d_val; break;
            default: break;
        }
    }

    if (!symtab_val || !strtab_val) return false;
    ctx.symtab = reinterpret_cast<const Elf64_Sym *>(resolve_ptr(symtab_val));
    ctx.strtab = reinterpret_cast<const char *>(resolve_ptr(strtab_val));

    if (jmprel_val && pltrelsz && pltrel_type == DT_RELA) {
        ctx.jmprel = reinterpret_cast<const Elf64_Rela *>(resolve_ptr(jmprel_val));
        ctx.jmprel_count = pltrelsz / sizeof(Elf64_Rela);
    }
    if (rela_val && relasz) {
        ctx.rela = reinterpret_cast<const Elf64_Rela *>(resolve_ptr(rela_val));
        ctx.rela_count = relasz / sizeof(Elf64_Rela);
    }
    if (android_rela_val && android_relasz > 4) {
        ctx.android_rela = reinterpret_cast<const uint8_t *>(resolve_ptr(android_rela_val));
        ctx.android_relasz = android_relasz;
    }
    return true;
}

static void apply_reloc(const std::vector<MapInfo> &maps, const ElfContext &ctx,
                        const std::unordered_map<std::string, std::vector<const HookEntry *>> &by_sym,
                        uint64_t r_offset, uint64_t r_info) {
    uint32_t rtype = static_cast<uint32_t>(ELF64_R_TYPE(r_info));
    if (!is_hookable_reloc_type(rtype)) return;
    uint32_t sym_idx = static_cast<uint32_t>(ELF64_R_SYM(r_info));
    if (sym_idx == 0) return;

    const Elf64_Sym &sym = ctx.symtab[sym_idx];
    const char *name = ctx.strtab + sym.st_name;
    auto it = by_sym.find(name);
    if (it == by_sym.end()) return;

    const uintptr_t slot_addr = ctx.load_bias + static_cast<uintptr_t>(r_offset);
    for (const HookEntry *he : it->second) {
        (void)patch_slot(maps, slot_addr, he->callback, he->backup);
    }
}

static void walk_android_rela(const std::vector<MapInfo> &maps, const ElfContext &ctx,
                              const std::unordered_map<std::string, std::vector<const HookEntry *>> &by_sym) {
    if (!ctx.android_rela || ctx.android_relasz <= 4) return;
    if (memcmp(ctx.android_rela, "APS2", 4) != 0) return;

    constexpr uint64_t kGroupedByInfo = 1;
    constexpr uint64_t kGroupedByOffsetDelta = 2;
    constexpr uint64_t kGroupedByAddend = 4;
    constexpr uint64_t kGroupHasAddend = 8;

    Sleb128Decoder dec(ctx.android_rela + 4, ctx.android_relasz - 4);
    uint64_t remaining = 0;
    uint64_t r_offset = 0;
    if (!dec.pop_u64(&remaining) || !dec.pop_u64(&r_offset)) return;

    int64_t r_addend = 0;
    while (remaining > 0) {
        uint64_t group_size = 0, group_flags = 0;
        if (!dec.pop_u64(&group_size) || !dec.pop_u64(&group_flags)) return;
        if (group_size > remaining) return;

        uint64_t group_offset_delta = 0;
        uint64_t group_r_info = 0;
        if (group_flags & kGroupedByOffsetDelta) {
            if (!dec.pop_u64(&group_offset_delta)) return;
        }
        if (group_flags & kGroupedByInfo) {
            if (!dec.pop_u64(&group_r_info)) return;
        }
        if ((group_flags & kGroupHasAddend) && (group_flags & kGroupedByAddend)) {
            int64_t delta = 0;
            if (!dec.pop(&delta)) return;
            r_addend += delta;
        } else if (!(group_flags & kGroupHasAddend)) {
            r_addend = 0;
        }

        for (uint64_t i = 0; i < group_size; ++i) {
            if (group_flags & kGroupedByOffsetDelta) {
                r_offset += group_offset_delta;
            } else {
                uint64_t od = 0;
                if (!dec.pop_u64(&od)) return;
                r_offset += od;
            }
            uint64_t r_info = group_r_info;
            if (!(group_flags & kGroupedByInfo)) {
                if (!dec.pop_u64(&r_info)) return;
            }
            if ((group_flags & kGroupHasAddend) && !(group_flags & kGroupedByAddend)) {
                int64_t delta = 0;
                if (!dec.pop(&delta)) return;
                r_addend += delta;
            }
            apply_reloc(maps, ctx, by_sym, r_offset, r_info);
        }
        remaining -= group_size;
    }
    (void)r_addend;
}

} // namespace

std::vector<MapInfo> MapInfo::Scan(const char *pid) {
    std::vector<MapInfo> out;
    char path[64];
    snprintf(path, sizeof(path), "/proc/%s/maps", pid ? pid : "self");
    FILE *fp = fopen(path, "r");
    if (!fp) return out;

    char line[1024];
    while (fgets(line, sizeof(line), fp)) {
        unsigned long long start = 0, end = 0, off = 0, ino = 0;
        unsigned int maj = 0, min = 0;
        char perm[8] = {};
        int path_pos = 0;
        int n = sscanf(line, "%llx-%llx %4s %llx %x:%x %llu %n",
                       &start, &end, perm, &off, &maj, &min, &ino, &path_pos);
        if (n < 7) continue;

        MapInfo m;
        m.start = static_cast<uintptr_t>(start);
        m.end = static_cast<uintptr_t>(end);
        m.perms = 0;
        if (perm[0] == 'r') m.perms |= PROT_READ;
        if (perm[1] == 'w') m.perms |= PROT_WRITE;
        if (perm[2] == 'x') m.perms |= PROT_EXEC;
        m.is_private = (perm[3] == 'p');
        m.offset = static_cast<uintptr_t>(off);
        m.dev = makedev(maj, min);
        m.inode = static_cast<ino_t>(ino);
        if (path_pos > 0 && line[path_pos] != '\0') {
            char *p = line + path_pos;
            while (*p == ' ' || *p == '\t') ++p;
            size_t len = strlen(p);
            while (len > 0 && (p[len - 1] == '\n' || p[len - 1] == '\r')) --len;
            m.path.assign(p, len);
        }
        out.push_back(std::move(m));
    }
    fclose(fp);
    return out;
}

bool RegisterHook(dev_t dev, ino_t inode, const std::string &symbol, void *callback, void **backup) {
    if (dev == 0 || inode == 0 || symbol.empty() || callback == nullptr) return false;
    std::lock_guard<std::mutex> lk(g_hook_mu);
    if (backup) *backup = nullptr;
    g_pending.push_back(HookEntry{ dev, inode, symbol, callback, backup });
    return true;
}

bool CommitHook() {
    std::vector<HookEntry> work;
    {
        std::lock_guard<std::mutex> lk(g_hook_mu);
        work.swap(g_pending);
    }
    if (work.empty()) return true;

    const auto maps = MapInfo::Scan();
    if (maps.empty()) return false;

    std::unordered_map<DevInoKey, std::vector<const HookEntry *>, DevInoHash> by_elf;
    for (const auto &h : work) {
        by_elf[{ h.dev, h.inode }].push_back(&h);
    }

    for (const auto &kv : by_elf) {
        ElfContext ctx;
        if (!parse_elf_from_maps(maps, kv.first.dev, kv.first.inode, ctx)) continue;

        std::unordered_map<std::string, std::vector<const HookEntry *>> by_sym;
        for (const HookEntry *he : kv.second) {
            by_sym[he->symbol].push_back(he);
        }

        for (size_t i = 0; i < ctx.jmprel_count; ++i) {
            apply_reloc(maps, ctx, by_sym, ctx.jmprel[i].r_offset, ctx.jmprel[i].r_info);
        }
        for (size_t i = 0; i < ctx.rela_count; ++i) {
            apply_reloc(maps, ctx, by_sym, ctx.rela[i].r_offset, ctx.rela[i].r_info);
        }
        walk_android_rela(maps, ctx, by_sym);
    }
    return true;
}

} // namespace svbox_plt
