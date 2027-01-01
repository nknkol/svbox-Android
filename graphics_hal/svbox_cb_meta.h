/* SPDX-License-Identifier: MIT */
/* Shared CB handle & metadata trailer definitions for svbox zero-VNDK
 * Gralloc5 (AIMapper v5 + AIDL IAllocator V2) and Composer3 HALs.
 *
 * Strictly ABI-compatible with goldfish-opengl's gralloc_old.cpp
 * (cb_handle_old_t) and hwcomposer_ranchu.cpp, while appending an optional
 * 10-word metadata trailer after cb_handle_old_t::mappedPid so Gralloc5
 * clients see exact requestedFormat, 64-bit usage, layerCount, stride,
 * bufferId, dataspace, and blendMode across Binder IPC.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct native_handle {
    int version; /* sizeof(native_handle_t) == 12 */
    int numFds;
    int numInts;
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wzero-length-array"
#endif
    int data[0];
#if defined(__clang__)
#pragma clang diagnostic pop
#endif
} native_handle_t;

typedef const native_handle_t* buffer_handle_t;

/* Exact layout of cb_handle_old_t from gralloc_cb_bp.h + gralloc_old.cpp */
enum : uint32_t {
    SVBOX_CB_MAGIC_MASK     = 0xFFFFFFF0u,
    SVBOX_CB_MAGIC_BASE     = 0xABFABFA0u,
    SVBOX_CB_MAGIC_OLD      = 0xABFABFA1u,
    SVBOX_CB_META_MAGIC     = 0x53564258u, /* "SVBX" */
};

enum {
    SVBOX_CB_OLD_WORDS      = 21, /* bufferFd + refcountFd + 19 ints */
    SVBOX_CB_META_WORDS     = 10,
    SVBOX_CB_TOTAL_WORDS    = SVBOX_CB_OLD_WORDS + SVBOX_CB_META_WORDS, /* 31 */
};

typedef struct SvboxCbOld {
    native_handle_t base;
    /* data[0..1] (fds: 1 or 2 valid fds) */
    int32_t  bufferFd;              /* data[0] */
    int32_t  hostHandleRefCountFd;  /* data[1] */
    /* data[2..20] (19 ints) */
    uint32_t magic;                 /* data[2] */
    uint32_t hostHandle;            /* data[3] */
    int32_t  usage;                 /* data[4] */
    int32_t  width;                 /* data[5] */
    int32_t  height;                /* data[6] */
    int32_t  format;                /* data[7] */
    int32_t  glFormat;              /* data[8] */
    int32_t  glType;                /* data[9] */
    uint32_t bufferSize;            /* data[10] */
    uint32_t bufferPtrLo;           /* data[11] */
    uint32_t bufferPtrHi;           /* data[12] */
    uint32_t mmapedOffsetLo;        /* data[13] */
    uint32_t mmapedOffsetHi;        /* data[14] */
    int32_t  lockedLeft;            /* data[15] */
    int32_t  lockedTop;             /* data[16] */
    int32_t  lockedWidth;           /* data[17] */
    int32_t  lockedHeight;          /* data[18] */
    int32_t  ashmemBasePid;         /* data[19] */
    int32_t  mappedPid;             /* data[20] */
} SvboxCbOld;

typedef struct SvboxCbMeta {
    uint32_t magic;                 /* data[21] == SVBOX_CB_META_MAGIC */
    int32_t  requestedFormat;       /* data[22] original PixelFormat */
    uint32_t layerCount;            /* data[23] */
    uint32_t usageLo;               /* data[24] low 32 bits of 64-bit BufferUsage */
    uint32_t usageHi;               /* data[25] high 32 bits of 64-bit BufferUsage */
    uint32_t stride;                /* data[26] pixel stride matching AllocationResult::stride */
    uint32_t bufferIdLo;            /* data[27] */
    uint32_t bufferIdHi;            /* data[28] */
    int32_t  dataspace;             /* data[29] mutable Dataspace */
    int32_t  blendMode;             /* data[30] mutable BlendMode */
} SvboxCbMeta;

/* Android HAL pixel formats */
enum {
    SVBOX_FMT_UNSPECIFIED            = 0,
    SVBOX_FMT_RGBA_8888              = 1,
    SVBOX_FMT_RGBX_8888              = 2,
    SVBOX_FMT_RGB_888                = 3,
    SVBOX_FMT_RGB_565                = 4,
    SVBOX_FMT_BGRA_8888              = 5,
    SVBOX_FMT_YCrCb_420_SP           = 17,   /* 0x11 NV21 */
    SVBOX_FMT_RGBA_FP16              = 22,   /* 0x16 */
    SVBOX_FMT_RAW16                  = 32,   /* 0x20 */
    SVBOX_FMT_BLOB                   = 33,   /* 0x21 */
    SVBOX_FMT_IMPLEMENTATION_DEFINED = 34,   /* 0x22 */
    SVBOX_FMT_YCbCr_420_888          = 35,   /* 0x23 */
    SVBOX_FMT_RGBA_1010102           = 43,   /* 0x2B */
    SVBOX_FMT_Y16                    = 0x20363159,
    SVBOX_FMT_YV12                   = 0x32315659,
};

