/* SPDX-License-Identifier: MIT */
#include "ohos_bridge/camera_bridge.h"
#include "ohos_bridge/camera_proto.h"
#include "ohos_bridge/log.h"
#include "ohos_bridge/sched_qos.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <unordered_map>

#if !defined(OHOS_BRIDGE_HEADLESS)
#include <multimedia/image_framework/image/image_native.h>
#include <multimedia/image_framework/image/image_receiver_native.h>
#include <native_buffer/native_buffer.h>
#include <ohcamera/camera.h>
#include <ohcamera/camera_input.h>
#include <ohcamera/camera_manager.h>
#include <ohcamera/capture_session.h>
#include <ohcamera/preview_output.h>
#endif

namespace {

int64_t NowBoottimeNs() {
    struct timespec ts{};
    if (clock_gettime(CLOCK_BOOTTIME, &ts) != 0) {
        clock_gettime(CLOCK_MONOTONIC, &ts);
    }
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + static_cast<int64_t>(ts.tv_nsec);
}

bool ReadFull(int fd, void* buf, size_t len) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    size_t got = 0;
    while (got < len) {
        ssize_t n = recv(fd, p + got, len - got, 0);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

bool WriteFull(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool SendRespWithFd(int sockFd, const SvboxCamResp& resp, int shmFd) {
    struct iovec iov{};
    iov.iov_base = const_cast<SvboxCamResp*>(&resp);
    iov.iov_len = sizeof(resp);
    alignas(struct cmsghdr) char cbuf[CMSG_SPACE(sizeof(int))] = {};
    struct msghdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    if (shmFd >= 0) {
        msg.msg_control = cbuf;
        msg.msg_controllen = sizeof(cbuf);
        struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
        cm->cmsg_level = SOL_SOCKET;
        cm->cmsg_type = SCM_RIGHTS;
        cm->cmsg_len = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(cm), &shmFd, sizeof(int));
    }
    while (true) {
        ssize_t n = sendmsg(sockFd, &msg, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (static_cast<size_t>(n) < sizeof(resp)) {
            return WriteFull(sockFd, reinterpret_cast<const uint8_t*>(&resp) + n,
                             sizeof(resp) - static_cast<size_t>(n));
        }
        return true;
    }
}

int CreateSharedFrameFile(const std::string& dir, size_t bytes, uint8_t** outMap) {
    *outMap = nullptr;
    static std::atomic<uint64_t> seq{1};
    uint64_t id = seq.fetch_add(1, std::memory_order_relaxed);
    std::string path = dir + "/cam_shm_" + std::to_string(getpid()) + "_" + std::to_string(id);
    int fd = open(path.c_str(), O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) {
        OB_LOG_WARN("SvboxCam", "CreateSharedFrameFile open(%s) failed: errno=%d", path.c_str(), errno);
        return -1;
    }
    unlink(path.c_str());
    if (ftruncate(fd, static_cast<off_t>(bytes)) != 0) {
        close(fd);
        return -1;
    }
    void* p = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (p == MAP_FAILED) {
        close(fd);
        return -1;
    }
    *outMap = static_cast<uint8_t*>(p);
    return fd;
}

/* ============================================================================
 * Compact Self-Contained Baseline JPEG Encoder (NV21 -> JFIF YCbCr 4:2:0)
 * Enables Android still photo capture (HAL_PIXEL_FORMAT_BLOB) directly from
 * live NV21 frames with zero external codec dependencies.
 * ============================================================================ */
namespace tinyjpeg {

static const uint8_t kZigZag[64] = {
     0,  1,  5,  6, 14, 15, 27, 28,
     2,  4,  7, 13, 16, 26, 29, 42,
     3,  8, 12, 17, 25, 30, 41, 43,
     9, 11, 18, 24, 31, 40, 44, 53,
    10, 19, 23, 32, 39, 45, 52, 54,
    20, 22, 33, 38, 46, 51, 55, 60,
    21, 34, 37, 47, 50, 56, 59, 61,
    35, 36, 48, 49, 57, 58, 62, 63
};

static const uint8_t kBaseYQuant[64] = {
    16, 11, 10, 16, 24,  40,  51,  61,
    12, 12, 14, 19, 26,  58,  60,  55,
    14, 13, 16, 24, 40,  57,  69,  56,
    14, 17, 22, 29, 51,  87,  80,  62,
    18, 22, 37, 56, 68, 109, 103,  77,
    24, 35, 55, 64, 81, 104, 113,  92,
    49, 64, 78, 87, 103, 121, 120, 101,
    72, 92, 95, 98, 112, 100, 103,  99
};

static const uint8_t kBaseCQuant[64] = {
    17, 18, 24, 47, 99, 99, 99, 99,
    18, 21, 26, 66, 99, 99, 99, 99,
    24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99
};

static const uint8_t kDcLumBits[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const uint8_t kDcLumVals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t kDcChrBits[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const uint8_t kDcChrVals[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };

static const uint8_t kAcLumBits[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 125 };
static const uint8_t kAcLumVals[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
    0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa
};

static const uint8_t kAcChrBits[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 119 };
static const uint8_t kAcChrVals[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
    0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
    0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa
};

struct HuffEntry { uint16_t code; uint8_t len; };

void BuildHuffTable(const uint8_t bits[16], const uint8_t* vals, HuffEntry out[256]) {
    std::memset(out, 0, 256 * sizeof(HuffEntry));
    uint16_t code = 0;
    int idx = 0;
    for (int len = 1; len <= 16; ++len) {
        for (int i = 0; i < bits[len - 1]; ++i) {
            out[vals[idx++]] = { code++, static_cast<uint8_t>(len) };
        }
        code <<= 1;
    }
}

struct BitWriter {
    uint8_t* dst = nullptr;
    size_t cap = 0;
    size_t pos = 0;
    uint32_t bitBuf = 0;
    int bitCnt = 0;

    void PutByte(uint8_t b) {
        if (pos < cap) dst[pos] = b;
        pos++;
    }
    void PutWord(uint16_t w) {
        PutByte(static_cast<uint8_t>(w >> 8));
        PutByte(static_cast<uint8_t>(w & 0xFF));
    }
    void PutBytes(const uint8_t* p, size_t n) {
        for (size_t i = 0; i < n; ++i) PutByte(p[i]);
    }
    void PutBits(uint32_t val, int len) {
        bitBuf = (bitBuf << len) | (val & ((1u << len) - 1u));
        bitCnt += len;
        while (bitCnt >= 8) {
            bitCnt -= 8;
            uint8_t b = static_cast<uint8_t>((bitBuf >> bitCnt) & 0xFFu);
            PutByte(b);
            if (b == 0xFF) PutByte(0x00);
        }
    }
    void FlushBits() {
        if (bitCnt > 0) PutBits((1u << (8 - bitCnt)) - 1u, 8 - bitCnt);
    }
};

/* Separable 8x8 AAN/float FDCT */
void Fdct8x8(float data[64]) {
    static const float c1 = 0.98078528f, c2 = 0.92387953f, c3 = 0.83146961f;
    static const float c4 = 0.70710678f, c5 = 0.55557023f, c6 = 0.38268343f, c7 = 0.19509032f;
    float tmp[64];
    for (int i = 0; i < 8; ++i) {
        const float* r = data + i * 8;
        float s07 = r[0] + r[7], d07 = r[0] - r[7];
        float s16 = r[1] + r[6], d16 = r[1] - r[6];
        float s25 = r[2] + r[5], d25 = r[2] - r[5];
        float s34 = r[3] + r[4], d34 = r[3] - r[4];
        float* o = tmp + i * 8;
        o[0] = 0.5f * ((s07 + s34) + (s16 + s25)) * c4;
        o[4] = 0.5f * ((s07 + s34) - (s16 + s25)) * c4;
        o[2] = 0.5f * ((s07 - s34) * c2 + (s16 - s25) * c6);
        o[6] = 0.5f * ((s07 - s34) * c6 - (s16 - s25) * c2);
        o[1] = 0.5f * (d07 * c1 + d16 * c3 + d25 * c5 + d34 * c7);
        o[3] = 0.5f * (d07 * c3 - d16 * c7 - d25 * c1 - d34 * c5);
        o[5] = 0.5f * (d07 * c5 - d16 * c1 + d25 * c7 + d34 * c3);
        o[7] = 0.5f * (d07 * c7 - d16 * c5 + d25 * c3 - d34 * c1);
    }
    for (int j = 0; j < 8; ++j) {
        float s07 = tmp[0 * 8 + j] + tmp[7 * 8 + j], d07 = tmp[0 * 8 + j] - tmp[7 * 8 + j];
        float s16 = tmp[1 * 8 + j] + tmp[6 * 8 + j], d16 = tmp[1 * 8 + j] - tmp[6 * 8 + j];
        float s25 = tmp[2 * 8 + j] + tmp[5 * 8 + j], d25 = tmp[2 * 8 + j] - tmp[5 * 8 + j];
        float s34 = tmp[3 * 8 + j] + tmp[4 * 8 + j], d34 = tmp[3 * 8 + j] - tmp[4 * 8 + j];
        data[0 * 8 + j] = 0.5f * ((s07 + s34) + (s16 + s25)) * c4;
        data[4 * 8 + j] = 0.5f * ((s07 + s34) - (s16 + s25)) * c4;
        data[2 * 8 + j] = 0.5f * ((s07 - s34) * c2 + (s16 - s25) * c6);
        data[6 * 8 + j] = 0.5f * ((s07 - s34) * c6 - (s16 - s25) * c2);
        data[1 * 8 + j] = 0.5f * (d07 * c1 + d16 * c3 + d25 * c5 + d34 * c7);
        data[3 * 8 + j] = 0.5f * (d07 * c3 - d16 * c7 - d25 * c1 - d34 * c5);
        data[5 * 8 + j] = 0.5f * (d07 * c5 - d16 * c1 + d25 * c7 + d34 * c3);
        data[7 * 8 + j] = 0.5f * (d07 * c7 - d16 * c5 + d25 * c3 - d34 * c1);
    }
}

int EncodeBlock(BitWriter& bw, float block[64], const float invQ[64],
                int prevDc, const HuffEntry dcTab[256], const HuffEntry acTab[256]) {
    Fdct8x8(block);
    int zz[64];
    for (int i = 0; i < 64; ++i) {
        float v = block[i] * invQ[i];
        zz[kZigZag[i]] = static_cast<int>(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
    }
    auto emitVal = [&](int v, int run, const HuffEntry tab[256], bool isDc) {
        int absV = v < 0 ? -v : v;
        int nbits = 0;
        for (int t = absV; t > 0; t >>= 1) nbits++;
        if (nbits > 11) nbits = 11;
        uint8_t sym = isDc ? static_cast<uint8_t>(nbits) : static_cast<uint8_t>((run << 4) | nbits);
        bw.PutBits(tab[sym].code, tab[sym].len);
        if (nbits > 0) {
            uint32_t bits = (v < 0) ? static_cast<uint32_t>(v + ((1 << nbits) - 1)) : static_cast<uint32_t>(v);
            bw.PutBits(bits, nbits);
        }
    };
    int diff = zz[0] - prevDc;
    emitVal(diff, 0, dcTab, true);

    int lastNz = 63;
    while (lastNz > 0 && zz[lastNz] == 0) lastNz--;
    int zeroRun = 0;
    for (int i = 1; i <= lastNz; ++i) {
        if (zz[i] == 0) {
            zeroRun++;
            if (zeroRun == 16) {
                bw.PutBits(acTab[0xF0].code, acTab[0xF0].len);
                zeroRun = 0;
            }
        } else {
            emitVal(zz[i], zeroRun, acTab, false);
            zeroRun = 0;
        }
    }
    if (lastNz < 63) {
        bw.PutBits(acTab[0x00].code, acTab[0x00].len);
    }
    return zz[0];
}

size_t EncodeNv21(const uint8_t* nv21, uint32_t srcW, uint32_t srcH,
                  uint32_t dstW, uint32_t dstH, int quality,
                  uint8_t* outBuf, size_t outCap) {
    if (!nv21 || srcW < 2 || srcH < 2 || dstW < 2 || dstH < 2 || !outBuf || outCap < 1024) return 0;
    if (quality < 10) quality = 10;
    if (quality > 95) quality = 95;
    int scale = (quality < 50) ? (5000 / quality) : (200 - quality * 2);

    uint8_t qY[64], qC[64];
    float invQY[64], invQC[64];
    for (int i = 0; i < 64; ++i) {
        int yv = (kBaseYQuant[i] * scale + 50) / 100;
        int cv = (kBaseCQuant[i] * scale + 50) / 100;
        yv = std::max(1, std::min(255, yv));
        cv = std::max(1, std::min(255, cv));
        qY[kZigZag[i]] = static_cast<uint8_t>(yv);
        qC[kZigZag[i]] = static_cast<uint8_t>(cv);
        invQY[i] = 1.0f / static_cast<float>(yv);
        invQC[i] = 1.0f / static_cast<float>(cv);
    }

    HuffEntry dcY[256], dcC[256], acY[256], acC[256];
    BuildHuffTable(kDcLumBits, kDcLumVals, dcY);
    BuildHuffTable(kDcChrBits, kDcChrVals, dcC);
    BuildHuffTable(kAcLumBits, kAcLumVals, acY);
    BuildHuffTable(kAcChrBits, kAcChrVals, acC);

    BitWriter bw{outBuf, outCap, 0, 0, 0};
    /* SOI + APP0 (JFIF) */
    bw.PutWord(0xFFD8);
    static const uint8_t kJfif[] = {
        0xFF, 0xE0, 0x00, 0x10, 'J', 'F', 'I', 'F', 0x00, 0x01, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00
    };
    bw.PutBytes(kJfif, sizeof(kJfif));
    /* DQT Y & C */
    bw.PutWord(0xFFDB); bw.PutWord(67); bw.PutByte(0); bw.PutBytes(qY, 64);
    bw.PutWord(0xFFDB); bw.PutWord(67); bw.PutByte(1); bw.PutBytes(qC, 64);
    /* SOF0 (Baseline DCT, 4:2:0) */
    bw.PutWord(0xFFC0); bw.PutWord(17); bw.PutByte(8);
    bw.PutWord(static_cast<uint16_t>(dstH)); bw.PutWord(static_cast<uint16_t>(dstW));
    bw.PutByte(3);
    bw.PutByte(1); bw.PutByte(0x22); bw.PutByte(0); /* Y: 2x2 */
    bw.PutByte(2); bw.PutByte(0x11); bw.PutByte(1); /* Cb: 1x1 */
    bw.PutByte(3); bw.PutByte(0x11); bw.PutByte(1); /* Cr: 1x1 */
    /* DHT */
    auto putDht = [&](uint8_t tcTh, const uint8_t bits[16], const uint8_t* vals, size_t nvals) {
        bw.PutWord(0xFFC4);
        bw.PutWord(static_cast<uint16_t>(3 + 16 + nvals));
        bw.PutByte(tcTh);
        bw.PutBytes(bits, 16);
        bw.PutBytes(vals, nvals);
    };
    putDht(0x00, kDcLumBits, kDcLumVals, sizeof(kDcLumVals));
    putDht(0x10, kAcLumBits, kAcLumVals, sizeof(kAcLumVals));
    putDht(0x01, kDcChrBits, kDcChrVals, sizeof(kDcChrVals));
    putDht(0x11, kAcChrBits, kAcChrVals, sizeof(kAcChrVals));
    /* SOS */
    bw.PutWord(0xFFDA); bw.PutWord(12); bw.PutByte(3);
    bw.PutByte(1); bw.PutByte(0x00);
    bw.PutByte(2); bw.PutByte(0x11);
    bw.PutByte(3); bw.PutByte(0x11);
    bw.PutByte(0); bw.PutByte(63); bw.PutByte(0);

    const uint8_t* srcY = nv21;
    const uint8_t* srcVU = nv21 + static_cast<size_t>(srcW) * srcH;
    int dcYPrev = 0, dcCbPrev = 0, dcCrPrev = 0;
    float blk[64], blkCb[64], blkCr[64];

    for (uint32_t my = 0; my < dstH; my += 16) {
        for (uint32_t mx = 0; mx < dstW; mx += 16) {
            /* 4 Y blocks (TL, TR, BL, BR) */
            for (int by = 0; by < 2; ++by) {
                for (int bx = 0; bx < 2; ++bx) {
                    for (int y = 0; y < 8; ++y) {
                        uint32_t dy = std::min(my + by * 8u + static_cast<uint32_t>(y), dstH - 1u);
                        uint32_t sy = (dy * srcH) / dstH;
                        const uint8_t* row = srcY + static_cast<size_t>(sy) * srcW;
                        for (int x = 0; x < 8; ++x) {
                            uint32_t dx = std::min(mx + bx * 8u + static_cast<uint32_t>(x), dstW - 1u);
                            uint32_t sx = (dx * srcW) / dstW;
                            blk[y * 8 + x] = static_cast<float>(row[sx]) - 128.0f;
                        }
                    }
                    dcYPrev = EncodeBlock(bw, blk, invQY, dcYPrev, dcY, acY);
                }
            }
            /* 1 Cb + 1 Cr block (NV21: V at even, U at odd) */
            for (int y = 0; y < 8; ++y) {
                uint32_t dy = std::min(my + static_cast<uint32_t>(y) * 2u, dstH - 1u);
                uint32_t sy = ((dy * srcH) / dstH) >> 1;
                const uint8_t* crow = srcVU + static_cast<size_t>(sy) * srcW;
                for (int x = 0; x < 8; ++x) {
                    uint32_t dx = std::min(mx + static_cast<uint32_t>(x) * 2u, dstW - 1u);
                    uint32_t sx = (((dx * srcW) / dstW) & ~1u);
                    blkCr[y * 8 + x] = static_cast<float>(crow[sx]) - 128.0f;
                    blkCb[y * 8 + x] = static_cast<float>(crow[sx + 1u]) - 128.0f;
                }
            }
            dcCbPrev = EncodeBlock(bw, blkCb, invQC, dcCbPrev, dcC, acC);
            dcCrPrev = EncodeBlock(bw, blkCr, invQC, dcCrPrev, dcC, acC);
        }
    }

    bw.FlushBits();
    bw.PutWord(0xFFD9); /* EOI */
    return (bw.pos <= bw.cap) ? bw.pos : 0;
}

} // namespace tinyjpeg

/* Synthetic animated SMPTE color-bar NV21 generator (fallback when camera permission is denied
 * or no physical camera exists, keeping Android Camera2 functional instead of crashing). */
void FillSyntheticNv21(uint8_t* dst, uint32_t w, uint32_t h, uint32_t frameSeq, bool permDenied) {
    if (!dst || w < 2 || h < 2) return;
    /* 8 color bars (Y, V, U) */
    static const uint8_t kBarY[8] = { 235, 210, 170, 145, 106,  81,  41,  16 };
    static const uint8_t kBarV[8] = { 128, 146,  16,  34, 222, 240, 110, 128 };
    static const uint8_t kBarU[8] = { 128,  16, 166,  54, 202,  90, 240, 128 };

    uint32_t shift = (frameSeq * 4u) % w;
    uint8_t* yPlane = dst;
    uint8_t* vuPlane = dst + static_cast<size_t>(w) * h;

    for (uint32_t y = 0; y < h; ++y) {
        uint8_t* row = yPlane + static_cast<size_t>(y) * w;
        bool inStripe = (y >= (h * 3u) / 4u && y < (h * 7u) / 8u);
        for (uint32_t x = 0; x < w; ++x) {
            if (inStripe) {
                uint32_t sx = (x + shift) % w;
                row[x] = static_cast<uint8_t>(40 + ((sx * 180u) / w));
            } else if (permDenied && y > h / 3u && y < (h * 2u) / 3u &&
                       x > w / 6u && x < (w * 5u) / 6u) {
                /* Subtle dark amber banner area indicating permission needed */
                row[x] = 64;
            } else {
                uint32_t bar = (x * 8u) / w;
                row[x] = kBarY[bar & 7u];
            }
        }
    }
    uint32_t uvH = h / 2u;
    for (uint32_t y = 0; y < uvH; ++y) {
        uint8_t* row = vuPlane + static_cast<size_t>(y) * w;
        bool inBanner = permDenied && (y * 2u > h / 3u && y * 2u < (h * 2u) / 3u);
        for (uint32_t x = 0; x < w; x += 2) {
            if (inBanner && x > w / 6u && x < (w * 5u) / 6u) {
                row[x] = 170;     /* V: warm amber */
                row[x + 1] = 88;  /* U */
            } else {
                uint32_t bar = (x * 8u) / w;
                row[x] = kBarV[bar & 7u];
                row[x + 1] = kBarU[bar & 7u];
            }
        }
    }
}

#if !defined(OHOS_BRIDGE_HEADLESS)

struct OhCamApi {
    /* libohcamera.so */
    Camera_ErrorCode (*getCameraManager)(Camera_Manager**) = nullptr;
    Camera_ErrorCode (*deleteCameraManager)(Camera_Manager*) = nullptr;
    Camera_ErrorCode (*getSupportedCameras)(Camera_Manager*, Camera_Device**, uint32_t*) = nullptr;
    Camera_ErrorCode (*deleteSupportedCameras)(Camera_Manager*, Camera_Device*, uint32_t) = nullptr;
    Camera_ErrorCode (*getOutputCap)(Camera_Manager*, const Camera_Device*, Camera_OutputCapability**) = nullptr;
    Camera_ErrorCode (*deleteOutputCap)(Camera_Manager*, Camera_OutputCapability*) = nullptr;
    Camera_ErrorCode (*createCameraInput)(Camera_Manager*, const Camera_Device*, Camera_Input**) = nullptr;
    Camera_ErrorCode (*cameraInputOpen)(Camera_Input*) = nullptr;
    Camera_ErrorCode (*cameraInputClose)(Camera_Input*) = nullptr;
    Camera_ErrorCode (*cameraInputRelease)(Camera_Input*) = nullptr;
    Camera_ErrorCode (*createPreviewOutput)(Camera_Manager*, const Camera_Profile*, const char*, Camera_PreviewOutput**) = nullptr;
    Camera_ErrorCode (*previewOutputRelease)(Camera_PreviewOutput*) = nullptr;
    Camera_ErrorCode (*createCaptureSession)(Camera_Manager*, Camera_CaptureSession**) = nullptr;
    Camera_ErrorCode (*sessionBeginConfig)(Camera_CaptureSession*) = nullptr;
    Camera_ErrorCode (*sessionAddInput)(Camera_CaptureSession*, Camera_Input*) = nullptr;
    Camera_ErrorCode (*sessionAddPreviewOutput)(Camera_CaptureSession*, Camera_PreviewOutput*) = nullptr;
    Camera_ErrorCode (*sessionCommitConfig)(Camera_CaptureSession*) = nullptr;
    Camera_ErrorCode (*sessionStart)(Camera_CaptureSession*) = nullptr;
    Camera_ErrorCode (*sessionStop)(Camera_CaptureSession*) = nullptr;
    Camera_ErrorCode (*sessionRemovePreviewOutput)(Camera_CaptureSession*, Camera_PreviewOutput*) = nullptr;
    Camera_ErrorCode (*sessionRemoveInput)(Camera_CaptureSession*, Camera_Input*) = nullptr;
    Camera_ErrorCode (*sessionRelease)(Camera_CaptureSession*) = nullptr;

    /* libimage_receiver.so */
    Image_ErrorCode (*imgOptsCreate)(OH_ImageReceiverOptions**) = nullptr;
    Image_ErrorCode (*imgOptsSetSize)(OH_ImageReceiverOptions*, Image_Size) = nullptr;
    Image_ErrorCode (*imgOptsSetCapacity)(OH_ImageReceiverOptions*, int32_t) = nullptr;
    Image_ErrorCode (*imgOptsRelease)(OH_ImageReceiverOptions*) = nullptr;
    Image_ErrorCode (*imgRecvCreate)(OH_ImageReceiverOptions*, OH_ImageReceiverNative**) = nullptr;
    Image_ErrorCode (*imgRecvGetSurfaceId)(OH_ImageReceiverNative*, uint64_t*) = nullptr;
    Image_ErrorCode (*imgRecvOn)(OH_ImageReceiverNative*, OH_ImageReceiver_OnCallback) = nullptr;
    Image_ErrorCode (*imgRecvOff)(OH_ImageReceiverNative*) = nullptr;
    Image_ErrorCode (*imgRecvReadLatest)(OH_ImageReceiverNative*, OH_ImageNative**) = nullptr;
    Image_ErrorCode (*imgRecvReadNext)(OH_ImageReceiverNative*, OH_ImageNative**) = nullptr;
    Image_ErrorCode (*imgRecvRelease)(OH_ImageReceiverNative*) = nullptr;

    /* libohimage.so */
    Image_ErrorCode (*imgGetSize)(OH_ImageNative*, Image_Size*) = nullptr;
    Image_ErrorCode (*imgGetCompTypes)(OH_ImageNative*, uint32_t**, size_t*) = nullptr;
    Image_ErrorCode (*imgGetByteBuf)(OH_ImageNative*, uint32_t, OH_NativeBuffer**) = nullptr;
    Image_ErrorCode (*imgGetBufSize)(OH_ImageNative*, uint32_t, size_t*) = nullptr;
    Image_ErrorCode (*imgGetRowStride)(OH_ImageNative*, uint32_t, int32_t*) = nullptr;
    Image_ErrorCode (*imgGetPixelStride)(OH_ImageNative*, uint32_t, int32_t*) = nullptr;
    Image_ErrorCode (*imgRelease)(OH_ImageNative*) = nullptr;

    /* libnative_buffer.so */
    void    (*nbGetConfig)(OH_NativeBuffer*, OH_NativeBuffer_Config*) = nullptr;
    int32_t (*nbMap)(OH_NativeBuffer*, void**) = nullptr;
    int32_t (*nbMapPlanes)(OH_NativeBuffer*, void**, OH_NativeBuffer_Planes*) = nullptr;
    int32_t (*nbUnmap)(OH_NativeBuffer*) = nullptr;
};

OhCamApi g_camApi;

struct DiscoveredCamera {
    SvboxCamInfo info{};
    uint32_t ohosIndex = 0; /* Index in OH_CameraManager_GetSupportedCameras */
};

struct ActiveCamStream {
    std::mutex mu;
    std::condition_variable cv;
    bool closed = false;
    bool isReal = false;
    bool permDenied = false;

    int shmFd = -1;
    uint8_t* shmMap = nullptr;
    size_t shmBytes = 0;

    uint32_t width = 640;
    uint32_t height = 480;
    uint32_t latestSlot = 0;
    uint32_t seq = 0;
    int64_t  latestTsNs = 0;
    uint32_t nextWriteSlot = 0;
    std::atomic<uint64_t>* globalFrames = nullptr;

    Camera_Manager* mgr = nullptr;
    Camera_Device* devList = nullptr;
    uint32_t devCount = 0;
    Camera_Input* camIn = nullptr;
    Camera_PreviewOutput* prevOut = nullptr;
    Camera_CaptureSession* session = nullptr;
    OH_ImageReceiverOptions* imgOpts = nullptr;
    OH_ImageReceiverNative* imgRecv = nullptr;
};

std::mutex g_recvMapMu;
std::unordered_map<OH_ImageReceiverNative*, ActiveCamStream*> g_recvMap;

void RegisterReceiver(OH_ImageReceiverNative* r, ActiveCamStream* s) {
    std::lock_guard<std::mutex> lk(g_recvMapMu);
    g_recvMap[r] = s;
}

void UnregisterReceiver(OH_ImageReceiverNative* r) {
    std::lock_guard<std::mutex> lk(g_recvMapMu);
    g_recvMap.erase(r);
}

/* Pack OH_ImageNative into tight stride-free NV21 inside shared memfd slot */
bool CopyOhImageToNv21(OH_ImageNative* img, uint8_t* dst, size_t dstCap,
                       uint32_t& outW, uint32_t& outH) {
    Image_Size sz{};
    if (g_camApi.imgGetSize(img, &sz) != IMAGE_SUCCESS || sz.width < 2 || sz.height < 2) {
        return false;
    }
    const uint32_t w = sz.width & ~1u;
    const uint32_t h = sz.height & ~1u;
    const size_t yBytes = static_cast<size_t>(w) * h;
    const size_t uvBytes = yBytes / 2u;
    if (yBytes + uvBytes > dstCap) return false;

    size_t typeCnt = 0;
    if (g_camApi.imgGetCompTypes(img, nullptr, &typeCnt) != IMAGE_SUCCESS || typeCnt == 0) {
        return false;
    }
    std::vector<uint32_t> types(typeCnt, 0);
    uint32_t* typesPtr = types.data();
    if (g_camApi.imgGetCompTypes(img, &typesPtr, &typeCnt) != IMAGE_SUCCESS || typeCnt == 0) {
        return false;
    }

    if (typeCnt == 1) {
        OH_NativeBuffer* nb = nullptr;
        if (g_camApi.imgGetByteBuf(img, types[0], &nb) != IMAGE_SUCCESS || !nb) return false;

        int32_t rowStride = static_cast<int32_t>(w);
        if (g_camApi.imgGetRowStride) {
            g_camApi.imgGetRowStride(img, types[0], &rowStride);
        }
        size_t bufSize = 0;
        if (g_camApi.imgGetBufSize) {
            g_camApi.imgGetBufSize(img, types[0], &bufSize);
        }
        OH_NativeBuffer_Config cfg{};
        if (g_camApi.nbGetConfig) {
            g_camApi.nbGetConfig(nb, &cfg);
        }
        const bool isNv12 = (cfg.format == 23 /* NATIVEBUFFER_PIXEL_FMT_YCBCR_420_SP */);

        /* Try OH_NativeBuffer_MapPlanes first (API 12+) for exact Y & UV plane offsets */
        void* vir = nullptr;
        OH_NativeBuffer_Planes planes{};
        if (g_camApi.nbMapPlanes && g_camApi.nbMapPlanes(nb, &vir, &planes) == 0 && vir && planes.planeCount >= 2) {
            const uint8_t* base = static_cast<const uint8_t*>(vir);
            const uint8_t* srcY = base + planes.planes[0].offset;
            const uint32_t yStr = planes.planes[0].rowStride >= w ? planes.planes[0].rowStride : w;
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * w, srcY + static_cast<size_t>(y) * yStr, w);
            }
            const uint8_t* srcUV = base + planes.planes[1].offset;
            const uint32_t uvStr = planes.planes[1].rowStride >= w ? planes.planes[1].rowStride : w;
            uint8_t* dstVU = dst + yBytes;
            const uint32_t uvH = h / 2u;
            if (!isNv12) {
                for (uint32_t y = 0; y < uvH; ++y) {
                    std::memcpy(dstVU + static_cast<size_t>(y) * w, srcUV + static_cast<size_t>(y) * uvStr, w);
                }
            } else {
                for (uint32_t y = 0; y < uvH; ++y) {
                    const uint8_t* sRow = srcUV + static_cast<size_t>(y) * uvStr;
                    uint8_t* dRow = dstVU + static_cast<size_t>(y) * w;
                    for (uint32_t x = 0; x < w; x += 2) {
                        dRow[x] = sRow[x + 1];
                        dRow[x + 1] = sRow[x];
                    }
                }
            }
            g_camApi.nbUnmap(nb);
            outW = w;
            outH = h;
            return true;
        }

        /* Fallback: OH_NativeBuffer_Map + rowStride removal (official HarmonyOS pattern) */
        vir = nullptr;
        if (!g_camApi.nbMap || g_camApi.nbMap(nb, &vir) != 0 || !vir) return false;
        const uint8_t* src = static_cast<const uint8_t*>(vir);
        const size_t stride = (rowStride >= static_cast<int32_t>(w))
            ? static_cast<size_t>(rowStride)
            : (cfg.stride >= static_cast<int32_t>(w) ? static_cast<size_t>(cfg.stride) : static_cast<size_t>(w));
        const size_t sliceH = (cfg.height >= static_cast<int32_t>(h) &&
                               bufSize >= stride * static_cast<size_t>(cfg.height) + stride * (h / 2u))
            ? static_cast<size_t>(cfg.height)
            : static_cast<size_t>(h);
        const size_t needTotal = stride * sliceH + stride * (h / 2u);
        bool ok = (bufSize == 0 || bufSize >= needTotal);
        if (ok) {
            for (uint32_t y = 0; y < h; ++y) {
                std::memcpy(dst + static_cast<size_t>(y) * w, src + static_cast<size_t>(y) * stride, w);
            }
            const uint8_t* srcUV = src + stride * sliceH;
            uint8_t* dstVU = dst + yBytes;
            const uint32_t uvH = h / 2u;
            if (!isNv12) {
                for (uint32_t y = 0; y < uvH; ++y) {
                    std::memcpy(dstVU + static_cast<size_t>(y) * w, srcUV + static_cast<size_t>(y) * stride, w);
                }
            } else {
                for (uint32_t y = 0; y < uvH; ++y) {
                    const uint8_t* sRow = srcUV + static_cast<size_t>(y) * stride;
                    uint8_t* dRow = dstVU + static_cast<size_t>(y) * w;
                    for (uint32_t x = 0; x < w; x += 2) {
                        dRow[x] = sRow[x + 1];
                        dRow[x + 1] = sRow[x];
                    }
                }
            }
        }
        g_camApi.nbUnmap(nb);
        if (!ok) return false;
        outW = w;
        outH = h;
        return true;
    }

    /* 3-plane YUV420 fallback (Y, U, V) */
    OH_NativeBuffer* nbY = nullptr;
    OH_NativeBuffer* nbU = nullptr;
    OH_NativeBuffer* nbV = nullptr;
    if (g_camApi.imgGetByteBuf(img, types[0], &nbY) != IMAGE_SUCCESS || !nbY ||
        g_camApi.imgGetByteBuf(img, types[1], &nbU) != IMAGE_SUCCESS || !nbU ||
        g_camApi.imgGetByteBuf(img, types[2], &nbV) != IMAGE_SUCCESS || !nbV) {
        return false;
    }
    int32_t strY = static_cast<int32_t>(w), strU = static_cast<int32_t>(w / 2u), strV = static_cast<int32_t>(w / 2u);
    int32_t pixU = 1, pixV = 1;
    if (g_camApi.imgGetRowStride) {
        g_camApi.imgGetRowStride(img, types[0], &strY);
        g_camApi.imgGetRowStride(img, types[1], &strU);
        g_camApi.imgGetRowStride(img, types[2], &strV);
    }
    if (g_camApi.imgGetPixelStride) {
        g_camApi.imgGetPixelStride(img, types[1], &pixU);
        g_camApi.imgGetPixelStride(img, types[2], &pixV);
    }
    if (pixU < 1) pixU = 1;
    if (pixV < 1) pixV = 1;

    void *vY = nullptr, *vU = nullptr, *vV = nullptr;
    if (g_camApi.nbMap(nbY, &vY) != 0 || !vY) return false;
    bool sameUV = (nbU == nbY);
    if (!sameUV && (g_camApi.nbMap(nbU, &vU) != 0 || !vU)) { g_camApi.nbUnmap(nbY); return false; }
    bool sameV = (nbV == nbY || nbV == nbU);
    if (!sameV && (g_camApi.nbMap(nbV, &vV) != 0 || !vV)) {
        if (!sameUV) g_camApi.nbUnmap(nbU);
        g_camApi.nbUnmap(nbY);
        return false;
    }
    if (sameUV) vU = vY;
    if (nbV == nbY) vV = vY; else if (nbV == nbU) vV = vU;

    const uint8_t* pY = static_cast<const uint8_t*>(vY);
    const uint8_t* pU = static_cast<const uint8_t*>(vU);
    const uint8_t* pV = static_cast<const uint8_t*>(vV);
    for (uint32_t y = 0; y < h; ++y) {
        std::memcpy(dst + static_cast<size_t>(y) * w, pY + static_cast<size_t>(y) * strY, w);
    }
    uint8_t* dstVU = dst + yBytes;
    const uint32_t cw = w / 2u, ch = h / 2u;
    for (uint32_t y = 0; y < ch; ++y) {
        const uint8_t* rU = pU + static_cast<size_t>(y) * strU;
        const uint8_t* rV = pV + static_cast<size_t>(y) * strV;
        uint8_t* dRow = dstVU + static_cast<size_t>(y) * w;
        for (uint32_t x = 0; x < cw; ++x) {
            dRow[x * 2u] = rV[x * static_cast<uint32_t>(pixV)];
            dRow[x * 2u + 1u] = rU[x * static_cast<uint32_t>(pixU)];
        }
    }
    if (!sameV) g_camApi.nbUnmap(nbV);
    if (!sameUV) g_camApi.nbUnmap(nbU);
    g_camApi.nbUnmap(nbY);
    outW = w;
    outH = h;
    return true;
}

void OnImageReceiverCallback(OH_ImageReceiverNative* receiver) {
    ActiveCamStream* s = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_recvMapMu);
        auto it = g_recvMap.find(receiver);
        if (it == g_recvMap.end()) return;
        s = it->second;
    }
    OH_ImageNative* img = nullptr;
    Image_ErrorCode rc = g_camApi.imgRecvReadLatest
        ? g_camApi.imgRecvReadLatest(receiver, &img)
        : g_camApi.imgRecvReadNext(receiver, &img);
    if (rc != IMAGE_SUCCESS || !img) return;

    {
        std::lock_guard<std::mutex> lk(s->mu);
        if (!s->closed && s->shmMap) {
            uint32_t slot = s->nextWriteSlot % SVBOX_CAM_LIVE_SLOTS;
            uint8_t* dst = s->shmMap + static_cast<size_t>(slot) * SVBOX_CAM_SLOT_BYTES;
            uint32_t fw = 0, fh = 0;
            if (CopyOhImageToNv21(img, dst, SVBOX_CAM_SLOT_BYTES, fw, fh)) {
                s->width = fw;
                s->height = fh;
                s->latestSlot = slot;
                s->nextWriteSlot++;
                s->seq++;
                s->latestTsNs = NowBoottimeNs();
                if (s->seq == 1) {
                    OB_LOG_WARN("SvboxCam", "OH_Camera first hardware frame received: %{public}ux%{public}u", fw, fh);
                }
                if (s->globalFrames) {
                    s->globalFrames->fetch_add(1, std::memory_order_relaxed);
                }
            }
        }
    }
    g_camApi.imgRelease(img);
    s->cv.notify_all();
}

void CloseActiveStream(ActiveCamStream& s) {
    {
        std::lock_guard<std::mutex> lk(s.mu);
        s.closed = true;
    }
    s.cv.notify_all();

    if (s.imgRecv) {
        UnregisterReceiver(s.imgRecv);
        if (g_camApi.imgRecvOff) g_camApi.imgRecvOff(s.imgRecv);
    }
    if (s.session) {
        if (g_camApi.sessionStop) g_camApi.sessionStop(s.session);
        if (g_camApi.sessionBeginConfig) g_camApi.sessionBeginConfig(s.session);
        if (s.prevOut && g_camApi.sessionRemovePreviewOutput) {
            g_camApi.sessionRemovePreviewOutput(s.session, s.prevOut);
        }
        if (s.camIn && g_camApi.sessionRemoveInput) {
            g_camApi.sessionRemoveInput(s.session, s.camIn);
        }
        if (g_camApi.sessionRelease) g_camApi.sessionRelease(s.session);
        s.session = nullptr;
    }
    if (s.prevOut) {
        if (g_camApi.previewOutputRelease) g_camApi.previewOutputRelease(s.prevOut);
        s.prevOut = nullptr;
    }
    if (s.camIn) {
        if (g_camApi.cameraInputClose) g_camApi.cameraInputClose(s.camIn);
        if (g_camApi.cameraInputRelease) g_camApi.cameraInputRelease(s.camIn);
        s.camIn = nullptr;
    }
    if (s.imgRecv) {
        if (g_camApi.imgRecvRelease) g_camApi.imgRecvRelease(s.imgRecv);
        s.imgRecv = nullptr;
    }
    if (s.imgOpts) {
        if (g_camApi.imgOptsRelease) g_camApi.imgOptsRelease(s.imgOpts);
        s.imgOpts = nullptr;
    }
    if (s.devList && s.mgr) {
        if (g_camApi.deleteSupportedCameras) g_camApi.deleteSupportedCameras(s.mgr, s.devList, s.devCount);
        s.devList = nullptr;
        s.devCount = 0;
    }
    if (s.mgr) {
        if (g_camApi.deleteCameraManager) g_camApi.deleteCameraManager(s.mgr);
        s.mgr = nullptr;
    }
    if (s.shmMap) {
        munmap(s.shmMap, s.shmBytes);
        s.shmMap = nullptr;
    }
    if (s.shmFd >= 0) {
        close(s.shmFd);
        s.shmFd = -1;
    }
}

void AddUniqueSize(SvboxCamInfo& info, uint32_t w, uint32_t h) {
    if (w < 160 || h < 120 || w > 1920 || h > 1440) return;
    if ((w & 1u) || (h & 1u)) return;
    for (uint32_t i = 0; i < info.num_sizes; ++i) {
        if (info.widths[i] == w && info.heights[i] == h) return;
    }
    if (info.num_sizes < SVBOX_CAM_MAX_SIZES) {
        info.widths[info.num_sizes] = w;
        info.heights[info.num_sizes] = h;
        info.num_sizes++;
    }
}

std::vector<DiscoveredCamera> EnumerateOhCameras(bool backendOk) {
    std::vector<DiscoveredCamera> result;
    if (backendOk) {
        Camera_Manager* mgr = nullptr;
        if (g_camApi.getCameraManager(&mgr) == CAMERA_OK && mgr) {
            Camera_Device* cams = nullptr;
            uint32_t cnt = 0;
            if (g_camApi.getSupportedCameras(mgr, &cams, &cnt) == CAMERA_OK && cams && cnt > 0) {
                /* Order: BACK first (Android camera 0), then FRONT (camera 1), then others */
                std::vector<uint32_t> order;
                for (uint32_t i = 0; i < cnt; ++i) {
                    if (cams[i].cameraPosition == CAMERA_POSITION_BACK) order.push_back(i);
                }
                for (uint32_t i = 0; i < cnt; ++i) {
                    if (cams[i].cameraPosition == CAMERA_POSITION_FRONT) order.push_back(i);
                }
                for (uint32_t i = 0; i < cnt; ++i) {
                    if (cams[i].cameraPosition != CAMERA_POSITION_BACK &&
                        cams[i].cameraPosition != CAMERA_POSITION_FRONT) {
                        order.push_back(i);
                    }
                }
                for (uint32_t idx : order) {
                    if (result.size() >= SVBOX_CAM_MAX_CAMERAS) break;
                    const Camera_Device& d = cams[idx];
                    DiscoveredCamera dc{};
                    dc.ohosIndex = idx;
                    dc.info.camera_idx = static_cast<uint32_t>(result.size());
                    if (d.cameraPosition == CAMERA_POSITION_BACK) {
                        dc.info.facing = SVBOX_CAM_FACING_BACK;
                        dc.info.orientation = 90;
                    } else if (d.cameraPosition == CAMERA_POSITION_FRONT) {
                        dc.info.facing = SVBOX_CAM_FACING_FRONT;
                        /* On HarmonyOS PC (only front/USB webcam, no back camera), sensor is landscape (0 deg) */
                        bool hasBack = false;
                        for (uint32_t j = 0; j < cnt; ++j) {
                            if (cams[j].cameraPosition == CAMERA_POSITION_BACK) hasBack = true;
                        }
                        dc.info.orientation = hasBack ? 270u : 0u;
                    } else {
                        dc.info.facing = SVBOX_CAM_FACING_FRONT;
                        dc.info.orientation = 0;
                    }
                    std::snprintf(dc.info.name, sizeof(dc.info.name), "%s",
                                  d.cameraId ? d.cameraId : "ohos-cam");

                    Camera_OutputCapability* cap = nullptr;
                    if (g_camApi.getOutputCap(mgr, &d, &cap) == CAMERA_OK && cap) {
                        /* Prefer standard Android-friendly resolutions (1280x720, 640x480, 1920x1080) */
                        static const uint32_t kPref[][2] = {
                            {1280, 720}, {640, 480}, {1920, 1080}, {1280, 960}, {960, 720}, {320, 240}
                        };
                        for (auto& pref : kPref) {
                            for (uint32_t p = 0; p < cap->previewProfilesSize; ++p) {
                                const Camera_Profile* prof = cap->previewProfiles[p];
                                if (!prof || prof->format != CAMERA_FORMAT_YUV_420_SP) continue;
                                if (prof->size.width == pref[0] && prof->size.height == pref[1]) {
                                    AddUniqueSize(dc.info, pref[0], pref[1]);
                                    break;
                                }
                            }
                        }
                        /* Also fill any remaining YUV_420_SP profiles up to max sizes */
                        for (uint32_t p = 0; p < cap->previewProfilesSize && dc.info.num_sizes < SVBOX_CAM_MAX_SIZES; ++p) {
                            const Camera_Profile* prof = cap->previewProfiles[p];
                            if (!prof || prof->format != CAMERA_FORMAT_YUV_420_SP) continue;
                            AddUniqueSize(dc.info, prof->size.width, prof->size.height);
                        }
                        g_camApi.deleteOutputCap(mgr, cap);
                    }
                    if (dc.info.num_sizes == 0) {
                        AddUniqueSize(dc.info, 1280, 720);
                        AddUniqueSize(dc.info, 640, 480);
                    }
                    dc.info.native_w = dc.info.widths[0];
                    dc.info.native_h = dc.info.heights[0];
                    result.push_back(dc);
                }
                g_camApi.deleteSupportedCameras(mgr, cams, cnt);
            }
            g_camApi.deleteCameraManager(mgr);
        }
    }

    if (result.empty()) {
        /* Safe virtual fallback camera so Camera2 apps never crash on headless/camera-less devices */
        DiscoveredCamera dc{};
        dc.ohosIndex = 0;
        dc.info.camera_idx = 0;
        dc.info.facing = SVBOX_CAM_FACING_FRONT;
        dc.info.orientation = 0;
        AddUniqueSize(dc.info, 1280, 720);
        AddUniqueSize(dc.info, 640, 480);
        dc.info.native_w = 1280;
        dc.info.native_h = 720;
        std::snprintf(dc.info.name, sizeof(dc.info.name), "svbox-virtual-cam");
        result.push_back(dc);
    }
    return result;
}

bool OpenOhCameraStream(ActiveCamStream& s, uint32_t camIdx, uint32_t reqW, uint32_t reqH,
                        bool backendOk, std::atomic<bool>& permDeniedOut) {
    s.width = (reqW >= 160 && reqW <= 1920) ? (reqW & ~1u) : 1280u;
    s.height = (reqH >= 120 && reqH <= 1440) ? (reqH & ~1u) : 720u;
    s.isReal = false;
    s.permDenied = false;

    if (!backendOk) return false;

    auto discovered = EnumerateOhCameras(true);
    if (camIdx >= discovered.size()) camIdx = 0;
    const uint32_t ohIdx = discovered[camIdx].ohosIndex;

    if (g_camApi.getCameraManager(&s.mgr) != CAMERA_OK || !s.mgr) {
        OB_LOG_WARN("SvboxCam", "OH_Camera_GetCameraManager failed");
        return false;
    }
    if (g_camApi.getSupportedCameras(s.mgr, &s.devList, &s.devCount) != CAMERA_OK ||
        !s.devList || ohIdx >= s.devCount) {
        OB_LOG_WARN("SvboxCam", "GetSupportedCameras failed (cnt=%u idx=%u)", s.devCount, ohIdx);
        return false;
    }

    const Camera_Device* targetDev = &s.devList[ohIdx];

    /* Pick closest supported YUV_420_SP preview profile */
    Camera_Profile chosenProf{};
    chosenProf.format = CAMERA_FORMAT_YUV_420_SP;
    chosenProf.size.width = s.width;
    chosenProf.size.height = s.height;
    bool foundProf = false;

    Camera_OutputCapability* cap = nullptr;
    if (g_camApi.getOutputCap(s.mgr, targetDev, &cap) == CAMERA_OK && cap) {
        int64_t bestScore = INT64_MAX;
        for (uint32_t p = 0; p < cap->previewProfilesSize; ++p) {
            const Camera_Profile* prof = cap->previewProfiles[p];
            if (!prof || prof->format != CAMERA_FORMAT_YUV_420_SP) continue;
            if (prof->size.width > 1920 || prof->size.height > 1440) continue;
            int64_t dw = static_cast<int64_t>(prof->size.width) - static_cast<int64_t>(s.width);
            int64_t dh = static_cast<int64_t>(prof->size.height) - static_cast<int64_t>(s.height);
            int64_t score = dw * dw + dh * dh;
            if (score < bestScore) {
                bestScore = score;
                chosenProf = *prof;
                foundProf = true;
            }
        }
        g_camApi.deleteOutputCap(s.mgr, cap);
    }
    if (!foundProf) {
        OB_LOG_WARN("SvboxCam", "No YUV_420_SP preview profile found for cam %u", camIdx);
        return false;
    }

    /* Create OH_ImageReceiverNative to receive live YUV preview buffers */
    if (g_camApi.imgOptsCreate(&s.imgOpts) != IMAGE_SUCCESS || !s.imgOpts) return false;
    Image_Size imgSz{ chosenProf.size.width, chosenProf.size.height };
    g_camApi.imgOptsSetSize(s.imgOpts, imgSz);
    g_camApi.imgOptsSetCapacity(s.imgOpts, 6);
    if (g_camApi.imgRecvCreate(s.imgOpts, &s.imgRecv) != IMAGE_SUCCESS || !s.imgRecv) {
        OB_LOG_WARN("SvboxCam", "OH_ImageReceiverNative_Create failed");
        return false;
    }
    RegisterReceiver(s.imgRecv, &s);
    if (g_camApi.imgRecvOn(s.imgRecv, &OnImageReceiverCallback) != IMAGE_SUCCESS) {
        OB_LOG_WARN("SvboxCam", "OH_ImageReceiverNative_On failed");
        return false;
    }
    uint64_t surfaceId = 0;
    if (g_camApi.imgRecvGetSurfaceId(s.imgRecv, &surfaceId) != IMAGE_SUCCESS || surfaceId == 0) {
        OB_LOG_WARN("SvboxCam", "OH_ImageReceiverNative_GetReceivingSurfaceId failed");
        return false;
    }
    std::string surfaceIdStr = std::to_string(surfaceId);

    Camera_ErrorCode rc = g_camApi.createCameraInput(s.mgr, targetDev, &s.camIn);
    if (rc != CAMERA_OK || !s.camIn) {
        OB_LOG_WARN("SvboxCam", "CreateCameraInput failed: rc=%d (missing CAMERA permission?)", static_cast<int>(rc));
        s.permDenied = true;
        permDeniedOut.store(true);
        return false;
    }
    rc = g_camApi.cameraInputOpen(s.camIn);
    if (rc != CAMERA_OK) {
        OB_LOG_WARN("SvboxCam", "OH_CameraInput_Open failed: rc=%d", static_cast<int>(rc));
        s.permDenied = (rc == CAMERA_SERVICE_FATAL_ERROR || rc == CAMERA_OPERATION_NOT_ALLOWED || rc == CAMERA_DEVICE_DISABLED);
        if (s.permDenied) permDeniedOut.store(true);
        return false;
    }
    rc = g_camApi.createPreviewOutput(s.mgr, &chosenProf, surfaceIdStr.c_str(), &s.prevOut);
    if (rc != CAMERA_OK || !s.prevOut) {
        OB_LOG_WARN("SvboxCam", "CreatePreviewOutput(%ux%u) failed: rc=%d",
                    chosenProf.size.width, chosenProf.size.height, static_cast<int>(rc));
        return false;
    }
    rc = g_camApi.createCaptureSession(s.mgr, &s.session);
    if (rc != CAMERA_OK || !s.session) {
        OB_LOG_WARN("SvboxCam", "CreateCaptureSession failed: rc=%d", static_cast<int>(rc));
        return false;
    }
    if (g_camApi.sessionBeginConfig(s.session) != CAMERA_OK ||
        g_camApi.sessionAddInput(s.session, s.camIn) != CAMERA_OK ||
        g_camApi.sessionAddPreviewOutput(s.session, s.prevOut) != CAMERA_OK ||
        g_camApi.sessionCommitConfig(s.session) != CAMERA_OK ||
        g_camApi.sessionStart(s.session) != CAMERA_OK) {
        OB_LOG_WARN("SvboxCam", "CaptureSession configure/start failed");
        return false;
    }

    s.width = chosenProf.size.width;
    s.height = chosenProf.size.height;
    s.isReal = true;
    permDeniedOut.store(false);
    OB_LOG_WARN("SvboxCam", "OH_Camera live stream started: cam=%{public}u (%{public}s) %{public}ux%{public}u surfaceId=%{public}s",
                camIdx, targetDev->cameraId ? targetDev->cameraId : "?",
                s.width, s.height, surfaceIdStr.c_str());
    return true;
}

#endif // !OHOS_BRIDGE_HEADLESS

} // namespace

CameraBridge& CameraBridge::Instance() {
    static CameraBridge inst;
    return inst;
}

CameraBridge::~CameraBridge() {
    Stop();
}

bool CameraBridge::EnsureOhCameraLoaded() {
#if defined(OHOS_BRIDGE_HEADLESS)
    backendAvailable_.store(false);
    return false;
#else
    std::lock_guard<std::mutex> lk(apiMu_);
    if (loadTried_) return backendAvailable_.load();
    loadTried_ = true;

    libCamera_ = dlopen("libohcamera.so", RTLD_NOW | RTLD_LOCAL);
    libImgRecv_ = dlopen("libimage_receiver.so", RTLD_NOW | RTLD_LOCAL);
    libOhImage_ = dlopen("libohimage.so", RTLD_NOW | RTLD_LOCAL);
    libNativeBuf_ = dlopen("libnative_buffer.so", RTLD_NOW | RTLD_LOCAL);

    if (!libCamera_ || !libImgRecv_ || !libOhImage_ || !libNativeBuf_) {
        OB_LOG_WARN("SvboxCam", "Camera NDK libs missing: cam=%d recv=%d img=%d nb=%d",
                    libCamera_ ? 1 : 0, libImgRecv_ ? 1 : 0, libOhImage_ ? 1 : 0, libNativeBuf_ ? 1 : 0);
        backendAvailable_.store(false);
        return false;
    }

    auto sym = [](void* lib, const char* name) { return dlsym(lib, name); };
    g_camApi.getCameraManager = reinterpret_cast<decltype(g_camApi.getCameraManager)>(sym(libCamera_, "OH_Camera_GetCameraManager"));
    g_camApi.deleteCameraManager = reinterpret_cast<decltype(g_camApi.deleteCameraManager)>(sym(libCamera_, "OH_Camera_DeleteCameraManager"));
    g_camApi.getSupportedCameras = reinterpret_cast<decltype(g_camApi.getSupportedCameras)>(sym(libCamera_, "OH_CameraManager_GetSupportedCameras"));
    g_camApi.deleteSupportedCameras = reinterpret_cast<decltype(g_camApi.deleteSupportedCameras)>(sym(libCamera_, "OH_CameraManager_DeleteSupportedCameras"));
    g_camApi.getOutputCap = reinterpret_cast<decltype(g_camApi.getOutputCap)>(sym(libCamera_, "OH_CameraManager_GetSupportedCameraOutputCapability"));
    g_camApi.deleteOutputCap = reinterpret_cast<decltype(g_camApi.deleteOutputCap)>(sym(libCamera_, "OH_CameraManager_DeleteSupportedCameraOutputCapability"));
    g_camApi.createCameraInput = reinterpret_cast<decltype(g_camApi.createCameraInput)>(sym(libCamera_, "OH_CameraManager_CreateCameraInput"));
    g_camApi.cameraInputOpen = reinterpret_cast<decltype(g_camApi.cameraInputOpen)>(sym(libCamera_, "OH_CameraInput_Open"));
    g_camApi.cameraInputClose = reinterpret_cast<decltype(g_camApi.cameraInputClose)>(sym(libCamera_, "OH_CameraInput_Close"));
    g_camApi.cameraInputRelease = reinterpret_cast<decltype(g_camApi.cameraInputRelease)>(sym(libCamera_, "OH_CameraInput_Release"));
    g_camApi.createPreviewOutput = reinterpret_cast<decltype(g_camApi.createPreviewOutput)>(sym(libCamera_, "OH_CameraManager_CreatePreviewOutput"));
    g_camApi.previewOutputRelease = reinterpret_cast<decltype(g_camApi.previewOutputRelease)>(sym(libCamera_, "OH_PreviewOutput_Release"));
    g_camApi.createCaptureSession = reinterpret_cast<decltype(g_camApi.createCaptureSession)>(sym(libCamera_, "OH_CameraManager_CreateCaptureSession"));
    g_camApi.sessionBeginConfig = reinterpret_cast<decltype(g_camApi.sessionBeginConfig)>(sym(libCamera_, "OH_CaptureSession_BeginConfig"));
    g_camApi.sessionAddInput = reinterpret_cast<decltype(g_camApi.sessionAddInput)>(sym(libCamera_, "OH_CaptureSession_AddInput"));
    g_camApi.sessionAddPreviewOutput = reinterpret_cast<decltype(g_camApi.sessionAddPreviewOutput)>(sym(libCamera_, "OH_CaptureSession_AddPreviewOutput"));
    g_camApi.sessionCommitConfig = reinterpret_cast<decltype(g_camApi.sessionCommitConfig)>(sym(libCamera_, "OH_CaptureSession_CommitConfig"));
    g_camApi.sessionStart = reinterpret_cast<decltype(g_camApi.sessionStart)>(sym(libCamera_, "OH_CaptureSession_Start"));
    g_camApi.sessionStop = reinterpret_cast<decltype(g_camApi.sessionStop)>(sym(libCamera_, "OH_CaptureSession_Stop"));
    g_camApi.sessionRemovePreviewOutput = reinterpret_cast<decltype(g_camApi.sessionRemovePreviewOutput)>(sym(libCamera_, "OH_CaptureSession_RemovePreviewOutput"));
    g_camApi.sessionRemoveInput = reinterpret_cast<decltype(g_camApi.sessionRemoveInput)>(sym(libCamera_, "OH_CaptureSession_RemoveInput"));
    g_camApi.sessionRelease = reinterpret_cast<decltype(g_camApi.sessionRelease)>(sym(libCamera_, "OH_CaptureSession_Release"));

    g_camApi.imgOptsCreate = reinterpret_cast<decltype(g_camApi.imgOptsCreate)>(sym(libImgRecv_, "OH_ImageReceiverOptions_Create"));
    g_camApi.imgOptsSetSize = reinterpret_cast<decltype(g_camApi.imgOptsSetSize)>(sym(libImgRecv_, "OH_ImageReceiverOptions_SetSize"));
    g_camApi.imgOptsSetCapacity = reinterpret_cast<decltype(g_camApi.imgOptsSetCapacity)>(sym(libImgRecv_, "OH_ImageReceiverOptions_SetCapacity"));
    g_camApi.imgOptsRelease = reinterpret_cast<decltype(g_camApi.imgOptsRelease)>(sym(libImgRecv_, "OH_ImageReceiverOptions_Release"));
    g_camApi.imgRecvCreate = reinterpret_cast<decltype(g_camApi.imgRecvCreate)>(sym(libImgRecv_, "OH_ImageReceiverNative_Create"));
    g_camApi.imgRecvGetSurfaceId = reinterpret_cast<decltype(g_camApi.imgRecvGetSurfaceId)>(sym(libImgRecv_, "OH_ImageReceiverNative_GetReceivingSurfaceId"));
    g_camApi.imgRecvOn = reinterpret_cast<decltype(g_camApi.imgRecvOn)>(sym(libImgRecv_, "OH_ImageReceiverNative_On"));
    g_camApi.imgRecvOff = reinterpret_cast<decltype(g_camApi.imgRecvOff)>(sym(libImgRecv_, "OH_ImageReceiverNative_Off"));
    g_camApi.imgRecvReadLatest = reinterpret_cast<decltype(g_camApi.imgRecvReadLatest)>(sym(libImgRecv_, "OH_ImageReceiverNative_ReadLatestImage"));
    g_camApi.imgRecvReadNext = reinterpret_cast<decltype(g_camApi.imgRecvReadNext)>(sym(libImgRecv_, "OH_ImageReceiverNative_ReadNextImage"));
    g_camApi.imgRecvRelease = reinterpret_cast<decltype(g_camApi.imgRecvRelease)>(sym(libImgRecv_, "OH_ImageReceiverNative_Release"));

    g_camApi.imgGetSize = reinterpret_cast<decltype(g_camApi.imgGetSize)>(sym(libOhImage_, "OH_ImageNative_GetImageSize"));
    g_camApi.imgGetCompTypes = reinterpret_cast<decltype(g_camApi.imgGetCompTypes)>(sym(libOhImage_, "OH_ImageNative_GetComponentTypes"));
    g_camApi.imgGetByteBuf = reinterpret_cast<decltype(g_camApi.imgGetByteBuf)>(sym(libOhImage_, "OH_ImageNative_GetByteBuffer"));
    g_camApi.imgGetBufSize = reinterpret_cast<decltype(g_camApi.imgGetBufSize)>(sym(libOhImage_, "OH_ImageNative_GetBufferSize"));
    g_camApi.imgGetRowStride = reinterpret_cast<decltype(g_camApi.imgGetRowStride)>(sym(libOhImage_, "OH_ImageNative_GetRowStride"));
    g_camApi.imgGetPixelStride = reinterpret_cast<decltype(g_camApi.imgGetPixelStride)>(sym(libOhImage_, "OH_ImageNative_GetPixelStride"));
    g_camApi.imgRelease = reinterpret_cast<decltype(g_camApi.imgRelease)>(sym(libOhImage_, "OH_ImageNative_Release"));

    g_camApi.nbGetConfig = reinterpret_cast<decltype(g_camApi.nbGetConfig)>(sym(libNativeBuf_, "OH_NativeBuffer_GetConfig"));
    g_camApi.nbMap = reinterpret_cast<decltype(g_camApi.nbMap)>(sym(libNativeBuf_, "OH_NativeBuffer_Map"));
    g_camApi.nbMapPlanes = reinterpret_cast<decltype(g_camApi.nbMapPlanes)>(sym(libNativeBuf_, "OH_NativeBuffer_MapPlanes"));
    g_camApi.nbUnmap = reinterpret_cast<decltype(g_camApi.nbUnmap)>(sym(libNativeBuf_, "OH_NativeBuffer_Unmap"));

    bool ok = g_camApi.getCameraManager && g_camApi.deleteCameraManager &&
              g_camApi.getSupportedCameras && g_camApi.deleteSupportedCameras &&
              g_camApi.getOutputCap && g_camApi.deleteOutputCap &&
              g_camApi.createCameraInput && g_camApi.cameraInputOpen &&
              g_camApi.cameraInputClose && g_camApi.cameraInputRelease &&
              g_camApi.createPreviewOutput && g_camApi.previewOutputRelease &&
              g_camApi.createCaptureSession && g_camApi.sessionBeginConfig &&
              g_camApi.sessionAddInput && g_camApi.sessionAddPreviewOutput &&
              g_camApi.sessionCommitConfig && g_camApi.sessionStart &&
              g_camApi.sessionStop && g_camApi.sessionRelease &&
              g_camApi.imgOptsCreate && g_camApi.imgOptsSetSize && g_camApi.imgOptsSetCapacity &&
              g_camApi.imgOptsRelease && g_camApi.imgRecvCreate && g_camApi.imgRecvGetSurfaceId &&
              g_camApi.imgRecvOn && g_camApi.imgRecvRelease &&
              (g_camApi.imgRecvReadLatest || g_camApi.imgRecvReadNext) &&
              g_camApi.imgGetSize && g_camApi.imgGetCompTypes && g_camApi.imgGetByteBuf &&
              g_camApi.imgRelease && g_camApi.nbMap && g_camApi.nbUnmap;
    backendAvailable_.store(ok);
    OB_LOG_WARN("SvboxCam", "OH_Camera NDK loaded: ok=%{public}d mapPlanes=%{public}d",
                ok ? 1 : 0, g_camApi.nbMapPlanes ? 1 : 0);
    return ok;
#endif
}

bool CameraBridge::Start(const std::string& sockPath) {
    if (running_.load()) return true;
    sockPath_ = sockPath;
    size_t slash = sockPath.rfind('/');
    ipcDir_ = (slash != std::string::npos) ? sockPath.substr(0, slash) : "/tmp";

    bool ok = EnsureOhCameraLoaded();
#if !defined(OHOS_BRIDGE_HEADLESS)
    auto cams = EnumerateOhCameras(ok);
    cameraCount_.store(static_cast<uint32_t>(cams.size()));
    OB_LOG_WARN("SvboxCam", "CameraBridge probed %{public}zu camera(s) (backend=%{public}d)", cams.size(), ok ? 1 : 0);
#else
    (void)ok;
    cameraCount_.store(1);
#endif

    unlink(sockPath_.c_str());
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sockPath_.size() >= sizeof(addr.sun_path)) {
        close(fd);
        return false;
    }
    std::strncpy(addr.sun_path, sockPath_.c_str(), sizeof(addr.sun_path) - 1);
    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(fd, 16) != 0) {
        close(fd);
        return false;
    }
    chmod(sockPath_.c_str(), 0666);
    listenFd_ = fd;
    running_.store(true);
    acceptThread_ = std::thread(&CameraBridge::AcceptLoop, this);
    OB_LOG_WARN("SvboxCam", "CameraBridge listening on %s", sockPath_.c_str());
    return true;
}

