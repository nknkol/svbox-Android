/* SPDX-License-Identifier: MIT */
/* mapper.ranchu.so: Freestanding zero-VNDK Stable-C AIMapper v5 implementation
 * for Android 14-17 GSIs backed by svbox gfxstream's gralloc.ranchu.so.
 *
 * Built with -nostdlib against Bionic libc.so + libdl.so only (zero libc++
 * or VNDK ABI coupling), for both ARM64 (/vendor/lib64/hw/mapper.ranchu.so)
 * and ARM32 (/vendor/lib/hw/mapper.ranchu.so).
 */

#include <stdalign.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "svbox_cb_meta.h"

extern "C" {
void* dlopen(const char* filename, int flags);
void* dlsym(void* handle, const char* symbol);
void* malloc(size_t sz);
void  free(void* p);
int   close(int fd);
int   fcntl(int fd, int cmd, ...);
int   dup(int fd);
int   poll(void* fds, unsigned long nfds, int timeout);
int   sched_yield(void);
}

#define RTLD_LOCAL_       0x0000
#define RTLD_NOW_         0x0002
#define F_DUPFD_CLOEXEC_  1030
#define POLLIN_           0x0001

struct PollFd {
    int fd;
    short events;
    short revents;
};

/* ============================================================================
 * AIMapper v5 Stable-C ABI (matches hardware/interfaces/graphics/mapper/.../IMapper.h)
 * ============================================================================ */

enum AIMapper_Version : uint32_t {
    AIMAPPER_VERSION_5 = 5,
};

enum AIMapper_Error : int32_t {
    AIMAPPER_ERROR_NONE           = 0,
    AIMAPPER_ERROR_BAD_DESCRIPTOR = 1,
    AIMAPPER_ERROR_BAD_BUFFER     = 2,
    AIMAPPER_ERROR_BAD_VALUE      = 3,
    AIMAPPER_ERROR_NO_RESOURCES   = 5,
    AIMAPPER_ERROR_UNSUPPORTED    = 7,
};

typedef struct ARect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} ARect;

typedef struct AIMapper_MetadataType {
    const char* name;
    int64_t value;
} AIMapper_MetadataType;

typedef struct AIMapper_MetadataTypeDescription {
    AIMapper_MetadataType metadataType;
    const char* description;
    bool isGettable;
    bool isSettable;
    uint8_t reserved[32];
} AIMapper_MetadataTypeDescription;

typedef void (*AIMapper_DumpBufferCallback)(void* context,
                                            AIMapper_MetadataType metadataType,
                                            const void* value, size_t valueSize);
typedef void (*AIMapper_BeginDumpBufferCallback)(void* context);

typedef struct AIMapperV5 {
    AIMapper_Error (*importBuffer)(const native_handle_t* handle,
                                   buffer_handle_t* outBufferHandle);
    AIMapper_Error (*freeBuffer)(buffer_handle_t buffer);
    AIMapper_Error (*getTransportSize)(buffer_handle_t buffer,
                                       uint32_t* outNumFds,
                                       uint32_t* outNumInts);
    AIMapper_Error (*lock)(buffer_handle_t buffer, uint64_t cpuUsage,
                           ARect accessRegion, int acquireFence,
                           void** outData);
    AIMapper_Error (*unlock)(buffer_handle_t buffer, int* releaseFence);
    AIMapper_Error (*flushLockedBuffer)(buffer_handle_t buffer);
    AIMapper_Error (*rereadLockedBuffer)(buffer_handle_t buffer);
    int32_t (*getMetadata)(buffer_handle_t buffer,
                           AIMapper_MetadataType metadataType,
                           void* destBuffer, size_t destBufferSize);
    int32_t (*getStandardMetadata)(buffer_handle_t buffer,
                                   int64_t standardMetadataType,
                                   void* destBuffer, size_t destBufferSize);
    AIMapper_Error (*setMetadata)(buffer_handle_t buffer,
                                  AIMapper_MetadataType metadataType,
                                  const void* metadata, size_t metadataSize);
    AIMapper_Error (*setStandardMetadata)(buffer_handle_t buffer,
                                          int64_t standardMetadataType,
                                          const void* metadata, size_t metadataSize);
    AIMapper_Error (*listSupportedMetadataTypes)(
            const AIMapper_MetadataTypeDescription** outDescriptionList,
            size_t* outNumberOfDescriptions);
    AIMapper_Error (*dumpBuffer)(buffer_handle_t buffer,
                                 AIMapper_DumpBufferCallback dumpBufferCallback,
                                 void* context);
    AIMapper_Error (*dumpAllBuffers)(AIMapper_BeginDumpBufferCallback beginDumpCallback,
                                     AIMapper_DumpBufferCallback dumpBufferCallback,
                                     void* context);
    AIMapper_Error (*getReservedRegion)(buffer_handle_t buffer,
                                        void** outReservedRegion,
                                        uint64_t* outReservedSize);
} AIMapperV5;

typedef struct AIMapper {
    alignas(alignof(max_align_t)) AIMapper_Version version;
    AIMapperV5 v5;
} AIMapper;

