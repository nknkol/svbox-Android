/* SPDX-License-Identifier: MIT */
/* svbox-allocator-service: Freestanding zero-VNDK Android 14-17 AIDL V2
 * Graphics Allocator HAL (android.hardware.graphics.allocator.IAllocator/default)
 * backed by svbox gfxstream's gralloc.ranchu.so.
 *
 * Built freestanding (-nostdlib) against Bionic libc.so + libdl.so only;
 * dynamically loads libbinder_ndk.so and /vendor/lib64/hw/gralloc.ranchu.so.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "svbox_cb_meta.h"

extern "C" {
void* dlopen(const char* filename, int flags);
void* dlsym(void* handle, const char* symbol);
const char* dlerror(void);
void* malloc(size_t sz);
void  free(void* p);
int   sched_yield(void);
}

#define RTLD_NOW_    0x0002
#define RTLD_LOCAL_  0x0000

#define NR_write      64
#define NR_exit_group 94
#define NR_nanosleep  101

static inline long sys6(long nr, long a0, long a1, long a2, long a3, long a4, long a5) {
    register long x8 __asm__("x8") = nr;
    register long x0 __asm__("x0") = a0;
    register long x1 __asm__("x1") = a1;
    register long x2 __asm__("x2") = a2;
    register long x3 __asm__("x3") = a3;
    register long x4 __asm__("x4") = a4;
    register long x5 __asm__("x5") = a5;
    __asm__ volatile("svc #0"
                     : "+r"(x0)
                     : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5)
                     : "memory");
    return x0;
}

static size_t cstrlen(const char* s) {
    size_t n = 0;
    while (s && s[n]) ++n;
    return n;
}

static void log_str(const char* s) {
    if (!s) return;
    sys6(NR_write, 2, reinterpret_cast<long>(s), static_cast<long>(cstrlen(s)), 0, 0, 0);
}

static void log_i64(int64_t v) {
    char buf[32];
    int pos = 0;
    uint64_t u;
    if (v < 0) {
        buf[pos++] = '-';
        u = static_cast<uint64_t>(-(v + 1)) + 1ULL;
    } else {
        u = static_cast<uint64_t>(v);
    }
    char rev[24];
    int r = 0;
    do { rev[r++] = static_cast<char>('0' + (u % 10ULL)); u /= 10ULL; } while (u);
    while (r > 0) buf[pos++] = rev[--r];
    sys6(NR_write, 2, reinterpret_cast<long>(buf), pos, 0, 0, 0);
}

static void sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct { int64_t sec; int64_t nsec; } req = { ms / 1000LL, (ms % 1000LL) * 1000000LL };
    sys6(NR_nanosleep, reinterpret_cast<long>(&req), 0, 0, 0, 0, 0);
}

/* ============================================================================
 * libbinder_ndk.so C ABI
 * ============================================================================ */

struct AIBinder;
struct AIBinder_Class;
struct AParcel;
struct AStatus;
using binder_status_t = int32_t;
using transaction_code_t = uint32_t;

using FnOnCreate   = void* (*)(void*);
using FnOnDestroy  = void (*)(void*);
using FnOnTransact = binder_status_t (*)(AIBinder*, transaction_code_t, const AParcel*, AParcel*);
using FnByteAlloc  = bool (*)(void*, int32_t, int8_t**);

struct BinderApi {
    AIBinder_Class* (*classDefine)(const char*, FnOnCreate, FnOnDestroy, FnOnTransact) = nullptr;
    AIBinder*       (*binderNew)(const AIBinder_Class*, void*) = nullptr;
    void            (*decStrong)(AIBinder*) = nullptr;
    void            (*markVintf)(AIBinder*) = nullptr;
    binder_status_t (*addService)(AIBinder*, const char*) = nullptr;
    void            (*setMaxThreads)(uint32_t) = nullptr;
    void            (*startPool)() = nullptr;
    void            (*joinPool)() = nullptr;

