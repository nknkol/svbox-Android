#include "ohos_hang_tracker.h"
#include "host-common/logging.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sys/syscall.h>
#include <thread>
#include <time.h>
#include <unistd.h>

namespace {

constexpr int kMaxSlots = 160;
constexpr int kNumLocks = 3;

struct GlBreadcrumb {
    const char* kind = nullptr;
    uint32_t prog = 0;
    uint32_t fbo = 0;
    uint32_t a = 0;
    uint32_t b = 0;
    uint32_t c = 0;
};

struct alignas(64) ThreadSlot {
    std::atomic<bool> inUse{false};
    std::atomic<int> tid{0};
    std::atomic<uint64_t> puid{0};
    std::atomic<uint64_t> enterMs{0};
    std::atomic<const char*> dec{nullptr};
    std::atomic<uint32_t> opcode{0};
    std::atomic<const char*> stage{nullptr};
    std::atomic<uint32_t> depth{0};
    std::atomic<uint32_t> histIdx{0};
    std::atomic<uint32_t> hist[32]{};
    uint32_t glHistIdx = 0;
    GlBreadcrumb glHist[16]{};
    char name[48]{};
};

struct LockOwner {
    std::atomic<int> tid{0};
    std::atomic<const char*> site{nullptr};
};

ThreadSlot gSlots[kMaxSlots];
LockOwner gLocks[kNumLocks];

std::atomic<bool> gWatchdogStop{true};
std::thread gWatchdogThread;

uint64_t NowMs() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<uint64_t>(ts.tv_sec) * 1000ULL +
           static_cast<uint64_t>(ts.tv_nsec) / 1000000ULL;
}

int CurrentTid() {
    static thread_local int cachedTid = 0;
    if (cachedTid == 0) {
        cachedTid = static_cast<int>(syscall(SYS_gettid));
    }
    return cachedTid;
}

struct TlsSlotGuard {
    ThreadSlot* slot = nullptr;
    ~TlsSlotGuard() {
        if (slot) {
            slot->enterMs.store(0, std::memory_order_release);
            slot->dec.store(nullptr, std::memory_order_relaxed);
            slot->stage.store(nullptr, std::memory_order_relaxed);
            slot->opcode.store(0, std::memory_order_relaxed);
            slot->depth.store(0, std::memory_order_relaxed);
            slot->tid.store(0, std::memory_order_relaxed);
            slot->inUse.store(false, std::memory_order_release);
            slot = nullptr;
        }
    }
};

thread_local TlsSlotGuard gTlsGuard;

ThreadSlot* GetOrAllocSlot() {
    if (gTlsGuard.slot) {
        return gTlsGuard.slot;
    }
    for (int i = 0; i < kMaxSlots; ++i) {
        bool expected = false;
        if (gSlots[i].inUse.compare_exchange_strong(expected, true, std::memory_order_acq_rel)) {
            gSlots[i].tid.store(CurrentTid(), std::memory_order_relaxed);
            gSlots[i].puid.store(0, std::memory_order_relaxed);
            gSlots[i].enterMs.store(0, std::memory_order_relaxed);
            gSlots[i].dec.store(nullptr, std::memory_order_relaxed);
            gSlots[i].opcode.store(0, std::memory_order_relaxed);
            gSlots[i].stage.store(nullptr, std::memory_order_relaxed);
            gSlots[i].depth.store(0, std::memory_order_relaxed);
            gSlots[i].histIdx.store(0, std::memory_order_relaxed);
            gSlots[i].glHistIdx = 0;
            gSlots[i].name[0] = '\0';
            gTlsGuard.slot = &gSlots[i];
            return gTlsGuard.slot;
        }
    }
    return nullptr;
}

