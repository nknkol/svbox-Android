#include "xz_tiny.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace svbox {
namespace {

constexpr uint32_t kNumBitModelTotalBits = 11;
constexpr uint32_t kBitModelTotal = 1u << kNumBitModelTotalBits; // 2048
constexpr uint32_t kNumMoveBits = 5;
constexpr uint32_t kTopValue = 1u << 24;

constexpr uint32_t kNumStates = 12;
constexpr uint32_t kNumPosBitsMax = 4;
constexpr uint32_t kNumPosStatesMax = 1u << kNumPosBitsMax;
constexpr uint32_t kNumLenToPosStates = 4;
constexpr uint32_t kNumPosSlotBits = 6;
constexpr uint32_t kStartPosModelIndex = 4;
constexpr uint32_t kEndPosModelIndex = 14;
constexpr uint32_t kNumFullDistances = 1u << (kEndPosModelIndex >> 1); // 128
constexpr uint32_t kNumAlignBits = 4;
constexpr uint32_t kAlignTableSize = 1u << kNumAlignBits; // 16
constexpr uint32_t kMatchMinLen = 2;

struct RangeDec {
    const uint8_t* ptr = nullptr;
    const uint8_t* end = nullptr;
    uint32_t range = 0xFFFFFFFFu;
    uint32_t code = 0;
    bool overflow = false;

    bool Init(const uint8_t* data, size_t len) {
        if (len < 5 || data[0] != 0) {
            return false;
        }
        ptr = data + 1;
        end = data + len;
        range = 0xFFFFFFFFu;
        code = 0;
        overflow = false;
        for (int i = 0; i < 4; ++i) {
            code = (code << 8) | *ptr++;
        }
        return true;
    }

    inline void Normalize() {
        if (range < kTopValue) {
            if (ptr < end) {
                range <<= 8;
                code = (code << 8) | *ptr++;
            } else {
                overflow = true;
            }
        }
    }

    inline uint32_t DecodeBit(uint16_t& prob) {
        Normalize();
        uint32_t bound = (range >> kNumBitModelTotalBits) * prob;
        if (code < bound) {
            range = bound;
            prob = static_cast<uint16_t>(prob + ((kBitModelTotal - prob) >> kNumMoveBits));
            return 0;
        } else {
            range -= bound;
            code -= bound;
            prob = static_cast<uint16_t>(prob - (prob >> kNumMoveBits));
            return 1;
        }
    }

    inline uint32_t DecodeDirectBits(int numBits) {
        uint32_t res = 0;
        for (int i = 0; i < numBits; ++i) {
            Normalize();
            range >>= 1;
            code -= range;
            uint32_t t = 0u - (code >> 31);
            code += range & t;
            res = (res << 1) | (1u - (t & 1u));
        }
        return res;
    }

    inline uint32_t DecodeBitTree(uint16_t* probs, int numBits) {
        uint32_t m = 1;
        for (int i = 0; i < numBits; ++i) {
            m = (m << 1) | DecodeBit(probs[m]);
        }
        return m - (1u << numBits);
    }

    inline uint32_t DecodeReverseBitTree(uint16_t* probs, int numBits) {
        uint32_t m = 1;
        uint32_t sym = 0;
        for (int i = 0; i < numBits; ++i) {
            uint32_t bit = DecodeBit(probs[m]);
            m = (m << 1) | bit;
            sym |= (bit << i);
        }
        return sym;
    }
};

struct LenDecoder {
    uint16_t choice = 1024;
    uint16_t choice2 = 1024;
    uint16_t low[kNumPosStatesMax][8];
    uint16_t mid[kNumPosStatesMax][8];
    uint16_t high[256];

    void Reset() {
        choice = 1024;
        choice2 = 1024;
        for (uint32_t p = 0; p < kNumPosStatesMax; ++p) {
            for (int i = 0; i < 8; ++i) {
                low[p][i] = 1024;
                mid[p][i] = 1024;
            }
        }
        for (int i = 0; i < 256; ++i) {
            high[i] = 1024;
        }
    }

    uint32_t Decode(RangeDec& rc, uint32_t posState) {
        if (rc.DecodeBit(choice) == 0) {
            return rc.DecodeBitTree(low[posState], 3);
        }
        if (rc.DecodeBit(choice2) == 0) {
            return 8u + rc.DecodeBitTree(mid[posState], 3);
        }
        return 16u + rc.DecodeBitTree(high, 8);
    }
};

struct LzmaState {
    uint32_t lc = 3;
    uint32_t lp = 0;
    uint32_t pb = 2;
    bool hasProps = false;
    bool needResetState = true;

    uint32_t state = 0;
    uint32_t rep0 = 0;
    uint32_t rep1 = 0;
    uint32_t rep2 = 0;
    uint32_t rep3 = 0;

    uint16_t isMatch[kNumStates][kNumPosStatesMax];
    uint16_t isRep[kNumStates];
    uint16_t isRepG0[kNumStates];
    uint16_t isRepG1[kNumStates];
    uint16_t isRepG2[kNumStates];
    uint16_t isRep0Long[kNumStates][kNumPosStatesMax];
    uint16_t posSlot[kNumLenToPosStates][1u << kNumPosSlotBits];
    uint16_t posDecoders[kNumFullDistances - kEndPosModelIndex + 1];
    uint16_t alignProbs[kAlignTableSize];
    LenDecoder lenDec;
    LenDecoder repLenDec;
    std::vector<uint16_t> litProbs;

    bool SetProps(uint8_t propByte) {
        if (propByte >= 9 * 5 * 5) return false;
        lc = propByte % 9;
        uint32_t rem = propByte / 9;
        lp = rem % 5;
        pb = rem / 5;
        if (lc + lp > 4) return false;
        hasProps = true;
        return true;
    }

