/* SPDX-License-Identifier: MIT */
/* Self-contained, zero-CLI userspace Android GSI extractor for HarmonyOS.
 * Supports:
 *   - Wrappers: .zip (ZIP64, STORE/DEFLATE), .img.xz (streaming LZMA2), .img.gz, raw .img
 *   - Android Sparse image (0xED26FF3A) via zero-copy chunk-indexed BlockSource
 *   - Filesystems: ext4 (extents + legacy indirect + 64-bit GDT) & EROFS (plain/inline/chunk/LZ4)
 *   - Layouts: System-as-Root (A/B) and A-only (auto-normalized)
 *   - APEX / CAPEX automatic expansion into /system/apex/<moduleName>/
 *   - Post-extract build.prop & ELF page-size introspection -> image_meta.json */

#include "gsi_extractor.h"
#include "xz_tiny.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include <zlib.h>

namespace svbox {
namespace {

static inline uint16_t Rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

static inline uint32_t Rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

static inline uint64_t Rd64(const uint8_t* p) {
    return static_cast<uint64_t>(Rd32(p)) | (static_cast<uint64_t>(Rd32(p + 4)) << 32);
}

static bool MkdirP(const std::string& path) {
    if (path.empty()) return false;
    struct stat st = {};
    if (stat(path.c_str(), &st) == 0) return S_ISDIR(st.st_mode);
    size_t pos = path.find('/', 1);
    while (pos != std::string::npos) {
        std::string sub = path.substr(0, pos);
        if (!sub.empty()) {
            mkdir(sub.c_str(), 0755);
        }
        pos = path.find('/', pos + 1);
    }
    if (mkdir(path.c_str(), 0755) == 0) return true;
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool FileExists(const std::string& path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

static bool DirExists(const std::string& path) {
    struct stat st = {};
    return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

static bool EntryExists(const std::string& path) {
    struct stat st = {};
    return lstat(path.c_str(), &st) == 0;
}

static bool WriteAllFd(int fd, const void* data, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t off = 0;
    while (off < len) {
        ssize_t w = write(fd, p + off, len - off);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return false;
        }
        off += static_cast<size_t>(w);
    }
    return true;
}

static bool WriteFileStr(const std::string& path, const std::string& content, mode_t mode = 0644) {
    auto sl = path.rfind('/');
    if (sl != std::string::npos) MkdirP(path.substr(0, sl));
    unlink(path.c_str());
    int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (fd < 0) return false;
    bool ok = WriteAllFd(fd, content.data(), content.size());
    fchmod(fd, mode);
    close(fd);
    return ok;
}

static bool CopyRegFile(const std::string& src, const std::string& dst, mode_t mode = 0644) {
    int inFd = open(src.c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) return false;
    auto sl = dst.rfind('/');
    if (sl != std::string::npos) MkdirP(dst.substr(0, sl));
    unlink(dst.c_str());
    int outFd = open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (outFd < 0) {
        close(inFd);
        return false;
    }
    std::vector<uint8_t> buf(262144u);
    bool ok = true;
    while (true) {
        ssize_t r = read(inFd, buf.data(), buf.size());
        if (r == 0) break;
        if (r < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        if (!WriteAllFd(outFd, buf.data(), static_cast<size_t>(r))) {
            ok = false;
            break;
        }
    }
    fchmod(outFd, mode);
    close(outFd);
    close(inFd);
    return ok;
}

static void RemoveTree(const std::string& path) {
    struct stat st = {};
    if (lstat(path.c_str(), &st) != 0) return;
    if (!S_ISDIR(st.st_mode)) {
        unlink(path.c_str());
        return;
    }
    DIR* d = opendir(path.c_str());
    if (d) {
        while (struct dirent* de = readdir(d)) {
            if (std::strcmp(de->d_name, ".") == 0 || std::strcmp(de->d_name, "..") == 0) continue;
            RemoveTree(path + "/" + de->d_name);
        }
        closedir(d);
    }
    rmdir(path.c_str());
}

static std::string JsonEsc(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        if (c == '"') out += "\\\"";
        else if (c == '\\') out += "\\\\";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else if (c == '\t') out += "\\t";
        else if (c >= 0x20) out.push_back(static_cast<char>(c));
    }
    return out;
}

static bool IsSafeRelComponent(const std::string& name) {
    if (name.empty() || name == "." || name == "..") return false;
    return name.find('/') == std::string::npos && name.find('\0') == std::string::npos;
}

static std::string ResolveAndroidLinkTarget(const std::string& rootfsDir,
                                            const std::string& relLink,
                                            const std::string& target) {
    if (target.empty()) return "";
    if (target[0] == '/') {
        if (target.rfind("/apex/com.android.vndk.v", 0) == 0) {
            auto sl = target.find('/', 24);
            if (sl != std::string::npos) {
                std::string p = rootfsDir + "/system/apex/com.android.vndk.current" + target.substr(sl);
                if (FileExists(p)) return p;
            }
        }
        if (target.rfind("/apex/", 0) == 0) {
            return rootfsDir + "/system/apex/" + target.substr(6);
        }
        if (target.rfind("/etc/", 0) == 0) {
            return rootfsDir + "/system/etc/" + target.substr(5);
        }
        if (target.rfind("/bin/", 0) == 0) {
            return rootfsDir + "/system/bin/" + target.substr(5);
        }
        if (target.rfind("/product/", 0) == 0) {
            return rootfsDir + "/system/product/" + target.substr(9);
        }
        if (target.rfind("/system_ext/", 0) == 0) {
            return rootfsDir + "/system/system_ext/" + target.substr(12);
        }
        return rootfsDir + target;
    }
    auto sl = relLink.rfind('/');
    std::string dir = (sl != std::string::npos) ? (rootfsDir + "/" + relLink.substr(0, sl)) : rootfsDir;
    return dir + "/" + target;
}

// ============================================================================
// BlockSource abstraction (Raw file slice, In-memory buffer, Android Sparse)
// ============================================================================
class BlockSource {
public:
    virtual ~BlockSource() = default;
    virtual uint64_t Size() const = 0;
    virtual bool ReadAt(uint64_t off, void* dst, size_t len) const = 0;
};

class FdBlockSource final : public BlockSource {
public:
    FdBlockSource(int fd, uint64_t baseOff, uint64_t size, bool ownFd)
        : fd_(fd), baseOff_(baseOff), size_(size), ownFd_(ownFd) {}
    ~FdBlockSource() override {
        if (ownFd_ && fd_ >= 0) close(fd_);
    }

    uint64_t Size() const override { return size_; }

    bool ReadAt(uint64_t off, void* dst, size_t len) const override {
        if (len == 0) return true;
        if (off > size_ || len > size_ - off) return false;
        uint8_t* p = static_cast<uint8_t*>(dst);
        uint64_t cur = baseOff_ + off;
        size_t rem = len;
        while (rem > 0) {
            ssize_t r = pread(fd_, p, rem, static_cast<off_t>(cur));
            if (r <= 0) {
                if (r < 0 && errno == EINTR) continue;
                return false;
            }
            p += static_cast<size_t>(r);
            cur += static_cast<uint64_t>(r);
            rem -= static_cast<size_t>(r);
        }
        return true;
    }

private:
    int fd_ = -1;
    uint64_t baseOff_ = 0;
    uint64_t size_ = 0;
    bool ownFd_ = false;
};

class MemBlockSource final : public BlockSource {
public:
    explicit MemBlockSource(std::vector<uint8_t> data) : data_(std::move(data)) {}
    uint64_t Size() const override { return data_.size(); }
    bool ReadAt(uint64_t off, void* dst, size_t len) const override {
        if (len == 0) return true;
        if (off > data_.size() || len > data_.size() - off) return false;
        std::memcpy(dst, data_.data() + off, len);
        return true;
    }
private:
    std::vector<uint8_t> data_;
};

class SparseBlockSource final : public BlockSource {
public:
    struct Chunk {
        uint64_t outStart = 0;
        uint64_t outEnd = 0;
        uint64_t inOff = 0;
        uint32_t fillVal = 0;
        uint16_t type = 0;
    };

    static std::unique_ptr<BlockSource> WrapIfSparse(std::unique_ptr<BlockSource> inner, std::string& err) {
        if (!inner || inner->Size() < 28) return inner;
        uint8_t hdr[28];
        if (!inner->ReadAt(0, hdr, 28)) return inner;
        if (Rd32(hdr) != 0xED26FF3Au) return inner;

        uint16_t major = Rd16(hdr + 4);
        uint16_t fileHdrSz = Rd16(hdr + 8);
        uint16_t chunkHdrSz = Rd16(hdr + 10);
        uint32_t blkSz = Rd32(hdr + 12);
        uint32_t totalBlks = Rd32(hdr + 16);
        uint32_t totalChunks = Rd32(hdr + 20);

        if (major != 1 || fileHdrSz < 28 || chunkHdrSz < 12 || blkSz == 0 || (blkSz & 3u) != 0) {
            err = "Invalid Android Sparse image header";
            return nullptr;
        }
        auto sp = std::make_unique<SparseBlockSource>();
        sp->inner_ = std::move(inner);
        sp->logicalSize_ = static_cast<uint64_t>(totalBlks) * blkSz;
        sp->chunks_.reserve(totalChunks);

        uint64_t inPos = fileHdrSz;
        uint64_t outPos = 0;
        std::vector<uint8_t> chdr(chunkHdrSz);
        for (uint32_t i = 0; i < totalChunks; ++i) {
            if (!sp->inner_->ReadAt(inPos, chdr.data(), chunkHdrSz)) {
                err = "Truncated Android Sparse chunk header";
                return nullptr;
            }
            uint16_t ctype = Rd16(chdr.data());
            uint32_t chunkBlks = Rd32(chdr.data() + 4);
            uint32_t totalSz = Rd32(chdr.data() + 8);
            if (totalSz < chunkHdrSz || inPos + totalSz > sp->inner_->Size()) {
                err = "Android Sparse chunk out of bounds";
                return nullptr;
            }
            uint64_t payloadOff = inPos + chunkHdrSz;
            uint64_t payloadSz = static_cast<uint64_t>(totalSz) - chunkHdrSz;
            uint64_t outBytes = static_cast<uint64_t>(chunkBlks) * blkSz;

            if (ctype == 0xCAC1u) { // RAW
                if (payloadSz < outBytes) {
                    err = "Android Sparse RAW chunk truncated";
                    return nullptr;
                }
                sp->chunks_.push_back(Chunk{ outPos, outPos + outBytes, payloadOff, 0, ctype });
                outPos += outBytes;
            } else if (ctype == 0xCAC2u) { // FILL
                uint8_t fbuf[4] = {};
                if (payloadSz < 4 || !sp->inner_->ReadAt(payloadOff, fbuf, 4)) {
                    err = "Android Sparse FILL chunk truncated";
                    return nullptr;
                }
                sp->chunks_.push_back(Chunk{ outPos, outPos + outBytes, 0, Rd32(fbuf), ctype });
                outPos += outBytes;
            } else if (ctype == 0xCAC3u) { // DONT_CARE
                sp->chunks_.push_back(Chunk{ outPos, outPos + outBytes, 0, 0, ctype });
                outPos += outBytes;
            } else if (ctype == 0xCAC4u) { // CRC32
                // No logical output bytes
            } else {
                err = "Unknown Android Sparse chunk type";
                return nullptr;
            }
            inPos += totalSz;
        }
        if (outPos > sp->logicalSize_) sp->logicalSize_ = outPos;
        return sp;
    }

    uint64_t Size() const override { return logicalSize_; }

    bool ReadAt(uint64_t off, void* dst, size_t len) const override {
        if (len == 0) return true;
        if (off > logicalSize_ || len > logicalSize_ - off) return false;
        uint8_t* out = static_cast<uint8_t*>(dst);
        uint64_t cur = off;
        size_t rem = len;

        auto it = std::upper_bound(
            chunks_.begin(), chunks_.end(), cur,
            [](uint64_t pos, const Chunk& c) { return pos < c.outEnd; });

        while (rem > 0) {
            if (it == chunks_.end() || cur < it->outStart) {
                size_t gap = (it == chunks_.end())
                    ? rem
                    : static_cast<size_t>(std::min<uint64_t>(rem, it->outStart - cur));
                std::memset(out, 0, gap);
                out += gap;
                cur += gap;
                rem -= gap;
                continue;
            }
            size_t take = static_cast<size_t>(std::min<uint64_t>(rem, it->outEnd - cur));
            uint64_t delta = cur - it->outStart;
            if (it->type == 0xCAC1u) {
                if (!inner_->ReadAt(it->inOff + delta, out, take)) return false;
            } else if (it->type == 0xCAC3u || it->fillVal == 0) {
                std::memset(out, 0, take);
            } else {
                uint8_t pat[4] = {
                    static_cast<uint8_t>(it->fillVal & 0xFFu),
                    static_cast<uint8_t>((it->fillVal >> 8) & 0xFFu),
                    static_cast<uint8_t>((it->fillVal >> 16) & 0xFFu),
                    static_cast<uint8_t>((it->fillVal >> 24) & 0xFFu),
                };
                for (size_t i = 0; i < take; ++i) {
                    out[i] = pat[(delta + i) & 3u];
                }
            }
            out += take;
            cur += take;
            rem -= take;
            if (cur >= it->outEnd) ++it;
        }
        return true;
    }

private:
    std::unique_ptr<BlockSource> inner_;
    std::vector<Chunk> chunks_;
    uint64_t logicalSize_ = 0;
};

// ============================================================================
// Minimal ZIP64 reader over any BlockSource (used for outer GSI .zip & .apex/.capex)
// ============================================================================
struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t lfhOff = 0;
};

static bool ParseZipEntries(const BlockSource& src, std::vector<ZipEntry>& out, std::string& err) {
    out.clear();
    const uint64_t fsz = src.Size();
    if (fsz < 22) {
        err = "ZIP archive too small";
        return false;
    }
    const size_t tailLen = static_cast<size_t>(std::min<uint64_t>(fsz, 65557ull));
    const uint64_t tailStart = fsz - tailLen;
    std::vector<uint8_t> tail(tailLen);
    if (!src.ReadAt(tailStart, tail.data(), tailLen)) {
        err = "Failed reading ZIP tail";
        return false;
    }
    int64_t eocdIdx = -1;
    for (int64_t i = static_cast<int64_t>(tailLen) - 22; i >= 0; --i) {
        if (Rd32(tail.data() + i) == 0x06054b50u) {
            uint16_t cmt = Rd16(tail.data() + i + 20);
            if (static_cast<uint64_t>(i) + 22u + cmt <= tailLen) {
                eocdIdx = i;
                break;
            }
        }
    }
    if (eocdIdx < 0) {
        err = "ZIP End-of-Central-Directory not found";
        return false;
    }
    const uint64_t eocdPos = tailStart + static_cast<uint64_t>(eocdIdx);
    uint64_t cdSize = Rd32(tail.data() + eocdIdx + 12);
    uint64_t cdOff = Rd32(tail.data() + eocdIdx + 16);

    if ((cdSize == 0xFFFFFFFFull || cdOff == 0xFFFFFFFFull || Rd16(tail.data() + eocdIdx + 10) == 0xFFFFu) &&
        eocdPos >= 20) {
        uint8_t loc[20];
        if (src.ReadAt(eocdPos - 20, loc, 20) && Rd32(loc) == 0x07064b50u) {
            uint64_t z64Off = Rd64(loc + 8);
            uint8_t z64[56];
            if (src.ReadAt(z64Off, z64, 56) && Rd32(z64) == 0x06064b50u) {
                cdSize = Rd64(z64 + 40);
                cdOff = Rd64(z64 + 48);
            }
        }
    }
    if (cdOff > fsz || cdSize > fsz - cdOff || cdSize > 64u * 1024u * 1024u) {
        err = "Invalid ZIP central directory bounds";
        return false;
    }
    std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
    if (!src.ReadAt(cdOff, cd.data(), cd.size())) {
        err = "Failed reading ZIP central directory";
        return false;
    }
    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        if (Rd32(cd.data() + pos) != 0x02014b50u) break;
        ZipEntry ze;
        ze.method = Rd16(cd.data() + pos + 10);
        ze.compSize = Rd32(cd.data() + pos + 20);
        ze.uncompSize = Rd32(cd.data() + pos + 24);
        uint16_t nameLen = Rd16(cd.data() + pos + 28);
        uint16_t extraLen = Rd16(cd.data() + pos + 30);
        uint16_t cmtLen = Rd16(cd.data() + pos + 32);
        ze.lfhOff = Rd32(cd.data() + pos + 42);
        if (pos + 46 + nameLen + extraLen + cmtLen > cd.size()) {
            err = "Truncated ZIP central directory entry";
            return false;
        }
        ze.name.assign(reinterpret_cast<const char*>(cd.data() + pos + 46), nameLen);
        const uint8_t* extra = cd.data() + pos + 46 + nameLen;
        size_t ep = 0;
        while (ep + 4 <= extraLen) {
            uint16_t eid = Rd16(extra + ep);
            uint16_t esz = Rd16(extra + ep + 2);
            ep += 4;
            if (ep + esz > extraLen) break;
            if (eid == 0x0001u) {
                size_t zp = 0;
                if (ze.uncompSize == 0xFFFFFFFFull && zp + 8 <= esz) { ze.uncompSize = Rd64(extra + ep + zp); zp += 8; }
                if (ze.compSize == 0xFFFFFFFFull && zp + 8 <= esz) { ze.compSize = Rd64(extra + ep + zp); zp += 8; }
                if (ze.lfhOff == 0xFFFFFFFFull && zp + 8 <= esz) { ze.lfhOff = Rd64(extra + ep + zp); zp += 8; }
            }
            ep += esz;
        }
        out.push_back(std::move(ze));
        pos += 46 + nameLen + extraLen + cmtLen;
    }
    return true;
}

static bool LocateZipDataOffset(const BlockSource& src, const ZipEntry& ze, uint64_t& dataOffOut, std::string& err) {
    uint8_t lfh[30];
    if (!src.ReadAt(ze.lfhOff, lfh, 30) || Rd32(lfh) != 0x04034b50u) {
        err = "Invalid ZIP local file header for " + ze.name;
        return false;
    }
    uint64_t dataOff = ze.lfhOff + 30u + Rd16(lfh + 26) + Rd16(lfh + 28);
    if (dataOff > src.Size() || ze.compSize > src.Size() - dataOff) {
        err = "ZIP entry data out of bounds: " + ze.name;
        return false;
    }
    dataOffOut = dataOff;
    return true;
}

static bool ReadZipEntryToMem(const BlockSource& src,
                              const ZipEntry& ze,
                              std::vector<uint8_t>& out,
                              std::string& err,
                              uint64_t maxBytes = 512ull * 1024ull * 1024ull) {
    out.clear();
    uint64_t dataOff = 0;
    if (!LocateZipDataOffset(src, ze, dataOff, err)) return false;
    if (ze.uncompSize > maxBytes) {
        err = "ZIP entry too large for memory buffer: " + ze.name;
        return false;
    }
    if (ze.method == 0) {
        out.resize(static_cast<size_t>(ze.compSize));
        if (!src.ReadAt(dataOff, out.data(), out.size())) {
            err = "Failed reading stored ZIP entry: " + ze.name;
            return false;
        }
        return true;
    }
    if (ze.method != 8) {
        err = "Unsupported ZIP compression method " + std::to_string(ze.method) + " for " + ze.name;
        return false;
    }
    out.reserve(static_cast<size_t>(ze.uncompSize));
    z_stream zs = {};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        err = "zlib inflateInit2 failed";
        return false;
    }
    std::vector<uint8_t> inBuf(262144u);
    std::vector<uint8_t> outBuf(262144u);
    uint64_t rem = ze.compSize;
    uint64_t curOff = dataOff;
    int zrc = Z_OK;
    bool ok = true;
    while (zrc != Z_STREAM_END) {
        if (zs.avail_in == 0) {
            if (rem == 0) break;
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, inBuf.size()));
            if (!src.ReadAt(curOff, inBuf.data(), chunk)) { ok = false; break; }
            curOff += chunk;
            rem -= chunk;
            zs.next_in = inBuf.data();
            zs.avail_in = static_cast<uInt>(chunk);
        }
        zs.next_out = outBuf.data();
        zs.avail_out = static_cast<uInt>(outBuf.size());
        zrc = inflate(&zs, Z_NO_FLUSH);
        if (zrc != Z_OK && zrc != Z_STREAM_END) { ok = false; break; }
        size_t have = outBuf.size() - zs.avail_out;
        if (have > 0) {
            if (out.size() + have > maxBytes) { ok = false; break; }
            out.insert(out.end(), outBuf.data(), outBuf.data() + have);
        }
    }
    inflateEnd(&zs);
    if (!ok || zrc != Z_STREAM_END) {
        err = "Failed inflating ZIP entry: " + ze.name;
        return false;
    }
    return true;
}