/* Gralloc 0.x usage bits */
enum {
    SVBOX_USAGE_SW_READ_RARELY       = 0x00000002u,
    SVBOX_USAGE_SW_READ_OFTEN        = 0x00000003u,
    SVBOX_USAGE_SW_READ_MASK         = 0x0000000Fu,
    SVBOX_USAGE_SW_WRITE_RARELY      = 0x00000020u,
    SVBOX_USAGE_SW_WRITE_OFTEN       = 0x00000030u,
    SVBOX_USAGE_SW_WRITE_MASK        = 0x000000F0u,
    SVBOX_USAGE_HW_TEXTURE           = 0x00000100u,
    SVBOX_USAGE_HW_RENDER            = 0x00000200u,
    SVBOX_USAGE_HW_2D                = 0x00000400u,
    SVBOX_USAGE_HW_COMPOSER          = 0x00000800u,
    SVBOX_USAGE_HW_FB                = 0x00001000u,
    SVBOX_USAGE_PROTECTED            = 0x00004000u,
    SVBOX_USAGE_HW_VIDEO_ENCODER     = 0x00010000u,
    SVBOX_USAGE_HW_CAMERA_WRITE      = 0x00020000u,
    SVBOX_USAGE_HW_CAMERA_READ       = 0x00040000u,
};

/* Minimal libhardware ABI structs for loading gralloc.ranchu.so & hwcomposer.ranchu.so */
struct hw_module_t;
struct hw_device_t;

typedef struct hw_module_methods_t {
    int (*open)(const struct hw_module_t* module, const char* id,
                struct hw_device_t** device);
} hw_module_methods_t;

typedef struct hw_module_t {
    uint32_t tag;
    uint16_t module_api_version;
    uint16_t hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    struct hw_module_methods_t* methods;
    void* dso;
    uint64_t reserved[32 - 7];
} hw_module_t;

typedef struct hw_device_t {
    uint32_t tag;
    uint32_t version;
    struct hw_module_t* module;
    uint64_t reserved[12];
    int (*close)(struct hw_device_t* device);
} hw_device_t;

struct android_ycbcr {
    void*  y;
    void*  cb;
    void*  cr;
    size_t ystride;
    size_t cstride;
    size_t chroma_step;
    uint32_t reserved[8];
};

typedef struct gralloc_module_t {
    hw_module_t common;
    int (*registerBuffer)(struct gralloc_module_t const* module, buffer_handle_t handle);
    int (*unregisterBuffer)(struct gralloc_module_t const* module, buffer_handle_t handle);
    int (*lock)(struct gralloc_module_t const* module, buffer_handle_t handle,
                int usage, int l, int t, int w, int h, void** vaddr);
    int (*unlock)(struct gralloc_module_t const* module, buffer_handle_t handle);
    int (*perform)(struct gralloc_module_t const* module, int operation, ...);
    int (*lock_ycbcr)(struct gralloc_module_t const* module, buffer_handle_t handle,
                      int usage, int l, int t, int w, int h, struct android_ycbcr* ycbcr);
    int (*lockAsync)(struct gralloc_module_t const* module, buffer_handle_t handle,
                     int usage, int l, int t, int w, int h, void** vaddr, int fenceFd);
    int (*unlockAsync)(struct gralloc_module_t const* module, buffer_handle_t handle,
                       int* fenceFd);
    int (*lockAsync_ycbcr)(struct gralloc_module_t const* module, buffer_handle_t handle,
                           int usage, int l, int t, int w, int h,
                           struct android_ycbcr* ycbcr, int fenceFd);
    int32_t (*getTransportSize)(struct gralloc_module_t const* module,
                                buffer_handle_t handle, uint32_t* outNumFds,
                                uint32_t* outNumInts);
    int32_t (*validateBufferSize)(struct gralloc_module_t const* device,
                                  buffer_handle_t handle, uint32_t w, uint32_t h,
                                  int32_t format, int usage, uint32_t stride);
    void* reserved_proc[1];
} gralloc_module_t;

typedef struct alloc_device_t {
    hw_device_t common;
    int (*alloc)(struct alloc_device_t* dev, int w, int h, int format, int usage,
                 buffer_handle_t* handle, int* stride);
    int (*free)(struct alloc_device_t* dev, buffer_handle_t handle);
    void (*dump)(struct alloc_device_t* dev, char* buff, int buff_len);
    void* reserved_proc[7];
} alloc_device_t;

static inline const SvboxCbOld* svbox_cb_from(buffer_handle_t h) {
    if (!h) return NULL;
    if (h->version != (int)sizeof(native_handle_t)) return NULL;
    if (h->numFds < 0 || h->numInts < 0) return NULL;
    if (h->numFds + h->numInts < SVBOX_CB_OLD_WORDS) return NULL;
    const SvboxCbOld* cb = (const SvboxCbOld*)h;
    if ((cb->magic & SVBOX_CB_MAGIC_MASK) != SVBOX_CB_MAGIC_BASE) return NULL;
    return cb;
}

static inline SvboxCbMeta* svbox_cb_meta_mut(buffer_handle_t h) {
    if (!h) return NULL;
    if (h->numFds + h->numInts < SVBOX_CB_TOTAL_WORDS) return NULL;
    SvboxCbMeta* meta = (SvboxCbMeta*)(&((native_handle_t*)h)->data[SVBOX_CB_OLD_WORDS]);
    if (meta->magic != SVBOX_CB_META_MAGIC) return NULL;
    return meta;
}

static inline const SvboxCbMeta* svbox_cb_meta(buffer_handle_t h) {
    return svbox_cb_meta_mut(h);
}

#ifdef __cplusplus
}
#endif