    void ResetState() {
        state = 0;
        rep0 = rep1 = rep2 = rep3 = 0;
        for (uint32_t i = 0; i < kNumStates; ++i) {
            isRep[i] = 1024;
            isRepG0[i] = 1024;
            isRepG1[i] = 1024;
            isRepG2[i] = 1024;
            for (uint32_t j = 0; j < kNumPosStatesMax; ++j) {
                isMatch[i][j] = 1024;
                isRep0Long[i][j] = 1024;
            }
        }
        for (uint32_t i = 0; i < kNumLenToPosStates; ++i) {
            for (uint32_t j = 0; j < (1u << kNumPosSlotBits); ++j) {
                posSlot[i][j] = 1024;
            }
        }
        for (size_t i = 0; i < sizeof(posDecoders) / sizeof(posDecoders[0]); ++i) {
            posDecoders[i] = 1024;
        }
        for (uint32_t i = 0; i < kAlignTableSize; ++i) {
            alignProbs[i] = 1024;
        }
        lenDec.Reset();
        repLenDec.Reset();
        litProbs.assign(static_cast<size_t>(0x300u) << (lc + lp), 1024);
        needResetState = false;
    }

    bool DecodeChunk(const uint8_t* packed,
                     size_t packedLen,
                     size_t unpackedLen,
                     size_t dictBase,
                     std::vector<uint8_t>& out,
                     std::string& err) {
        if (!hasProps || needResetState) {
            err = "LZMA2 chunk missing properties or state reset";
            return false;
        }
        RangeDec rc;
        if (!rc.Init(packed, packedLen)) {
            err = "Invalid LZMA range coder header";
            return false;
        }

        const uint32_t posMask = (1u << pb) - 1u;
        const uint32_t lpMask = (1u << lp) - 1u;
        const size_t targetSize = out.size() + unpackedLen;
        out.reserve(targetSize);

        while (out.size() < targetSize) {
            if (rc.overflow) {
                err = "LZMA range coder input truncated";
                return false;
            }
            const size_t dictPos = out.size() - dictBase;
            const uint32_t posState = static_cast<uint32_t>(dictPos) & posMask;

            if (rc.DecodeBit(isMatch[state][posState]) == 0) {
                // Literal
                const uint8_t prevByte = dictPos > 0 ? out.back() : 0;
                const uint32_t litIdx =
                    ((static_cast<uint32_t>(dictPos) & lpMask) << lc) + (prevByte >> (8u - lc));
                uint16_t* probs = litProbs.data() + static_cast<size_t>(litIdx) * 0x300u;
                uint32_t sym = 1;
                if (state >= 7) {
                    if (rep0 + 1u > dictPos) {
                        err = "LZMA literal match byte out of dictionary";
                        return false;
                    }
                    uint32_t matchByte = out[out.size() - 1u - rep0];
                    do {
                        uint32_t matchBit = (matchByte >> 7) & 1u;
                        matchByte <<= 1;
                        uint32_t bit = rc.DecodeBit(probs[((1u + matchBit) << 8) + sym]);
                        sym = (sym << 1) | bit;
                        if (matchBit != bit) break;
                    } while (sym < 0x100u);
                }
                while (sym < 0x100u) {
                    sym = (sym << 1) | rc.DecodeBit(probs[sym]);
                }
                out.push_back(static_cast<uint8_t>(sym - 0x100u));
                if (state < 4) state = 0;
                else if (state < 10) state -= 3;
                else state -= 6;
            } else {
                uint32_t len = 0;
                if (rc.DecodeBit(isRep[state]) != 0) {
                    if (rc.DecodeBit(isRepG0[state]) == 0) {
                        if (rc.DecodeBit(isRep0Long[state][posState]) == 0) {
                            // ShortRep (1 byte)
                            if (rep0 + 1u > dictPos) {
                                err = "LZMA shortrep distance out of range";
                                return false;
                            }
                            out.push_back(out[out.size() - 1u - rep0]);
                            state = state < 7 ? 9 : 11;
                            continue;
                        }
                    } else {
                        uint32_t dist = 0;
                        if (rc.DecodeBit(isRepG1[state]) == 0) {
                            dist = rep1;
                        } else {
                            if (rc.DecodeBit(isRepG2[state]) == 0) {
                                dist = rep2;
                            } else {
                                dist = rep3;
                                rep3 = rep2;
                            }
                            rep2 = rep1;
                        }
                        rep1 = rep0;
                        rep0 = dist;
                    }
                    len = kMatchMinLen + repLenDec.Decode(rc, posState);
                    state = state < 7 ? 8 : 11;
                } else {
                    rep3 = rep2;
                    rep2 = rep1;
                    rep1 = rep0;
                    len = kMatchMinLen + lenDec.Decode(rc, posState);
                    state = state < 7 ? 7 : 10;

                    uint32_t lenToPos = len - kMatchMinLen;
                    if (lenToPos >= kNumLenToPosStates) {
                        lenToPos = kNumLenToPosStates - 1u;
                    }
                    uint32_t slot = rc.DecodeBitTree(posSlot[lenToPos], kNumPosSlotBits);
                    if (slot < kStartPosModelIndex) {
                        rep0 = slot;
                    } else {
                        int numDirectBits = static_cast<int>((slot >> 1) - 1u);
                        rep0 = (2u | (slot & 1u)) << numDirectBits;
                        if (slot < kEndPosModelIndex) {
                            uint32_t base = rep0 - slot;
                            rep0 += rc.DecodeReverseBitTree(posDecoders + base, numDirectBits);
                        } else {
                            rep0 += rc.DecodeDirectBits(numDirectBits - kNumAlignBits) << kNumAlignBits;
                            rep0 += rc.DecodeReverseBitTree(alignProbs, kNumAlignBits);
                        }
                    }
                }

                if (rep0 + 1u > dictPos) {
                    err = "LZMA match distance out of dictionary";
                    return false;
                }
                if (out.size() + len > targetSize) {
                    err = "LZMA match exceeds unpacked chunk length";
                    return false;
                }
                size_t copyFrom = out.size() - 1u - rep0;
                for (uint32_t k = 0; k < len; ++k) {
                    out.push_back(out[copyFrom + k]);
                }
            }
        }

        rc.Normalize();
        if (rc.code != 0 || rc.ptr != rc.end) {
            err = "LZMA chunk range coder trailer mismatch";
            return false;
        }
        return true;
    }
};

bool ReadVarInt(const uint8_t* src, size_t len, size_t& pos, uint64_t& val) {
    val = 0;
    for (int i = 0; i < 9; ++i) {
        if (pos >= len) return false;
        uint8_t b = src[pos++];
        val |= static_cast<uint64_t>(b & 0x7Fu) << (i * 7);
        if ((b & 0x80u) == 0) return true;
    }
    return false;
}

size_t CheckTypeSize(uint8_t checkType) {
    switch (checkType) {
        case 0x00: return 0;
        case 0x01: return 4;  // CRC32
        case 0x04: return 8;  // CRC64
        case 0x0A: return 32; // SHA-256
        default: return static_cast<size_t>(-1);
    }
}

void ApplyArm64Bcj(uint8_t* buf, size_t len, uint32_t startOffset) {
    size_t n = len & ~static_cast<size_t>(3u);
    for (size_t i = 0; i < n; i += 4) {
        uint32_t instr = static_cast<uint32_t>(buf[i]) |
                         (static_cast<uint32_t>(buf[i + 1]) << 8) |
                         (static_cast<uint32_t>(buf[i + 2]) << 16) |
                         (static_cast<uint32_t>(buf[i + 3]) << 24);
        uint32_t pc = startOffset + static_cast<uint32_t>(i);
        if ((instr >> 26) == 0x25u) {
            // BL imm26
            uint32_t src = instr - (pc >> 2);
            instr = 0x94000000u | (src & 0x03FFFFFFu);
        } else if ((instr & 0x9F000000u) == 0x90000000u) {
            // ADRP
            uint32_t src = ((instr >> 29) & 3u) | ((instr >> 3) & 0x001FFFFCu);
            if (((src + 0x00020000u) & 0x001C0000u) != 0) continue;
            src -= (pc >> 12);
            instr &= 0x9000001Fu;
            instr |= (src & 3u) << 29;
            instr |= (src & 0x0003FFFCu) << 3;
            instr |= (0u - (src & 0x00020000u)) & 0x00E00000u;
        } else {
            continue;
        }
        buf[i]     = static_cast<uint8_t>(instr & 0xFFu);
        buf[i + 1] = static_cast<uint8_t>((instr >> 8) & 0xFFu);
        buf[i + 2] = static_cast<uint8_t>((instr >> 16) & 0xFFu);
        buf[i + 3] = static_cast<uint8_t>((instr >> 24) & 0xFFu);
    }
}

bool DecodeLzma2Stream(const uint8_t* src,
                       size_t len,
                       size_t& pos,
                       std::vector<uint8_t>& out,
                       size_t maxOutBytes,
                       std::string& err) {
    LzmaState lz;
    size_t dictBase = out.size();
    bool needDictReset = true;

    while (pos < len) {
        uint8_t ctrl = src[pos++];
        if (ctrl == 0x00) {
            return true;
        }
        if (ctrl == 0x01 || ctrl == 0x02) {
            if (ctrl == 0x01) {
                dictBase = out.size();
                needDictReset = false;
            } else if (needDictReset) {
                err = "LZMA2 uncompressed chunk before dictionary reset";
                return false;
            }
            if (pos + 2 > len) {
                err = "LZMA2 uncompressed header truncated";
                return false;
            }
            size_t chunkLen = (static_cast<size_t>(src[pos]) << 8 | src[pos + 1]) + 1u;
            pos += 2;
            if (pos + chunkLen > len) {
                err = "LZMA2 uncompressed payload truncated";
                return false;
            }
            if (out.size() + chunkLen > maxOutBytes) {
                err = "XZ output exceeds safety limit";
                return false;
            }
            out.insert(out.end(), src + pos, src + pos + chunkLen);
            pos += chunkLen;
            continue;
        }
        if ((ctrl & 0x80u) == 0) {
            err = "Invalid LZMA2 control byte";
            return false;
        }
        uint32_t resetMode = (ctrl >> 5) & 3u;
        if (pos + 4 > len) {
            err = "LZMA2 compressed header truncated";
            return false;
        }
        size_t unpackedLen = ((static_cast<size_t>(ctrl & 0x1Fu) << 16) |
                              (static_cast<size_t>(src[pos]) << 8) |
                              static_cast<size_t>(src[pos + 1])) + 1u;
        size_t packedLen = ((static_cast<size_t>(src[pos + 2]) << 8) |
                            static_cast<size_t>(src[pos + 3])) + 1u;
        pos += 4;

        if (resetMode >= 2) {
            if (pos >= len) {
                err = "LZMA2 properties byte missing";
                return false;
            }
            if (!lz.SetProps(src[pos++])) {
                err = "Invalid LZMA2 properties byte";
                return false;
            }
        }
        if (resetMode == 3) {
            dictBase = out.size();
            needDictReset = false;
        } else if (needDictReset) {
            err = "LZMA2 chunk before initial dictionary reset";
            return false;
        }
        if (resetMode >= 1) {
            lz.ResetState();
        }
        if (pos + packedLen > len) {
            err = "LZMA2 compressed data truncated";
            return false;
        }
        if (out.size() + unpackedLen > maxOutBytes) {
            err = "XZ output exceeds safety limit";
            return false;
        }
        if (!lz.DecodeChunk(src + pos, packedLen, unpackedLen, dictBase, out, err)) {
            return false;
        }
        pos += packedLen;
    }

    err = "Unexpected EOF inside LZMA2 stream";
    return false;
}

} // namespace