static bool ExtractZipEntryToFile(const BlockSource& src,
                                  const ZipEntry& ze,
                                  const std::string& dstPath,
                                  std::string& err,
                                  const std::function<void(uint64_t done, uint64_t total)>& onProgress,
                                  const std::atomic<bool>* cancelFlag) {
    uint64_t dataOff = 0;
    if (!LocateZipDataOffset(src, ze, dataOff, err)) return false;
    auto sl = dstPath.rfind('/');
    if (sl != std::string::npos) MkdirP(dstPath.substr(0, sl));
    unlink(dstPath.c_str());
    int outFd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (outFd < 0) {
        err = "Cannot create temp image file: " + dstPath;
        return false;
    }
    struct FdGuard { int fd; ~FdGuard() { if (fd >= 0) close(fd); } } guard{outFd};

    std::vector<uint8_t> inBuf(512u * 1024u);
    std::vector<uint8_t> outBuf(512u * 1024u);
    uint64_t written = 0;
    uint64_t lastEmit = 0;
    const uint64_t total = ze.uncompSize > 0 ? ze.uncompSize : ze.compSize;

    if (ze.method == 0) {
        uint64_t rem = ze.compSize;
        uint64_t curOff = dataOff;
        while (rem > 0) {
            if (cancelFlag && cancelFlag->load()) { err = "CANCELLED"; return false; }
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, inBuf.size()));
            if (!src.ReadAt(curOff, inBuf.data(), chunk) || !WriteAllFd(outFd, inBuf.data(), chunk)) {
                err = "Failed copying stored ZIP entry: " + ze.name;
                return false;
            }
            curOff += chunk;
            rem -= chunk;
            written += chunk;
            if (onProgress && written - lastEmit >= 4u * 1024u * 1024u) {
                lastEmit = written;
                onProgress(written, total);
            }
        }
        if (onProgress) onProgress(total, total);
        return true;
    }
    if (ze.method != 8) {
        err = "Unsupported ZIP compression method for " + ze.name;
        return false;
    }
    z_stream zs = {};
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
        err = "zlib inflateInit2 failed";
        return false;
    }
    uint64_t rem = ze.compSize;
    uint64_t curOff = dataOff;
    int zrc = Z_OK;
    bool ok = true;
    while (zrc != Z_STREAM_END) {
        if (cancelFlag && cancelFlag->load()) {
            inflateEnd(&zs);
            err = "CANCELLED";
            return false;
        }
        if (zs.avail_in == 0) {
            if (rem == 0) break;
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, inBuf.size()));
            if (!src.ReadAt(curOff, inBuf.data(), chunk)) { ok = false; break; }
            curOff += chunk;
            rem -= chunk;
            zs.next_in = inBuf.data();
            zs.avail_in = static_cast<uInt>(chunk);
        }
        zs.next_out = outBuf.data();
        zs.avail_out = static_cast<uInt>(outBuf.size());
        zrc = inflate(&zs, Z_NO_FLUSH);
        if (zrc != Z_OK && zrc != Z_STREAM_END) { ok = false; break; }
        size_t have = outBuf.size() - zs.avail_out;
        if (have > 0) {
            if (!WriteAllFd(outFd, outBuf.data(), have)) { ok = false; break; }
            written += have;
            if (onProgress && written - lastEmit >= 4u * 1024u * 1024u) {
                lastEmit = written;
                onProgress(written, total);
            }
        }
    }
    inflateEnd(&zs);
    if (!ok || zrc != Z_STREAM_END) {
        err = "Failed inflating ZIP entry: " + ze.name;
        return false;
    }
    if (onProgress) onProgress(total, total);
    return true;
}

// ============================================================================
// Extraction context shared by ext4 & EROFS extractors
// ============================================================================
struct ExtractStats {
    int files = 0;
    int dirs = 0;
    int symlinksOk = 0;
    int symlinksDeferred = 0;
    std::vector<std::pair<std::string, std::string>> deferredSymlinks; // (relUnderRootfs, target)
    std::unordered_map<uint64_t, std::string> hardlinkMap;
};

static bool EmitSymlink(const std::string& rootfsDir,
                        const std::string& relPath,
                        const std::string& target,
                        ExtractStats& stats) {
    const std::string full = rootfsDir + "/" + relPath;
    auto sl = full.rfind('/');
    if (sl != std::string::npos) MkdirP(full.substr(0, sl));
    unlink(full.c_str());
    if (symlink(target.c_str(), full.c_str()) == 0) {
        ++stats.symlinksOk;
    } else {
        ++stats.symlinksDeferred;
        stats.deferredSymlinks.emplace_back(relPath, target);
    }
    return true;
}

