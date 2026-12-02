/* SPDX-License-Identifier: MIT */
#include "shared_app_pool.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace SharedAppPool {

namespace {

bool MkdirP(const std::string& path) {
    if (path.empty()) return false;
    std::string cur;
    for (size_t i = 0; i < path.size(); ++i) {
        cur.push_back(path[i]);
        if (path[i] == '/' && cur.size() > 1) {
            mkdir(cur.c_str(), 0755);
        }
    }
    return mkdir(cur.c_str(), 0755) == 0 || errno == EEXIST;
}

bool FileExists(const std::string& p) {
    struct stat st = {};
    return stat(p.c_str(), &st) == 0;
}

bool IsDir(const std::string& p) {
    struct stat st = {};
    return stat(p.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

void RemoveTree(const std::string& path) {
    struct stat st = {};
    if (lstat(path.c_str(), &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR* d = opendir(path.c_str());
        if (d) {
            while (struct dirent* de = readdir(d)) {
                if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
                RemoveTree(path + "/" + de->d_name);
            }
            closedir(d);
        }
        rmdir(path.c_str());
    } else {
        unlink(path.c_str());
    }
}

uint64_t DirSizeBytes(const std::string& path) {
    struct stat st = {};
    if (lstat(path.c_str(), &st) != 0) return 0;
    if (!S_ISDIR(st.st_mode)) return static_cast<uint64_t>(st.st_size > 0 ? st.st_size : 0);
    uint64_t total = 0;
    DIR* d = opendir(path.c_str());
    if (!d) return 0;
    while (struct dirent* de = readdir(d)) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        total += DirSizeBytes(path + "/" + de->d_name);
    }
    closedir(d);
    return total;
}

bool CopyFile(const std::string& src, const std::string& dst, mode_t mode) {
    int inFd = open(src.c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) return false;
    int outFd = open(dst.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (outFd < 0) {
        close(inFd);
        return false;
    }
    char buf[65536];
    bool ok = true;
    while (true) {
        ssize_t n = read(inFd, buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            ok = false;
            break;
        }
        ssize_t off = 0;
        while (off < n) {
            ssize_t w = write(outFd, buf + off, static_cast<size_t>(n - off));
            if (w < 0) {
                if (errno == EINTR) continue;
                ok = false;
                break;
            }
            off += w;
        }
        if (!ok) break;
    }
    close(outFd);
    close(inFd);
    if (ok) chmod(dst.c_str(), mode);
    else unlink(dst.c_str());
    return ok;
}

bool HardlinkOrCopy(const std::string& src, const std::string& dst, mode_t mode) {
    unlink(dst.c_str());
    if (link(src.c_str(), dst.c_str()) == 0) {
        chmod(dst.c_str(), mode);
        return true;
    }
    return CopyFile(src, dst, mode);
}

bool IsValidPkgName(const std::string& pkg) {
    if (pkg.size() < 3 || pkg.size() > 160) return false;
    if (pkg.find("..") != std::string::npos) return false;
    bool hasDot = false;
    for (char c : pkg) {
        if (c == '.') {
            hasDot = true;
        } else if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                     (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return hasDot;
}

std::string JsonEscape(const std::string& s) {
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

std::string BaseName(const std::string& p) {
    size_t slash = p.find_last_of('/');
    return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

bool EndsWithCI(const std::string& s, const char* suf) {
    size_t sl = strlen(suf);
    if (s.size() < sl) return false;
    for (size_t i = 0; i < sl; ++i) {
        char a = s[s.size() - sl + i];
        char b = suf[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) return false;
    }
    return true;
}

inline uint16_t Rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

inline uint32_t Rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t Rd64(const uint8_t* p) {
    return static_cast<uint64_t>(Rd32(p)) | (static_cast<uint64_t>(Rd32(p + 4)) << 32);
}

struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint64_t compSize = 0;
    uint64_t uncompSize = 0;
    uint64_t localOff = 0;
};

bool PreadAll(int fd, void* buf, size_t len, uint64_t off) {
    uint8_t* dst = static_cast<uint8_t*>(buf);
    size_t done = 0;
    while (done < len) {
        ssize_t n = pread(fd, dst + done, len - done, static_cast<off_t>(off + done));
        if (n <= 0) {
            if (n < 0 && errno == EINTR) continue;
            return false;
        }
        done += static_cast<size_t>(n);
    }
    return true;
}

bool ReadZipEntries(int fd, uint64_t fileSize, std::vector<ZipEntry>& out) {
    out.clear();
    if (fileSize < 22) return false;
    const size_t scanLen = static_cast<size_t>(std::min<uint64_t>(fileSize, 65558ull));
    std::vector<uint8_t> tail(scanLen);
    if (!PreadAll(fd, tail.data(), scanLen, fileSize - scanLen)) return false;

    int64_t eocdPos = -1;
    for (int64_t i = static_cast<int64_t>(scanLen) - 22; i >= 0; --i) {
        if (Rd32(tail.data() + i) == 0x06054b50u) {
            eocdPos = i;
            break;
        }
    }
    if (eocdPos < 0) return false;

    uint64_t cdSize = Rd32(tail.data() + eocdPos + 12);
    uint64_t cdOff = Rd32(tail.data() + eocdPos + 16);
    uint64_t eocdAbs = (fileSize - scanLen) + static_cast<uint64_t>(eocdPos);

    if ((cdOff == 0xffffffffu || cdSize == 0xffffffffu) && eocdAbs >= 20) {
        uint8_t loc[20];
        if (PreadAll(fd, loc, sizeof(loc), eocdAbs - 20) && Rd32(loc) == 0x07064b50u) {
            uint64_t z64Off = Rd64(loc + 8);
            uint8_t z64[56];
            if (z64Off + 56 <= fileSize && PreadAll(fd, z64, sizeof(z64), z64Off) &&
                Rd32(z64) == 0x06064b50u) {
                cdSize = Rd64(z64 + 40);
                cdOff = Rd64(z64 + 48);
            }
        }
    }

    if (cdOff >= fileSize || cdSize == 0 || cdOff + cdSize > fileSize || cdSize > 64ull * 1024 * 1024) {
        return false;
    }

    std::vector<uint8_t> cd(static_cast<size_t>(cdSize));
    if (!PreadAll(fd, cd.data(), cd.size(), cdOff)) return false;

    size_t pos = 0;
    while (pos + 46 <= cd.size()) {
        if (Rd32(cd.data() + pos) != 0x02014b50u) break;
        ZipEntry e;
        e.method = Rd16(cd.data() + pos + 10);
        e.compSize = Rd32(cd.data() + pos + 20);
        e.uncompSize = Rd32(cd.data() + pos + 24);
        uint16_t nameLen = Rd16(cd.data() + pos + 28);
        uint16_t extraLen = Rd16(cd.data() + pos + 30);
        uint16_t commLen = Rd16(cd.data() + pos + 32);
        e.localOff = Rd32(cd.data() + pos + 42);
        if (pos + 46 + nameLen + extraLen + commLen > cd.size()) break;
        e.name.assign(reinterpret_cast<const char*>(cd.data() + pos + 46), nameLen);

        if (e.uncompSize == 0xffffffffu || e.compSize == 0xffffffffu || e.localOff == 0xffffffffu) {
            size_t ep = pos + 46 + nameLen;
            size_t eend = ep + extraLen;
            while (ep + 4 <= eend) {
                uint16_t hid = Rd16(cd.data() + ep);
                uint16_t hsz = Rd16(cd.data() + ep + 2);
                ep += 4;
                if (ep + hsz > eend) break;
                if (hid == 0x0001u) {
                    size_t p = ep;
                    if (e.uncompSize == 0xffffffffu && p + 8 <= ep + hsz) { e.uncompSize = Rd64(cd.data() + p); p += 8; }
                    if (e.compSize == 0xffffffffu && p + 8 <= ep + hsz) { e.compSize = Rd64(cd.data() + p); p += 8; }
                    if (e.localOff == 0xffffffffu && p + 8 <= ep + hsz) { e.localOff = Rd64(cd.data() + p); p += 8; }
                }
                ep += hsz;
            }
        }

        out.push_back(std::move(e));
        pos += 46 + nameLen + extraLen + commLen;
    }
    return !out.empty();
}

bool LocateZipDataOffset(int fd, uint64_t fileSize, const ZipEntry& e, uint64_t& dataOff) {
    if (e.localOff + 30 > fileSize) return false;
    uint8_t lfh[30];
    if (!PreadAll(fd, lfh, sizeof(lfh), e.localOff)) return false;
    if (Rd32(lfh) != 0x04034b50u) return false;
    uint16_t nlen = Rd16(lfh + 26);
    uint16_t elen = Rd16(lfh + 28);
    dataOff = e.localOff + 30 + nlen + elen;
    return dataOff + e.compSize <= fileSize;
}

bool ExtractZipEntryToMemory(int fd, uint64_t fileSize, const ZipEntry& e,
                             size_t maxBytes, std::vector<uint8_t>& out) {
    if (e.uncompSize > maxBytes || e.compSize > maxBytes * 2) return false;
    uint64_t dataOff = 0;
    if (!LocateZipDataOffset(fd, fileSize, e, dataOff)) return false;
    std::vector<uint8_t> comp(static_cast<size_t>(e.compSize));
    if (!PreadAll(fd, comp.data(), comp.size(), dataOff)) return false;

    if (e.method == 0) {
        out = std::move(comp);
        return true;
    }
    if (e.method != 8) return false;

    out.resize(static_cast<size_t>(e.uncompSize));
    z_stream zs = {};
    zs.next_in = comp.data();
    zs.avail_in = static_cast<uInt>(comp.size());
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());
    if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) return false;
    int rc = inflate(&zs, Z_FINISH);
    size_t produced = zs.total_out;
    inflateEnd(&zs);
    if (rc != Z_STREAM_END && rc != Z_OK) return false;
    out.resize(produced);
    return true;
}

bool ExtractZipEntryToFile(int fd, uint64_t fileSize, const ZipEntry& e,
                           const std::string& dstPath, mode_t mode) {
    uint64_t dataOff = 0;
    if (!LocateZipDataOffset(fd, fileSize, e, dataOff)) return false;
    int outFd = open(dstPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, mode);
    if (outFd < 0) return false;

    auto writeAll = [&](const uint8_t* p, size_t n) -> bool {
        size_t off = 0;
        while (off < n) {
            ssize_t w = write(outFd, p + off, n - off);
            if (w < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            off += static_cast<size_t>(w);
        }
        return true;
    };

    bool ok = true;
    uint8_t inBuf[65536];
    if (e.method == 0) {
        uint64_t rem = e.compSize;
        uint64_t cur = dataOff;
        while (rem > 0) {
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, sizeof(inBuf)));
            if (!PreadAll(fd, inBuf, chunk, cur) || !writeAll(inBuf, chunk)) {
                ok = false;
                break;
            }
            cur += chunk;
            rem -= chunk;
        }
    } else if (e.method == 8) {
        uint8_t outBuf[65536];
        z_stream zs = {};
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) {
            close(outFd);
            unlink(dstPath.c_str());
            return false;
        }
        uint64_t rem = e.compSize;
        uint64_t cur = dataOff;
        while (rem > 0 && ok) {
            size_t chunk = static_cast<size_t>(std::min<uint64_t>(rem, sizeof(inBuf)));
            if (!PreadAll(fd, inBuf, chunk, cur)) {
                ok = false;
                break;
            }
            cur += chunk;
            rem -= chunk;
            zs.next_in = inBuf;
            zs.avail_in = static_cast<uInt>(chunk);
            while (zs.avail_in > 0) {
                zs.next_out = outBuf;
                zs.avail_out = sizeof(outBuf);
                int zrc = inflate(&zs, Z_NO_FLUSH);
                size_t got = sizeof(outBuf) - zs.avail_out;
                if (got > 0 && !writeAll(outBuf, got)) {
                    ok = false;
                    break;
                }
                if (zrc == Z_STREAM_END) break;
                if (zrc != Z_OK && zrc != Z_BUF_ERROR) {
                    ok = false;
                    break;
                }
            }
        }
        inflateEnd(&zs);
    } else {
        ok = false;
    }

    close(outFd);
    if (ok) chmod(dstPath.c_str(), mode);
    else unlink(dstPath.c_str());
    return ok;
}

// Parse Android binary AXML (AndroidManifest.xml) for manifest package name.
std::string ParsePackageFromAxml(const std::vector<uint8_t>& data) {
    if (data.size() < 8) return "";
    if (Rd16(data.data()) != 0x0003u) return ""; // RES_XML_TYPE

    std::vector<std::string> strings;
    size_t pos = Rd16(data.data() + 2);
    while (pos + 8 <= data.size()) {
        uint16_t type = Rd16(data.data() + pos);
        uint16_t hdrSz = Rd16(data.data() + pos + 2);
        uint32_t chunkSz = Rd32(data.data() + pos + 4);
        if (chunkSz < 8 || pos + chunkSz > data.size()) break;

        if (type == 0x0001u && chunkSz >= 28) { // RES_STRING_POOL_TYPE
            uint32_t strCount = Rd32(data.data() + pos + 8);
            uint32_t flags = Rd32(data.data() + pos + 16);
            uint32_t stringsStart = Rd32(data.data() + pos + 20);
            bool isUtf8 = (flags & (1u << 8)) != 0;
            size_t offsetsBase = pos + hdrSz;
            size_t poolBase = pos + stringsStart;
            if (offsetsBase + static_cast<size_t>(strCount) * 4 <= pos + chunkSz &&
                poolBase < pos + chunkSz) {
                strings.resize(strCount);
                for (uint32_t i = 0; i < strCount; ++i) {
                    uint32_t soff = Rd32(data.data() + offsetsBase + i * 4);
                    size_t p = poolBase + soff;
                    if (p >= pos + chunkSz) continue;
                    if (isUtf8) {
                        // UTF-16 length (1-2 bytes) + UTF-8 byte length (1-2 bytes)
                        if (p >= pos + chunkSz) continue;
                        uint8_t b0 = data[p++];
                        if (b0 & 0x80u) { if (p < pos + chunkSz) p++; }
                        if (p >= pos + chunkSz) continue;
                        uint32_t blen = data[p++];
                        if (blen & 0x80u) {
                            if (p >= pos + chunkSz) continue;
                            blen = ((blen & 0x7fu) << 8) | data[p++];
                        }
                        if (p + blen <= pos + chunkSz) {
                            strings[i].assign(reinterpret_cast<const char*>(data.data() + p), blen);
                        }
                    } else {
                        if (p + 2 > pos + chunkSz) continue;
                        uint32_t clen = Rd16(data.data() + p);
                        p += 2;
                        if (clen & 0x8000u) {
                            if (p + 2 > pos + chunkSz) continue;
                            clen = ((clen & 0x7fffu) << 16) | Rd16(data.data() + p);
                            p += 2;
                        }
                        std::string s;
                        s.reserve(clen);
                        for (uint32_t k = 0; k < clen && p + 2 <= pos + chunkSz; ++k, p += 2) {
                            uint16_t ch = Rd16(data.data() + p);
                            if (ch < 0x80u) s.push_back(static_cast<char>(ch));
                            else if (ch < 0x800u) {
                                s.push_back(static_cast<char>(0xc0u | (ch >> 6)));
                                s.push_back(static_cast<char>(0x80u | (ch & 0x3fu)));
                            } else {
                                s.push_back(static_cast<char>(0xe0u | (ch >> 12)));
                                s.push_back(static_cast<char>(0x80u | ((ch >> 6) & 0x3fu)));
                                s.push_back(static_cast<char>(0x80u | (ch & 0x3fu)));
                            }
                        }
                        strings[i] = std::move(s);
                    }
                }
            }
        } else if (type == 0x0102u && chunkSz >= 36 && !strings.empty()) { // RES_XML_START_ELEMENT_TYPE
            uint32_t nameIdx = Rd32(data.data() + pos + 20);
            if (nameIdx < strings.size() && strings[nameIdx] == "manifest") {
                uint16_t attrStart = Rd16(data.data() + pos + 24);
                uint16_t attrSize = Rd16(data.data() + pos + 26);
                uint16_t attrCount = Rd16(data.data() + pos + 28);
                size_t abase = pos + hdrSz + attrStart;
                for (uint16_t a = 0; a < attrCount && abase + attrSize <= pos + chunkSz; ++a, abase += attrSize) {
                    uint32_t anameIdx = Rd32(data.data() + abase + 4);
                    uint32_t rawValIdx = Rd32(data.data() + abase + 8);
                    uint8_t valType = data[abase + 15];
                    uint32_t valData = Rd32(data.data() + abase + 16);
                    if (anameIdx < strings.size() && strings[anameIdx] == "package") {
                        if (rawValIdx < strings.size() && !strings[rawValIdx].empty()) {
                            return strings[rawValIdx];
                        }
                        if (valType == 0x03u && valData < strings.size() && !strings[valData].empty()) {
                            return strings[valData];
                        }
                    }
                }
            }
        }
        pos += chunkSz;
    }
    return "";
}

bool ExtractNativeLibsFromApk(const std::string& apkPath, const std::string& pkgDir,
                              bool& outArm64, bool& outArm32) {
    struct stat st = {};
    if (stat(apkPath.c_str(), &st) != 0 || st.st_size <= 0) return false;
    int fd = open(apkPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    std::vector<ZipEntry> entries;
    bool ok = ReadZipEntries(fd, static_cast<uint64_t>(st.st_size), entries);
    if (!ok) {
        close(fd);
        return false;
    }
    for (const auto& e : entries) {
        if (e.name.rfind("lib/arm64-v8a/", 0) == 0 && EndsWithCI(e.name, ".so")) {
            std::string base = BaseName(e.name);
            if (base.empty() || base.find("..") != std::string::npos) continue;
            MkdirP(pkgDir + "/lib/arm64");
            if (ExtractZipEntryToFile(fd, static_cast<uint64_t>(st.st_size), e,
                                      pkgDir + "/lib/arm64/" + base, 0755)) {
                outArm64 = true;
            }
        } else if (e.name.rfind("lib/armeabi-v7a/", 0) == 0 && EndsWithCI(e.name, ".so")) {
            std::string base = BaseName(e.name);
            if (base.empty() || base.find("..") != std::string::npos) continue;
            MkdirP(pkgDir + "/lib/arm");
            if (ExtractZipEntryToFile(fd, static_cast<uint64_t>(st.st_size), e,
                                      pkgDir + "/lib/arm/" + base, 0755)) {
                outArm32 = true;
            }
        }
    }
    close(fd);
    return true;
}

std::string InspectApkPackageName(const std::string& apkPath) {
    struct stat st = {};
    if (stat(apkPath.c_str(), &st) != 0 || st.st_size <= 0) return "";
    int fd = open(apkPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    std::vector<ZipEntry> entries;
    std::string pkg;
    if (ReadZipEntries(fd, static_cast<uint64_t>(st.st_size), entries)) {
        for (const auto& e : entries) {
            if (e.name == "AndroidManifest.xml") {
                std::vector<uint8_t> axml;
                if (ExtractZipEntryToMemory(fd, static_cast<uint64_t>(st.st_size), e,
                                            8 * 1024 * 1024, axml)) {
                    pkg = ParsePackageFromAxml(axml);
                }
                break;
            }
        }
    }
    close(fd);
    return pkg;
}

struct SharedMeta {
    std::string pkg;
    std::string label;
    uint64_t sizeBytes = 0;
    bool hasArm64 = false;
    bool hasArm32 = false;
    bool hasObb = false;
    int64_t addedAt = 0;
};

void WritePkgMeta(const std::string& pkgDir, const SharedMeta& m) {
    std::ofstream f(pkgDir + "/.svbox_shared_meta", std::ios::out | std::ios::trunc);
    if (!f) return;
    f << "pkg=" << m.pkg << "\n"
      << "label=" << m.label << "\n"
      << "arm64=" << (m.hasArm64 ? 1 : 0) << "\n"
      << "arm32=" << (m.hasArm32 ? 1 : 0) << "\n"
      << "obb=" << (m.hasObb ? 1 : 0) << "\n"
      << "addedAt=" << m.addedAt << "\n";
}

SharedMeta ReadPkgMeta(const std::string& filesDir, const std::string& pkg) {
    SharedMeta m;
    m.pkg = pkg;
    m.label = pkg;
    const std::string pkgDir = LayerRoot(filesDir) + "/system/app/" + pkg;
    std::ifstream f(pkgDir + "/.svbox_shared_meta");
    std::string line;
    while (std::getline(f, line)) {
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq);
        std::string v = line.substr(eq + 1);
        if (k == "label" && !v.empty()) m.label = v;
        else if (k == "arm64") m.hasArm64 = (v == "1");
        else if (k == "arm32") m.hasArm32 = (v == "1");
        else if (k == "obb") m.hasObb = (v == "1");
        else if (k == "addedAt") m.addedAt = std::atoll(v.c_str());
    }
    if (IsDir(pkgDir + "/lib/arm64")) m.hasArm64 = true;
    if (IsDir(pkgDir + "/lib/arm")) m.hasArm32 = true;
    const std::string obbDir = LayerRoot(filesDir) + "/data/media/0/Android/obb/" + pkg;
    if (IsDir(obbDir)) m.hasObb = true;
    m.sizeBytes = DirSizeBytes(pkgDir) + (m.hasObb ? DirSizeBytes(obbDir) : 0);
    return m;
}

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

// Find Android 14 /data/app/~~<rand>/<pkg>-<rand>/ or /data/app/<pkg>-<rand>/
std::string FindInstalledAppDir(const std::string& dataAppRoot, const std::string& pkg) {
    if (!IsDir(dataAppRoot)) return "";
    const std::string pfx = pkg + "-";
    auto checkLevel = [&](const std::string& dir) -> std::string {
        DIR* d = opendir(dir.c_str());
        if (!d) return "";
        std::string found;
        while (struct dirent* de = readdir(d)) {
            if (de->d_name[0] == '.') continue;
            std::string name(de->d_name);
            if (name == pkg || name.rfind(pfx, 0) == 0) {
                std::string cand = dir + "/" + name;
                if (FileExists(cand + "/base.apk")) {
                    found = cand;
                    break;
                }
            }
        }
        closedir(d);
        return found;
    };

    std::string direct = checkLevel(dataAppRoot);
    if (!direct.empty()) return direct;

    DIR* d = opendir(dataAppRoot.c_str());
    if (!d) return "";
    std::string found;
    while (struct dirent* de = readdir(d)) {
        if (de->d_name[0] == '.') continue;
        std::string sub = dataAppRoot + "/" + de->d_name;
        if (!IsDir(sub)) continue;
        std::string hit = checkLevel(sub);
        if (!hit.empty()) {
            found = hit;
            break;
        }
    }
    closedir(d);
    return found;
}

} // namespace

std::string LayerRoot(const std::string& filesDir) {
    return filesDir + "/shared_apps_layer";
}

bool HasSharedApps(const std::string& filesDir) {
    const std::string appRoot = LayerRoot(filesDir) + "/system/app";
    DIR* d = opendir(appRoot.c_str());
    if (!d) return false;
    bool any = false;
    while (struct dirent* de = readdir(d)) {
        if (de->d_name[0] == '.') continue;
        std::string p = appRoot + "/" + de->d_name;
        if (IsDir(p) && FileExists(p + "/base.apk")) {
            any = true;
            break;
        }
    }
    closedir(d);
    return any;
}

std::string GetSharedPkgDir(const std::string& filesDir, const std::string& pkg) {
    if (!IsValidPkgName(pkg)) return "";
    std::string p = LayerRoot(filesDir) + "/system/app/" + pkg;
    return FileExists(p + "/base.apk") ? p : "";
}

std::string AddFromPackageFile(const std::string& filesDir,
                               const std::string& srcPath,
                               const std::string& hintLabel) {
    struct stat st = {};
    if (stat(srcPath.c_str(), &st) != 0 || st.st_size <= 0) {
        return "ERR:找不到安装包文件";
    }
    int fd = open(srcPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return "ERR:无法读取安装包文件";
    }
    std::vector<ZipEntry> entries;
    if (!ReadZipEntries(fd, static_cast<uint64_t>(st.st_size), entries)) {
        close(fd);
        return "ERR:不是有效的 APK / XAPK / APKS 压缩包";
    }

    bool isDirectApk = false;
    std::vector<ZipEntry> innerApks;
    std::vector<ZipEntry> innerObbs;
    for (const auto& e : entries) {
        if (e.name == "AndroidManifest.xml") {
            isDirectApk = true;
        } else if (EndsWithCI(e.name, ".apk") && e.name.find("..") == std::string::npos) {
            innerApks.push_back(e);
        } else if (EndsWithCI(e.name, ".obb") && e.name.find("..") == std::string::npos) {
            innerObbs.push_back(e);
        }
    }

    std::string pkg;
    bool hasArm64 = false;
    bool hasArm32 = false;
    bool hasObb = false;

    if (isDirectApk) {
        for (const auto& e : entries) {
            if (e.name == "AndroidManifest.xml") {
                std::vector<uint8_t> axml;
                if (ExtractZipEntryToMemory(fd, static_cast<uint64_t>(st.st_size), e,
                                            8 * 1024 * 1024, axml)) {
                    pkg = ParsePackageFromAxml(axml);
                }
                break;
            }
        }
        close(fd);
        if (!IsValidPkgName(pkg)) {
            return "ERR:无法从 AndroidManifest.xml 解析包名";
        }
        const std::string pkgDir = LayerRoot(filesDir) + "/system/app/" + pkg;
        RemoveTree(pkgDir);
        MkdirP(pkgDir);
        const std::string dstApk = pkgDir + "/base.apk";
        if (!HardlinkOrCopy(srcPath, dstApk, 0644)) {
            RemoveTree(pkgDir);
            return "ERR:写入共享应用库失败（请检查存储空间）";
        }
        ExtractNativeLibsFromApk(dstApk, pkgDir, hasArm64, hasArm32);
    } else if (!innerApks.empty()) {
        // XAPK / APKS bundle: stage into a temporary directory, inspect base APK for package name
        const std::string tmpDir = LayerRoot(filesDir) + "/.staging_" + std::to_string(NowMs());
        MkdirP(tmpDir);
        std::vector<std::string> stagedApks;
        for (const auto& e : innerApks) {
            std::string bn = BaseName(e.name);
            if (bn.empty()) continue;
            std::string dst = tmpDir + "/" + bn;
            if (!ExtractZipEntryToFile(fd, static_cast<uint64_t>(st.st_size), e, dst, 0644)) {
                close(fd);
                RemoveTree(tmpDir);
                return "ERR:解压 XAPK/APKS 内部 APK 失败";
            }
            stagedApks.push_back(dst);
        }
        // Identify base APK & package name
        std::string baseApkPath;
        for (const auto& ap : stagedApks) {
            std::string bn = BaseName(ap);
            std::string p = InspectApkPackageName(ap);
            if (IsValidPkgName(p)) {
                if (pkg.empty() || bn == "base.apk" || bn == (p + ".apk") ||
                    bn.find("config.") == std::string::npos) {
                    pkg = p;
                    baseApkPath = ap;
                    if (bn == "base.apk" || bn == (p + ".apk")) break;
                }
            }
        }
        if (!IsValidPkgName(pkg) || baseApkPath.empty()) {
            close(fd);
            RemoveTree(tmpDir);
            return "ERR:无法识别 XAPK/APKS 中的主 APK 包名";
        }

        const std::string pkgDir = LayerRoot(filesDir) + "/system/app/" + pkg;
        RemoveTree(pkgDir);
        MkdirP(pkgDir);

        for (const auto& ap : stagedApks) {
            std::string bn = (ap == baseApkPath) ? "base.apk" : BaseName(ap);
            std::string dst = pkgDir + "/" + bn;
            if (rename(ap.c_str(), dst.c_str()) != 0) {
                if (!CopyFile(ap, dst, 0644)) {
                    close(fd);
                    RemoveTree(tmpDir);
                    RemoveTree(pkgDir);
                    return "ERR:移动分包 APK 失败";
                }
            }
            chmod(dst.c_str(), 0644);
            ExtractNativeLibsFromApk(dst, pkgDir, hasArm64, hasArm32);
        }

        if (!innerObbs.empty()) {
            const std::string obbDir = LayerRoot(filesDir) + "/data/media/0/Android/obb/" + pkg;
            RemoveTree(obbDir);
            MkdirP(obbDir);
            for (const auto& oe : innerObbs) {
                std::string obn = BaseName(oe.name);
                if (obn.empty()) continue;
                if (ExtractZipEntryToFile(fd, static_cast<uint64_t>(st.st_size), oe,
                                          obbDir + "/" + obn, 0644)) {
                    hasObb = true;
                }
            }
        }
        close(fd);
        RemoveTree(tmpDir);
    } else {
        close(fd);
        return "ERR:压缩包内未包含 APK 文件";
    }

    SharedMeta meta;
    meta.pkg = pkg;
    meta.label = hintLabel.empty() ? pkg : hintLabel;
    meta.hasArm64 = hasArm64;
    meta.hasArm32 = hasArm32;
    meta.hasObb = hasObb;
    meta.addedAt = NowMs();
    WritePkgMeta(LayerRoot(filesDir) + "/system/app/" + pkg, meta);
    return "OK:" + pkg + ":" + meta.label;
}

std::string ShareFromInstance(const std::string& filesDir,
                              const std::string& dataSubdir,
                              const std::string& pkg,
                              const std::string& hintLabel) {
    if (!IsValidPkgName(pkg)) return "ERR:无效的包名";
    const std::string instRoot = filesDir + "/" + (dataSubdir.empty() ? "userdata14" : dataSubdir);
    const std::string srcDir = FindInstalledAppDir(instRoot + "/data/app", pkg);
    if (srcDir.empty()) {
        return "ERR:该设备中未找到已安装的应用目录 (" + pkg + ")";
    }

    const std::string dstDir = LayerRoot(filesDir) + "/system/app/" + pkg;
    RemoveTree(dstDir);
    MkdirP(dstDir);

    bool hasArm64 = false;
    bool hasArm32 = false;
    int apkCount = 0;

    DIR* d = opendir(srcDir.c_str());
    if (!d) return "ERR:无法打开设备应用目录";
    while (struct dirent* de = readdir(d)) {
        if (de->d_name[0] == '.') continue;
        std::string name(de->d_name);
        if (EndsWithCI(name, ".apk")) {
            if (HardlinkOrCopy(srcDir + "/" + name, dstDir + "/" + name, 0644)) {
                apkCount++;
            }
        }
    }
    closedir(d);

    if (apkCount == 0 || !FileExists(dstDir + "/base.apk")) {
        RemoveTree(dstDir);
        return "ERR:复制应用 APK 失败";
    }

    // Hardlink already-extracted native libraries (arm64 / arm)
    auto linkLibDir = [&](const char* abiSub, bool& flag) {
        std::string sLib = srcDir + "/lib/" + abiSub;
        if (!IsDir(sLib)) return;
        DIR* ld = opendir(sLib.c_str());
        if (!ld) return;
        std::string dLib = dstDir + "/lib/" + abiSub;
        while (struct dirent* le = readdir(ld)) {
            if (le->d_name[0] == '.') continue;
            MkdirP(dLib);
            if (HardlinkOrCopy(sLib + "/" + le->d_name, dLib + "/" + le->d_name, 0755)) {
                flag = true;
            }
        }
        closedir(ld);
    };
    linkLibDir("arm64", hasArm64);
    linkLibDir("arm", hasArm32);

    // If native libs were stored uncompressed inside APK instead of extracted on disk,
    // extract them so /system/app/<pkg>/lib/<abi>/ is always ready for PackageManager.
    if (!hasArm64 && !hasArm32) {
        DIR* ad = opendir(dstDir.c_str());
        if (ad) {
            while (struct dirent* ae = readdir(ad)) {
                std::string nm(ae->d_name);
                if (EndsWithCI(nm, ".apk")) {
                    ExtractNativeLibsFromApk(dstDir + "/" + nm, dstDir, hasArm64, hasArm32);
                }
            }
            closedir(ad);
        }
    }

    // Zero-copy hardlink optional OBB files
    bool hasObb = false;
    const std::string srcObb = instRoot + "/data/media/0/Android/obb/" + pkg;
    if (IsDir(srcObb)) {
        DIR* od = opendir(srcObb.c_str());
        if (od) {
            const std::string dstObb = LayerRoot(filesDir) + "/data/media/0/Android/obb/" + pkg;
            while (struct dirent* oe = readdir(od)) {
                if (oe->d_name[0] == '.') continue;
                MkdirP(dstObb);
                if (HardlinkOrCopy(srcObb + "/" + oe->d_name, dstObb + "/" + oe->d_name, 0644)) {
                    hasObb = true;
                }
            }
            closedir(od);
        }
    }

    SharedMeta meta;
    meta.pkg = pkg;
    meta.label = hintLabel.empty() ? pkg : hintLabel;
    meta.hasArm64 = hasArm64;
    meta.hasArm32 = hasArm32;
    meta.hasObb = hasObb;
    meta.addedAt = NowMs();
    WritePkgMeta(dstDir, meta);
    return "OK:" + pkg;
}

std::string Remove(const std::string& filesDir, const std::string& pkg) {
    if (!IsValidPkgName(pkg)) return "ERR:无效的包名";
    RemoveTree(LayerRoot(filesDir) + "/system/app/" + pkg);
    RemoveTree(LayerRoot(filesDir) + "/data/media/0/Android/obb/" + pkg);
    return "OK";
}

std::string ListJson(const std::string& filesDir) {
    const std::string appRoot = LayerRoot(filesDir) + "/system/app";
    std::vector<SharedMeta> items;
    if (DIR* d = opendir(appRoot.c_str())) {
        while (struct dirent* de = readdir(d)) {
            if (de->d_name[0] == '.') continue;
            std::string pkg(de->d_name);
            if (!IsValidPkgName(pkg)) continue;
            if (!FileExists(appRoot + "/" + pkg + "/base.apk")) continue;
            items.push_back(ReadPkgMeta(filesDir, pkg));
        }
        closedir(d);
    }
    std::sort(items.begin(), items.end(), [](const SharedMeta& a, const SharedMeta& b) {
        return a.addedAt > b.addedAt;
    });

    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < items.size(); ++i) {
        if (i > 0) oss << ",";
        const auto& m = items[i];
        oss << "{\"pkg\":\"" << JsonEscape(m.pkg) << "\""
            << ",\"label\":\"" << JsonEscape(m.label) << "\""
            << ",\"sizeBytes\":" << m.sizeBytes
            << ",\"hasArm64\":" << (m.hasArm64 ? "true" : "false")
            << ",\"hasArm32\":" << (m.hasArm32 ? "true" : "false")
            << ",\"hasObb\":" << (m.hasObb ? "true" : "false")
            << ",\"addedAt\":" << m.addedAt << "}";
    }
    oss << "]";
    return oss.str();
}

std::string ListInstanceUserAppsJson(const std::string& filesDir,
                                     const std::string& dataSubdir) {
    const std::string instRoot = filesDir + "/" + (dataSubdir.empty() ? "userdata14" : dataSubdir);
    const std::string dataApp = instRoot + "/data/app";
    struct UserApp {
        std::string pkg;
        uint64_t sizeBytes = 0;
        bool alreadyShared = false;
    };
    std::vector<UserApp> out;

    auto scanDir = [&](const std::string& dir) {
        DIR* d = opendir(dir.c_str());
        if (!d) return;
        while (struct dirent* de = readdir(d)) {
            if (de->d_name[0] == '.') continue;
            std::string name(de->d_name);
            std::string full = dir + "/" + name;
            if (!IsDir(full)) continue;
            if (FileExists(full + "/base.apk")) {
                size_t dash = name.find('-');
                std::string pkg = (dash == std::string::npos) ? name : name.substr(0, dash);
                if (!IsValidPkgName(pkg)) continue;
                UserApp ua;
                ua.pkg = pkg;
                ua.sizeBytes = DirSizeBytes(full);
                const std::string obb = instRoot + "/data/media/0/Android/obb/" + pkg;
                if (IsDir(obb)) ua.sizeBytes += DirSizeBytes(obb);
                ua.alreadyShared = !GetSharedPkgDir(filesDir, pkg).empty();
                out.push_back(std::move(ua));
            }
        }
        closedir(d);
    };

    if (IsDir(dataApp)) {
        scanDir(dataApp);
        if (DIR* d = opendir(dataApp.c_str())) {
            while (struct dirent* de = readdir(d)) {
                if (de->d_name[0] == '.') continue;
                std::string sub = dataApp + "/" + de->d_name;
                if (IsDir(sub) && !FileExists(sub + "/base.apk")) {
                    scanDir(sub);
                }
            }
            closedir(d);
        }
    }

    std::sort(out.begin(), out.end(), [](const UserApp& a, const UserApp& b) {
        return a.sizeBytes > b.sizeBytes;
    });

    std::ostringstream oss;
    oss << "[";
    for (size_t i = 0; i < out.size(); ++i) {
        if (i > 0) oss << ",";
        oss << "{\"pkg\":\"" << JsonEscape(out[i].pkg) << "\""
            << ",\"sizeBytes\":" << out[i].sizeBytes
            << ",\"alreadyShared\":" << (out[i].alreadyShared ? "true" : "false") << "}";
    }
    oss << "]";
    return oss.str();
}

} // namespace SharedAppPool