bool DecompressXz(const uint8_t* src,
                  size_t srcLen,
                  std::vector<uint8_t>& out,
                  std::string& err,
                  size_t maxOutBytes) {
    out.clear();
    err.clear();
    static constexpr uint8_t kXzMagic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0x00 };
    static constexpr uint8_t kXzFooterMagic[2] = { 'Y', 'Z' };

    size_t pos = 0;
    bool decodedAnyStream = false;

    while (pos < srcLen) {
        // Skip optional 4-byte stream padding between concatenated streams
        while (pos + 4 <= srcLen && src[pos] == 0 && src[pos + 1] == 0 &&
               src[pos + 2] == 0 && src[pos + 3] == 0) {
            pos += 4;
        }
        if (pos >= srcLen) break;

        if (pos + 12 > srcLen || std::memcmp(src + pos, kXzMagic, 6) != 0) {
            err = "Invalid XZ stream magic";
            return false;
        }
        if (src[pos + 6] != 0x00) {
            err = "Unsupported XZ stream flags";
            return false;
        }
        size_t checkSz = CheckTypeSize(src[pos + 7] & 0x0Fu);
        if (checkSz == static_cast<size_t>(-1)) {
            err = "Unsupported XZ check type";
            return false;
        }
        pos += 12; // Header (6 magic + 2 flags + 4 CRC32)

        // Blocks loop
        while (pos < srcLen) {
            uint8_t hdrSizeByte = src[pos];
            if (hdrSizeByte == 0x00) {
                // Index starts here
                pos += 1;
                uint64_t numRecords = 0;
                if (!ReadVarInt(src, srcLen, pos, numRecords)) {
                    err = "Truncated XZ index";
                    return false;
                }
                for (uint64_t r = 0; r < numRecords; ++r) {
                    uint64_t unpadded = 0, uncomp = 0;
                    if (!ReadVarInt(src, srcLen, pos, unpadded) ||
                        !ReadVarInt(src, srcLen, pos, uncomp)) {
                        err = "Truncated XZ index record";
                        return false;
                    }
                }
                while ((pos & 3u) != 0 && pos < srcLen) ++pos; // Index padding
                pos += 4; // Index CRC32
                if (pos + 12 > srcLen || std::memcmp(src + pos + 10, kXzFooterMagic, 2) != 0) {
                    err = "Invalid XZ stream footer";
                    return false;
                }
                pos += 12; // Stream footer
                decodedAnyStream = true;
                break;
            }

            size_t blockHdrStart = pos;
            size_t blockHdrSize = (static_cast<size_t>(hdrSizeByte) + 1u) * 4u;
            if (blockHdrStart + blockHdrSize > srcLen) {
                err = "Truncated XZ block header";
                return false;
            }
            size_t hp = blockHdrStart + 1;
            uint8_t bflags = src[hp++];
            uint32_t numFilters = (bflags & 3u) + 1u;
            if ((bflags & 0x3Cu) != 0) {
                err = "Reserved XZ block flags set";
                return false;
            }
            if ((bflags & 0x40u) != 0) {
                uint64_t compSz = 0;
                if (!ReadVarInt(src, blockHdrStart + blockHdrSize - 4, hp, compSz)) {
                    err = "Invalid XZ block compressed size";
                    return false;
                }
            }
            if ((bflags & 0x80u) != 0) {
                uint64_t uncompSz = 0;
                if (!ReadVarInt(src, blockHdrStart + blockHdrSize - 4, hp, uncompSz)) {
                    err = "Invalid XZ block uncompressed size";
                    return false;
                }
            }

            bool hasArm64Bcj = false;
            uint32_t arm64BcjStart = 0;
            bool hasLzma2 = false;
            for (uint32_t fi = 0; fi < numFilters; ++fi) {
                uint64_t fid = 0, propSz = 0;
                if (!ReadVarInt(src, blockHdrStart + blockHdrSize - 4, hp, fid) ||
                    !ReadVarInt(src, blockHdrStart + blockHdrSize - 4, hp, propSz) ||
                    hp + propSz > blockHdrStart + blockHdrSize - 4) {
                    err = "Invalid XZ filter specification";
                    return false;
                }
                if (fid == 0x21u && propSz == 1) {
                    hasLzma2 = true;
                } else if (fid == 0x0Au && (propSz == 0 || propSz == 4)) {
                    hasArm64Bcj = true;
                    if (propSz == 4) {
                        arm64BcjStart = static_cast<uint32_t>(src[hp]) |
                                        (static_cast<uint32_t>(src[hp + 1]) << 8) |
                                        (static_cast<uint32_t>(src[hp + 2]) << 16) |
                                        (static_cast<uint32_t>(src[hp + 3]) << 24);
                    }
                } else {
                    err = "Unsupported XZ filter ID";
                    return false;
                }
                hp += static_cast<size_t>(propSz);
            }
            if (!hasLzma2) {
                err = "XZ block missing LZMA2 filter";
                return false;
            }

            pos = blockHdrStart + blockHdrSize;
            size_t blockDataStart = pos;
            size_t outBlockStart = out.size();

            if (!DecodeLzma2Stream(src, srcLen, pos, out, maxOutBytes, err)) {
                return false;
            }
            if (hasArm64Bcj && out.size() > outBlockStart) {
                ApplyArm64Bcj(out.data() + outBlockStart, out.size() - outBlockStart, arm64BcjStart);
            }

            // Block padding to 4-byte multiple of compressed data
            size_t compUsed = pos - blockDataStart;
            size_t pad = (4u - (compUsed & 3u)) & 3u;
            if (pos + pad + checkSz > srcLen) {
                err = "Truncated XZ block trailer";
                return false;
            }
            pos += pad + checkSz;
        }
    }

    if (!decodedAnyStream) {
        err = "Empty or incomplete XZ stream";
        return false;
    }
    return true;
}