// ============================================================================
// ext4 userspace read-only filesystem extractor
// ============================================================================
class Ext4Extractor {
public:
    bool Init(const BlockSource& src, std::string& err) {
        src_ = &src;
        if (src.Size() < 2048) {
            err = "Image too small for ext4 superblock";
            return false;
        }
        uint8_t sb[1024];
        if (!src.ReadAt(1024, sb, sizeof(sb))) {
            err = "Failed reading ext4 superblock";
            return false;
        }
        if (Rd16(sb + 56) != 0xEF53u) {
            err = "Not an ext4 filesystem";
            return false;
        }
        uint32_t logBlk = Rd32(sb + 24);
        if (logBlk > 6) {
            err = "Invalid ext4 block size";
            return false;
        }
        blkSz_ = 1024u << logBlk;
        inodesCount_ = Rd32(sb + 0);
        inodesPerGroup_ = Rd32(sb + 40);
        incompat_ = Rd32(sb + 96);
        inodeSz_ = Rd16(sb + 88);
        if (inodeSz_ < 128) inodeSz_ = 128;
        descSz_ = (incompat_ & 0x80u) ? Rd16(sb + 254) : 32;
        if (descSz_ < 32) descSz_ = 32;
        if (inodesPerGroup_ == 0) {
            err = "Invalid ext4 inodes_per_group";
            return false;
        }
        gdtOff_ = (blkSz_ == 1024u) ? 2048u : blkSz_;
        numGroups_ = (inodesCount_ + inodesPerGroup_ - 1u) / inodesPerGroup_;
        // Cache inode table block offsets for every block group
        inodeTableBlks_.resize(numGroups_, 0);
        std::vector<uint8_t> gd(descSz_);
        for (uint32_t g = 0; g < numGroups_; ++g) {
            if (!src_->ReadAt(gdtOff_ + static_cast<uint64_t>(g) * descSz_, gd.data(), descSz_)) {
                err = "Truncated ext4 group descriptor table";
                return false;
            }
            uint64_t lo = Rd32(gd.data() + 8);
            uint64_t hi = (descSz_ >= 64) ? Rd32(gd.data() + 40) : 0;
            inodeTableBlks_[g] = lo | (hi << 32);
        }
        return true;
    }

    struct Inode {
        uint16_t mode = 0;
        uint16_t linksCount = 0;
        uint32_t flags = 0;
        uint32_t blocksLo = 0;
        uint64_t fileAcl = 0;
        uint64_t size = 0;
        uint8_t iblock[60] = {};
    };

    bool ReadInode(uint32_t ino, Inode& out) const {
        if (ino == 0 || ino > inodesCount_) return false;
        uint32_t grp = (ino - 1u) / inodesPerGroup_;
        uint32_t idx = (ino - 1u) % inodesPerGroup_;
        if (grp >= inodeTableBlks_.size()) return false;
        uint64_t off = inodeTableBlks_[grp] * blkSz_ + static_cast<uint64_t>(idx) * inodeSz_;
        uint8_t raw[128];
        if (!src_->ReadAt(off, raw, sizeof(raw))) return false;
        out.mode = Rd16(raw + 0);
        out.linksCount = Rd16(raw + 26);
        out.blocksLo = Rd32(raw + 28);
        out.flags = Rd32(raw + 32);
        uint32_t szLo = Rd32(raw + 4);
        uint32_t szHi = Rd32(raw + 108);
        out.fileAcl = Rd32(raw + 104);
        out.size = ((out.mode & 0xF000u) == 0x8000u)
            ? (static_cast<uint64_t>(szLo) | (static_cast<uint64_t>(szHi) << 32))
            : static_cast<uint64_t>(szLo);
        std::memcpy(out.iblock, raw + 40, 60);
        return true;
    }

    struct DataRun {
        uint64_t logicalBlk = 0;
        uint64_t physBlk = 0;
        uint32_t count = 0;
        bool zero = false;
    };

    bool CollectExtents(const uint8_t* node, size_t nodeLen, std::vector<DataRun>& runs, int depthGuard = 0) const {
        if (nodeLen < 12 || depthGuard > 6) return false;
        uint16_t magic = Rd16(node + 0);
        uint16_t entries = Rd16(node + 2);
        uint16_t depth = Rd16(node + 6);
        if (magic != 0xF30Au) return false;
        if (12u + static_cast<size_t>(entries) * 12u > nodeLen) return false;
        if (depth == 0) {
            for (uint16_t i = 0; i < entries; ++i) {
                const uint8_t* e = node + 12 + i * 12;
                uint32_t eeBlk = Rd32(e + 0);
                uint16_t eeLen = Rd16(e + 4);
                uint16_t eeHi = Rd16(e + 6);
                uint32_t eeLo = Rd32(e + 8);
                bool uninit = eeLen > 32768u;
                uint32_t realLen = uninit ? static_cast<uint32_t>(eeLen - 32768u) : eeLen;
                uint64_t phys = static_cast<uint64_t>(eeLo) | (static_cast<uint64_t>(eeHi) << 32);
                runs.push_back(DataRun{ eeBlk, phys, realLen, uninit });
            }
            return true;
        }
        std::vector<uint8_t> childBuf(blkSz_);
        for (uint16_t i = 0; i < entries; ++i) {
            const uint8_t* idx = node + 12 + i * 12;
            uint32_t lo = Rd32(idx + 4);
            uint16_t hi = Rd16(idx + 8);
            uint64_t phys = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32);
            if (!src_->ReadAt(phys * blkSz_, childBuf.data(), blkSz_)) return false;
            if (!CollectExtents(childBuf.data(), blkSz_, runs, depthGuard + 1)) return false;
        }
        return true;
    }

    bool CollectIndirect(uint32_t blk, int level, uint64_t& curLogical, uint64_t maxLogical,
                         std::vector<DataRun>& runs) const {
        if (curLogical >= maxLogical) return true;
        const uint32_t ptrsPerBlk = blkSz_ / 4u;
        if (blk == 0) {
            uint64_t span = 1;
            for (int l = 0; l < level; ++l) span *= ptrsPerBlk;
            curLogical += span;
            return true;
        }
        if (level == 0) {
            runs.push_back(DataRun{ curLogical, blk, 1u, false });
            ++curLogical;
            return true;
        }
        std::vector<uint8_t> buf(blkSz_);
        if (!src_->ReadAt(static_cast<uint64_t>(blk) * blkSz_, buf.data(), blkSz_)) return false;
        for (uint32_t i = 0; i < ptrsPerBlk && curLogical < maxLogical; ++i) {
            uint32_t child = Rd32(buf.data() + i * 4u);
            if (!CollectIndirect(child, level - 1, curLogical, maxLogical, runs)) return false;
        }
        return true;
    }

    bool CollectRuns(const Inode& in, std::vector<DataRun>& runs) const {
        runs.clear();
        if (in.size == 0) return true;
        if (in.flags & 0x80000u) { // EXT4_EXTENTS_FL
            return CollectExtents(in.iblock, 60, runs);
        }
        uint64_t totalBlks = (in.size + blkSz_ - 1u) / blkSz_;
        uint64_t curLogical = 0;
        for (int i = 0; i < 12 && curLogical < totalBlks; ++i) {
            uint32_t b = Rd32(in.iblock + i * 4);
            if (b != 0) runs.push_back(DataRun{ curLogical, b, 1u, false });
            ++curLogical;
        }
        if (curLogical < totalBlks) {
            if (!CollectIndirect(Rd32(in.iblock + 12 * 4), 1, curLogical, totalBlks, runs)) return false;
        }
        if (curLogical < totalBlks) {
            if (!CollectIndirect(Rd32(in.iblock + 13 * 4), 2, curLogical, totalBlks, runs)) return false;
        }
        if (curLogical < totalBlks) {
            if (!CollectIndirect(Rd32(in.iblock + 14 * 4), 3, curLogical, totalBlks, runs)) return false;
        }
        return true;
    }

    bool IsFastSymlink(const Inode& in) const {
        if ((in.mode & 0xF000u) != 0xA000u || in.size > 60) return false;
        if (in.flags & 0x80000u) return false;
        uint32_t eaBlocks = in.fileAcl ? (blkSz_ >> 9) : 0u;
        return in.blocksLo == 0 || in.blocksLo == eaBlocks;
    }

    bool ReadInodeBytes(const Inode& in, std::vector<uint8_t>& out, uint64_t maxBytes = 64ull * 1024ull * 1024ull) const {
        out.clear();
        if (in.size > maxBytes) return false;
        if (IsFastSymlink(in)) {
            out.assign(in.iblock, in.iblock + in.size);
            return true;
        }
        out.assign(static_cast<size_t>(in.size), 0);
        if (in.size == 0) return true;
        std::vector<DataRun> runs;
        if (!CollectRuns(in, runs)) return false;
        for (const auto& r : runs) {
            if (r.zero) continue;
            uint64_t off = r.logicalBlk * blkSz_;
            if (off >= in.size) continue;
            uint64_t bytes = std::min<uint64_t>(in.size - off, static_cast<uint64_t>(r.count) * blkSz_);
            if (!src_->ReadAt(r.physBlk * blkSz_, out.data() + off, static_cast<size_t>(bytes))) {
                return false;
            }
        }
        return true;
    }

    struct DirEntry {
        std::string name;
        uint32_t ino = 0;
        uint8_t ftype = 0;
    };

    bool ReadDir(uint32_t dirIno, std::vector<DirEntry>& entries) const {
        entries.clear();
        Inode in;
        if (!ReadInode(dirIno, in) || (in.mode & 0xF000u) != 0x4000u) return false;
        std::vector<uint8_t> data;
        if (!ReadInodeBytes(in, data)) return false;
        size_t pos = 0;
        while (pos + 8 <= data.size()) {
            uint32_t eIno = Rd32(data.data() + pos);
            uint16_t recLen = Rd16(data.data() + pos + 4);
            uint8_t nameLen = data[pos + 6];
            uint8_t ftype = data[pos + 7];
            if (recLen < 8 || pos + recLen > data.size()) break;
            if (eIno != 0 && nameLen > 0 && pos + 8 + nameLen <= data.size()) {
                std::string name(reinterpret_cast<const char*>(data.data() + pos + 8), nameLen);
                entries.push_back(DirEntry{ std::move(name), eIno, ftype });
            }
            pos += recLen;
        }
        return true;
    }

    uint32_t LookupPath(const std::string& path) const {
        uint32_t cur = 2; // root inode
        size_t pos = 0;
        while (pos < path.size()) {
            while (pos < path.size() && path[pos] == '/') ++pos;
            if (pos >= path.size()) break;
            size_t next = path.find('/', pos);
            std::string comp = (next == std::string::npos) ? path.substr(pos) : path.substr(pos, next - pos);
            pos = (next == std::string::npos) ? path.size() : next;
            std::vector<DirEntry> ents;
            if (!ReadDir(cur, ents)) return 0;
            uint32_t found = 0;
            for (const auto& e : ents) {
                if (e.name == comp) { found = e.ino; break; }
            }
            if (found == 0) return 0;
            cur = found;
        }
        return cur;
    }

    bool ExtractFileToHost(const Inode& in, const std::string& dstPath, mode_t mode) const {
        auto sl = dstPath.rfind('/');
        if (sl != std::string::npos) MkdirP(dstPath.substr(0, sl));
        unlink(dstPath.c_str());
        int fd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
        if (fd < 0) return false;
        struct FdGuard { int fd; ~FdGuard() { if (fd >= 0) close(fd); } } guard{fd};

        if (in.size == 0) {
            fchmod(fd, mode);
            return true;
        }
        std::vector<DataRun> runs;
        if (!CollectRuns(in, runs)) return false;
        std::sort(runs.begin(), runs.end(),
                  [](const DataRun& a, const DataRun& b) { return a.logicalBlk < b.logicalBlk; });

        std::vector<uint8_t> buf(262144u);
        std::vector<uint8_t> zeros(65536u, 0);
        uint64_t curOut = 0;

        auto emitZeros = [&](uint64_t n) -> bool {
            while (n > 0) {
                size_t c = static_cast<size_t>(std::min<uint64_t>(n, zeros.size()));
                if (!WriteAllFd(fd, zeros.data(), c)) return false;
                n -= c;
                curOut += c;
            }
            return true;
        };

        for (const auto& r : runs) {
            uint64_t runStart = r.logicalBlk * blkSz_;
            if (runStart >= in.size) break;
            if (runStart > curOut) {
                if (!emitZeros(runStart - curOut)) return false;
            }
            uint64_t runBytes = std::min<uint64_t>(in.size - runStart, static_cast<uint64_t>(r.count) * blkSz_);
            if (r.zero) {
                if (!emitZeros(runBytes)) return false;
                continue;
            }
            uint64_t srcOff = r.physBlk * blkSz_;
            uint64_t rem = runBytes;
            while (rem > 0) {
                size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, buf.size()));
                if (!src_->ReadAt(srcOff, buf.data(), chunk)) return false;
                if (!WriteAllFd(fd, buf.data(), chunk)) return false;
                srcOff += chunk;
                rem -= chunk;
                curOut += chunk;
            }
        }
        if (curOut < in.size) {
            if (!emitZeros(in.size - curOut)) return false;
        }
        fchmod(fd, mode);
        return true;
    }

    bool ExtractTree(const std::string& rootfsDir,
                     const std::string& relPrefix,
                     ExtractStats& stats,
                     std::string& err,
                     const std::function<void(int filesDone, int estTotal)>& onFileProgress,
                     const std::atomic<bool>* cancelFlag) const {
        const int estTotal = static_cast<int>(inodesCount_ > 0 ? inodesCount_ : 1);
        return ExtractDirRec(2, rootfsDir, relPrefix, stats, err, onFileProgress, estTotal, cancelFlag, 0);
    }