void CameraBridge::Stop() {
    if (!running_.exchange(false)) return;
    if (listenFd_ >= 0) {
        shutdown(listenFd_, SHUT_RDWR);
        close(listenFd_);
        listenFd_ = -1;
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    for (int i = 0; i < 40 && activeWorkers_.load() > 0; ++i) {
        usleep(10000);
    }
    if (!sockPath_.empty()) {
        unlink(sockPath_.c_str());
    }
    streaming_.store(false);
}

void CameraBridge::AcceptLoop() {
    SchedQos::SetCurrentThreadQoS(SchedQos::Level::UserInitiated, "camera-bridge");
    while (running_.load()) {
        struct pollfd pfd = { listenFd_, POLLIN, 0 };
        int rc = poll(&pfd, 1, 250);
        if (rc <= 0) continue;
        int cfd = accept4(listenFd_, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) continue;
        activeWorkers_.fetch_add(1);
        std::thread([this, cfd]() {
            HandleClient(cfd);
            close(cfd);
            activeWorkers_.fetch_sub(1);
        }).detach();
    }
}

void CameraBridge::HandleClient(int clientFd) {
#if defined(OHOS_BRIDGE_HEADLESS)
    (void)clientFd;
    return;
#else
    ActiveCamStream st;
    st.globalFrames = &framesCaptured_;
    bool streamOpen = false;
    uint32_t synthSeq = 0;

    auto sendErr = [&](int32_t code) {
        SvboxCamResp r{};
        r.magic = SVBOX_CAM_MAGIC;
        r.status = code;
        WriteFull(clientFd, &r, sizeof(r));
    };

    while (running_.load()) {
        struct pollfd pfd = { clientFd, POLLIN, 0 };
        int pr = poll(&pfd, 1, 250);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        SvboxCamReq req{};
        if (!ReadFull(clientFd, &req, sizeof(req))) break;
        if (req.magic != SVBOX_CAM_MAGIC) {
            sendErr(-EINVAL);
            break;
        }

        if (req.cmd == SVBOX_CAM_CMD_LIST) {
            auto cams = EnumerateOhCameras(EnsureOhCameraLoaded());
            cameraCount_.store(static_cast<uint32_t>(cams.size()));
            SvboxCamResp resp{};
            resp.magic = SVBOX_CAM_MAGIC;
            resp.status = 0;
            resp.count = static_cast<uint32_t>(cams.size());
            resp.is_real = backendAvailable_.load() ? 1u : 0u;
            if (!WriteFull(clientFd, &resp, sizeof(resp))) break;
            for (const auto& c : cams) {
                if (!WriteFull(clientFd, &c.info, sizeof(c.info))) break;
            }

        } else if (req.cmd == SVBOX_CAM_CMD_OPEN) {
            if (streamOpen) {
                CloseActiveStream(st);
                streamOpen = false;
                streaming_.store(false);
            }
            st.closed = false;
            st.seq = 0;
            st.latestSlot = 0;
            st.nextWriteSlot = 0;
            st.shmBytes = SVBOX_CAM_SHM_BYTES;
            st.shmFd = CreateSharedFrameFile(ipcDir_, st.shmBytes, &st.shmMap);
            if (st.shmFd < 0) {
                sendErr(-ENOMEM);
                continue;
            }
            bool realOk = OpenOhCameraStream(st, req.arg0, req.arg1, req.arg2,
                                             EnsureOhCameraLoaded(), permissionDenied_);
            if (!realOk) {
                /* Tear down partial OH_Camera objects but keep shmFd for synthetic fallback */
                if (st.imgRecv) {
                    UnregisterReceiver(st.imgRecv);
                    if (g_camApi.imgRecvOff) g_camApi.imgRecvOff(st.imgRecv);
                    g_camApi.imgRecvRelease(st.imgRecv);
                    st.imgRecv = nullptr;
                }
                if (st.session) { g_camApi.sessionRelease(st.session); st.session = nullptr; }
                if (st.prevOut) { g_camApi.previewOutputRelease(st.prevOut); st.prevOut = nullptr; }
                if (st.camIn) { g_camApi.cameraInputClose(st.camIn); g_camApi.cameraInputRelease(st.camIn); st.camIn = nullptr; }
                if (st.imgOpts) { g_camApi.imgOptsRelease(st.imgOpts); st.imgOpts = nullptr; }
                if (st.devList && st.mgr) { g_camApi.deleteSupportedCameras(st.mgr, st.devList, st.devCount); st.devList = nullptr; st.devCount = 0; }
                if (st.mgr) { g_camApi.deleteCameraManager(st.mgr); st.mgr = nullptr; }
                /* Pre-populate slot 0 with initial synthetic frame */
                FillSyntheticNv21(st.shmMap, st.width, st.height, ++synthSeq, st.permDenied);
                st.seq = synthSeq;
                st.latestSlot = 0;
                st.latestTsNs = NowBoottimeNs();
            } else {
                streaming_.store(true);
            }
            streamOpen = true;

            SvboxCamResp resp{};
            resp.magic = SVBOX_CAM_MAGIC;
            resp.status = 0;
            resp.count = st.latestSlot;
            resp.width = st.width;
            resp.height = st.height;
            resp.pixfmt = SVBOX_CAM_FMT_NV21;
            resp.data_bytes = static_cast<uint32_t>(st.shmBytes);
            resp.seq = st.seq;
            resp.is_real = st.isReal ? 1u : 0u;
            resp.perm_denied = st.permDenied ? 1u : 0u;
            resp.timestamp_ns = NowBoottimeNs();
            if (!SendRespWithFd(clientFd, resp, st.shmFd)) break;

        } else if (req.cmd == SVBOX_CAM_CMD_GET_FRAME) {
            if (!streamOpen || !st.shmMap) {
                sendErr(-EINVAL);
                continue;
            }
            uint32_t waitMs = std::min<uint32_t>(req.arg0 ? req.arg0 : 40u, 200u);
            uint32_t lastSeq = req.arg1;
            SvboxCamResp resp{};
            resp.magic = SVBOX_CAM_MAGIC;
            resp.status = 0;
            resp.pixfmt = SVBOX_CAM_FMT_NV21;
            resp.is_real = st.isReal ? 1u : 0u;
            resp.perm_denied = st.permDenied ? 1u : 0u;

            if (st.isReal) {
                std::unique_lock<std::mutex> lk(st.mu);
                if (st.seq <= lastSeq && !st.closed) {
                    st.cv.wait_for(lk, std::chrono::milliseconds(waitMs), [&]() {
                        return st.seq > lastSeq || st.closed;
                    });
                }
                if (st.seq == 0) {
                    /* First frame not arrived from sensor yet; deliver dark neutral frame cleanly */
                    uint32_t yBytes = st.width * st.height;
                    std::memset(st.shmMap, 16, yBytes);
                    std::memset(st.shmMap + yBytes, 128, yBytes / 2u);
                    resp.count = 0;
                    resp.width = st.width;
                    resp.height = st.height;
                    resp.data_bytes = (st.width * st.height * 3u) / 2u;
                    resp.seq = 0;
                    resp.timestamp_ns = NowBoottimeNs();
                } else {
                    resp.count = st.latestSlot;
                    resp.width = st.width;
                    resp.height = st.height;
                    resp.data_bytes = (st.width * st.height * 3u) / 2u;
                    resp.seq = st.seq;
                    resp.timestamp_ns = st.latestTsNs;
                }
            } else {
                /* Synthetic ~30fps fallback */
                usleep(33000);
                uint32_t slot = synthSeq % SVBOX_CAM_LIVE_SLOTS;
                FillSyntheticNv21(st.shmMap + static_cast<size_t>(slot) * SVBOX_CAM_SLOT_BYTES,
                                  st.width, st.height, ++synthSeq, st.permDenied);
                st.latestSlot = slot;
                st.seq = synthSeq;
                st.latestTsNs = NowBoottimeNs();
                resp.count = slot;
                resp.width = st.width;
                resp.height = st.height;
                resp.data_bytes = (st.width * st.height * 3u) / 2u;
                resp.seq = st.seq;
                resp.timestamp_ns = st.latestTsNs;
            }
            if (!WriteFull(clientFd, &resp, sizeof(resp))) break;

        } else if (req.cmd == SVBOX_CAM_CMD_GET_JPEG) {
            if (!streamOpen || !st.shmMap) {
                sendErr(-EINVAL);
                continue;
            }
            uint32_t dstW = (req.arg0 >= 160 && req.arg0 <= 1920) ? (req.arg0 & ~1u) : st.width;
            uint32_t dstH = (req.arg1 >= 120 && req.arg1 <= 1440) ? (req.arg1 & ~1u) : st.height;
            int quality = (req.arg2 >= 10 && req.arg2 <= 100) ? static_cast<int>(req.arg2) : 85;

            uint32_t srcSlot = 0, srcW = st.width, srcH = st.height;
            int64_t tsNs = NowBoottimeNs();
            {
                std::lock_guard<std::mutex> lk(st.mu);
                srcSlot = st.latestSlot;
                srcW = st.width;
                srcH = st.height;
                if (st.latestTsNs > 0) tsNs = st.latestTsNs;
            }
            const uint8_t* srcNv21 = st.shmMap + static_cast<size_t>(srcSlot) * SVBOX_CAM_SLOT_BYTES;
            uint8_t* dstJpeg = st.shmMap + static_cast<size_t>(SVBOX_CAM_JPEG_SLOT) * SVBOX_CAM_SLOT_BYTES;
            size_t jpegLen = tinyjpeg::EncodeNv21(srcNv21, srcW, srcH, dstW, dstH, quality,
                                                  dstJpeg, SVBOX_CAM_SLOT_BYTES - 1024u);
            SvboxCamResp resp{};
            resp.magic = SVBOX_CAM_MAGIC;
            resp.status = (jpegLen > 0) ? 0 : -EIO;
            resp.count = SVBOX_CAM_JPEG_SLOT;
            resp.width = dstW;
            resp.height = dstH;
            resp.pixfmt = SVBOX_CAM_FMT_JPEG;
            resp.data_bytes = static_cast<uint32_t>(jpegLen);
            resp.seq = st.seq;
            resp.is_real = st.isReal ? 1u : 0u;
            resp.perm_denied = st.permDenied ? 1u : 0u;
            resp.timestamp_ns = tsNs;
            if (!WriteFull(clientFd, &resp, sizeof(resp))) break;

        } else if (req.cmd == SVBOX_CAM_CMD_CLOSE) {
            if (streamOpen) {
                CloseActiveStream(st);
                streamOpen = false;
                streaming_.store(false);
            }
            SvboxCamResp resp{};
            resp.magic = SVBOX_CAM_MAGIC;
            resp.status = 0;
            WriteFull(clientFd, &resp, sizeof(resp));
            break;
        } else {
            sendErr(-ENOSYS);
        }
    }

    if (streamOpen) {
        CloseActiveStream(st);
        streaming_.store(false);
    }
#endif
}
