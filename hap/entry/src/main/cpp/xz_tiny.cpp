#include "xz_tiny.h"

#include <algorithm>
#include <cstring>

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

} // namespace svbox