private:
    bool ExtractDirRec(uint32_t dirIno,
                       const std::string& rootfsDir,
                       const std::string& relDir,
                       ExtractStats& stats,
                       std::string& err,
                       const std::function<void(int, int)>& onFileProgress,
                       int estTotal,
                       const std::atomic<bool>* cancelFlag,
                       int depth) const {
        if (depth > 64) {
            err = "ext4 directory recursion limit exceeded";
            return false;
        }
        if (cancelFlag && cancelFlag->load()) {
            err = "CANCELLED";
            return false;
        }
        std::vector<DirEntry> ents;
        if (!ReadDir(dirIno, ents)) {
            err = "Failed reading ext4 directory inode " + std::to_string(dirIno);
            return false;
        }
        for (const auto& e : ents) {
            if (cancelFlag && cancelFlag->load()) { err = "CANCELLED"; return false; }
            if (!IsSafeRelComponent(e.name) || e.name == "lost+found") continue;
            Inode child;
            if (!ReadInode(e.ino, child)) continue;
            std::string childRel = relDir.empty() ? e.name : (relDir + "/" + e.name);
            std::string childFull = rootfsDir + "/" + childRel;
            uint16_t ft = child.mode & 0xF000u;

            if (ft == 0x4000u) { // DIR
                MkdirP(childFull);
                chmod(childFull.c_str(), ((child.mode & 0777u) | 0700u) & ~static_cast<mode_t>(0022u));
                ++stats.dirs;
                if (!ExtractDirRec(e.ino, rootfsDir, childRel, stats, err, onFileProgress, estTotal, cancelFlag, depth + 1)) {
                    return false;
                }
            } else if (ft == 0xA000u) { // SYMLINK
                std::vector<uint8_t> tgt;
                if (ReadInodeBytes(child, tgt, 4096)) {
                    std::string target(reinterpret_cast<const char*>(tgt.data()), tgt.size());
                    EmitSymlink(rootfsDir, childRel, target, stats);
                }
            } else if (ft == 0x8000u) { // REG
                mode_t fmode = ((child.mode & 0755u) | 0644u) & ~static_cast<mode_t>(0022u);
                if (child.linksCount > 1) {
                    auto it = stats.hardlinkMap.find(e.ino);
                    if (it != stats.hardlinkMap.end()) {
                        auto sl = childFull.rfind('/');
                        if (sl != std::string::npos) MkdirP(childFull.substr(0, sl));
                        unlink(childFull.c_str());
                        if (link(it->second.c_str(), childFull.c_str()) == 0 ||
                            CopyRegFile(it->second, childFull, fmode)) {
                            ++stats.files;
                            continue;
                        }
                    }
                }
                if (!ExtractFileToHost(child, childFull, fmode)) {
                    err = "Failed extracting ext4 file: " + childRel;
                    return false;
                }
                if (child.linksCount > 1) {
                    stats.hardlinkMap[e.ino] = childFull;
                }
                ++stats.files;
                if (onFileProgress && (stats.files % 128 == 0)) {
                    onFileProgress(stats.files, estTotal);
                }
            }
        }
        return true;
    }

    const BlockSource* src_ = nullptr;
    uint32_t blkSz_ = 4096;
    uint32_t inodesCount_ = 0;
    uint32_t inodesPerGroup_ = 0;
    uint32_t incompat_ = 0;
    uint16_t inodeSz_ = 256;
    uint16_t descSz_ = 32;
    uint32_t gdtOff_ = 4096;
    uint32_t numGroups_ = 0;
    std::vector<uint64_t> inodeTableBlks_;
};

// ============================================================================
// EROFS userspace read-only filesystem extractor (plain + inline + chunk + LZ4)
// ============================================================================
static bool Lz4DecompressBlock(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen) {
    // EROFS uses LZ4_decompress_safe_partial semantics: the compressed pcluster may
    // encode extra tail bytes past dstLen (targetOutputSize), so clamp the final
    // literal/match run at dstLen and stop cleanly once dp == dstLen.
    size_t sp = 0, dp = 0;
    while (sp < srcLen && dp < dstLen) {
        uint8_t tok = src[sp++];
        size_t litLen = tok >> 4;
        if (litLen == 15) {
            while (sp < srcLen) {
                uint8_t b = src[sp++];
                litLen += b;
                if (b != 255) break;
            }
        }
        if (sp + litLen > srcLen) return false;
        size_t copyLit = std::min(litLen, dstLen - dp);
        if (copyLit > 0) {
            std::memcpy(dst + dp, src + sp, copyLit);
            dp += copyLit;
        }
        sp += litLen;
        if (sp >= srcLen || dp >= dstLen) break;
        if (sp + 2 > srcLen) return false;
        uint16_t off = Rd16(src + sp);
        sp += 2;
        if (off == 0 || off > dp) return false;
        size_t matchLen = (tok & 0x0Fu) + 4u;
        if ((tok & 0x0Fu) == 15) {
            while (sp < srcLen) {
                uint8_t b = src[sp++];
                matchLen += b;
                if (b != 255) break;
            }
        }
        size_t copyMatch = std::min(matchLen, dstLen - dp);
        for (size_t i = 0; i < copyMatch; ++i) {
            dst[dp + i] = dst[dp - off + i];
        }
        dp += copyMatch;
    }
    return dp == dstLen;
}

class ErofsExtractor {
public:
    bool Init(const BlockSource& src, std::string& err) {
        src_ = &src;
        if (src.Size() < 1152) {
            err = "Image too small for EROFS superblock";
            return false;
        }
        uint8_t sb[128];
        if (!src.ReadAt(1024, sb, sizeof(sb))) {
            err = "Failed reading EROFS superblock";
            return false;
        }
        if (Rd32(sb + 0) != 0xE0F5E1E2u) {
            err = "Not an EROFS filesystem";
            return false;
        }
        blkSzBits_ = sb[12];
        if (blkSzBits_ < 9 || blkSzBits_ > 16) {
            err = "Unsupported EROFS block size bits";
            return false;
        }
        blkSz_ = 1u << blkSzBits_;
        rootNid_ = Rd16(sb + 14);
        inos_ = Rd64(sb + 16);
        metaBlkAddr_ = Rd32(sb + 40);
        featureIncompat_ = Rd32(sb + 80);
        packedNid_ = (featureIncompat_ & 0x80u) ? Rd64(sb + 96) : 0ull;
        return true;
    }

    struct Inode {
        uint64_t nid = 0;
        uint16_t format = 0;
        uint16_t mode = 0;
        uint16_t xattrIcount = 0;
        uint32_t rawBlkAddr = 0;
        uint64_t size = 0;
        uint32_t inodeSize = 32;
        uint32_t xattrSize = 0;
        uint8_t layout = 0;
    };

    uint64_t NidOffset(uint64_t nid) const {
        return static_cast<uint64_t>(metaBlkAddr_) * blkSz_ + (nid << 5);
    }

    bool ReadInode(uint64_t nid, Inode& out) const {
        uint8_t hdr[64];
        uint64_t off = NidOffset(nid);
        if (!src_->ReadAt(off, hdr, 32)) return false;
        out.nid = nid;
        out.format = Rd16(hdr + 0);
        uint8_t ver = out.format & 1u;
        out.layout = (out.format >> 1) & 7u;
        out.xattrIcount = Rd16(hdr + 2);
        out.mode = Rd16(hdr + 4);
        out.xattrSize = (out.xattrIcount == 0) ? 0u : (12u + (static_cast<uint32_t>(out.xattrIcount) - 1u) * 4u);
        if (ver == 0) { // compact 32B
            out.inodeSize = 32;
            out.size = Rd32(hdr + 8);
            out.rawBlkAddr = Rd32(hdr + 16);
        } else { // extended 64B
            if (!src_->ReadAt(off + 32, hdr + 32, 32)) return false;
            out.inodeSize = 64;
            out.size = Rd64(hdr + 8);
            out.rawBlkAddr = Rd32(hdr + 40);
        }
        return true;
    }

    bool ReadInodeData(const Inode& in, std::vector<uint8_t>& out, std::string& err) const {
        out.clear();
        if (in.size == 0) return true;
        if (in.size > 512ull * 1024ull * 1024ull) {
            err = "EROFS file exceeds safety limit";
            return false;
        }
        out.resize(static_cast<size_t>(in.size), 0);
        const uint64_t inlineOff = NidOffset(in.nid) + in.inodeSize + in.xattrSize;

        if (in.layout == 0) { // FLAT_PLAIN
            return src_->ReadAt(static_cast<uint64_t>(in.rawBlkAddr) * blkSz_, out.data(), out.size());
        }
        if (in.layout == 2) { // FLAT_INLINE
            uint64_t fullBlks = in.size / blkSz_;
            uint64_t tail = in.size % blkSz_;
            if (fullBlks > 0) {
                if (!src_->ReadAt(static_cast<uint64_t>(in.rawBlkAddr) * blkSz_, out.data(),
                                  static_cast<size_t>(fullBlks * blkSz_))) return false;
            }
            if (tail > 0) {
                if (!src_->ReadAt(inlineOff, out.data() + fullBlks * blkSz_, static_cast<size_t>(tail))) return false;
            }
            return true;
        }
        if (in.layout == 4) { // CHUNK_BASED
            uint16_t fmt = static_cast<uint16_t>(in.rawBlkAddr & 0xFFFFu);
            uint32_t chunkBits = blkSzBits_ + (fmt & 0x1Fu);
            uint64_t chunkSz = 1ull << chunkBits;
            bool isIdx = (fmt & 0x20u) != 0;
            uint64_t nChunks = (in.size + chunkSz - 1u) / chunkSz;
            uint64_t tabOff = (inlineOff + 7ull) & ~7ull;
            for (uint64_t i = 0; i < nChunks; ++i) {
                uint32_t blkAddr = 0xFFFFFFFFu;
                if (isIdx) {
                    uint8_t idx[8];
                    if (!src_->ReadAt(tabOff + i * 8u, idx, 8)) return false;
                    blkAddr = Rd32(idx + 4);
                } else {
                    uint8_t b4[4];
                    if (!src_->ReadAt(tabOff + i * 4u, b4, 4)) return false;
                    blkAddr = Rd32(b4);
                }
                uint64_t dstOff = i * chunkSz;
                size_t take = static_cast<size_t>(std::min<uint64_t>(chunkSz, in.size - dstOff));
                if (blkAddr == 0xFFFFFFFFu) {
                    std::memset(out.data() + dstOff, 0, take);
                } else {
                    if (!src_->ReadAt(static_cast<uint64_t>(blkAddr) * blkSz_, out.data() + dstOff, take)) return false;
                }
            }
            return true;
        }
        if (in.layout == 1 || in.layout == 3) { // COMPRESSED_FULL / COMPRESSED_COMPACT
            return ReadCompressedErofs(in, inlineOff, out, err);
        }
        err = "Unsupported EROFS inode layout " + std::to_string(in.layout);
        return false;
    }

    struct DirEntry {
        std::string name;
        uint64_t nid = 0;
        uint8_t ftype = 0;
    };

    bool ReadDir(uint64_t dirNid, std::vector<DirEntry>& entries, std::string& err) const {
        entries.clear();
        Inode in;
        if (!ReadInode(dirNid, in) || (in.mode & 0xF000u) != 0x4000u) return false;
        std::vector<uint8_t> data;
        if (!ReadInodeData(in, data, err)) return false;
        for (size_t blkOff = 0; blkOff < data.size(); blkOff += blkSz_) {
            size_t blkLen = std::min<size_t>(blkSz_, data.size() - blkOff);
            if (blkLen < 12) break;
            const uint8_t* blk = data.data() + blkOff;
            uint16_t nameoff0 = Rd16(blk + 8);
            if (nameoff0 < 12 || nameoff0 > blkLen) break;
            size_t count = nameoff0 / 12u;
            for (size_t i = 0; i < count; ++i) {
                const uint8_t* de = blk + i * 12u;
                uint64_t cnid = Rd64(de + 0);
                uint16_t noff = Rd16(de + 8);
                uint8_t ft = de[10];
                uint16_t nend = (i + 1 < count) ? Rd16(blk + (i + 1) * 12u + 8) : static_cast<uint16_t>(blkLen);
                if (noff >= blkLen || nend > blkLen || nend < noff) continue;
                size_t nlen = nend - noff;
                while (nlen > 0 && blk[noff + nlen - 1] == '\0') --nlen;
                if (nlen > 0) {
                    entries.push_back(DirEntry{ std::string(reinterpret_cast<const char*>(blk + noff), nlen), cnid, ft });
                }
            }
        }
        return true;
    }