namespace {

class StreamFdReader {
public:
    StreamFdReader(int fd, uint64_t totalSize)
        : fd_(fd), totalSize_(totalSize), buf_(256u * 1024u) {}

    uint64_t BytesRead() const { return consumed_; }
    uint64_t TotalSize() const { return totalSize_; }

    bool PeekByte(uint8_t& out) {
        if (pos_ >= avail_ && !Refill()) return false;
        out = buf_[pos_];
        return true;
    }

    bool ReadByte(uint8_t& out) {
        if (pos_ >= avail_ && !Refill()) return false;
        out = buf_[pos_++];
        ++consumed_;
        return true;
    }

    bool ReadExact(uint8_t* dst, size_t n) {
        size_t got = 0;
        while (got < n) {
            if (pos_ >= avail_ && !Refill()) return false;
            size_t take = std::min(n - got, avail_ - pos_);
            std::memcpy(dst + got, buf_.data() + pos_, take);
            pos_ += take;
            consumed_ += take;
            got += take;
        }
        return true;
    }

    bool SkipExact(size_t n) {
        while (n > 0) {
            if (pos_ >= avail_ && !Refill()) return false;
            size_t take = std::min(n, avail_ - pos_);
            pos_ += take;
            consumed_ += take;
            n -= take;
        }
        return true;
    }