    int32_t         (*getPos)(const AParcel*) = nullptr;
    binder_status_t (*setPos)(const AParcel*, int32_t) = nullptr;
    binder_status_t (*readInt32)(const AParcel*, int32_t*) = nullptr;
    binder_status_t (*readInt64)(const AParcel*, int64_t*) = nullptr;
    binder_status_t (*readByteArray)(const AParcel*, void*, FnByteAlloc) = nullptr;

    binder_status_t (*writeInt32)(AParcel*, int32_t) = nullptr;
    binder_status_t (*writeInt32Array)(AParcel*, const int32_t*, int32_t) = nullptr;
    binder_status_t (*writeBool)(AParcel*, bool) = nullptr;
    binder_status_t (*writeString)(AParcel*, const char*, int32_t) = nullptr;
    binder_status_t (*writePfd)(AParcel*, int) = nullptr;

    AStatus*        (*statusNewOk)() = nullptr;
    AStatus*        (*statusFromSSE)(int32_t) = nullptr;
    binder_status_t (*writeStatusHeader)(AParcel*, const AStatus*) = nullptr;
    void            (*statusDelete)(AStatus*) = nullptr;
};
static BinderApi g_b;

static bool loadBinderApi() {
    void* h = dlopen("libbinder_ndk.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!h) h = dlopen("/system/lib64/libbinder_ndk.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!h) {
        log_str("svbox-allocator: dlopen(libbinder_ndk.so) failed\n");
        return false;
    }
#define LOAD_SYM(field, sym) \
    g_b.field = reinterpret_cast<decltype(g_b.field)>(dlsym(h, sym)); \
    if (!g_b.field) { log_str("svbox-allocator: missing symbol " sym "\n"); return false; }

    LOAD_SYM(classDefine,       "AIBinder_Class_define");
    LOAD_SYM(binderNew,         "AIBinder_new");
    LOAD_SYM(decStrong,         "AIBinder_decStrong");
    LOAD_SYM(markVintf,         "AIBinder_markVintfStability");
    LOAD_SYM(addService,        "AServiceManager_addService");
    LOAD_SYM(setMaxThreads,     "ABinderProcess_setThreadPoolMaxThreadCount");
    LOAD_SYM(startPool,         "ABinderProcess_startThreadPool");
    LOAD_SYM(joinPool,          "ABinderProcess_joinThreadPool");
    LOAD_SYM(getPos,            "AParcel_getDataPosition");
    LOAD_SYM(setPos,            "AParcel_setDataPosition");
    LOAD_SYM(readInt32,         "AParcel_readInt32");
    LOAD_SYM(readInt64,         "AParcel_readInt64");
    LOAD_SYM(readByteArray,     "AParcel_readByteArray");
    LOAD_SYM(writeInt32,        "AParcel_writeInt32");
    LOAD_SYM(writeInt32Array,   "AParcel_writeInt32Array");
    LOAD_SYM(writeBool,         "AParcel_writeBool");
    LOAD_SYM(writeString,       "AParcel_writeString");
    LOAD_SYM(writePfd,          "AParcel_writeParcelFileDescriptor");
    LOAD_SYM(statusNewOk,       "AStatus_newOk");
    LOAD_SYM(statusFromSSE,     "AStatus_fromServiceSpecificError");
    LOAD_SYM(writeStatusHeader, "AParcel_writeStatusHeader");
    LOAD_SYM(statusDelete,      "AStatus_delete");
#undef LOAD_SYM
    return true;
}

static binder_status_t writeStatusOk(AParcel* out) {
    AStatus* st = g_b.statusNewOk();
    binder_status_t rc = g_b.writeStatusHeader(out, st);
    g_b.statusDelete(st);
    return rc;
}

static binder_status_t writeStatusSse(AParcel* out, int32_t err) {
    AStatus* st = g_b.statusFromSSE(err);
    binder_status_t rc = g_b.writeStatusHeader(out, st);
    g_b.statusDelete(st);
    return rc;
}

/* ============================================================================
 * Gralloc backend (gralloc.ranchu.so)
 * ============================================================================ */

static alloc_device_t* g_allocDev = nullptr;
static volatile int    g_allocLock = 0;
static uint64_t        g_nextBufferId = 1;