void WatchdogLoop() {
    uint64_t lastDumpMs = 0;
    int consecutiveDumps = 0;
    while (!gWatchdogStop.load(std::memory_order_acquire)) {
        for (int i = 0; i < 10 && !gWatchdogStop.load(std::memory_order_acquire); ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        if (gWatchdogStop.load(std::memory_order_acquire)) break;

        uint64_t now = NowMs();
        int stuck2500 = 0;
        for (int i = 0; i < kMaxSlots; ++i) {
            if (!gSlots[i].inUse.load(std::memory_order_acquire)) continue;
            uint64_t enter = gSlots[i].enterMs.load(std::memory_order_acquire);
            if (enter != 0 && now > enter && (now - enter) >= 2500ULL) {
                ++stuck2500;
            }
        }

        if (stuck2500 == 0) {
            consecutiveDumps = 0;
            continue;
        }

        if (consecutiveDumps >= 15) continue;
        if (lastDumpMs != 0 && now > lastDumpMs && (now - lastDumpMs) < 4000ULL) continue;
        lastDumpMs = now;
        ++consecutiveDumps;

        int drvTid = gLocks[0].tid.load(std::memory_order_acquire);
        const char* drvSite = gLocks[0].site.load(std::memory_order_acquire);
        int fbTid = gLocks[1].tid.load(std::memory_order_acquire);
        const char* fbSite = gLocks[1].site.load(std::memory_order_acquire);
        int grallocTid = gLocks[2].tid.load(std::memory_order_acquire);

        ERR("[HANG-WATCHDOG #%d] stuck=%d drvLock=%d(%s) fbLock=%d(%s) grallocLock=%d",
            consecutiveDumps, stuck2500,
            drvTid, drvSite ? drvSite : "-",
            fbTid, fbSite ? fbSite : "-",
            grallocTid);

        for (int i = 0; i < kMaxSlots; ++i) {
            if (!gSlots[i].inUse.load(std::memory_order_acquire)) continue;
            uint64_t enter = gSlots[i].enterMs.load(std::memory_order_acquire);
            if (enter == 0 || now <= enter) continue;
            uint64_t elapsed = now - enter;
            if (elapsed < 500ULL) continue;
            int tid = gSlots[i].tid.load(std::memory_order_relaxed);
            uint64_t puid = gSlots[i].puid.load(std::memory_order_relaxed);
            const char* dec = gSlots[i].dec.load(std::memory_order_relaxed);
            uint32_t op = gSlots[i].opcode.load(std::memory_order_relaxed);
            const char* stage = gSlots[i].stage.load(std::memory_order_relaxed);
            char nameBuf[48];
            std::memcpy(nameBuf, gSlots[i].name, sizeof(nameBuf));
            nameBuf[sizeof(nameBuf) - 1] = '\0';
            uint32_t hidx = gSlots[i].histIdx.load(std::memory_order_relaxed);
            char opsBuf[160];
            size_t pos = 0;
            uint32_t count = hidx < 16 ? hidx : 16;
            for (uint32_t k = 0; k < count && pos + 12 < sizeof(opsBuf); ++k) {
                uint32_t idx = (hidx - count + k) & 31U;
                uint32_t hop = gSlots[i].hist[idx].load(std::memory_order_relaxed);
                pos += static_cast<size_t>(std::snprintf(
                    opsBuf + pos, sizeof(opsBuf) - pos, "%s%u", k ? "," : "", hop));
            }
            opsBuf[pos] = '\0';
            ERR("  [STUCK] tid=%d puid=%llu name=%s elapsed=%llums dec=%s op=%u stage=%s lastOps=[%s]",
                tid,
                static_cast<unsigned long long>(puid),
                nameBuf[0] ? nameBuf : "?",
                static_cast<unsigned long long>(elapsed),
                dec ? dec : "-",
                op,
                stage ? stage : "-",
                opsBuf);
        }
    }
}

}  // namespace

extern "C" {

void svbox_hang_watchdog_start(void) {
    bool expected = true;
    if (!gWatchdogStop.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
        return;
    }
    gWatchdogThread = std::thread(WatchdogLoop);
}

void svbox_hang_watchdog_stop(void) {
    if (gWatchdogStop.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (gWatchdogThread.joinable()) {
        gWatchdogThread.join();
    }
}

void svbox_hang_thread_set_info(const char* name, uint64_t puid) {
    ThreadSlot* s = GetOrAllocSlot();
    if (!s) return;
    s->puid.store(puid, std::memory_order_relaxed);
    if (name && name[0]) {
        std::snprintf(s->name, sizeof(s->name), "%s", name);
    }
}

void svbox_hang_thread_unregister(void) {
    if (gTlsGuard.slot) {
        gTlsGuard.slot->enterMs.store(0, std::memory_order_release);
        gTlsGuard.slot->inUse.store(false, std::memory_order_release);
        gTlsGuard.slot = nullptr;
    }
}

void svbox_hang_enter(const char* dec, uint32_t opcode) {
    ThreadSlot* s = GetOrAllocSlot();
    if (!s) return;
    uint32_t d = s->depth.fetch_add(1, std::memory_order_relaxed);
    if (d == 0) {
        s->dec.store(dec, std::memory_order_relaxed);
        s->opcode.store(opcode, std::memory_order_relaxed);
        s->stage.store(nullptr, std::memory_order_relaxed);
        s->enterMs.store(NowMs(), std::memory_order_release);
    }
}

void svbox_hang_leave(void) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s) return;
    uint32_t prev = s->depth.fetch_sub(1, std::memory_order_relaxed);
    if (prev <= 1) {
        s->depth.store(0, std::memory_order_relaxed);
        s->enterMs.store(0, std::memory_order_release);
        s->stage.store(nullptr, std::memory_order_relaxed);
    }
}