    uint64_t LookupPath(const std::string& path) const {
        uint64_t cur = rootNid_;
        size_t pos = 0;
        std::string tmpErr;
        while (pos < path.size()) {
            while (pos < path.size() && path[pos] == '/') ++pos;
            if (pos >= path.size()) break;
            size_t next = path.find('/', pos);
            std::string comp = (next == std::string::npos) ? path.substr(pos) : path.substr(pos, next - pos);
            pos = (next == std::string::npos) ? path.size() : next;
            std::vector<DirEntry> ents;
            if (!ReadDir(cur, ents, tmpErr)) return 0;
            uint64_t found = 0;
            for (const auto& e : ents) {
                if (e.name == comp) { found = e.nid; break; }
            }
            if (found == 0) return 0;
            cur = found;
        }
        return cur;
    }

    bool ExtractTree(const std::string& rootfsDir,
                     const std::string& relPrefix,
                     ExtractStats& stats,
                     std::string& err,
                     const std::function<void(int, int)>& onFileProgress,
                     const std::atomic<bool>* cancelFlag) const {
        const int estTotal = static_cast<int>(inos_ > 0 ? inos_ : 1);
        return ExtractDirRec(rootNid_, rootfsDir, relPrefix, stats, err, onFileProgress, estTotal, cancelFlag, 0);
    }

private:
    bool ReadCompressedErofs(const Inode& in, uint64_t inlineOff, std::vector<uint8_t>& out, std::string& err) const {
        uint64_t hdrOff = (inlineOff + 7ull) & ~7ull;
        uint8_t mhdr[8];
        if (!src_->ReadAt(hdrOff, mhdr, 8)) return false;
        uint16_t advise = Rd16(mhdr + 4);
        uint8_t alg = mhdr[6]; // bit 0..3 head1 algo (0=LZ4, 2=DEFLATE), bit 4..7 head2
        uint8_t alg1 = alg & 0x0Fu;
        uint8_t alg2 = (alg >> 4) & 0x0Fu;
        uint8_t lclusterBits = blkSzBits_ + (mhdr[7] & 0x07u);
        uint32_t lclusterSz = 1u << lclusterBits;
        uint64_t nLclusters = (in.size + lclusterSz - 1u) / lclusterSz;
        bool bigPcluster = (advise & 0x06u) != 0; // BIG_PCLUSTER_1 (0x2) | BIG_PCLUSTER_2 (0x4)
        bool compact2B = (in.layout == 3) && ((advise & 0x01u) != 0); // Z_EROFS_ADVISE_COMPACTED_2B = 0x1

        struct LCluster {
            uint8_t type = 0; // 0=PLAIN, 1=HEAD1, 2=NONHEAD, 3=HEAD2
            uint16_t clusterofs = 0;
            uint32_t pblk = 0;
            uint32_t pblks = 1;
        };
        std::vector<LCluster> lcs(static_cast<size_t>(nLclusters));

        if (in.layout == 1) { // COMPRESSED_FULL: 8 bytes per lcluster
            uint64_t idxOff = hdrOff + 8u;
            std::vector<uint8_t> raw(static_cast<size_t>(nLclusters * 8u));
            if (!src_->ReadAt(idxOff, raw.data(), raw.size())) return false;
            for (size_t i = 0; i < lcs.size(); ++i) {
                uint16_t adv = Rd16(raw.data() + i * 8u);
                lcs[i].type = adv & 3u;
                lcs[i].clusterofs = Rd16(raw.data() + i * 8u + 2u);
                lcs[i].pblk = Rd32(raw.data() + i * 8u + 4u);
                lcs[i].pblks = 1;
            }
        } else { // COMPRESSED_COMPACT (Linux fs/erofs/zmap.c bit-exact layout)
            // Compact lcluster index starts at base = hdrOff + 8 (8-byte aligned).
            // Each compact entry encodes clusterofs/delta0 in bits [0..11] and type in bits [12..13].
            // - compact_4b: vcnt=2, packSz=8B (2 x 16-bit LE + 4B startblk)
            // - compact_2b: vcnt=16, packSz=32B (16 x 14-bit LE + 4B startblk), aligned to 32B:
            //   leading (32 - base%32)/4 lclusters and trailing remainder (<16) use compact_4b.
            uint64_t base = hdrOff + 8u;
            size_t totalIdx = lcs.size();
            size_t c4Init = 0;
            size_t c2Count = 0;
            if (compact2B) {
                c4Init = static_cast<size_t>((32u - (base % 32u)) / 4u);
                if (c4Init == 8u) c4Init = 0;
                if (c4Init > totalIdx) {
                    c4Init = 0;
                    c2Count = 0;
                } else {
                    c2Count = ((totalIdx - c4Init) / 16u) * 16u;
                }
            }

            struct PackSpan {
                size_t startIdx;
                size_t endIdx;
                uint32_t startblk;
            };
            std::vector<PackSpan> packs;
            uint64_t curOff = base;

            auto readPacks = [&](size_t startIdx, size_t count, bool is2b) -> bool {
                if (count == 0) return true;
                uint32_t vcnt = is2b ? 16u : 2u;
                uint32_t packSz = is2b ? 32u : 8u;
                size_t nPacks = (count + vcnt - 1u) / vcnt;
                std::vector<uint8_t> buf(nPacks * packSz);
                if (!src_->ReadAt(curOff, buf.data(), buf.size())) return false;
                curOff += buf.size();
                for (size_t pkIdx = 0; pkIdx < nPacks; ++pkIdx) {
                    const uint8_t* p = buf.data() + pkIdx * packSz;
                    uint32_t startblk = Rd32(p + packSz - 4u);
                    size_t sIdx = startIdx + pkIdx * vcnt;
                    size_t eIdx = std::min(startIdx + count, sIdx + vcnt);
                    for (size_t j = 0; j < eIdx - sIdx; ++j) {
                        uint32_t lo = 0;
                        if (is2b) {
                            uint32_t bitPos = static_cast<uint32_t>(j) * 14u;
                            uint32_t bytePos = bitPos >> 3;
                            uint32_t bitShift = bitPos & 7u;
                            uint32_t w = static_cast<uint32_t>(p[bytePos]) |
                                         (static_cast<uint32_t>(p[bytePos + 1]) << 8) |
                                         (static_cast<uint32_t>(p[bytePos + 2]) << 16);
                            lo = (w >> bitShift) & 0x3FFFu;
                        } else {
                            lo = Rd16(p + j * 2u);
                        }
                        auto& lc = lcs[sIdx + j];
                        lc.clusterofs = static_cast<uint16_t>(lo & 0x0FFFu);
                        lc.type = static_cast<uint8_t>((lo >> 12) & 0x03u);
                    }
                    packs.push_back(PackSpan{ sIdx, eIdx, startblk });
                }
                return true;
            };

            if (c2Count > 0) {
                if (!readPacks(0, c4Init, false) ||
                    !readPacks(c4Init, c2Count, true) ||
                    !readPacks(c4Init + c2Count, totalIdx - c4Init - c2Count, false)) {
                    err = "Failed decoding EROFS compact_2b lclusters";
                    return false;
                }
            } else {
                if (!readPacks(0, totalIdx, false)) {
                    err = "Failed decoding EROFS compact_4b lclusters";
                    return false;
                }
            }

            // Assign physical block addresses per pack (Linux fs/erofs/zmap.c):
            // In each compact pack, startblk is the blkaddr before the first non-CBLKCNT
            // advancement: if j==0 is a NONHEAD carrying D0_CBLKCNT (belonging to the HEAD
            // at the end of the previous pack), startblk is that HEAD's blkaddr and must
            // advance by CBLKCNT before the first HEAD in this pack.
            for (const auto& pk : packs) {
                uint32_t curPblk = pk.startblk;
                for (size_t idx = pk.startIdx; idx < pk.endIdx; ++idx) {
                    if (lcs[idx].type == 2) { // NONHEAD
                        lcs[idx].pblk = curPblk;
                        if (bigPcluster && (lcs[idx].clusterofs & 0x800u)) {
                            uint32_t cblkcnt = lcs[idx].clusterofs & 0x7FFu;
                            curPblk += (cblkcnt > 0 ? cblkcnt : 1u);
                        }
                    } else {
                        lcs[idx].pblk = curPblk;
                        bool nextHasCblkcnt = bigPcluster && (idx + 1 < lcs.size()) &&
                                              (lcs[idx + 1].type == 2) &&
                                              ((lcs[idx + 1].clusterofs & 0x800u) != 0);
                        if (!nextHasCblkcnt) {
                            curPblk += 1u;
                        }
                    }
                }
            }
        }

        // Decompress each pcluster starting at HEAD1 / HEAD2 / PLAIN
        for (size_t i = 0; i < lcs.size(); ++i) {
            if (lcs[i].type == 2) continue; // NONHEAD covered by previous HEAD
            uint64_t lStart = static_cast<uint64_t>(i) * lclusterSz + lcs[i].clusterofs;
            size_t nextHead = i + 1;
            while (nextHead < lcs.size() && lcs[nextHead].type == 2) ++nextHead;
            uint64_t lEnd = (nextHead < lcs.size())
                ? (static_cast<uint64_t>(nextHead) * lclusterSz + lcs[nextHead].clusterofs)
                : in.size;
            if (lEnd > in.size) lEnd = in.size;
            if (lEnd <= lStart) continue;
            size_t outLen = static_cast<size_t>(lEnd - lStart);

            uint32_t pblks = 1;
            if (bigPcluster && nextHead > i + 1 && lcs[i + 1].type == 2) {
                uint16_t c0 = lcs[i + 1].clusterofs;
                if (c0 & 0x800u) pblks = c0 & 0x7FFu;
            }
            if (pblks == 0) pblks = 1;
            size_t pBytes = static_cast<size_t>(pblks) * blkSz_;
            std::vector<uint8_t> comp(pBytes);
            if (!src_->ReadAt(static_cast<uint64_t>(lcs[i].pblk) * blkSz_, comp.data(), pBytes)) {
                err = "Failed reading EROFS compressed pcluster";
                return false;
            }
            if (lcs[i].type == 0) { // PLAIN
                size_t cp = std::min(outLen, comp.size());
                std::memcpy(out.data() + lStart, comp.data(), cp);
            } else {
                uint8_t useAlg = (lcs[i].type == 3) ? alg2 : alg1;
                // Trim leading zero padding (EROFS LZ4 uses zero-padded head)
                size_t nz = 0;
                while (nz < comp.size() && comp[nz] == 0) ++nz;
                if (useAlg == 0) { // LZ4
                    if (!Lz4DecompressBlock(comp.data() + nz, comp.size() - nz, out.data() + lStart, outLen)) {
                        // Retry from offset 0 in case uncompressed literal starts with 0x00 token
                        if (!Lz4DecompressBlock(comp.data(), comp.size(), out.data() + lStart, outLen)) {
                            err = "EROFS LZ4 decompression failed";
                            return false;
                        }
                    }
                } else if (useAlg == 2) { // DEFLATE
                    z_stream zs = {};
                    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
                    zs.next_in = comp.data() + nz;
                    zs.avail_in = static_cast<uInt>(comp.size() - nz);
                    zs.next_out = out.data() + lStart;
                    zs.avail_out = static_cast<uInt>(outLen);
                    int zrc = inflate(&zs, Z_FINISH);
                    inflateEnd(&zs);
                    if (zrc != Z_STREAM_END && zrc != Z_OK) {
                        err = "EROFS DEFLATE decompression failed";
                        return false;
                    }
                } else {
                    err = "Unsupported EROFS compression algorithm " + std::to_string(useAlg);
                    return false;
                }
            }
        }
        return true;
    }