static inline void alloc_lock() {
    while (__atomic_exchange_n(&g_allocLock, 1, __ATOMIC_ACQUIRE) != 0) sched_yield();
}
static inline void alloc_unlock() {
    __atomic_store_n(&g_allocLock, 0, __ATOMIC_RELEASE);
}

static bool initGrallocBackend() {
    void* so = dlopen("gralloc.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!so) so = dlopen("/vendor/lib64/hw/gralloc.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!so) {
        log_str("svbox-allocator: dlopen(gralloc.ranchu.so) failed: ");
        const char* err = dlerror();
        log_str(err ? err : "unknown");
        log_str("\n");
        return false;
    }
    const hw_module_t* mod = static_cast<const hw_module_t*>(dlsym(so, "HMI"));
    if (!mod || !mod->methods || !mod->methods->open) {
        log_str("svbox-allocator: gralloc.ranchu.so missing HMI\n");
        return false;
    }
    hw_device_t* dev = nullptr;
    int rc = mod->methods->open(mod, "gpu0", &dev);
    if (rc != 0 || !dev) {
        log_str("svbox-allocator: gralloc_open failed rc=");
        log_i64(rc);
        log_str("\n");
        return false;
    }
    g_allocDev = reinterpret_cast<alloc_device_t*>(dev);
    return true;
}

/* ============================================================================
 * AIDL IAllocator V2 parcelable helpers
 * ============================================================================ */

static constexpr char kIAllocatorDesc[] = "android.hardware.graphics.allocator.IAllocator";
static constexpr char kIAllocatorInst[] = "android.hardware.graphics.allocator.IAllocator/default";
static constexpr int32_t kIAllocatorVersion = 2;
static constexpr char kIAllocatorHash[] = "9499fec09c544e9de5be3c87125721600f8ade66";

enum AllocError : int32_t {
    ALLOC_ERR_BAD_DESCRIPTOR = 1,
    ALLOC_ERR_NO_RESOURCES   = 5,
    ALLOC_ERR_UNSUPPORTED    = 7,
};

struct BufferDescInfo {
    int8_t   name[128];
    int32_t  width;
    int32_t  height;
    int32_t  layerCount;
    int32_t  format;
    uint64_t usage;
    int64_t  reservedSize;
};

static bool fixedNameAlloc(void* data, int32_t len, int8_t** outBuf) {
    if (len < 0) return false;
    if (len == 0) {
        *outBuf = nullptr;
        return true;
    }
    /* BufferDescriptorInfo.name is byte[128]; allocate temporary if len > 128 */
    if (len <= 128) {
        *outBuf = static_cast<int8_t*>(data);
        return true;
    }
    return false;
}

static bool readBufferDescriptorInfo(const AParcel* in, BufferDescInfo* out) {
    for (int i = 0; i < 128; ++i) out->name[i] = 0;
    out->width = 0;
    out->height = 0;
    out->layerCount = 1;
    out->format = 0;
    out->usage = 0;
    out->reservedSize = 0;

    int32_t startPos = g_b.getPos(in);
    int32_t parcelSize = 0;
    if (g_b.readInt32(in, &parcelSize) != 0 || parcelSize < 4) return false;
    int32_t endPos = startPos + parcelSize;

    auto more = [&]() { return g_b.getPos(in) < endPos; };

    if (more()) {
        if (g_b.readByteArray(in, out->name, fixedNameAlloc) != 0) return false;
    }
    if (more()) {
        if (g_b.readInt32(in, &out->width) != 0) return false;
    }
    if (more()) {
        if (g_b.readInt32(in, &out->height) != 0) return false;
    }
    if (more()) {
        if (g_b.readInt32(in, &out->layerCount) != 0) return false;
    }
    if (more()) {
        if (g_b.readInt32(in, &out->format) != 0) return false;
    }
    if (more()) {
        int64_t u = 0;
        if (g_b.readInt64(in, &u) != 0) return false;
        out->usage = static_cast<uint64_t>(u);
    }
    if (more()) {
        if (g_b.readInt64(in, &out->reservedSize) != 0) return false;
    }
    /* Skip additionalOptions (and any future A15+ fields) safely */
    g_b.setPos(in, endPos);
    return true;
}