    bool ReadVarInt(uint64_t& val) {
        val = 0;
        for (int i = 0; i < 9; ++i) {
            uint8_t b = 0;
            if (!ReadByte(b)) return false;
            val |= static_cast<uint64_t>(b & 0x7Fu) << (i * 7);
            if ((b & 0x80u) == 0) return true;
        }
        return false;
    }

private:
    bool Refill() {
        pos_ = 0;
        avail_ = 0;
        while (true) {
            ssize_t r = read(fd_, buf_.data(), buf_.size());
            if (r > 0) {
                avail_ = static_cast<size_t>(r);
                return true;
            }
            if (r < 0 && errno == EINTR) continue;
            return false;
        }
    }

    int fd_ = -1;
    uint64_t totalSize_ = 0;
    uint64_t consumed_ = 0;
    std::vector<uint8_t> buf_;
    size_t pos_ = 0;
    size_t avail_ = 0;
};

class RingDictSink {
public:
    RingDictSink(int outFd, size_t dictSize, uint64_t maxOutBytes)
        : outFd_(outFd), maxOutBytes_(maxOutBytes) {
        if (dictSize < 4096u) dictSize = 4096u;
        constexpr size_t kMaxDict = 128u * 1024u * 1024u;
        if (dictSize > kMaxDict) dictSize = kMaxDict;
        dict_.resize(dictSize);
    }

    void SetArm64Bcj(bool enabled, uint32_t startOff) {
        useBcj_ = enabled;
        bcjPos_ = startOff;
        bcjTailLen_ = 0;
    }

    void ResetDict() {
        if (!FlushPending()) return;
        validLen_ = 0;
        writePos_ = 0;
        flushPos_ = 0;
    }

    uint64_t TotalWritten() const { return totalWritten_; }
    size_t ValidLen() const { return validLen_; }
    bool Failed() const { return failed_; }
    const std::string& Error() const { return err_; }

    inline uint8_t PrevByte(size_t dist) const {
        // dist == 0 means last emitted byte
        size_t idx = (writePos_ + dict_.size() - 1u - dist) % dict_.size();
        return dict_[idx];
    }

    inline bool PutByte(uint8_t b) {
        if (totalWritten_ >= maxOutBytes_) {
            failed_ = true;
            err_ = "XZ output exceeds safety limit";
            return false;
        }
        dict_[writePos_] = b;
        writePos_ = (writePos_ + 1u == dict_.size()) ? 0u : (writePos_ + 1u);
        if (validLen_ < dict_.size()) ++validLen_;
        ++totalWritten_;
        ++pendingCount_;
        if (pendingCount_ >= 262144u || writePos_ == 0u) {
            return FlushPending();
        }
        return true;
    }

    bool PutBytes(const uint8_t* data, size_t len) {
        for (size_t i = 0; i < len; ++i) {
            if (!PutByte(data[i])) return false;
        }
        return true;
    }

    bool FlushPending() {
        if (failed_) return false;
        if (pendingCount_ == 0) return true;
        size_t rem = pendingCount_;
        while (rem > 0) {
            size_t contiguous = std::min(rem, dict_.size() - flushPos_);
            if (!WriteBlock(dict_.data() + flushPos_, contiguous)) {
                return false;
            }
            flushPos_ += contiguous;
            if (flushPos_ == dict_.size()) flushPos_ = 0;
            rem -= contiguous;
        }
        pendingCount_ = 0;
        return true;
    }

    bool FinishBlock() {
        if (!FlushPending()) return false;
        if (useBcj_ && bcjTailLen_ > 0) {
            if (!WriteRawAll(bcjTail_, bcjTailLen_)) return false;
            bcjTailLen_ = 0;
        }
        return true;
    }

private:
    bool WriteRawAll(const uint8_t* p, size_t len) {
        size_t off = 0;
        while (off < len) {
            ssize_t w = write(outFd_, p + off, len - off);
            if (w <= 0) {
                if (w < 0 && errno == EINTR) continue;
                failed_ = true;
                err_ = "Failed writing decompressed XZ output";
                return false;
            }
            off += static_cast<size_t>(w);
        }
        return true;
    }

    bool WriteBlock(const uint8_t* p, size_t len) {
        if (!useBcj_) return WriteRawAll(p, len);
        std::vector<uint8_t> tmp;
        tmp.reserve(bcjTailLen_ + len);
        tmp.insert(tmp.end(), bcjTail_, bcjTail_ + bcjTailLen_);
        tmp.insert(tmp.end(), p, p + len);
        size_t aligned = tmp.size() & ~static_cast<size_t>(3u);
        if (aligned > 0) {
            ApplyArm64Bcj(tmp.data(), aligned, bcjPos_);
            bcjPos_ += static_cast<uint32_t>(aligned);
            if (!WriteRawAll(tmp.data(), aligned)) return false;
        }
        bcjTailLen_ = tmp.size() - aligned;
        if (bcjTailLen_ > 0) {
            std::memcpy(bcjTail_, tmp.data() + aligned, bcjTailLen_);
        }
        return true;
    }