/* StandardMetadataType enum values */
enum StandardMetadataType : int64_t {
    SMT_INVALID                = 0,
    SMT_BUFFER_ID              = 1,
    SMT_NAME                   = 2,
    SMT_WIDTH                  = 3,
    SMT_HEIGHT                 = 4,
    SMT_LAYER_COUNT            = 5,
    SMT_PIXEL_FORMAT_REQUESTED = 6,
    SMT_PIXEL_FORMAT_FOURCC    = 7,
    SMT_PIXEL_FORMAT_MODIFIER  = 8,
    SMT_USAGE                  = 9,
    SMT_ALLOCATION_SIZE        = 10,
    SMT_PROTECTED_CONTENT      = 11,
    SMT_COMPRESSION            = 12,
    SMT_INTERLACED             = 13,
    SMT_CHROMA_SITING          = 14,
    SMT_PLANE_LAYOUTS          = 15,
    SMT_CROP                   = 16,
    SMT_DATASPACE              = 17,
    SMT_BLEND_MODE             = 18,
    SMT_SMPTE2086              = 19,
    SMT_CTA861_3               = 20,
    SMT_SMPTE2094_40           = 21,
    SMT_SMPTE2094_10           = 22,
    SMT_STRIDE                 = 23,
};

/* PlaneLayoutComponentType enum values */
enum PlaneCompType : int64_t {
    COMP_Y   = 1LL << 0,
    COMP_CB  = 1LL << 1,
    COMP_CR  = 1LL << 2,
    COMP_R   = 1LL << 10,
    COMP_G   = 1LL << 11,
    COMP_B   = 1LL << 12,
    COMP_RAW = 1LL << 20,
    COMP_A   = 1LL << 30,
};

static constexpr char kStandardMetaName[] = "android.hardware.graphics.common.StandardMetadataType";
static constexpr char kCompressionName[]  = "android.hardware.graphics.common.Compression";
static constexpr char kInterlacedName[]   = "android.hardware.graphics.common.Interlaced";
static constexpr char kChromaSitingName[] = "android.hardware.graphics.common.ChromaSiting";
static constexpr char kPlaneCompName[]    = "android.hardware.graphics.common.PlaneLayoutComponentType";