static int32_t resolveGrallocFormat(int32_t reqFormat, uint64_t usage) {
    if (reqFormat == SVBOX_FMT_IMPLEMENTATION_DEFINED) {
        if ((usage & SVBOX_USAGE_HW_CAMERA_WRITE) && (usage & SVBOX_USAGE_HW_VIDEO_ENCODER)) {
            return SVBOX_FMT_YCrCb_420_SP;
        }
        if ((usage & SVBOX_USAGE_HW_VIDEO_ENCODER) &&
            !(usage & (SVBOX_USAGE_HW_TEXTURE | SVBOX_USAGE_HW_RENDER | SVBOX_USAGE_HW_COMPOSER))) {
            return SVBOX_FMT_YCrCb_420_SP;
        }
        return SVBOX_FMT_RGBA_8888;
    }
    return reqFormat;
}

static bool isDescriptorSupported(const BufferDescInfo& d) {
    if (d.width <= 0 || d.height <= 0) return false;
    if (d.layerCount != 1) return false;
    if (d.usage & SVBOX_USAGE_PROTECTED) return false;
    if (d.reservedSize > 0) return false;

    int32_t fmt = resolveGrallocFormat(d.format, d.usage);
    switch (fmt) {
        case SVBOX_FMT_RGBA_8888:
        case SVBOX_FMT_RGBX_8888:
        case SVBOX_FMT_BGRA_8888:
        case SVBOX_FMT_RGB_565:
        case SVBOX_FMT_RGBA_FP16:
        case SVBOX_FMT_RGBA_1010102:
        case SVBOX_FMT_BLOB:
        case SVBOX_FMT_YV12:
        case SVBOX_FMT_YCbCr_420_888:
        case SVBOX_FMT_YCrCb_420_SP:
            return true;
        case SVBOX_FMT_RGB_888: {
            const uint64_t hwMask = SVBOX_USAGE_HW_TEXTURE | SVBOX_USAGE_HW_RENDER |
                                    SVBOX_USAGE_HW_2D | SVBOX_USAGE_HW_COMPOSER |
                                    SVBOX_USAGE_HW_FB;
            return (d.usage & hwMask) == 0;
        }
        case SVBOX_FMT_RAW16:
        case SVBOX_FMT_Y16: {
            bool rOk = (d.usage & (SVBOX_USAGE_SW_READ_MASK | SVBOX_USAGE_HW_CAMERA_READ)) != 0;
            bool wOk = (d.usage & (SVBOX_USAGE_SW_WRITE_MASK | SVBOX_USAGE_HW_CAMERA_WRITE)) != 0;
            return rOk && wOk;
        }
        default:
            return false;
    }
}

static binder_status_t writeNativeHandleWithMeta(AParcel* out,
                                                 const native_handle_t* h,
                                                 const SvboxCbMeta& meta) {
    int32_t startPos = g_b.getPos(out);
    if (g_b.writeInt32(out, 0) != 0) return -1;

    /* fds: ParcelFileDescriptor[] */
    if (g_b.writeInt32(out, h->numFds) != 0) return -1;
    for (int i = 0; i < h->numFds; ++i) {
        if (g_b.writePfd(out, h->data[i]) != 0) return -1;
    }

    /* ints: original ints + SvboxCbMeta trailer (10 ints) */
    int32_t combinedInts[128];
    const int baseInts = h->numInts;
    if (baseInts < 0 || baseInts + SVBOX_CB_META_WORDS > 128) return -1;
    for (int i = 0; i < baseInts; ++i) {
        combinedInts[i] = h->data[h->numFds + i];
    }
    const int32_t* metaWords = reinterpret_cast<const int32_t*>(&meta);
    for (int i = 0; i < SVBOX_CB_META_WORDS; ++i) {
        combinedInts[baseInts + i] = metaWords[i];
    }
    if (g_b.writeInt32Array(out, combinedInts, baseInts + SVBOX_CB_META_WORDS) != 0) return -1;

    int32_t endPos = g_b.getPos(out);
    g_b.setPos(out, startPos);
    g_b.writeInt32(out, endPos - startPos);
    g_b.setPos(out, endPos);
    return 0;
}