    int outFd_ = -1;
    uint64_t maxOutBytes_ = 0;
    std::vector<uint8_t> dict_;
    size_t writePos_ = 0;
    size_t flushPos_ = 0;
    size_t validLen_ = 0;
    size_t pendingCount_ = 0;
    uint64_t totalWritten_ = 0;
    bool useBcj_ = false;
    uint32_t bcjPos_ = 0;
    uint8_t bcjTail_[4] = {};
    size_t bcjTailLen_ = 0;
    bool failed_ = false;
    std::string err_;
};

bool DecodeLzmaChunkStreaming(LzmaState& lz,
                              const uint8_t* packed,
                              size_t packedLen,
                              size_t unpackedLen,
                              RingDictSink& sink,
                              std::string& err) {
    if (!lz.hasProps || lz.needResetState) {
        err = "LZMA2 chunk missing properties or state reset";
        return false;
    }
    RangeDec rc;
    if (!rc.Init(packed, packedLen)) {
        err = "Invalid LZMA range coder header";
        return false;
    }

    const uint32_t posMask = (1u << lz.pb) - 1u;
    const uint32_t lpMask = (1u << lz.lp) - 1u;
    const uint64_t targetTotal = sink.TotalWritten() + unpackedLen;

    while (sink.TotalWritten() < targetTotal) {
        if (rc.overflow) {
            err = "LZMA range coder input truncated";
            return false;
        }
        const uint64_t dictPos = sink.TotalWritten();
        const size_t validLen = sink.ValidLen();
        const uint32_t posState = static_cast<uint32_t>(dictPos) & posMask;

        if (rc.DecodeBit(lz.isMatch[lz.state][posState]) == 0) {
            const uint8_t prevByte = validLen > 0 ? sink.PrevByte(0) : 0;
            const uint32_t litIdx =
                ((static_cast<uint32_t>(dictPos) & lpMask) << lz.lc) + (prevByte >> (8u - lz.lc));
            uint16_t* probs = lz.litProbs.data() + static_cast<size_t>(litIdx) * 0x300u;
            uint32_t sym = 1;
            if (lz.state >= 7) {
                if (lz.rep0 + 1u > validLen) {
                    err = "LZMA literal match byte out of dictionary";
                    return false;
                }
                uint32_t matchByte = sink.PrevByte(lz.rep0);
                do {
                    uint32_t matchBit = (matchByte >> 7) & 1u;
                    matchByte <<= 1;
                    uint32_t bit = rc.DecodeBit(probs[((1u + matchBit) << 8) + sym]);
                    sym = (sym << 1) | bit;
                    if (matchBit != bit) break;
                } while (sym < 0x100u);
            }
            while (sym < 0x100u) {
                sym = (sym << 1) | rc.DecodeBit(probs[sym]);
            }
            if (!sink.PutByte(static_cast<uint8_t>(sym - 0x100u))) {
                err = sink.Error();
                return false;
            }
            if (lz.state < 4) lz.state = 0;
            else if (lz.state < 10) lz.state -= 3;
            else lz.state -= 6;
        } else {
            uint32_t len = 0;
            if (rc.DecodeBit(lz.isRep[lz.state]) != 0) {
                if (rc.DecodeBit(lz.isRepG0[lz.state]) == 0) {
                    if (rc.DecodeBit(lz.isRep0Long[lz.state][posState]) == 0) {
                        if (lz.rep0 + 1u > validLen) {
                            err = "LZMA shortrep distance out of range";
                            return false;
                        }
                        if (!sink.PutByte(sink.PrevByte(lz.rep0))) {
                            err = sink.Error();
                            return false;
                        }
                        lz.state = lz.state < 7 ? 9 : 11;
                        continue;
                    }
                } else {
                    uint32_t dist = 0;
                    if (rc.DecodeBit(lz.isRepG1[lz.state]) == 0) {
                        dist = lz.rep1;
                    } else {
                        if (rc.DecodeBit(lz.isRepG2[lz.state]) == 0) {
                            dist = lz.rep2;
                        } else {
                            dist = lz.rep3;
                            lz.rep3 = lz.rep2;
                        }
                        lz.rep2 = lz.rep1;
                    }
                    lz.rep1 = lz.rep0;
                    lz.rep0 = dist;
                }
                len = kMatchMinLen + lz.repLenDec.Decode(rc, posState);
                lz.state = lz.state < 7 ? 8 : 11;
            } else {
                lz.rep3 = lz.rep2;
                lz.rep2 = lz.rep1;
                lz.rep1 = lz.rep0;
                len = kMatchMinLen + lz.lenDec.Decode(rc, posState);
                lz.state = lz.state < 7 ? 7 : 10;

                uint32_t lenToPos = len - kMatchMinLen;
                if (lenToPos >= kNumLenToPosStates) {
                    lenToPos = kNumLenToPosStates - 1u;
                }
                uint32_t slot = rc.DecodeBitTree(lz.posSlot[lenToPos], kNumPosSlotBits);
                if (slot < kStartPosModelIndex) {
                    lz.rep0 = slot;
                } else {
                    int numDirectBits = static_cast<int>((slot >> 1) - 1u);
                    lz.rep0 = (2u | (slot & 1u)) << numDirectBits;
                    if (slot < kEndPosModelIndex) {
                        uint32_t base = lz.rep0 - slot;
                        lz.rep0 += rc.DecodeReverseBitTree(lz.posDecoders + base, numDirectBits);
                    } else {
                        lz.rep0 += rc.DecodeDirectBits(numDirectBits - kNumAlignBits) << kNumAlignBits;
                        lz.rep0 += rc.DecodeReverseBitTree(lz.alignProbs, kNumAlignBits);
                    }
                }
            }

            if (lz.rep0 + 1u > sink.ValidLen()) {
                err = "LZMA match distance out of dictionary";
                return false;
            }
            if (sink.TotalWritten() + len > targetTotal) {
                err = "LZMA match exceeds unpacked chunk length";
                return false;
            }
            for (uint32_t k = 0; k < len; ++k) {
                if (!sink.PutByte(sink.PrevByte(lz.rep0))) {
                    err = sink.Error();
                    return false;
                }
            }
        }
    }

    rc.Normalize();
    if (rc.code != 0 || rc.ptr != rc.end) {
        err = "LZMA chunk range coder trailer mismatch";
        return false;
    }
    return true;
}

size_t DecodeLzma2DictSize(uint8_t prop) {
    uint8_t bits = prop & 0x3Fu;
    if (bits > 40) return 0;
    if (bits == 40) return 128u * 1024u * 1024u;
    uint64_t sz = (2ull | (bits & 1ull)) << (bits / 2u + 11u);
    if (sz > 128ull * 1024ull * 1024ull) sz = 128ull * 1024ull * 1024ull;
    return static_cast<size_t>(sz);
}

} // namespace