    bool ExtractDirRec(uint64_t dirNid,
                       const std::string& rootfsDir,
                       const std::string& relDir,
                       ExtractStats& stats,
                       std::string& err,
                       const std::function<void(int, int)>& onFileProgress,
                       int estTotal,
                       const std::atomic<bool>* cancelFlag,
                       int depth) const {
        if (depth > 64) {
            err = "EROFS directory recursion limit exceeded";
            return false;
        }
        if (cancelFlag && cancelFlag->load()) { err = "CANCELLED"; return false; }
        std::vector<DirEntry> ents;
        if (!ReadDir(dirNid, ents, err)) return false;
        for (const auto& e : ents) {
            if (cancelFlag && cancelFlag->load()) { err = "CANCELLED"; return false; }
            if (!IsSafeRelComponent(e.name) || e.name == "lost+found") continue;
            Inode child;
            if (!ReadInode(e.nid, child)) continue;
            std::string childRel = relDir.empty() ? e.name : (relDir + "/" + e.name);
            std::string childFull = rootfsDir + "/" + childRel;
            uint16_t ft = child.mode & 0xF000u;

            if (ft == 0x4000u) {
                MkdirP(childFull);
                chmod(childFull.c_str(), ((child.mode & 0777u) | 0700u) & ~static_cast<mode_t>(0022u));
                ++stats.dirs;
                if (!ExtractDirRec(e.nid, rootfsDir, childRel, stats, err, onFileProgress, estTotal, cancelFlag, depth + 1)) {
                    return false;
                }
            } else if (ft == 0xA000u) {
                std::vector<uint8_t> tgt;
                if (ReadInodeData(child, tgt, err)) {
                    std::string target(reinterpret_cast<const char*>(tgt.data()), tgt.size());
                    EmitSymlink(rootfsDir, childRel, target, stats);
                }
            } else if (ft == 0x8000u) {
                mode_t fmode = ((child.mode & 0755u) | 0644u) & ~static_cast<mode_t>(0022u);
                std::vector<uint8_t> fdata;
                if (!ReadInodeData(child, fdata, err)) {
                    err = "Failed reading EROFS file " + childRel + ": " + err;
                    return false;
                }
                auto sl = childFull.rfind('/');
                if (sl != std::string::npos) MkdirP(childFull.substr(0, sl));
                unlink(childFull.c_str());
                int fd = open(childFull.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, fmode);
                if (fd < 0 || (!fdata.empty() && !WriteAllFd(fd, fdata.data(), fdata.size()))) {
                    if (fd >= 0) close(fd);
                    err = "Failed writing EROFS file " + childRel;
                    return false;
                }
                fchmod(fd, fmode);
                close(fd);
                ++stats.files;
                if (onFileProgress && (stats.files % 128 == 0)) {
                    onFileProgress(stats.files, estTotal);
                }
            }
        }
        return true;
    }

    const BlockSource* src_ = nullptr;
    uint8_t blkSzBits_ = 12;
    uint32_t blkSz_ = 4096;
    uint16_t rootNid_ = 0;
    uint64_t inos_ = 0;
    uint32_t metaBlkAddr_ = 0;
    uint32_t featureIncompat_ = 0;
    uint64_t packedNid_ = 0;
};

// ============================================================================
// Filesystem detection & APEX/CAPEX expander
// ============================================================================
enum class FsType { kUnknown, kExt4, kErofs };

static FsType DetectFsType(const BlockSource& src) {
    if (src.Size() < 2048) return FsType::kUnknown;
    uint8_t buf[128];
    if (!src.ReadAt(1024, buf, sizeof(buf))) return FsType::kUnknown;
    if (Rd16(buf + 56) == 0xEF53u) return FsType::kExt4;
    if (Rd32(buf + 0) == 0xE0F5E1E2u) return FsType::kErofs;
    return FsType::kUnknown;
}

static std::string ParseApexModuleName(const std::vector<uint8_t>& pb) {
    size_t i = 0;
    while (i < pb.size()) {
        uint8_t tag = pb[i++];
        uint8_t fieldNum = tag >> 3;
        uint8_t wireType = tag & 7u;
        if (wireType == 2) { // length-delimited
            uint64_t ln = 0;
            int sh = 0;
            while (i < pb.size() && sh < 64) {
                uint8_t b = pb[i++];
                ln |= static_cast<uint64_t>(b & 0x7Fu) << sh;
                sh += 7;
                if (!(b & 0x80u)) break;
            }
            if (i + ln > pb.size()) break;
            if (fieldNum == 1 && ln > 0 && ln < 128) {
                return std::string(reinterpret_cast<const char*>(pb.data() + i), static_cast<size_t>(ln));
            }
            i += static_cast<size_t>(ln);
        } else if (wireType == 0) {
            while (i < pb.size() && (pb[i++] & 0x80u)) {}
        } else if (wireType == 1) {
            i += 8;
        } else if (wireType == 5) {
            i += 4;
        } else {
            break;
        }
    }
    return "";
}

static bool ExtractFsImageToDir(const BlockSource& imgSrc,
                                const std::string& dstDir,
                                const std::string& relPrefix,
                                ExtractStats& stats,
                                std::string& fsNameOut,
                                std::string& err,
                                const std::function<void(int, int)>& onFileProgress,
                                const std::atomic<bool>* cancelFlag) {
    FsType ft = DetectFsType(imgSrc);
    if (ft == FsType::kExt4) {
        fsNameOut = "gsi_ext4";
        Ext4Extractor ext4;
        if (!ext4.Init(imgSrc, err)) return false;
        return ext4.ExtractTree(dstDir, relPrefix, stats, err, onFileProgress, cancelFlag);
    }
    if (ft == FsType::kErofs) {
        fsNameOut = "gsi_erofs";
        ErofsExtractor erofs;
        if (!erofs.Init(imgSrc, err)) return false;
        return erofs.ExtractTree(dstDir, relPrefix, stats, err, onFileProgress, cancelFlag);
    }
    err = "Unrecognized filesystem in image (expected ext4 or EROFS)";
    return false;
}

static bool ExpandApexArchive(const std::string& apexFilePath,
                              const std::string& apexParentDir,
                              const std::string& fallbackStem,
                              ExtractStats& stats,
                              std::string& err,
                              const std::atomic<bool>* cancelFlag) {
    int fd = open(apexFilePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        err = "Cannot open APEX archive: " + apexFilePath;
        return false;
    }
    struct stat st = {};
    if (fstat(fd, &st) != 0 || st.st_size < 64) {
        close(fd);
        err = "Invalid APEX file size: " + apexFilePath;
        return false;
    }
    std::unique_ptr<BlockSource> outerSrc =
        std::make_unique<FdBlockSource>(fd, 0, static_cast<uint64_t>(st.st_size), true);

    std::vector<ZipEntry> outerEntries;
    if (!ParseZipEntries(*outerSrc, outerEntries, err)) return false;

    std::unique_ptr<BlockSource> innerStorage;
    std::vector<uint8_t> preservedOrigApex;
    const BlockSource* apexSrc = outerSrc.get();
    std::vector<ZipEntry> apexEntries = outerEntries;

    // Handle .capex (compressed APEX wrapping original_apex)
    for (const auto& ze : outerEntries) {
        if (ze.name == "original_apex") {
            std::vector<uint8_t> origBuf;
            if (!ReadZipEntryToMem(*outerSrc, ze, origBuf, err)) return false;
            preservedOrigApex = origBuf;
            innerStorage = std::make_unique<MemBlockSource>(std::move(origBuf));
            apexSrc = innerStorage.get();
            if (!ParseZipEntries(*apexSrc, apexEntries, err)) return false;
            break;
        }
    }

    const ZipEntry* payloadEntry = nullptr;
    const ZipEntry* manifestEntry = nullptr;
    for (const auto& ze : apexEntries) {
        if (ze.name == "apex_payload.img") payloadEntry = &ze;
        else if (ze.name == "apex_manifest.pb") manifestEntry = &ze;
    }
    if (!payloadEntry) {
        err = "APEX missing apex_payload.img: " + apexFilePath;
        return false;
    }

    std::vector<uint8_t> manifestPb;
    std::string modName;
    if (manifestEntry) {
        std::string mErr;
        if (ReadZipEntryToMem(*apexSrc, *manifestEntry, manifestPb, mErr, 1024u * 1024u)) {
            modName = ParseApexModuleName(manifestPb);
        }
    }
    if (modName.empty() || !IsSafeRelComponent(modName)) {
        modName = fallbackStem;
    }

    std::vector<uint8_t> payloadBuf;
    if (!ReadZipEntryToMem(*apexSrc, *payloadEntry, payloadBuf, err)) return false;
    MemBlockSource payloadSrc(std::move(payloadBuf));

    const std::string targetDir = apexParentDir + "/" + modName;
    RemoveTree(targetDir);
    MkdirP(targetDir);

    std::string dummyFs;
    if (!ExtractFsImageToDir(payloadSrc, targetDir, "", stats, dummyFs, err, nullptr, cancelFlag)) {
        return false;
    }

    // Ensure apex_manifest.pb is present in expanded APEX directory
    if (!manifestPb.empty() && !FileExists(targetDir + "/apex_manifest.pb")) {
        WriteFileStr(targetDir + "/apex_manifest.pb",
                     std::string(reinterpret_cast<const char*>(manifestPb.data()), manifestPb.size()),
                     0644);
    }

    // Preserve the genuine signed <modName>.apex archive alongside the expanded directory so
    // Android 15+ PackageManagerService::scanApexPackages() verifies authentic APK v2/v3
    // signatures and parses <apex-system-service> manifests cleanly.
    const std::string finalApexPath = apexParentDir + "/" + modName + ".apex";
    outerSrc.reset();
    if (!preservedOrigApex.empty()) {
        int outFd = open(finalApexPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (outFd >= 0) {
            const uint8_t* p = preservedOrigApex.data();
            size_t left = preservedOrigApex.size();
            while (left > 0) {
                ssize_t w = write(outFd, p, left);
                if (w <= 0) break;
                p += w;
                left -= static_cast<size_t>(w);
            }
            close(outFd);
            chmod(finalApexPath.c_str(), 0644);
        }
        if (apexFilePath != finalApexPath) {
            unlink(apexFilePath.c_str());
        }
    } else if (apexFilePath != finalApexPath) {
        if (rename(apexFilePath.c_str(), finalApexPath.c_str()) != 0) {
            unlink(apexFilePath.c_str());
        } else {
            chmod(finalApexPath.c_str(), 0644);
        }
    } else {
        chmod(finalApexPath.c_str(), 0644);
    }
    return true;
}

static bool IsLegacyVndkApex(const std::string& name) {
    // Historical VNDK APEXes (v28..v33) in /system/system_ext/apex are only for
    // Android 9-13 vendor partitions and consume ~350 MB unused by zero-VNDK A14+.
    static const char* kLegacy[] = {
        "com.android.vndk.v28", "com.android.vndk.v29", "com.android.vndk.v30",
        "com.android.vndk.v31", "com.android.vndk.v32", "com.android.vndk.v33",
    };
    for (const char* p : kLegacy) {
        size_t len = std::strlen(p);
        if (name == p || (name.size() > len && name.compare(0, len, p) == 0 && name[len] == '.')) {
            return true;
        }
    }
    return false;
}

static bool ExpandAllApexes(const std::string& rootfsDir,
                            ExtractStats& stats,
                            int& apexCountOut,
                            std::string& err,
                            const std::function<void(int done, int total, const std::string& name)>& onApexProgress,
                            const std::atomic<bool>* cancelFlag) {
    apexCountOut = 0;
    const std::string mainApexDir = rootfsDir + "/system/apex";
    MkdirP(mainApexDir);

    struct PendingApex {
        std::string fullPath;
        std::string stem;
    };
    std::vector<PendingApex> archives;
    int existingDirs = 0;

    // Scan /system/apex, /system/system_ext/apex, and /system/product/apex so
    // APEX modules like com.android.compos (in system_ext) are unified into
    // /system/apex/<moduleName>/ where /apex is mounted and scanned by derive_classpath.
    const std::string scanDirs[] = {
        mainApexDir,
        rootfsDir + "/system/system_ext/apex",
        rootfsDir + "/system/product/apex",
    };
    for (size_t di = 0; di < 3; ++di) {
        const std::string& curDir = scanDirs[di];
        DIR* d = opendir(curDir.c_str());
        if (!d) continue;
        std::vector<std::string> names;
        while (struct dirent* de = readdir(d)) {
            std::string nm(de->d_name);
            if (nm == "." || nm == "..") continue;
            names.push_back(std::move(nm));
        }
        closedir(d);
        std::sort(names.begin(), names.end());

        for (const auto& nm : names) {
            std::string full = curDir + "/" + nm;
            struct stat st = {};
            if (lstat(full.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) {
                if (di == 0) {
                    ++existingDirs;
                } else if (!IsLegacyVndkApex(nm)) {
                    std::string dst = mainApexDir + "/" + nm;
                    if (!EntryExists(dst)) {
                        if (rename(full.c_str(), dst.c_str()) == 0) {
                            ++existingDirs;
                        }
                    }
                }
                continue;
            }
            if (S_ISREG(st.st_mode)) {
                bool isApex = nm.size() > 5 && nm.compare(nm.size() - 5, 5, ".apex") == 0;
                bool isCapex = nm.size() > 6 && nm.compare(nm.size() - 6, 6, ".capex") == 0;
                if (isApex || isCapex) {
                    if (di > 0 && IsLegacyVndkApex(nm)) {
                        unlink(full.c_str());
                        continue;
                    }
                    std::string stem = nm;
                    if (isCapex) stem.resize(stem.size() - 6);
                    else stem.resize(stem.size() - 5);
                    archives.push_back(PendingApex{ full, std::move(stem) });
                }
            }
        }
    }

    const int total = static_cast<int>(archives.size());
    for (int i = 0; i < total; ++i) {
        if (cancelFlag && cancelFlag->load()) { err = "CANCELLED"; return false; }
        const auto& item = archives[static_cast<size_t>(i)];
        if (onApexProgress) onApexProgress(i, total, item.stem);
        if (!ExpandApexArchive(item.fullPath, mainApexDir, item.stem, stats, err, cancelFlag)) {
            return false;
        }
        ++apexCountOut;
    }
    apexCountOut += existingDirs;
    if (onApexProgress && total > 0) onApexProgress(total, total, "done");
    return true;
}

static void EnsureRootfsSkeleton(const std::string& rootfsDir, ExtractStats& stats) {
    static const char* kDirs[] = {
        "acct", "apex", "cache", "config", "data", "data_mirror", "debug_ramdisk",
        "dev", "linkerconfig", "metadata", "mnt", "odm", "oem", "postinstall",
        "proc", "storage", "sys", "system", "vendor"
    };
    for (const char* d : kDirs) {
        MkdirP(rootfsDir + "/" + d);
    }
    static const std::pair<const char*, const char*> kLinks[] = {
        { "bin", "/system/bin" },
        { "etc", "/system/etc" },
        { "init", "/system/bin/init" },
        { "product", "/system/product" },
        { "system_ext", "/system/system_ext" },
        { "sdcard", "/storage/self/primary" },
    };
    for (const auto& kv : kLinks) {
        std::string full = rootfsDir + "/" + kv.first;
        if (!EntryExists(full)) {
            EmitSymlink(rootfsDir, kv.first, kv.second, stats);
        }
    }
}

static void ParsePropFile(const std::string& path, std::map<std::string, std::string>& props) {
    std::ifstream in(path);
    if (!in) return;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos || eq == 0) continue;
        props[line.substr(0, eq)] = line.substr(eq + 1);
    }
}