void svbox_hang_set_op(uint32_t opcode) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s) return;
    s->opcode.store(opcode, std::memory_order_relaxed);
    uint32_t idx = s->histIdx.load(std::memory_order_relaxed);
    s->hist[idx & 31U].store(opcode, std::memory_order_relaxed);
    s->histIdx.store(idx + 1, std::memory_order_relaxed);
    // Refresh start timestamp per RenderControl command (~120Hz) so streaming
    // back-to-back rcFBPost ops in a single decode() batch don't false-trigger.
    if (opcode >= 10000U) {
        s->enterMs.store(NowMs(), std::memory_order_relaxed);
    }
}

void svbox_hang_set_stage(const char* stage) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s) return;
    s->stage.store(stage, std::memory_order_relaxed);
}

void svbox_hang_lock_acquired(int lockId, const char* site) {
    if (lockId < 0 || lockId >= kNumLocks) return;
    gLocks[lockId].site.store(site, std::memory_order_relaxed);
    gLocks[lockId].tid.store(CurrentTid(), std::memory_order_release);
}

void svbox_hang_lock_released(int lockId) {
    if (lockId < 0 || lockId >= kNumLocks) return;
    int me = CurrentTid();
    if (gLocks[lockId].tid.load(std::memory_order_relaxed) == me) {
        gLocks[lockId].site.store(nullptr, std::memory_order_relaxed);
        gLocks[lockId].tid.store(0, std::memory_order_release);
    }
}

void svbox_hang_record_gl(const char* kind, uint32_t prog, uint32_t fbo,
                          uint32_t a, uint32_t b, uint32_t c) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s) return;
    uint32_t idx = s->glHistIdx++;
    GlBreadcrumb& bc = s->glHist[idx & 15U];
    bc.kind = kind;
    bc.prog = prog;
    bc.fbo = fbo;
    bc.a = a;
    bc.b = b;
    bc.c = c;
}

uint32_t svbox_hang_dump_thread_history(const char* reason) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s) return 0;
    uint32_t hidx = s->histIdx.load(std::memory_order_relaxed);
    char opsBuf[320];
    size_t pos = 0;
    uint32_t count = hidx < 32 ? hidx : 32;
    for (uint32_t k = 0; k < count && pos + 12 < sizeof(opsBuf); ++k) {
        uint32_t idx = (hidx - count + k) & 31U;
        uint32_t hop = s->hist[idx].load(std::memory_order_relaxed);
        pos += static_cast<size_t>(std::snprintf(
            opsBuf + pos, sizeof(opsBuf) - pos, "%s%u", k ? "," : "", hop));
    }
    opsBuf[pos] = '\0';
    ERR("[GL-FORENSIC] %s tid=%d puid=%llu last32Ops=[%s]",
        reason ? reason : "-",
        CurrentTid(),
        static_cast<unsigned long long>(s->puid.load(std::memory_order_relaxed)),
        opsBuf);

    uint32_t gidx = s->glHistIdx;
    uint32_t gcount = gidx < 16 ? gidx : 16;
    uint32_t lastProg = 0;
    for (uint32_t k = 0; k < gcount; ++k) {
        const GlBreadcrumb& bc = s->glHist[(gidx - gcount + k) & 15U];
        if (!bc.kind) continue;
        if (bc.prog != 0) lastProg = bc.prog;
        ERR("  [GL-HIST %u] %s prog=%u fbo=%u a=%u(0x%x) b=%u c=%u",
            k, bc.kind, bc.prog, bc.fbo, bc.a, bc.a, bc.b, bc.c);
    }
    return lastProg;
}

size_t svbox_hang_collect_gl_progs(uint32_t* outProgs, size_t maxProgs) {
    ThreadSlot* s = gTlsGuard.slot;
    if (!s || !outProgs || maxProgs == 0) return 0;
    uint32_t gidx = s->glHistIdx;
    uint32_t gcount = gidx < 16 ? gidx : 16;
    size_t n = 0;
    for (uint32_t k = 0; k < gcount && n < maxProgs; ++k) {
        const GlBreadcrumb& bc = s->glHist[(gidx - gcount + k) & 15U];
        if (bc.prog == 0) continue;
        bool dup = false;
        for (size_t j = 0; j < n; ++j) {
            if (outProgs[j] == bc.prog) {
                dup = true;
                break;
            }
        }
        if (!dup) outProgs[n++] = bc.prog;
    }
    return n;
}

}  // extern "C"