/* ============================================================================
 * IAllocator transaction handler
 * ============================================================================ */

enum AllocatorTx : uint32_t {
    TX_ALLOCATE              = 1,
    TX_ALLOCATE2             = 2,
    TX_IS_SUPPORTED          = 3,
    TX_GET_IMAPPER_SUFFIX    = 4,
    TX_GET_INTERFACE_HASH    = 16777214,
    TX_GET_INTERFACE_VERSION = 16777215,
};

static void* onCreate(void* args) { return args; }
static void  onDestroy(void*) {}

static binder_status_t onTransact(AIBinder*, transaction_code_t code,
                                  const AParcel* in, AParcel* out) {
    switch (code) {
        case TX_GET_INTERFACE_VERSION: {
            writeStatusOk(out);
            return g_b.writeInt32(out, kIAllocatorVersion);
        }
        case TX_GET_INTERFACE_HASH: {
            writeStatusOk(out);
            return g_b.writeString(out, kIAllocatorHash, 40);
        }
        case TX_GET_IMAPPER_SUFFIX: {
            writeStatusOk(out);
            return g_b.writeString(out, "ranchu", 6);
        }
        case TX_ALLOCATE: {
            /* Deprecated HIDL-descriptor allocate(); Gralloc5 uses allocate2(). */
            return writeStatusSse(out, ALLOC_ERR_UNSUPPORTED);
        }
        case TX_IS_SUPPORTED: {
            int32_t nonNull = 0;
            if (g_b.readInt32(in, &nonNull) != 0 || nonNull == 0) {
                writeStatusOk(out);
                return g_b.writeBool(out, false);
            }
            BufferDescInfo desc{};
            bool ok = readBufferDescriptorInfo(in, &desc) && isDescriptorSupported(desc);
            writeStatusOk(out);
            return g_b.writeBool(out, ok);
        }
        case TX_ALLOCATE2: {
            int32_t nonNull = 0;
            if (g_b.readInt32(in, &nonNull) != 0 || nonNull == 0) {
                return writeStatusSse(out, ALLOC_ERR_BAD_DESCRIPTOR);
            }
            BufferDescInfo desc{};
            if (!readBufferDescriptorInfo(in, &desc)) {
                return writeStatusSse(out, ALLOC_ERR_BAD_DESCRIPTOR);
            }
            int32_t count = 0;
            if (g_b.readInt32(in, &count) != 0 || count <= 0 || count > 64) {
                return writeStatusSse(out, ALLOC_ERR_BAD_DESCRIPTOR);
            }
            if (!isDescriptorSupported(desc)) {
                return writeStatusSse(out, ALLOC_ERR_UNSUPPORTED);
            }

            int32_t grallocFmt = resolveGrallocFormat(desc.format, desc.usage);
            int grallocUsage = static_cast<int>(desc.usage & 0xFFFFFFFFULL);
            if (grallocFmt == SVBOX_FMT_BLOB && (grallocUsage & SVBOX_USAGE_SW_READ_MASK) == 0) {
                /* gralloc_old rejects BLOB without SW_READ; add SW_READ_RARELY */
                grallocUsage |= SVBOX_USAGE_SW_READ_RARELY;
            }

            buffer_handle_t handles[64];
            uint64_t bufIds[64];
            int stride = 0;
            int allocated = 0;

            alloc_lock();
            for (int i = 0; i < count; ++i) {
                buffer_handle_t h = nullptr;
                int s = 0;
                int rc = g_allocDev->alloc(g_allocDev, desc.width, desc.height,
                                           grallocFmt, grallocUsage, &h, &s);
                if (rc != 0 || !h) {
                    for (int j = 0; j < allocated; ++j) {
                        g_allocDev->free(g_allocDev, handles[j]);
                    }
                    alloc_unlock();
                    log_str("svbox-allocator: alloc failed fmt=");
                    log_i64(desc.format);
                    log_str(" w="); log_i64(desc.width);
                    log_str(" h="); log_i64(desc.height);
                    log_str(" rc="); log_i64(rc);
                    log_str("\n");
                    return writeStatusSse(out, ALLOC_ERR_NO_RESOURCES);
                }
                handles[allocated] = h;
                bufIds[allocated] = g_nextBufferId++;
                stride = s;
                ++allocated;
            }
            alloc_unlock();

            /* Serialize AllocationResult into reply AParcel (AParcel_writePfd dup's FDs) */
            writeStatusOk(out);
            /* non-null AllocationResult */
            g_b.writeInt32(out, 1);
            int32_t resStart = g_b.getPos(out);
            g_b.writeInt32(out, 0); /* parcelable size placeholder */

            g_b.writeInt32(out, stride);
            g_b.writeInt32(out, allocated); /* buffers[] length */
            for (int i = 0; i < allocated; ++i) {
                SvboxCbMeta meta{};
                meta.magic = SVBOX_CB_META_MAGIC;
                meta.requestedFormat = desc.format;
                meta.layerCount = static_cast<uint32_t>(desc.layerCount > 0 ? desc.layerCount : 1);
                meta.usageLo = static_cast<uint32_t>(desc.usage & 0xFFFFFFFFULL);
                meta.usageHi = static_cast<uint32_t>(desc.usage >> 32);
                meta.stride = static_cast<uint32_t>(stride);
                meta.bufferIdLo = static_cast<uint32_t>(bufIds[i] & 0xFFFFFFFFULL);
                meta.bufferIdHi = static_cast<uint32_t>(bufIds[i] >> 32);
                meta.dataspace = 0;
                meta.blendMode = 0;

                g_b.writeInt32(out, 1); /* non-null NativeHandle */
                writeNativeHandleWithMeta(out, handles[i], meta);
            }

            int32_t resEnd = g_b.getPos(out);
            g_b.setPos(out, resStart);
            g_b.writeInt32(out, resEnd - resStart);
            g_b.setPos(out, resEnd);

            /* Free allocator-side copies (Parcel holds dup'd bufferFd + refcount pipe fd) */
            alloc_lock();
            for (int i = 0; i < allocated; ++i) {
                g_allocDev->free(g_allocDev, handles[i]);
            }
            alloc_unlock();
            return 0;
        }
        default:
            return -38; /* STATUS_UNKNOWN_TRANSACTION */
    }
}