static size_t m_strlen(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static bool m_streq(const char* a, const char* b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (*a != *b) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

static void m_memcpy(void* dst, const void* src, size_t n) {
    uint8_t* d = static_cast<uint8_t*>(dst);
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
}

/* ============================================================================
 * Lazy gralloc.ranchu.so module loader
 * ============================================================================ */

static volatile int g_lock = 0;
static const gralloc_module_t* g_gralloc = nullptr;

static inline void spin_lock() {
    while (__atomic_exchange_n(&g_lock, 1, __ATOMIC_ACQUIRE) != 0) {
        sched_yield();
    }
}

static inline void spin_unlock() {
    __atomic_store_n(&g_lock, 0, __ATOMIC_RELEASE);
}

static const gralloc_module_t* getGrallocModule() {
    const gralloc_module_t* mod = __atomic_load_n(&g_gralloc, __ATOMIC_ACQUIRE);
    if (mod) return mod;

    spin_lock();
    mod = g_gralloc;
    if (!mod) {
        void* so = dlopen("gralloc.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
        if (!so) {
#if defined(__aarch64__)
            so = dlopen("/vendor/lib64/hw/gralloc.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
#else
            so = dlopen("/vendor/lib/hw/gralloc.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
#endif
        }
        if (so) {
            mod = static_cast<const gralloc_module_t*>(dlsym(so, "HMI"));
            __atomic_store_n(&g_gralloc, mod, __ATOMIC_RELEASE);
        }
    }
    spin_unlock();
    return mod;
}

static void waitAndCloseFence(int fenceFd) {
    if (fenceFd < 0) return;
    PollFd pfd{fenceFd, POLLIN_, 0};
    poll(&pfd, 1, 3000);
    close(fenceFd);
}

/* ============================================================================
 * Metadata byte stream writer & reader (exact match to AOSP IMapperProvider.h)
 * ============================================================================ */

struct MetaWriter {
    uint8_t* dst;
    size_t   rem;
    int32_t  desired;

    MetaWriter(void* buf, size_t sz)
        : dst(static_cast<uint8_t*>(buf)), rem(buf ? sz : 0), desired(0) {}

    void writeRaw(const void* data, size_t n) {
        if (desired < 0) return;
        if (n > 0x3fffffffU || desired > 0x3fffffff - static_cast<int32_t>(n)) {
            desired = -AIMAPPER_ERROR_BAD_VALUE;
            rem = 0;
            return;
        }
        desired += static_cast<int32_t>(n);
        if (n <= rem) {
            m_memcpy(dst, data, n);
            dst += n;
            rem -= n;
        } else {
            rem = 0;
        }
    }

    template <typename T>
    void writeVal(T v) {
        writeRaw(&v, sizeof(T));
    }

    void writeStr(const char* s) {
        size_t len = m_strlen(s);
        writeVal<int64_t>(static_cast<int64_t>(len));
        if (len > 0) writeRaw(s, len);
    }

    void writeHeader(int64_t smt) {
        writeStr(kStandardMetaName);
        writeVal<int64_t>(smt);
    }

    void writeExtType(const char* name, int64_t val) {
        writeStr(name);
        writeVal<int64_t>(val);
    }
};

struct MetaReader {
    const uint8_t* src;
    size_t         rem;
    bool           ok;

    MetaReader(const void* buf, size_t sz)
        : src(static_cast<const uint8_t*>(buf)), rem(buf ? sz : 0), ok(buf != nullptr) {}

    bool readRaw(void* out, size_t n) {
        if (!ok || rem < n) {
            ok = false;
            return false;
        }
        m_memcpy(out, src, n);
        src += n;
        rem -= n;
        return true;
    }

    template <typename T>
    bool readVal(T* out) {
        return readRaw(out, sizeof(T));
    }

    bool checkHeader(int64_t expectedSmt) {
        int64_t slen = 0;
        if (!readVal(&slen) || slen < 0 || static_cast<size_t>(slen) > rem) {
            ok = false;
            return false;
        }
        size_t expectLen = sizeof(kStandardMetaName) - 1;
        if (static_cast<size_t>(slen) != expectLen) {
            ok = false;
            return false;
        }
        for (size_t i = 0; i < expectLen; ++i) {
            if (src[i] != static_cast<uint8_t>(kStandardMetaName[i])) {
                ok = false;
                return false;
            }
        }
        src += expectLen;
        rem -= expectLen;
        int64_t val = 0;
        if (!readVal(&val) || val != expectedSmt) {
            ok = false;
            return false;
        }
        return true;
    }
};

/* ============================================================================
 * Format & PlaneLayout helpers (aligned with gralloc_old.cpp)
 * ============================================================================ */

static constexpr uint32_t makeFourcc(char a, char b, char c, char d) {
    return static_cast<uint32_t>(static_cast<uint8_t>(a)) |
           (static_cast<uint32_t>(static_cast<uint8_t>(b)) << 8) |
           (static_cast<uint32_t>(static_cast<uint8_t>(c)) << 16) |
           (static_cast<uint32_t>(static_cast<uint8_t>(d)) << 24);
}

static uint32_t formatToFourcc(int32_t fmt) {
    switch (fmt) {
        case SVBOX_FMT_RGBA_8888:   return makeFourcc('A', 'B', '2', '4'); /* DRM_FORMAT_ABGR8888 */
        case SVBOX_FMT_RGBX_8888:   return makeFourcc('X', 'B', '2', '4'); /* DRM_FORMAT_XBGR8888 */
        case SVBOX_FMT_RGB_888:     return makeFourcc('B', 'G', '2', '4'); /* DRM_FORMAT_BGR888 */
        case SVBOX_FMT_RGB_565:     return makeFourcc('R', 'G', '1', '6'); /* DRM_FORMAT_RGB565 */
        case SVBOX_FMT_BGRA_8888:   return makeFourcc('A', 'R', '2', '4'); /* DRM_FORMAT_ARGB8888 */
        case SVBOX_FMT_RGBA_FP16:   return makeFourcc('A', 'B', '4', 'H'); /* DRM_FORMAT_ABGR16161616F */
        case SVBOX_FMT_RGBA_1010102:return makeFourcc('A', 'B', '3', '0'); /* DRM_FORMAT_ABGR2101010 */
        case SVBOX_FMT_YV12:        return makeFourcc('Y', 'V', '1', '2'); /* DRM_FORMAT_YVU420 */
        case SVBOX_FMT_YCbCr_420_888: return makeFourcc('Y', 'U', '1', '2'); /* DRM_FORMAT_YUV420 */
        case SVBOX_FMT_YCrCb_420_SP:return makeFourcc('N', 'V', '2', '1'); /* DRM_FORMAT_NV21 */
        case SVBOX_FMT_Y16:         return makeFourcc('R', '1', '6', ' ');
        case SVBOX_FMT_RAW16:       return makeFourcc('R', '1', '6', ' ');
        default:                    return 0;
    }
}

static uint32_t defaultStrideForCb(const SvboxCbOld* cb) {
    int32_t w = cb->width > 0 ? cb->width : 0;
    switch (cb->format) {
        case SVBOX_FMT_YV12:
            return static_cast<uint32_t>((w + 15) & ~15);
        case SVBOX_FMT_RAW16:
        case SVBOX_FMT_Y16:
            return static_cast<uint32_t>((w + 15) & ~15);
        case SVBOX_FMT_YCbCr_420_888:
            return 0; /* matches gralloc_old.cpp line 944 */
        default:
            return static_cast<uint32_t>(w);
    }
}

struct CompSpec {
    int64_t type;
    int64_t offsetInBits;
    int64_t sizeInBits;
};

struct PlaneSpec {
    int      numComps;
    CompSpec comps[4];
    int64_t  offsetInBytes;
    int64_t  sampleIncrementInBits;
    int64_t  strideInBytes;
    int64_t  widthInSamples;
    int64_t  heightInSamples;
    int64_t  totalSizeInBytes;
    int64_t  hSub;
    int64_t  vSub;
};

static int buildPlaneSpecs(const SvboxCbOld* cb, PlaneSpec out[3]) {
    const int64_t w = cb->width > 0 ? cb->width : 1;
    const int64_t h = cb->height > 0 ? cb->height : 1;

    switch (cb->format) {
        case SVBOX_FMT_RGBA_8888: {
            out[0] = {4, {{COMP_R, 0, 8}, {COMP_G, 8, 8}, {COMP_B, 16, 8}, {COMP_A, 24, 8}},
                      0, 32, w * 4, w, h, w * 4 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RGBX_8888: {
            out[0] = {3, {{COMP_R, 0, 8}, {COMP_G, 8, 8}, {COMP_B, 16, 8}, {}},
                      0, 32, w * 4, w, h, w * 4 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_BGRA_8888: {
            out[0] = {4, {{COMP_B, 0, 8}, {COMP_G, 8, 8}, {COMP_R, 16, 8}, {COMP_A, 24, 8}},
                      0, 32, w * 4, w, h, w * 4 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RGB_888: {
            out[0] = {3, {{COMP_R, 0, 8}, {COMP_G, 8, 8}, {COMP_B, 16, 8}, {}},
                      0, 24, w * 3, w, h, w * 3 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RGB_565: {
            out[0] = {3, {{COMP_B, 0, 5}, {COMP_G, 5, 6}, {COMP_R, 11, 5}, {}},
                      0, 16, w * 2, w, h, w * 2 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RGBA_FP16: {
            out[0] = {4, {{COMP_R, 0, 16}, {COMP_G, 16, 16}, {COMP_B, 32, 16}, {COMP_A, 48, 16}},
                      0, 64, w * 8, w, h, w * 8 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RGBA_1010102: {
            out[0] = {4, {{COMP_R, 0, 10}, {COMP_G, 10, 10}, {COMP_B, 20, 10}, {COMP_A, 30, 2}},
                      0, 32, w * 4, w, h, w * 4 * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_BLOB: {
            out[0] = {1, {{COMP_RAW, 0, 8}, {}, {}, {}},
                      0, 8, w, w, 1, w, 1, 1};
            return 1;
        }
        case SVBOX_FMT_RAW16:
        case SVBOX_FMT_Y16: {
            const int64_t bpr = ((w * 2) + 31) & ~31LL;
            const int64_t comp = (cb->format == SVBOX_FMT_Y16) ? COMP_Y : COMP_RAW;
            out[0] = {1, {{comp, 0, 16}, {}, {}, {}},
                      0, 16, bpr, w, h, bpr * h, 1, 1};
            return 1;
        }
        case SVBOX_FMT_YCbCr_420_888: {
            const int64_t yStride = w;
            const int64_t cStride = w / 2;
            const int64_t cw = w / 2;
            const int64_t ch = h / 2;
            const int64_t ySize = yStride * h;
            const int64_t cSize = cStride * ch;
            out[0] = {1, {{COMP_Y, 0, 8}, {}, {}, {}},
                      0, 8, yStride, w, h, ySize, 1, 1};
            out[1] = {1, {{COMP_CB, 0, 8}, {}, {}, {}},
                      ySize, 8, cStride, cw, ch, cSize, 2, 2};
            out[2] = {1, {{COMP_CR, 0, 8}, {}, {}, {}},
                      ySize + cSize, 8, cStride, cw, ch, cSize, 2, 2};
            return 3;
        }
        case SVBOX_FMT_YV12: {
            const int64_t yStride = (w + 15) & ~15LL;
            const int64_t cStride = ((yStride / 2) + 15) & ~15LL;
            const int64_t cw = w / 2;
            const int64_t ch = h / 2;
            const int64_t ySize = yStride * h;
            const int64_t cSize = cStride * ch;
            out[0] = {1, {{COMP_Y, 0, 8}, {}, {}, {}},
                      0, 8, yStride, w, h, ySize, 1, 1};
            out[1] = {1, {{COMP_CR, 0, 8}, {}, {}, {}},
                      ySize, 8, cStride, cw, ch, cSize, 2, 2};
            out[2] = {1, {{COMP_CB, 0, 8}, {}, {}, {}},
                      ySize + cSize, 8, cStride, cw, ch, cSize, 2, 2};
            return 3;
        }
        case SVBOX_FMT_YCrCb_420_SP: {
            const int64_t cw = w / 2;
            const int64_t ch = h / 2;
            const int64_t ySize = w * h;
            out[0] = {1, {{COMP_Y, 0, 8}, {}, {}, {}},
                      0, 8, w, w, h, ySize, 1, 1};
            out[1] = {2, {{COMP_CR, 0, 8}, {COMP_CB, 8, 8}, {}, {}},
                      ySize, 16, w, cw, ch, w * ch, 2, 2};
            return 2;
        }
        default: {
            out[0] = {4, {{COMP_R, 0, 8}, {COMP_G, 8, 8}, {COMP_B, 16, 8}, {COMP_A, 24, 8}},
                      0, 32, w * 4, w, h, w * 4 * h, 1, 1};
            return 1;
        }
    }
}

/* ============================================================================
 * AIMapperV5 implementation
 * ============================================================================ */

static AIMapper_Error v5_importBuffer(const native_handle_t* handle,
                                      buffer_handle_t* outBufferHandle) {
    if (!handle || !outBufferHandle) return AIMAPPER_ERROR_BAD_VALUE;
    *outBufferHandle = nullptr;

    if (!svbox_cb_from(handle)) return AIMAPPER_ERROR_BAD_BUFFER;
    if (handle->numFds > 16 || handle->numInts > 128) return AIMAPPER_ERROR_BAD_BUFFER;

    const gralloc_module_t* mod = getGrallocModule();
    if (!mod || !mod->registerBuffer) return AIMAPPER_ERROR_NO_RESOURCES;

    const int nFds = handle->numFds;
    const int nInts = handle->numInts;
    const size_t totalBytes = sizeof(native_handle_t) +
                              static_cast<size_t>(nFds + nInts) * sizeof(int);
    native_handle_t* clone = static_cast<native_handle_t*>(malloc(totalBytes));
    if (!clone) return AIMAPPER_ERROR_NO_RESOURCES;

    clone->version = sizeof(native_handle_t);
    clone->numFds = nFds;
    clone->numInts = nInts;

    for (int i = 0; i < nFds; ++i) {
        int srcFd = handle->data[i];
        int dupFd = -1;
        if (srcFd >= 0) {
            dupFd = fcntl(srcFd, F_DUPFD_CLOEXEC_, 0);
            if (dupFd < 0) dupFd = dup(srcFd);
            if (dupFd < 0) {
                for (int j = 0; j < i; ++j) {
                    if (clone->data[j] >= 0) close(clone->data[j]);
                }
                free(clone);
                return AIMAPPER_ERROR_NO_RESOURCES;
            }
        }
        clone->data[i] = dupFd;
    }

    for (int i = 0; i < nInts; ++i) {
        clone->data[nFds + i] = handle->data[nFds + i];
    }

    /* Reset process-local mapping state so gralloc_register_buffer always maps
     * cleanly even when re-importing within the same process. */
    SvboxCbOld* cb = reinterpret_cast<SvboxCbOld*>(clone);
    cb->bufferPtrLo = 0;
    cb->bufferPtrHi = 0;
    cb->lockedLeft = 0;
    cb->lockedTop = 0;
    cb->lockedWidth = 0;
    cb->lockedHeight = 0;
    cb->ashmemBasePid = 0;
    cb->mappedPid = 0;

    if (mod->registerBuffer(mod, clone) != 0) {
        for (int i = 0; i < nFds; ++i) {
            if (clone->data[i] >= 0) close(clone->data[i]);
        }
        free(clone);
        return AIMAPPER_ERROR_BAD_BUFFER;
    }

    *outBufferHandle = clone;
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_freeBuffer(buffer_handle_t buffer) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;

    const gralloc_module_t* mod = getGrallocModule();
    if (mod && mod->unregisterBuffer) {
        mod->unregisterBuffer(mod, buffer);
    }

    native_handle_t* h = const_cast<native_handle_t*>(buffer);
    for (int i = 0; i < h->numFds; ++i) {
        if (h->data[i] >= 0) close(h->data[i]);
    }
    free(h);
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_getTransportSize(buffer_handle_t buffer,
                                          uint32_t* outNumFds,
                                          uint32_t* outNumInts) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    if (!outNumFds || !outNumInts) return AIMAPPER_ERROR_BAD_VALUE;
    *outNumFds = static_cast<uint32_t>(buffer->numFds);
    *outNumInts = static_cast<uint32_t>(buffer->numInts);
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_lock(buffer_handle_t buffer, uint64_t cpuUsage,
                              ARect accessRegion, int acquireFence,
                              void** outData) {
    waitAndCloseFence(acquireFence);

    const SvboxCbOld* cb = svbox_cb_from(buffer);
    if (!cb) return AIMAPPER_ERROR_BAD_BUFFER;
    if (!outData) return AIMAPPER_ERROR_BAD_VALUE;
    *outData = nullptr;

    const gralloc_module_t* mod = getGrallocModule();
    if (!mod || !mod->lock) return AIMAPPER_ERROR_NO_RESOURCES;

    int l = accessRegion.left;
    int t = accessRegion.top;
    int r = accessRegion.right;
    int b = accessRegion.bottom;
    if (l == 0 && t == 0 && r == 0 && b == 0) {
        r = cb->width;
        b = cb->height;
    }
    if (l < 0 || t < 0 || r < l || b < t || r > cb->width || b > cb->height) {
        return AIMAPPER_ERROR_BAD_VALUE;
    }
    int w = r - l;
    int h = b - t;

    int lockUsage = static_cast<int>(cpuUsage & 0xFFFFFFFFULL);
    if ((lockUsage & (SVBOX_USAGE_SW_READ_MASK | SVBOX_USAGE_SW_WRITE_MASK)) == 0) {
        return AIMAPPER_ERROR_BAD_VALUE;
    }

    void* vaddr = nullptr;
    int rc = mod->lock(mod, buffer, lockUsage, l, t, w, h, &vaddr);
    if (rc != 0 || !vaddr) {
        return AIMAPPER_ERROR_BAD_BUFFER;
    }

    *outData = vaddr;
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_unlock(buffer_handle_t buffer, int* releaseFence) {
    if (releaseFence) *releaseFence = -1;
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;

    const gralloc_module_t* mod = getGrallocModule();
    if (!mod || !mod->unlock) return AIMAPPER_ERROR_NO_RESOURCES;

    if (mod->unlock(mod, buffer) != 0) {
        return AIMAPPER_ERROR_BAD_BUFFER;
    }
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_flushLockedBuffer(buffer_handle_t buffer) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_rereadLockedBuffer(buffer_handle_t buffer) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    return AIMAPPER_ERROR_NONE;
}

static int32_t v5_getStandardMetadata(buffer_handle_t buffer,
                                      int64_t standardMetadataType,
                                      void* destBuffer, size_t destBufferSize) {
    const SvboxCbOld* cb = svbox_cb_from(buffer);
    if (!cb) return -AIMAPPER_ERROR_BAD_BUFFER;
    const SvboxCbMeta* meta = svbox_cb_meta(buffer);

    MetaWriter w(destBuffer, destBufferSize);

    switch (standardMetadataType) {
        case SMT_BUFFER_ID: {
            uint64_t id = meta
                ? ((static_cast<uint64_t>(meta->bufferIdHi) << 32) | meta->bufferIdLo)
                : ((static_cast<uint64_t>(cb->hostHandle) << 32) |
                   static_cast<uint32_t>(reinterpret_cast<uintptr_t>(cb)));
            w.writeHeader(SMT_BUFFER_ID);
            w.writeVal<uint64_t>(id);
            return w.desired;
        }
        case SMT_NAME: {
            w.writeHeader(SMT_NAME);
            w.writeStr("svbox");
            return w.desired;
        }
        case SMT_WIDTH: {
            w.writeHeader(SMT_WIDTH);
            w.writeVal<uint64_t>(cb->width > 0 ? static_cast<uint64_t>(cb->width) : 0ULL);
            return w.desired;
        }
        case SMT_HEIGHT: {
            w.writeHeader(SMT_HEIGHT);
            w.writeVal<uint64_t>(cb->height > 0 ? static_cast<uint64_t>(cb->height) : 0ULL);
            return w.desired;
        }
        case SMT_LAYER_COUNT: {
            uint64_t layers = (meta && meta->layerCount > 0) ? meta->layerCount : 1ULL;
            w.writeHeader(SMT_LAYER_COUNT);
            w.writeVal<uint64_t>(layers);
            return w.desired;
        }
        case SMT_PIXEL_FORMAT_REQUESTED: {
            int32_t fmt = (meta && meta->requestedFormat != 0) ? meta->requestedFormat : cb->format;
            w.writeHeader(SMT_PIXEL_FORMAT_REQUESTED);
            w.writeVal<int32_t>(fmt);
            return w.desired;
        }
        case SMT_PIXEL_FORMAT_FOURCC: {
            w.writeHeader(SMT_PIXEL_FORMAT_FOURCC);
            w.writeVal<uint32_t>(formatToFourcc(cb->format));
            return w.desired;
        }
        case SMT_PIXEL_FORMAT_MODIFIER: {
            w.writeHeader(SMT_PIXEL_FORMAT_MODIFIER);
            w.writeVal<uint64_t>(0ULL); /* DRM_FORMAT_MOD_LINEAR */
            return w.desired;
        }
        case SMT_USAGE: {
            uint64_t usage = meta
                ? ((static_cast<uint64_t>(meta->usageHi) << 32) | meta->usageLo)
                : static_cast<uint64_t>(static_cast<uint32_t>(cb->usage));
            w.writeHeader(SMT_USAGE);
            w.writeVal<uint64_t>(usage);
            return w.desired;
        }
        case SMT_ALLOCATION_SIZE: {
            uint64_t sz = cb->bufferSize;
            if (sz == 0) {
                PlaneSpec planes[3];
                int n = buildPlaneSpecs(cb, planes);
                for (int i = 0; i < n; ++i) {
                    uint64_t end = static_cast<uint64_t>(planes[i].offsetInBytes + planes[i].totalSizeInBytes);
                    if (end > sz) sz = end;
                }
            }
            w.writeHeader(SMT_ALLOCATION_SIZE);
            w.writeVal<uint64_t>(sz);
            return w.desired;
        }
        case SMT_PROTECTED_CONTENT: {
            w.writeHeader(SMT_PROTECTED_CONTENT);
            w.writeVal<uint64_t>(0ULL);
            return w.desired;
        }
        case SMT_COMPRESSION: {
            w.writeHeader(SMT_COMPRESSION);
            w.writeExtType(kCompressionName, 0); /* NONE */
            return w.desired;
        }
        case SMT_INTERLACED: {
            w.writeHeader(SMT_INTERLACED);
            w.writeExtType(kInterlacedName, 0); /* NONE */
            return w.desired;
        }
        case SMT_CHROMA_SITING: {
            w.writeHeader(SMT_CHROMA_SITING);
            w.writeExtType(kChromaSitingName, 0); /* NONE */
            return w.desired;
        }
        case SMT_PLANE_LAYOUTS: {
            PlaneSpec planes[3];
            int n = buildPlaneSpecs(cb, planes);
            w.writeHeader(SMT_PLANE_LAYOUTS);
            w.writeVal<int64_t>(n);
            for (int i = 0; i < n; ++i) {
                const PlaneSpec& p = planes[i];
                w.writeVal<int64_t>(p.numComps);
                for (int c = 0; c < p.numComps; ++c) {
                    w.writeExtType(kPlaneCompName, p.comps[c].type);
                    w.writeVal<int64_t>(p.comps[c].offsetInBits);
                    w.writeVal<int64_t>(p.comps[c].sizeInBits);
                }
                w.writeVal<int64_t>(p.offsetInBytes);
                w.writeVal<int64_t>(p.sampleIncrementInBits);
                w.writeVal<int64_t>(p.strideInBytes);
                w.writeVal<int64_t>(p.widthInSamples);
                w.writeVal<int64_t>(p.heightInSamples);
                w.writeVal<int64_t>(p.totalSizeInBytes);
                w.writeVal<int64_t>(p.hSub);
                w.writeVal<int64_t>(p.vSub);
            }
            return w.desired;
        }
        case SMT_CROP: {
            PlaneSpec planes[3];
            int n = buildPlaneSpecs(cb, planes);
            w.writeHeader(SMT_CROP);
            w.writeVal<int64_t>(n);
            for (int i = 0; i < n; ++i) {
                w.writeVal<int32_t>(0);
                w.writeVal<int32_t>(0);
                w.writeVal<int32_t>(static_cast<int32_t>(planes[i].widthInSamples));
                w.writeVal<int32_t>(static_cast<int32_t>(planes[i].heightInSamples));
            }
            return w.desired;
        }
        case SMT_DATASPACE: {
            int32_t ds = meta ? meta->dataspace : 0;
            w.writeHeader(SMT_DATASPACE);
            w.writeVal<int32_t>(ds);
            return w.desired;
        }
        case SMT_BLEND_MODE: {
            int32_t bm = meta ? meta->blendMode : 0;
            w.writeHeader(SMT_BLEND_MODE);
            w.writeVal<int32_t>(bm);
            return w.desired;
        }
        case SMT_SMPTE2086:
        case SMT_CTA861_3:
        case SMT_SMPTE2094_40:
        case SMT_SMPTE2094_10: {
            /* Unset optional HDR metadata encodes as 0 bytes */
            return 0;
        }
        case SMT_STRIDE: {
            uint32_t stride = meta ? meta->stride : defaultStrideForCb(cb);
            w.writeHeader(SMT_STRIDE);
            w.writeVal<uint32_t>(stride);
            return w.desired;
        }
        default:
            return -AIMAPPER_ERROR_UNSUPPORTED;
    }
}

static int32_t v5_getMetadata(buffer_handle_t buffer,
                              AIMapper_MetadataType metadataType,
                              void* destBuffer, size_t destBufferSize) {
    if (!metadataType.name) return -AIMAPPER_ERROR_UNSUPPORTED;
    if (m_streq(metadataType.name, kStandardMetaName)) {
        return v5_getStandardMetadata(buffer, metadataType.value, destBuffer, destBufferSize);
    }
    return -AIMAPPER_ERROR_UNSUPPORTED;
}

static AIMapper_Error v5_setStandardMetadata(buffer_handle_t buffer,
                                             int64_t standardMetadataType,
                                             const void* metadata, size_t metadataSize) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    SvboxCbMeta* meta = svbox_cb_meta_mut(buffer);

    switch (standardMetadataType) {
        case SMT_BUFFER_ID:
        case SMT_NAME:
        case SMT_WIDTH:
        case SMT_HEIGHT:
        case SMT_LAYER_COUNT:
        case SMT_PIXEL_FORMAT_REQUESTED:
        case SMT_USAGE:
        case SMT_STRIDE:
            return AIMAPPER_ERROR_BAD_VALUE;

        case SMT_DATASPACE: {
            MetaReader r(metadata, metadataSize);
            int32_t ds = 0;
            if (!r.checkHeader(SMT_DATASPACE) || !r.readVal(&ds)) {
                return AIMAPPER_ERROR_BAD_VALUE;
            }
            if (meta) meta->dataspace = ds;
            return AIMAPPER_ERROR_NONE;
        }
        case SMT_BLEND_MODE: {
            MetaReader r(metadata, metadataSize);
            int32_t bm = 0;
            if (!r.checkHeader(SMT_BLEND_MODE) || !r.readVal(&bm)) {
                return AIMAPPER_ERROR_BAD_VALUE;
            }
            if (meta) meta->blendMode = bm;
            return AIMAPPER_ERROR_NONE;
        }
        case SMT_SMPTE2086:
        case SMT_CTA861_3:
        case SMT_SMPTE2094_40:
        case SMT_SMPTE2094_10:
            /* Accept HDR metadata updates as no-op for SDR display */
            return AIMAPPER_ERROR_NONE;

        default:
            return AIMAPPER_ERROR_UNSUPPORTED;
    }
}

static AIMapper_Error v5_setMetadata(buffer_handle_t buffer,
                                     AIMapper_MetadataType metadataType,
                                     const void* metadata, size_t metadataSize) {
    if (!metadataType.name) return AIMAPPER_ERROR_UNSUPPORTED;
    if (m_streq(metadataType.name, kStandardMetaName)) {
        return v5_setStandardMetadata(buffer, metadataType.value, metadata, metadataSize);
    }
    return AIMAPPER_ERROR_UNSUPPORTED;
}

static const AIMapper_MetadataTypeDescription kSupportedMetadata[] = {
    {{kStandardMetaName, SMT_BUFFER_ID},              nullptr, true, false, {}},
    {{kStandardMetaName, SMT_NAME},                   nullptr, true, false, {}},
    {{kStandardMetaName, SMT_WIDTH},                  nullptr, true, false, {}},
    {{kStandardMetaName, SMT_HEIGHT},                 nullptr, true, false, {}},
    {{kStandardMetaName, SMT_LAYER_COUNT},            nullptr, true, false, {}},
    {{kStandardMetaName, SMT_PIXEL_FORMAT_REQUESTED}, nullptr, true, false, {}},
    {{kStandardMetaName, SMT_PIXEL_FORMAT_FOURCC},    nullptr, true, false, {}},
    {{kStandardMetaName, SMT_PIXEL_FORMAT_MODIFIER},  nullptr, true, false, {}},
    {{kStandardMetaName, SMT_USAGE},                  nullptr, true, false, {}},
    {{kStandardMetaName, SMT_ALLOCATION_SIZE},        nullptr, true, false, {}},
    {{kStandardMetaName, SMT_PROTECTED_CONTENT},      nullptr, true, false, {}},
    {{kStandardMetaName, SMT_COMPRESSION},            nullptr, true, false, {}},
    {{kStandardMetaName, SMT_INTERLACED},             nullptr, true, false, {}},
    {{kStandardMetaName, SMT_CHROMA_SITING},          nullptr, true, false, {}},
    {{kStandardMetaName, SMT_PLANE_LAYOUTS},          nullptr, true, false, {}},
    {{kStandardMetaName, SMT_CROP},                   nullptr, true, false, {}},
    {{kStandardMetaName, SMT_DATASPACE},              nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_BLEND_MODE},             nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_SMPTE2086},              nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_CTA861_3},               nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_SMPTE2094_40},           nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_SMPTE2094_10},           nullptr, true, true,  {}},
    {{kStandardMetaName, SMT_STRIDE},                 nullptr, true, false, {}},
};

static AIMapper_Error v5_listSupportedMetadataTypes(
        const AIMapper_MetadataTypeDescription** outDescriptionList,
        size_t* outNumberOfDescriptions) {
    if (!outDescriptionList || !outNumberOfDescriptions) return AIMAPPER_ERROR_BAD_VALUE;
    *outDescriptionList = kSupportedMetadata;
    *outNumberOfDescriptions = sizeof(kSupportedMetadata) / sizeof(kSupportedMetadata[0]);
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_dumpBuffer(buffer_handle_t buffer,
                                    AIMapper_DumpBufferCallback dumpBufferCallback,
                                    void* context) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    if (!dumpBufferCallback) return AIMAPPER_ERROR_BAD_VALUE;
    uint8_t tmp[256];
    const int64_t types[] = {
        SMT_BUFFER_ID, SMT_WIDTH, SMT_HEIGHT, SMT_PIXEL_FORMAT_REQUESTED,
        SMT_USAGE, SMT_ALLOCATION_SIZE, SMT_STRIDE
    };
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); ++i) {
        int32_t sz = v5_getStandardMetadata(buffer, types[i], tmp, sizeof(tmp));
        if (sz > 0 && static_cast<size_t>(sz) <= sizeof(tmp)) {
            AIMapper_MetadataType mt{kStandardMetaName, types[i]};
            dumpBufferCallback(context, mt, tmp, static_cast<size_t>(sz));
        }
    }
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_dumpAllBuffers(AIMapper_BeginDumpBufferCallback /*beginDumpCallback*/,
                                        AIMapper_DumpBufferCallback /*dumpBufferCallback*/,
                                        void* /*context*/) {
    return AIMAPPER_ERROR_NONE;
}

static AIMapper_Error v5_getReservedRegion(buffer_handle_t buffer,
                                           void** outReservedRegion,
                                           uint64_t* outReservedSize) {
    if (!svbox_cb_from(buffer)) return AIMAPPER_ERROR_BAD_BUFFER;
    if (outReservedRegion) *outReservedRegion = nullptr;
    if (outReservedSize) *outReservedSize = 0;
    return AIMAPPER_ERROR_UNSUPPORTED;
}

static AIMapper g_mapper = {
    AIMAPPER_VERSION_5,
    {
        v5_importBuffer,
        v5_freeBuffer,
        v5_getTransportSize,
        v5_lock,
        v5_unlock,
        v5_flushLockedBuffer,
        v5_rereadLockedBuffer,
        v5_getMetadata,
        v5_getStandardMetadata,
        v5_setMetadata,
        v5_setStandardMetadata,
        v5_listSupportedMetadataTypes,
        v5_dumpBuffer,
        v5_dumpAllBuffers,
        v5_getReservedRegion,
    }
};

extern "C" {

__attribute__((visibility("default")))
uint32_t ANDROID_HAL_STABLEC_VERSION = 5;

__attribute__((visibility("default")))
AIMapper_Error AIMapper_loadIMapper(AIMapper** outImplementation) {
    if (!outImplementation) return AIMAPPER_ERROR_BAD_VALUE;
    if (!getGrallocModule()) return AIMAPPER_ERROR_UNSUPPORTED;
    *outImplementation = &g_mapper;
    return AIMAPPER_ERROR_NONE;
}

}