static int DetectElfPageAlignKb(const std::string& elfPath) {
    int fd = open(elfPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 4;
    uint8_t ehdr[64];
    ssize_t n = read(fd, ehdr, sizeof(ehdr));
    if (n != 64 || ehdr[0] != 0x7F || ehdr[1] != 'E' || ehdr[2] != 'L' || ehdr[3] != 'F' || ehdr[4] != 2) {
        close(fd);
        return 4;
    }
    uint64_t phoff = Rd64(ehdr + 32);
    uint16_t phentsize = Rd16(ehdr + 54);
    uint16_t phnum = Rd16(ehdr + 56);
    uint64_t maxAlign = 4096;
    if (phentsize >= 56 && phnum > 0 && phnum <= 64) {
        std::vector<uint8_t> ph(static_cast<size_t>(phentsize) * phnum);
        if (pread(fd, ph.data(), ph.size(), static_cast<off_t>(phoff)) == static_cast<ssize_t>(ph.size())) {
            for (uint16_t i = 0; i < phnum; ++i) {
                const uint8_t* p = ph.data() + i * phentsize;
                uint32_t ptype = Rd32(p + 0);
                if (ptype == 1u) { // PT_LOAD
                    uint64_t palign = Rd64(p + 48);
                    if (palign > maxAlign) maxAlign = palign;
                }
            }
        }
    }
    close(fd);
    return (maxAlign >= 16384u) ? 16 : 4;
}

} // namespace

std::string GsiMetadata::ToJson() const {
    std::ostringstream oss;
    oss << "{\n"
        << "  \"sdkInt\": " << sdkInt << ",\n"
        << "  \"release\": \"" << JsonEsc(release) << "\",\n"
        << "  \"buildId\": \"" << JsonEsc(buildId) << "\",\n"
        << "  \"fingerprint\": \"" << JsonEsc(fingerprint) << "\",\n"
        << "  \"securityPatch\": \"" << JsonEsc(securityPatch) << "\",\n"
        << "  \"abiList\": \"" << JsonEsc(abiList) << "\",\n"
        << "  \"sourceFormat\": \"" << JsonEsc(sourceFormat) << "\",\n"
        << "  \"layout\": \"" << JsonEsc(layout) << "\",\n"
        << "  \"has32Bit\": " << (has32Bit ? "true" : "false") << ",\n"
        << "  \"hasVendor\": " << (hasVendor ? "true" : "false") << ",\n"
        << "  \"hasVndkCurrent\": " << (hasVndkCurrent ? "true" : "false") << ",\n"
        << "  \"hasGms\": " << (hasGms ? "true" : "false") << ",\n"
        << "  \"apexCount\": " << apexCount << ",\n"
        << "  \"filesExtracted\": " << filesExtracted << ",\n"
        << "  \"symlinksCreated\": " << symlinksCreated << ",\n"
        << "  \"symlinksMaterialized\": " << symlinksMaterialized << ",\n"
        << "  \"pageSizeKb\": " << pageSizeKb << ",\n"
        << "  \"imageBytes\": " << imageBytes << "\n"
        << "}\n";
    return oss.str();
}