extern "C" int main_entry() {
    log_str("svbox-allocator: starting AIDL IAllocator V2 service\n");
    if (!loadBinderApi()) return 1;
    bool grallocOk = false;
    for (int attempt = 0; attempt < 50; ++attempt) {
        if (initGrallocBackend()) {
            grallocOk = true;
            break;
        }
        sleep_ms(100);
    }
    if (!grallocOk) return 2;

    g_b.setMaxThreads(4);
    g_b.startPool();

    AIBinder_Class* cls = g_b.classDefine(kIAllocatorDesc, onCreate, onDestroy, onTransact);
    if (!cls) {
        log_str("svbox-allocator: AIBinder_Class_define failed\n");
        return 3;
    }
    AIBinder* binder = g_b.binderNew(cls, nullptr);
    if (!binder) {
        log_str("svbox-allocator: AIBinder_new failed\n");
        return 4;
    }
    g_b.markVintf(binder);

    binder_status_t st = -1;
    for (int attempt = 0; attempt < 50; ++attempt) {
        st = g_b.addService(binder, kIAllocatorInst);
        if (st == 0) break;
        sleep_ms(100);
    }
    if (st != 0) {
        log_str("svbox-allocator: addService failed st=");
        log_i64(st);
        log_str("\n");
        g_b.decStrong(binder);
        return 5;
    }

    log_str("svbox-allocator: registered ");
    log_str(kIAllocatorInst);
    log_str("\n");
    g_b.joinPool();
    return 0;
}

extern "C" void _start() {
    int rc = main_entry();
    sys6(NR_exit_group, rc, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