bool DecompressXzFile(const std::string& inPath,
                      const std::string& outPath,
                      std::string& err,
                      const std::function<void(uint64_t inDone, uint64_t inTotal)>& onProgress,
                      const std::function<bool()>& shouldCancel,
                      uint64_t maxOutBytes) {
    err.clear();
    int inFd = open(inPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (inFd < 0) {
        err = "Cannot open XZ input file";
        return false;
    }
    struct stat st = {};
    if (fstat(inFd, &st) != 0 || st.st_size < 24) {
        close(inFd);
        err = "Invalid or empty XZ file";
        return false;
    }
    const uint64_t totalIn = static_cast<uint64_t>(st.st_size);

    int outFd = open(outPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (outFd < 0) {
        close(inFd);
        err = "Cannot create XZ output file";
        return false;
    }

    struct FdCloser {
        int a, b;
        ~FdCloser() {
            if (b >= 0) close(b);
            if (a >= 0) close(a);
        }
    } closer{inFd, outFd};

    StreamFdReader rd(inFd, totalIn);
    static constexpr uint8_t kXzMagic[6] = { 0xFD, '7', 'z', 'X', 'Z', 0x00 };
    static constexpr uint8_t kXzFooterMagic[2] = { 'Y', 'Z' };

    std::vector<uint8_t> chunkBuf(65536u);
    uint64_t lastProgressAt = 0;
    bool decodedAnyStream = false;

    while (rd.BytesRead() < totalIn) {
        if (shouldCancel && shouldCancel()) {
            err = "CANCELLED";
            return false;
        }
        uint8_t peek = 0;
        while (rd.PeekByte(peek) && peek == 0) {
            uint8_t pad4[4];
            if (!rd.ReadExact(pad4, 4) || pad4[0] || pad4[1] || pad4[2] || pad4[3]) {
                err = "Invalid XZ stream padding";
                return false;
            }
        }
        if (rd.BytesRead() >= totalIn) break;

        uint8_t hdr[12];
        if (!rd.ReadExact(hdr, 12) || std::memcmp(hdr, kXzMagic, 6) != 0) {
            err = "Invalid XZ stream magic";
            return false;
        }
        if (hdr[6] != 0x00) {
            err = "Unsupported XZ stream flags";
            return false;
        }
        size_t checkSz = CheckTypeSize(hdr[7] & 0x0Fu);
        if (checkSz == static_cast<size_t>(-1)) {
            err = "Unsupported XZ check type";
            return false;
        }

        while (true) {
            if (shouldCancel && shouldCancel()) {
                err = "CANCELLED";
                return false;
            }
            uint8_t hdrSizeByte = 0;
            if (!rd.ReadByte(hdrSizeByte)) {
                err = "Truncated XZ block header";
                return false;
            }
            if (hdrSizeByte == 0x00) {
                uint64_t idxStart = rd.BytesRead() - 1u;
                uint64_t numRecords = 0;
                if (!rd.ReadVarInt(numRecords)) {
                    err = "Truncated XZ index";
                    return false;
                }
                for (uint64_t r = 0; r < numRecords; ++r) {
                    uint64_t u1 = 0, u2 = 0;
                    if (!rd.ReadVarInt(u1) || !rd.ReadVarInt(u2)) {
                        err = "Truncated XZ index record";
                        return false;
                    }
                }
                uint64_t idxLen = rd.BytesRead() - idxStart;
                size_t pad = static_cast<size_t>((4u - (idxLen & 3u)) & 3u);
                if (!rd.SkipExact(pad + 4u)) {
                    err = "Truncated XZ index CRC32";
                    return false;
                }
                uint8_t footer[12];
                if (!rd.ReadExact(footer, 12) || std::memcmp(footer + 10, kXzFooterMagic, 2) != 0) {
                    err = "Invalid XZ stream footer";
                    return false;
                }
                decodedAnyStream = true;
                break;
            }

            size_t blockHdrSize = (static_cast<size_t>(hdrSizeByte) + 1u) * 4u;
            std::vector<uint8_t> bhdr(blockHdrSize);
            bhdr[0] = hdrSizeByte;
            if (!rd.ReadExact(bhdr.data() + 1, blockHdrSize - 1u)) {
                err = "Truncated XZ block header";
                return false;
            }
            size_t hp = 1;
            uint8_t bflags = bhdr[hp++];
            uint32_t numFilters = (bflags & 3u) + 1u;
            if ((bflags & 0x3Cu) != 0) {
                err = "Reserved XZ block flags set";
                return false;
            }
            if ((bflags & 0x40u) != 0) {
                uint64_t compSz = 0;
                if (!ReadVarInt(bhdr.data(), blockHdrSize - 4, hp, compSz)) {
                    err = "Invalid XZ block compressed size";
                    return false;
                }
            }
            if ((bflags & 0x80u) != 0) {
                uint64_t uncompSz = 0;
                if (!ReadVarInt(bhdr.data(), blockHdrSize - 4, hp, uncompSz)) {
                    err = "Invalid XZ block uncompressed size";
                    return false;
                }
            }

            bool hasArm64Bcj = false;
            uint32_t arm64BcjStart = 0;
            bool hasLzma2 = false;
            size_t dictSize = 8u * 1024u * 1024u;
            for (uint32_t fi = 0; fi < numFilters; ++fi) {
                uint64_t fid = 0, propSz = 0;
                if (!ReadVarInt(bhdr.data(), blockHdrSize - 4, hp, fid) ||
                    !ReadVarInt(bhdr.data(), blockHdrSize - 4, hp, propSz) ||
                    hp + propSz > blockHdrSize - 4) {
                    err = "Invalid XZ filter specification";
                    return false;
                }
                if (fid == 0x21u && propSz == 1) {
                    hasLzma2 = true;
                    dictSize = DecodeLzma2DictSize(bhdr[hp]);
                    if (dictSize == 0) {
                        err = "Unsupported LZMA2 dictionary size";
                        return false;
                    }
                } else if (fid == 0x0Au && (propSz == 0 || propSz == 4)) {
                    hasArm64Bcj = true;
                    if (propSz == 4) {
                        arm64BcjStart = static_cast<uint32_t>(bhdr[hp]) |
                                        (static_cast<uint32_t>(bhdr[hp + 1]) << 8) |
                                        (static_cast<uint32_t>(bhdr[hp + 2]) << 16) |
                                        (static_cast<uint32_t>(bhdr[hp + 3]) << 24);
                    }
                } else {
                    err = "Unsupported XZ filter ID";
                    return false;
                }
                hp += static_cast<size_t>(propSz);
            }
            if (!hasLzma2) {
                err = "XZ block missing LZMA2 filter";
                return false;
            }

            RingDictSink sink(outFd, dictSize, maxOutBytes);
            sink.SetArm64Bcj(hasArm64Bcj, arm64BcjStart);
            LzmaState lz;
            bool needDictReset = true;
            uint64_t blockDataStart = rd.BytesRead();

            while (true) {
                if (shouldCancel && shouldCancel()) {
                    err = "CANCELLED";
                    return false;
                }
                uint8_t ctrl = 0;
                if (!rd.ReadByte(ctrl)) {
                    err = "Unexpected EOF inside LZMA2 stream";
                    return false;
                }
                if (ctrl == 0x00) break;

                if (ctrl == 0x01 || ctrl == 0x02) {
                    if (ctrl == 0x01) {
                        sink.ResetDict();
                        needDictReset = false;
                    } else if (needDictReset) {
                        err = "LZMA2 uncompressed chunk before dictionary reset";
                        return false;
                    }
                    uint8_t lenBytes[2];
                    if (!rd.ReadExact(lenBytes, 2)) {
                        err = "LZMA2 uncompressed header truncated";
                        return false;
                    }
                    size_t chunkLen = (static_cast<size_t>(lenBytes[0]) << 8 | lenBytes[1]) + 1u;
                    if (!rd.ReadExact(chunkBuf.data(), chunkLen)) {
                        err = "LZMA2 uncompressed payload truncated";
                        return false;
                    }
                    if (!sink.PutBytes(chunkBuf.data(), chunkLen)) {
                        err = sink.Error();
                        return false;
                    }
                } else {
                    if ((ctrl & 0x80u) == 0) {
                        err = "Invalid LZMA2 control byte";
                        return false;
                    }
                    uint32_t resetMode = (ctrl >> 5) & 3u;
                    uint8_t chdr[4];
                    if (!rd.ReadExact(chdr, 4)) {
                        err = "LZMA2 compressed header truncated";
                        return false;
                    }
                    size_t unpackedLen = ((static_cast<size_t>(ctrl & 0x1Fu) << 16) |
                                          (static_cast<size_t>(chdr[0]) << 8) |
                                          static_cast<size_t>(chdr[1])) + 1u;
                    size_t packedLen = ((static_cast<size_t>(chdr[2]) << 8) |
                                        static_cast<size_t>(chdr[3])) + 1u;
                    if (resetMode >= 2) {
                        uint8_t propByte = 0;
                        if (!rd.ReadByte(propByte) || !lz.SetProps(propByte)) {
                            err = "Invalid LZMA2 properties byte";
                            return false;
                        }
                    }
                    if (resetMode == 3) {
                        sink.ResetDict();
                        needDictReset = false;
                    } else if (needDictReset) {
                        err = "LZMA2 chunk before initial dictionary reset";
                        return false;
                    }
                    if (resetMode >= 1) {
                        lz.ResetState();
                    }
                    if (!rd.ReadExact(chunkBuf.data(), packedLen)) {
                        err = "LZMA2 compressed data truncated";
                        return false;
                    }
                    if (!DecodeLzmaChunkStreaming(lz, chunkBuf.data(), packedLen, unpackedLen, sink, err)) {
                        return false;
                    }
                }

                if (onProgress && rd.BytesRead() - lastProgressAt >= 1024u * 1024u) {
                    lastProgressAt = rd.BytesRead();
                    onProgress(lastProgressAt, totalIn);
                }
            }

            if (!sink.FinishBlock()) {
                err = sink.Error();
                return false;
            }
            uint64_t compUsed = rd.BytesRead() - blockDataStart;
            size_t pad = static_cast<size_t>((4u - (compUsed & 3u)) & 3u);
            if (!rd.SkipExact(pad + checkSz)) {
                err = "Truncated XZ block trailer";
                return false;
            }
        }
    }

    if (!decodedAnyStream) {
        err = "Empty or incomplete XZ stream";
        return false;
    }
    if (onProgress) onProgress(totalIn, totalIn);
    return true;
}

} // namespace svbox