std::string ClassifyFirmwareFile(const std::string& filePath) {
    int fd = open(filePath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "unknown";
    uint8_t buf[2048] = {};
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    if (n < 16) return "unknown";

    if (buf[0] == 0xFD && buf[1] == '7' && buf[2] == 'z' && buf[3] == 'X' && buf[4] == 'Z' && buf[5] == 0x00) {
        return "gsi_xz";
    }
    if (buf[0] == 'P' && buf[1] == 'K' && buf[2] == 0x03 && buf[3] == 0x04) {
        return "gsi_zip";
    }
    if (Rd32(buf) == 0xED26FF3Au) {
        return "gsi_sparse";
    }
    if (n >= 1082 && (Rd16(buf + 1024 + 56) == 0xEF53u || Rd32(buf + 1024) == 0xE0F5E1E2u)) {
        return "gsi_img";
    }
    if (buf[0] == 0x1F && buf[1] == 0x8B) {
        // Peek first 2048 decompressed bytes to distinguish .tar.gz vs .img.gz
        gzFile gz = gzopen(filePath.c_str(), "rb");
        if (gz) {
            uint8_t dec[2048] = {};
            int r = gzread(gz, dec, sizeof(dec));
            gzclose(gz);
            if (r >= 265 && std::memcmp(dec + 257, "ustar", 5) == 0) {
                return "tar_gz";
            }
            if (r >= 1082 && (Rd32(dec) == 0xED26FF3Au || Rd16(dec + 1080) == 0xEF53u || Rd32(dec + 1024) == 0xE0F5E1E2u)) {
                return "gsi_gz";
            }
        }
        return "tar_gz";
    }
    if (n >= 265 && std::memcmp(buf + 257, "ustar", 5) == 0) {
        return "tar";
    }
    return "unknown";
}

bool IntrospectRootfs(const std::string& rootfsDir,
                      GsiMetadata& metaOut,
                      std::string& errOut) {
    errOut.clear();
    if (!FileExists(rootfsDir + "/system/build.prop") ||
        !FileExists(rootfsDir + "/system/bin/surfaceflinger") ||
        !EntryExists(rootfsDir + "/system/bin/linker64")) {
        errOut = "Missing core Android system files (build.prop / surfaceflinger / linker64)";
        return false;
    }

    std::map<std::string, std::string> props;
    ParsePropFile(rootfsDir + "/system/etc/prop.default", props);
    ParsePropFile(rootfsDir + "/system/build.prop", props);
    ParsePropFile(rootfsDir + "/system/system_ext/etc/build.prop", props);
    ParsePropFile(rootfsDir + "/system/product/etc/build.prop", props);

    auto getP = [&](const char* k1, const char* k2 = nullptr) -> std::string {
        auto it = props.find(k1);
        if (it != props.end() && !it->second.empty()) return it->second;
        if (k2) {
            auto it2 = props.find(k2);
            if (it2 != props.end() && !it2->second.empty()) return it2->second;
        }
        return "";
    };

    std::string sdkStr = getP("ro.build.version.sdk", "ro.system.build.version.sdk");
    metaOut.sdkInt = sdkStr.empty() ? 34 : std::atoi(sdkStr.c_str());
    metaOut.release = getP("ro.build.version.release", "ro.system.build.version.release");
    if (metaOut.release.empty()) metaOut.release = std::to_string(metaOut.sdkInt >= 34 ? (metaOut.sdkInt - 20) : 14);
    metaOut.buildId = getP("ro.build.id", "ro.system.build.id");
    metaOut.fingerprint = getP("ro.build.fingerprint", "ro.system.build.fingerprint");
    metaOut.securityPatch = getP("ro.build.version.security_patch");
    metaOut.abiList = getP("ro.system.product.cpu.abilist", "ro.product.cpu.abilist");
    metaOut.has32Bit = FileExists(rootfsDir + "/system/bin/app_process32") &&
                       EntryExists(rootfsDir + "/system/bin/linker");
    metaOut.hasVendor = FileExists(rootfsDir + "/vendor/build.prop") &&
                        (FileExists(rootfsDir + "/vendor/bin/hw/android.hardware.graphics.allocator@2.0-service") ||
                         FileExists(rootfsDir + "/vendor/bin/hw/android.hardware.graphics.composer@2.1-service") ||
                         FileExists(rootfsDir + "/vendor/bin/hw/android.hardware.audio.service"));
    metaOut.hasVndkCurrent =
        DirExists(rootfsDir + "/system/apex/com.android.vndk.current") ||
        DirExists(rootfsDir + "/system/apex/com.android.vndk.v" + std::to_string(metaOut.sdkInt));
    metaOut.hasGms =
        FileExists(rootfsDir + "/system/product/priv-app/PrebuiltGmsCore/PrebuiltGmsCore.apk") ||
        FileExists(rootfsDir + "/system/product/priv-app/GmsCore/GmsCore.apk") ||
        FileExists(rootfsDir + "/system/priv-app/GmsCore/GmsCore.apk") ||
        FileExists(rootfsDir + "/system/system_ext/priv-app/PrebuiltGmsCore/PrebuiltGmsCore.apk");

    // Detect 16 KB page-only builds via ro.product.page_size (4 KB compatible 16K-aligned ELFs remain fine)
    std::string pageProp = getP("ro.product.page_size");
    if (!pageProp.empty() && std::atoi(pageProp.c_str()) >= 16384) {
        metaOut.pageSizeKb = 16;
    } else {
        metaOut.pageSizeKb = 4;
    }
    // Also probe ELF alignment if runtime linker64 exists
    if (FileExists(rootfsDir + "/system/apex/com.android.runtime/bin/linker64")) {
        (void)DetectElfPageAlignKb(rootfsDir + "/system/apex/com.android.runtime/bin/linker64");
    }

    int apexDirs = 0;
    if (DIR* ad = opendir((rootfsDir + "/system/apex").c_str())) {
        while (struct dirent* de = readdir(ad)) {
            if (de->d_name[0] == '.') continue;
            if (DirExists(rootfsDir + "/system/apex/" + de->d_name)) ++apexDirs;
        }
        closedir(ad);
    }
    metaOut.apexCount = apexDirs;
    return true;
}

bool ExtractGsiImage(const std::string& srcPath,
                     const std::string& outImageDir,
                     GsiMetadata& metaOut,
                     std::string& errOut,
                     const std::function<void(const GsiProgress&)>& onProgress,
                     const std::atomic<bool>* cancelFlag) {
    errOut.clear();
    metaOut = GsiMetadata{};

    auto emit = [&](int pct, const char* stage, const std::string& detail) {
        if (onProgress) onProgress(GsiProgress{ pct, stage, detail });
    };

    if (srcPath.empty() || outImageDir.empty() ||
        srcPath.find("..") != std::string::npos ||
        outImageDir.find("..") != std::string::npos) {
        errOut = "Invalid GSI extraction path";
        return false;
    }

    struct stat srcSt = {};
    if (stat(srcPath.c_str(), &srcSt) != 0 || !S_ISREG(srcSt.st_mode) || srcSt.st_size < 1024 * 1024) {
        errOut = "Source GSI file missing or too small";
        return false;
    }
    metaOut.imageBytes = static_cast<uint64_t>(srcSt.st_size);

    emit(2, "probe", "Inspecting GSI image format...");
    const std::string kind = ClassifyFirmwareFile(srcPath);
    if (kind == "tar" || kind == "tar_gz" || kind == "unknown") {
        errOut = "Not a GSI disk image (.img / .img.xz / .img.gz / .zip containing system.img)";
        return false;
    }

    const std::string rootfsDir = outImageDir + "/rootfs";
    const std::string tempImgPath = outImageDir + "/._gsi_stage.img";
    RemoveTree(outImageDir);
    MkdirP(rootfsDir);

    struct TempCleanup {
        std::string path;
        ~TempCleanup() { if (!path.empty()) unlink(path.c_str()); }
    } tempCleaner;

    std::unique_ptr<BlockSource> rawSource;

    if (kind == "gsi_zip") {
        int zfd = open(srcPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (zfd < 0) {
            errOut = "Cannot open GSI ZIP archive";
            return false;
        }
        auto zipFileSrc = std::make_unique<FdBlockSource>(zfd, 0, static_cast<uint64_t>(srcSt.st_size), true);
        std::vector<ZipEntry> entries;
        if (!ParseZipEntries(*zipFileSrc, entries, errOut)) return false;

        // Pick system.img (or largest .img)
        const ZipEntry* chosen = nullptr;
        for (const auto& ze : entries) {
            std::string lower = ze.name;
            std::transform(lower.begin(), lower.end(), lower.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (lower == "system.img" ||
                (lower.size() > 11 && lower.compare(lower.size() - 11, 11, "/system.img") == 0)) {
                chosen = &ze;
                break;
            }
            if (lower.size() > 4 && lower.compare(lower.size() - 4, 4, ".img") == 0 &&
                lower.find("vbmeta") == std::string::npos && lower.find("boot") == std::string::npos) {
                if (!chosen || ze.uncompSize > chosen->uncompSize) chosen = &ze;
            }
        }
        if (!chosen) {
            errOut = "No system.img found inside ZIP archive";
            return false;
        }
        if (chosen->method == 0) {
            // Zero-copy direct slice into the stored system.img!
            uint64_t dataOff = 0;
            if (!LocateZipDataOffset(*zipFileSrc, *chosen, dataOff, errOut)) return false;
            int dupFd = dup(zfd);
            if (dupFd < 0) { errOut = "dup() failed"; return false; }
            rawSource = std::make_unique<FdBlockSource>(dupFd, dataOff, chosen->compSize, true);
            emit(35, "unpack_archive", "Mapped stored " + chosen->name);
        } else {
            tempCleaner.path = tempImgPath;
            emit(5, "unpack_archive", "Extracting " + chosen->name + " from ZIP...");
            bool ok = ExtractZipEntryToFile(
                *zipFileSrc, *chosen, tempImgPath, errOut,
                [&](uint64_t done, uint64_t total) {
                    int pct = total > 0 ? (5 + static_cast<int>((done * 30ull) / total)) : 20;
                    emit(std::min(35, pct), "unpack_archive", "Extracting " + chosen->name + "...");
                },
                cancelFlag);
            if (!ok) return false;
            int tfd = open(tempImgPath.c_str(), O_RDONLY | O_CLOEXEC);
            struct stat tst = {};
            if (tfd < 0 || fstat(tfd, &tst) != 0) {
                if (tfd >= 0) close(tfd);
                errOut = "Cannot reopen extracted system.img";
                return false;
            }
            rawSource = std::make_unique<FdBlockSource>(tfd, 0, static_cast<uint64_t>(tst.st_size), true);
        }
    } else if (kind == "gsi_xz") {
        tempCleaner.path = tempImgPath;
        emit(5, "unpack_archive", "Decompressing .img.xz stream...");
        bool ok = DecompressXzFile(
            srcPath, tempImgPath, errOut,
            [&](uint64_t done, uint64_t total) {
                int pct = total > 0 ? (5 + static_cast<int>((done * 30ull) / total)) : 20;
                emit(std::min(35, pct), "unpack_archive", "Decompressing .img.xz...");
            },
            [&]() -> bool { return cancelFlag && cancelFlag->load(); });
        if (!ok) return false;
        int tfd = open(tempImgPath.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat tst = {};
        if (tfd < 0 || fstat(tfd, &tst) != 0) {
            if (tfd >= 0) close(tfd);
            errOut = "Cannot open decompressed XZ image";
            return false;
        }
        rawSource = std::make_unique<FdBlockSource>(tfd, 0, static_cast<uint64_t>(tst.st_size), true);
    } else if (kind == "gsi_gz") {
        tempCleaner.path = tempImgPath;
        emit(5, "unpack_archive", "Decompressing .img.gz stream...");
        gzFile gz = gzopen(srcPath.c_str(), "rb");
        if (!gz) { errOut = "Cannot open .img.gz"; return false; }
        gzbuffer(gz, 262144u);
        int outFd = open(tempImgPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (outFd < 0) { gzclose(gz); errOut = "Cannot create temp image"; return false; }
        std::vector<uint8_t> buf(262144u);
        bool ok = true;
        uint64_t done = 0;
        while (true) {
            if (cancelFlag && cancelFlag->load()) { errOut = "CANCELLED"; ok = false; break; }
            int r = gzread(gz, buf.data(), static_cast<unsigned>(buf.size()));
            if (r == 0) break;
            if (r < 0) { errOut = "Gzip decompression error"; ok = false; break; }
            if (!WriteAllFd(outFd, buf.data(), static_cast<size_t>(r))) {
                errOut = "Failed writing decompressed .img.gz";
                ok = false;
                break;
            }
            done += static_cast<uint64_t>(r);
            if ((done & ((16u << 20) - 1u)) == 0) {
                emit(20, "unpack_archive", "Decompressing .img.gz...");
            }
        }
        close(outFd);
        gzclose(gz);
        if (!ok) return false;
        int tfd = open(tempImgPath.c_str(), O_RDONLY | O_CLOEXEC);
        struct stat tst = {};
        if (tfd < 0 || fstat(tfd, &tst) != 0) {
            if (tfd >= 0) close(tfd);
            errOut = "Cannot open decompressed .img.gz";
            return false;
        }
        rawSource = std::make_unique<FdBlockSource>(tfd, 0, static_cast<uint64_t>(tst.st_size), true);
    } else {
        int fd = open(srcPath.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) { errOut = "Cannot open GSI .img"; return false; }
        rawSource = std::make_unique<FdBlockSource>(fd, 0, static_cast<uint64_t>(srcSt.st_size), true);
        emit(35, "unpack_archive", "Opened GSI image directly");
    }

    // Wrap transparently if Android Sparse (0xED26FF3A)
    std::unique_ptr<BlockSource> fsSrc = SparseBlockSource::WrapIfSparse(std::move(rawSource), errOut);
    if (!fsSrc) return false;

    // Detect A/B (system-as-root) vs A-only layout
    std::string relPrefix;
    FsType ft = DetectFsType(*fsSrc);
    if (ft == FsType::kExt4) {
        Ext4Extractor probe;
        if (!probe.Init(*fsSrc, errOut)) return false;
        if (probe.LookupPath("/system/build.prop") != 0) {
            metaOut.layout = "ab_sar";
            relPrefix = "";
        } else if (probe.LookupPath("/build.prop") != 0 && probe.LookupPath("/bin/surfaceflinger") != 0) {
            metaOut.layout = "a_only";
            relPrefix = "system";
        } else {
            errOut = "Not a valid Android system image (missing system/build.prop)";
            return false;
        }
    } else if (ft == FsType::kErofs) {
        ErofsExtractor probe;
        if (!probe.Init(*fsSrc, errOut)) return false;
        if (probe.LookupPath("/system/build.prop") != 0) {
            metaOut.layout = "ab_sar";
            relPrefix = "";
        } else if (probe.LookupPath("/build.prop") != 0 && probe.LookupPath("/bin/surfaceflinger") != 0) {
            metaOut.layout = "a_only";
            relPrefix = "system";
        } else {
            errOut = "Not a valid Android EROFS system image (missing system/build.prop)";
            return false;
        }
    } else {
        errOut = "Unrecognized filesystem inside GSI image (expected ext4 or EROFS)";
        return false;
    }

    emit(36, "extract_fs", "Extracting Android system filesystem...");
    ExtractStats stats;
    bool ok = ExtractFsImageToDir(
        *fsSrc, rootfsDir, relPrefix, stats, metaOut.sourceFormat, errOut,
        [&](int done, int estTotal) {
            int pct = 36 + static_cast<int>((static_cast<uint64_t>(std::min(done, estTotal)) * 39ull) /
                                            static_cast<uint64_t>(std::max(estTotal, 1)));
            emit(std::min(75, pct), "extract_fs",
                 "Extracting system files (" + std::to_string(done) + ")...");
        },
        cancelFlag);
    fsSrc.reset();
    if (!ok) {
        RemoveTree(outImageDir);
        return false;
    }
    if (!tempCleaner.path.empty()) {
        unlink(tempCleaner.path.c_str());
        tempCleaner.path.clear();
    }

    EnsureRootfsSkeleton(rootfsDir, stats);

    // Expand all /system/apex/*.{apex,capex} into /system/apex/<moduleName>/
    emit(76, "extract_apex", "Expanding APEX modules...");
    int apexCount = 0;
    if (!ExpandAllApexes(
            rootfsDir, stats, apexCount, errOut,
            [&](int done, int total, const std::string& name) {
                int pct = total > 0 ? (76 + (done * 20) / total) : 95;
                emit(std::min(96, pct), "extract_apex", "Expanding APEX: " + name);
            },
            cancelFlag)) {
        RemoveTree(outImageDir);
        return false;
    }

    // Resolve any deferred symlinks (HarmonyOS Phone SELinux fallback where symlink(2) is denied)
    emit(97, "finalize", "Verifying system links & metadata...");
    int matOk = 0;
    for (int pass = 0; pass < 3 && !stats.deferredSymlinks.empty(); ++pass) {
        std::vector<std::pair<std::string, std::string>> pending;
        for (const auto& kv : stats.deferredSymlinks) {
            std::string dstFull = rootfsDir + "/" + kv.first;
            std::string srcFull = ResolveAndroidLinkTarget(rootfsDir, kv.first, kv.second);
            struct stat tst = {};
            if (!srcFull.empty() && stat(srcFull.c_str(), &tst) == 0 && S_ISREG(tst.st_mode)) {
                auto dsl = dstFull.rfind('/');
                if (dsl != std::string::npos) MkdirP(dstFull.substr(0, dsl));
                unlink(dstFull.c_str());
                if (link(srcFull.c_str(), dstFull.c_str()) == 0 ||
                    CopyRegFile(srcFull, dstFull, ((tst.st_mode & 0755u) | 0644u))) {
                    ++matOk;
                } else {
                    pending.push_back(kv);
                }
            } else {
                pending.push_back(kv);
            }
        }
        if (pending.size() == stats.deferredSymlinks.size()) break;
        stats.deferredSymlinks.swap(pending);
    }

    // Guarantee linker64 / linker entries exist even if symlink(2) failed
    auto ensureLinker = [&](const std::string& relLink, const std::string& relTarget) {
        std::string dst = rootfsDir + "/" + relLink;
        std::string src = rootfsDir + "/" + relTarget;
        if (!EntryExists(dst) && FileExists(src)) {
            auto sl = dst.rfind('/');
            if (sl != std::string::npos) MkdirP(dst.substr(0, sl));
            if (link(src.c_str(), dst.c_str()) == 0 || CopyRegFile(src, dst, 0755)) {
                ++matOk;
            }
        }
    };
    ensureLinker("system/bin/linker64", "system/apex/com.android.runtime/bin/linker64");
    ensureLinker("system/bin/linker", "system/apex/com.android.runtime/bin/linker");

    if (!IntrospectRootfs(rootfsDir, metaOut, errOut)) {
        RemoveTree(outImageDir);
        return false;
    }
    metaOut.apexCount = std::max(metaOut.apexCount, apexCount);
    metaOut.filesExtracted = stats.files;
    metaOut.symlinksCreated = stats.symlinksOk;
    metaOut.symlinksMaterialized = matOk;

    if (metaOut.sdkInt < 34) {
        errOut = "Unsupported Android API level " + std::to_string(metaOut.sdkInt) +
                 " (currently requires Android 14 / API 34 or newer)";
        RemoveTree(outImageDir);
        return false;
    }
    if (metaOut.pageSizeKb >= 16) {
        errOut = "This GSI requires a 16 KB kernel page size (ro.product.page_size=16384), "
                 "which is incompatible with the 4 KB host kernel. Please use a standard 4 KB GSI.";
        RemoveTree(outImageDir);
        return false;
    }

    WriteFileStr(outImageDir + "/image_meta.json", metaOut.ToJson(), 0644);
    WriteFileStr(outImageDir + "/.ready",
                 "format=" + metaOut.sourceFormat +
                 "\nsdk=" + std::to_string(metaOut.sdkInt) +
                 "\nrelease=" + metaOut.release +
                 "\nbuild=" + metaOut.buildId + "\n",
                 0644);

    emit(100, "finalize", "GSI ready: Android " + metaOut.release + " (API " + std::to_string(metaOut.sdkInt) + ")");
    return true;
}

} // namespace svbox
