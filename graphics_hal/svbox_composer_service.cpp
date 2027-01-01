/* SPDX-License-Identifier: MIT */
/* svbox-composer-service: Freestanding zero-VNDK Android 14-17 AIDL V2
 * Graphics Composer3 HAL (android.hardware.graphics.composer3.IComposer/default)
 * wrapping svbox gfxstream's hwcomposer.ranchu.so (HWC2).
 *
 * Built freestanding (-nostdlib) against Bionic libc.so + libdl.so only;
 * dynamically loads libbinder_ndk.so and /vendor/lib64/hw/hwcomposer.ranchu.so.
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
int   close(int fd);
int   sched_yield(void);
}

#define RTLD_NOW_    0x0002
#define RTLD_LOCAL_  0x0000

#define NR_write         64
#define NR_exit_group    94
#define NR_nanosleep     101
#define NR_clock_gettime 113
#define CLOCK_MONOTONIC_ 1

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

static int64_t monotonic_ns() {
    struct { int64_t sec; int64_t nsec; } ts = {0, 0};
    sys6(NR_clock_gettime, CLOCK_MONOTONIC_, reinterpret_cast<long>(&ts), 0, 0, 0, 0);
    return ts.sec * 1000000000LL + ts.nsec;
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
using FnInt32Alloc = bool (*)(void*, int32_t, int32_t**);

#define FLAG_ONEWAY_ 1u

struct BinderApi {
    AIBinder_Class* (*classDefine)(const char*, FnOnCreate, FnOnDestroy, FnOnTransact) = nullptr;
    bool            (*associateClass)(AIBinder*, const AIBinder_Class*) = nullptr;
    AIBinder*       (*binderNew)(const AIBinder_Class*, void*) = nullptr;
    void*           (*getUserData)(AIBinder*) = nullptr;
    void            (*incStrong)(AIBinder*) = nullptr;
    void            (*decStrong)(AIBinder*) = nullptr;
    void            (*markVintf)(AIBinder*) = nullptr;
    binder_status_t (*prepareTx)(AIBinder*, AParcel**) = nullptr;
    binder_status_t (*transact)(AIBinder*, transaction_code_t, AParcel**, AParcel**, uint32_t) = nullptr;
    void            (*parcelDelete)(AParcel*) = nullptr;
    binder_status_t (*addService)(AIBinder*, const char*) = nullptr;
    void            (*setMaxThreads)(uint32_t) = nullptr;
    void            (*startPool)() = nullptr;
    void            (*joinPool)() = nullptr;

    int32_t         (*getPos)(const AParcel*) = nullptr;
    binder_status_t (*setPos)(const AParcel*, int32_t) = nullptr;
    binder_status_t (*readInt32)(const AParcel*, int32_t*) = nullptr;
    binder_status_t (*readInt64)(const AParcel*, int64_t*) = nullptr;
    binder_status_t (*readBool)(const AParcel*, bool*) = nullptr;
    binder_status_t (*readFloat)(const AParcel*, float*) = nullptr;
    binder_status_t (*readInt32Array)(const AParcel*, void*, FnInt32Alloc) = nullptr;
    binder_status_t (*readStrongBinder)(const AParcel*, AIBinder**) = nullptr;
    binder_status_t (*readPfd)(const AParcel*, int*) = nullptr;

    binder_status_t (*writeInt32)(AParcel*, int32_t) = nullptr;
    binder_status_t (*writeInt64)(AParcel*, int64_t) = nullptr;
    binder_status_t (*writeBool)(AParcel*, bool) = nullptr;
    binder_status_t (*writeFloat)(AParcel*, float) = nullptr;
    binder_status_t (*writeString)(AParcel*, const char*, int32_t) = nullptr;
    binder_status_t (*writeByteArray)(AParcel*, const int8_t*, int32_t) = nullptr;
    binder_status_t (*writeInt32Array)(AParcel*, const int32_t*, int32_t) = nullptr;
    binder_status_t (*writeFloatArray)(AParcel*, const float*, int32_t) = nullptr;
    binder_status_t (*writeStrongBinder)(AParcel*, AIBinder*) = nullptr;
    binder_status_t (*writePfd)(AParcel*, int) = nullptr;

    AStatus*        (*statusNewOk)() = nullptr;
    AStatus*        (*statusFromSSE)(int32_t) = nullptr;
    binder_status_t (*writeStatusHeader)(AParcel*, const AStatus*) = nullptr;
    binder_status_t (*readStatusHeader)(const AParcel*, AStatus**) = nullptr;
    void            (*statusDelete)(AStatus*) = nullptr;
};
static BinderApi g_b;

static bool loadBinderApi() {
    void* h = dlopen("libbinder_ndk.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!h) h = dlopen("/system/lib64/libbinder_ndk.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!h) {
        log_str("svbox-composer: dlopen(libbinder_ndk.so) failed\n");
        return false;
    }
#define LOAD_SYM(field, sym) \
    g_b.field = reinterpret_cast<decltype(g_b.field)>(dlsym(h, sym)); \
    if (!g_b.field) { log_str("svbox-composer: missing symbol " sym "\n"); return false; }

    LOAD_SYM(classDefine,       "AIBinder_Class_define");
    LOAD_SYM(associateClass,    "AIBinder_associateClass");
    LOAD_SYM(binderNew,         "AIBinder_new");
    LOAD_SYM(getUserData,       "AIBinder_getUserData");
    LOAD_SYM(incStrong,         "AIBinder_incStrong");
    LOAD_SYM(decStrong,         "AIBinder_decStrong");
    LOAD_SYM(markVintf,         "AIBinder_markVintfStability");
    LOAD_SYM(prepareTx,         "AIBinder_prepareTransaction");
    LOAD_SYM(transact,          "AIBinder_transact");
    LOAD_SYM(parcelDelete,      "AParcel_delete");
    LOAD_SYM(addService,        "AServiceManager_addService");
    LOAD_SYM(setMaxThreads,     "ABinderProcess_setThreadPoolMaxThreadCount");
    LOAD_SYM(startPool,         "ABinderProcess_startThreadPool");
    LOAD_SYM(joinPool,          "ABinderProcess_joinThreadPool");
    LOAD_SYM(getPos,            "AParcel_getDataPosition");
    LOAD_SYM(setPos,            "AParcel_setDataPosition");
    LOAD_SYM(readInt32,         "AParcel_readInt32");
    LOAD_SYM(readInt64,         "AParcel_readInt64");
    LOAD_SYM(readBool,          "AParcel_readBool");
    LOAD_SYM(readFloat,         "AParcel_readFloat");
    LOAD_SYM(readInt32Array,    "AParcel_readInt32Array");
    LOAD_SYM(readStrongBinder,  "AParcel_readStrongBinder");
    LOAD_SYM(readPfd,           "AParcel_readParcelFileDescriptor");
    LOAD_SYM(writeInt32,        "AParcel_writeInt32");
    LOAD_SYM(writeInt64,        "AParcel_writeInt64");
    LOAD_SYM(writeBool,         "AParcel_writeBool");
    LOAD_SYM(writeFloat,        "AParcel_writeFloat");
    LOAD_SYM(writeString,       "AParcel_writeString");
    LOAD_SYM(writeByteArray,    "AParcel_writeByteArray");
    LOAD_SYM(writeInt32Array,   "AParcel_writeInt32Array");
    LOAD_SYM(writeFloatArray,   "AParcel_writeFloatArray");
    LOAD_SYM(writeStrongBinder, "AParcel_writeStrongBinder");
    LOAD_SYM(writePfd,          "AParcel_writeParcelFileDescriptor");
    LOAD_SYM(statusNewOk,       "AStatus_newOk");
    LOAD_SYM(statusFromSSE,     "AStatus_fromServiceSpecificError");
    LOAD_SYM(writeStatusHeader, "AParcel_writeStatusHeader");
    LOAD_SYM(readStatusHeader,  "AParcel_readStatusHeader");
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
 * HWC2 C ABI (matches hardware/hwcomposer2.h & hwcomposer_ranchu.cpp)
 * ============================================================================ */

using hwc2_display_t = uint64_t;
using hwc2_layer_t   = uint64_t;
using hwc2_config_t  = uint32_t;
using hwc2_callback_data_t = void*;
using hwc2_function_pointer_t = void (*)();

struct hwc_rect_t { int32_t left, top, right, bottom; };
struct hwc_region_t { size_t numRects; const hwc_rect_t* rects; };

struct hwc2_device_t {
    hw_device_t common;
    void (*getCapabilities)(hwc2_device_t* device, uint32_t* outCount, int32_t* outCapabilities);
    hwc2_function_pointer_t (*getFunction)(hwc2_device_t* device, int32_t descriptor);
};

/* HWC2 function descriptor constants (exact match to hwcomposer2.h) */
enum {
    HWC2_FN_ACCEPT_DISPLAY_CHANGES       = 1,
    HWC2_FN_CREATE_LAYER                 = 2,
    HWC2_FN_DESTROY_LAYER                = 4,
    HWC2_FN_GET_ACTIVE_CONFIG            = 7,
    HWC2_FN_GET_CHANGED_COMPOSITION_TYPES= 8,
    HWC2_FN_GET_COLOR_MODES              = 10,
    HWC2_FN_GET_DISPLAY_ATTRIBUTE        = 11,
    HWC2_FN_GET_DISPLAY_CONFIGS          = 12,
    HWC2_FN_GET_DISPLAY_NAME             = 13,
    HWC2_FN_GET_HDR_CAPABILITIES         = 17,
    HWC2_FN_GET_MAX_VIRTUAL_DISPLAY_CNT  = 18,
    HWC2_FN_PRESENT_DISPLAY              = 20,
    HWC2_FN_REGISTER_CALLBACK            = 21,
    HWC2_FN_SET_ACTIVE_CONFIG            = 22,
    HWC2_FN_SET_CLIENT_TARGET            = 23,
    HWC2_FN_SET_COLOR_MODE               = 24,
    HWC2_FN_SET_LAYER_COMPOSITION_TYPE   = 30,
    HWC2_FN_SET_POWER_MODE               = 41,
    HWC2_FN_SET_VSYNC_ENABLED            = 42,
    HWC2_FN_VALIDATE_DISPLAY             = 43,
};

enum {
    HWC2_CB_HOTPLUG = 1,
    HWC2_CB_REFRESH = 2,
    HWC2_CB_VSYNC   = 3,
};

enum {
    HWC2_ERR_NONE          = 0,
    HWC2_ERR_BAD_CONFIG    = 1,
    HWC2_ERR_BAD_DISPLAY   = 2,
    HWC2_ERR_BAD_LAYER     = 3,
    HWC2_ERR_BAD_PARAMETER = 4,
    HWC2_ERR_HAS_CHANGES   = 5,
    HWC2_ERR_NO_RESOURCES  = 6,
    HWC2_ERR_NOT_VALIDATED = 7,
    HWC2_ERR_UNSUPPORTED   = 8,
};

enum {
    C3_EX_BAD_CONFIG    = 1,
    C3_EX_BAD_DISPLAY   = 2,
    C3_EX_BAD_LAYER     = 3,
    C3_EX_BAD_PARAMETER = 4,
    C3_EX_NO_RESOURCES  = 6,
    C3_EX_NOT_VALIDATED = 7,
    C3_EX_UNSUPPORTED   = 8,
};

struct Hwc2Fns {
    hwc2_device_t* dev = nullptr;
    int32_t (*acceptDisplayChanges)(hwc2_device_t*, hwc2_display_t) = nullptr;
    int32_t (*createLayer)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t*) = nullptr;
    int32_t (*destroyLayer)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t) = nullptr;
    int32_t (*getActiveConfig)(hwc2_device_t*, hwc2_display_t, hwc2_config_t*) = nullptr;
    int32_t (*getChangedCompositionTypes)(hwc2_device_t*, hwc2_display_t, uint32_t*, hwc2_layer_t*, int32_t*) = nullptr;
    int32_t (*getColorModes)(hwc2_device_t*, hwc2_display_t, uint32_t*, int32_t*) = nullptr;
    int32_t (*getDisplayAttribute)(hwc2_device_t*, hwc2_display_t, hwc2_config_t, int32_t, int32_t*) = nullptr;
    int32_t (*getDisplayConfigs)(hwc2_device_t*, hwc2_display_t, uint32_t*, hwc2_config_t*) = nullptr;
    int32_t (*getDisplayName)(hwc2_device_t*, hwc2_display_t, uint32_t*, char*) = nullptr;
    int32_t (*presentDisplay)(hwc2_device_t*, hwc2_display_t, int32_t*) = nullptr;
    int32_t (*registerCallback)(hwc2_device_t*, int32_t, hwc2_callback_data_t, hwc2_function_pointer_t) = nullptr;
    int32_t (*setActiveConfig)(hwc2_device_t*, hwc2_display_t, hwc2_config_t) = nullptr;
    int32_t (*setClientTarget)(hwc2_device_t*, hwc2_display_t, buffer_handle_t, int32_t, int32_t, hwc_region_t) = nullptr;
    int32_t (*setColorMode)(hwc2_device_t*, hwc2_display_t, int32_t) = nullptr;
    int32_t (*setLayerCompositionType)(hwc2_device_t*, hwc2_display_t, hwc2_layer_t, int32_t) = nullptr;
    int32_t (*setPowerMode)(hwc2_device_t*, hwc2_display_t, int32_t) = nullptr;
    int32_t (*setVsyncEnabled)(hwc2_device_t*, hwc2_display_t, int32_t) = nullptr;
    int32_t (*validateDisplay)(hwc2_device_t*, hwc2_display_t, uint32_t*, uint32_t*) = nullptr;
};
static Hwc2Fns g_hwc;

static bool initHwc2Backend() {
    void* so = dlopen("hwcomposer.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!so) so = dlopen("/vendor/lib64/hw/hwcomposer.ranchu.so", RTLD_NOW_ | RTLD_LOCAL_);
    if (!so) {
        log_str("svbox-composer: dlopen(hwcomposer.ranchu.so) failed: ");
        const char* err = dlerror();
        log_str(err ? err : "unknown");
        log_str("\n");
        return false;
    }
    const hw_module_t* mod = static_cast<const hw_module_t*>(dlsym(so, "HMI"));
    if (!mod || !mod->methods || !mod->methods->open) {
        log_str("svbox-composer: hwcomposer.ranchu.so missing HMI\n");
        return false;
    }
    hw_device_t* dev = nullptr;
    int rc = mod->methods->open(mod, "composer", &dev);
    if (rc != 0 || !dev) {
        log_str("svbox-composer: hwc2Open failed rc=");
        log_i64(rc);
        log_str("\n");
        return false;
    }
    g_hwc.dev = reinterpret_cast<hwc2_device_t*>(dev);

#define GET_HWC_FN(field, id) \
    g_hwc.field = reinterpret_cast<decltype(g_hwc.field)>(g_hwc.dev->getFunction(g_hwc.dev, id)); \
    if (!g_hwc.field) { log_str("svbox-composer: missing hwc2 fn " #id "\n"); return false; }

    GET_HWC_FN(acceptDisplayChanges,       HWC2_FN_ACCEPT_DISPLAY_CHANGES);
    GET_HWC_FN(createLayer,                HWC2_FN_CREATE_LAYER);
    GET_HWC_FN(destroyLayer,               HWC2_FN_DESTROY_LAYER);
    GET_HWC_FN(getActiveConfig,            HWC2_FN_GET_ACTIVE_CONFIG);
    GET_HWC_FN(getChangedCompositionTypes, HWC2_FN_GET_CHANGED_COMPOSITION_TYPES);
    GET_HWC_FN(getColorModes,              HWC2_FN_GET_COLOR_MODES);
    GET_HWC_FN(getDisplayAttribute,        HWC2_FN_GET_DISPLAY_ATTRIBUTE);
    GET_HWC_FN(getDisplayConfigs,          HWC2_FN_GET_DISPLAY_CONFIGS);
    GET_HWC_FN(getDisplayName,             HWC2_FN_GET_DISPLAY_NAME);
    GET_HWC_FN(presentDisplay,             HWC2_FN_PRESENT_DISPLAY);
    GET_HWC_FN(registerCallback,           HWC2_FN_REGISTER_CALLBACK);
    GET_HWC_FN(setActiveConfig,            HWC2_FN_SET_ACTIVE_CONFIG);
    GET_HWC_FN(setClientTarget,            HWC2_FN_SET_CLIENT_TARGET);
    GET_HWC_FN(setColorMode,               HWC2_FN_SET_COLOR_MODE);
    GET_HWC_FN(setLayerCompositionType,    HWC2_FN_SET_LAYER_COMPOSITION_TYPE);
    GET_HWC_FN(setPowerMode,               HWC2_FN_SET_POWER_MODE);
    GET_HWC_FN(setVsyncEnabled,            HWC2_FN_SET_VSYNC_ENABLED);
    GET_HWC_FN(validateDisplay,            HWC2_FN_VALIDATE_DISPLAY);
#undef GET_HWC_FN
    return true;
}

static int32_t hwcErrToC3(int32_t err) {
    switch (err) {
        case HWC2_ERR_BAD_CONFIG:    return C3_EX_BAD_CONFIG;
        case HWC2_ERR_BAD_DISPLAY:   return C3_EX_BAD_DISPLAY;
        case HWC2_ERR_BAD_LAYER:     return C3_EX_BAD_LAYER;
        case HWC2_ERR_BAD_PARAMETER: return C3_EX_BAD_PARAMETER;
        case HWC2_ERR_NO_RESOURCES:  return C3_EX_NO_RESOURCES;
        case HWC2_ERR_NOT_VALIDATED: return C3_EX_NOT_VALIDATED;
        default:                     return C3_EX_UNSUPPORTED;
    }
}

/* ============================================================================
 * NativeHandle helpers (for ClientTarget slot cache & FD-leak-free skipping)
 * ============================================================================ */

static void freeNativeHandle(native_handle_t* h) {
    if (!h) return;
    for (int i = 0; i < h->numFds; ++i) {
        if (h->data[i] >= 0) close(h->data[i]);
    }
    free(h);
}

struct IntVecTmp {
    int32_t* ptr = nullptr;
    int32_t  len = 0;
};

static bool int32VecAlloc(void* data, int32_t len, int32_t** outBuf) {
    IntVecTmp* v = static_cast<IntVecTmp*>(data);
    v->ptr = nullptr;
    v->len = 0;
    if (len < 0) return false;
    if (len == 0) {
        *outBuf = nullptr;
        return true;
    }
    if (len > 4096) return false;
    int32_t* p = static_cast<int32_t*>(malloc(static_cast<size_t>(len) * sizeof(int32_t)));
    if (!p) return false;
    v->ptr = p;
    v->len = len;
    *outBuf = p;
    return true;
}

/* Reads an android.hardware.common.NativeHandle parcelable.
 * If keepHandle is false, all incoming FDs are immediately closed and nullptr returned. */
static bool readNativeHandle(const AParcel* in, bool keepHandle, native_handle_t** outHandle) {
    if (outHandle) *outHandle = nullptr;
    int32_t startPos = g_b.getPos(in);
    int32_t size = 0;
    if (g_b.readInt32(in, &size) != 0 || size < 4) return false;
    int32_t endPos = startPos + size;

    int32_t fds[32];
    int32_t numFds = 0;
    if (g_b.getPos(in) < endPos) {
        if (g_b.readInt32(in, &numFds) != 0) return false;
        if (numFds < 0) numFds = 0;
        for (int32_t i = 0; i < numFds; ++i) {
            int fd = -1;
            if (g_b.readPfd(in, &fd) != 0) {
                for (int32_t j = 0; j < i && j < 32; ++j) {
                    if (fds[j] >= 0) close(fds[j]);
                }
                return false;
            }
            if (keepHandle && i < 32) {
                fds[i] = fd;
            } else if (fd >= 0) {
                close(fd);
            }
        }
        if (numFds > 32) numFds = 32;
    }

    IntVecTmp ints{};
    if (g_b.getPos(in) < endPos) {
        if (g_b.readInt32Array(in, &ints, int32VecAlloc) != 0) {
            if (keepHandle) {
                for (int32_t j = 0; j < numFds; ++j) {
                    if (fds[j] >= 0) close(fds[j]);
                }
            }
            return false;
        }
    }
    g_b.setPos(in, endPos);

    if (keepHandle && outHandle) {
        const size_t bytes = sizeof(native_handle_t) +
                             static_cast<size_t>(numFds + ints.len) * sizeof(int);
        native_handle_t* nh = static_cast<native_handle_t*>(malloc(bytes));
        if (!nh) {
            for (int32_t j = 0; j < numFds; ++j) {
                if (fds[j] >= 0) close(fds[j]);
            }
            free(ints.ptr);
            return false;
        }
        nh->version = sizeof(native_handle_t);
        nh->numFds = numFds;
        nh->numInts = ints.len;
        for (int32_t j = 0; j < numFds; ++j) nh->data[j] = fds[j];
        for (int32_t j = 0; j < ints.len; ++j) nh->data[numFds + j] = ints.ptr[j];
        *outHandle = nh;
    }
    free(ints.ptr);
    return true;
}

static bool skipParcelableBody(const AParcel* in) {
    int32_t startPos = g_b.getPos(in);
    int32_t size = 0;
    if (g_b.readInt32(in, &size) != 0 || size < 4) return false;
    return g_b.setPos(in, startPos + size) == 0;
}

static bool skipNullableParcelable(const AParcel* in) {
    int32_t nonNull = 0;
    if (g_b.readInt32(in, &nonNull) != 0) return false;
    if (nonNull == 0) return true;
    return skipParcelableBody(in);
}

static bool skipNullableParcelableArray(const AParcel* in) {
    int32_t count = 0;
    if (g_b.readInt32(in, &count) != 0) return false;
    if (count < 0) return true;
    for (int32_t i = 0; i < count; ++i) {
        if (!skipNullableParcelable(in)) return false;
    }
    return true;
}

static bool skipNullableFloatArray(const AParcel* in) {
    int32_t count = 0;
    if (g_b.readInt32(in, &count) != 0) return false;
    if (count <= 0) return true;
    for (int32_t i = 0; i < count; ++i) {
        float tmp = 0.0f;
        if (g_b.readFloat(in, &tmp) != 0) return false;
    }
    return true;
}

/* Reads composer3::Buffer parcelable */
static bool readComposerBuffer(const AParcel* in, bool keepHandle, bool keepFence,
                               int32_t* outSlot, native_handle_t** outHandle, int* outFence) {
    if (outSlot) *outSlot = -1;
    if (outHandle) *outHandle = nullptr;
    if (outFence) *outFence = -1;

    int32_t startPos = g_b.getPos(in);
    int32_t size = 0;
    if (g_b.readInt32(in, &size) != 0 || size < 4) return false;
    int32_t endPos = startPos + size;

    int32_t slot = -1;
    if (g_b.getPos(in) < endPos) {
        if (g_b.readInt32(in, &slot) != 0) return false;
    }
    if (outSlot) *outSlot = slot;

    if (g_b.getPos(in) < endPos) {
        int32_t hasHandle = 0;
        if (g_b.readInt32(in, &hasHandle) != 0) return false;
        if (hasHandle != 0) {
            if (!readNativeHandle(in, keepHandle, outHandle)) return false;
        }
    }

    if (g_b.getPos(in) < endPos) {
        int fence = -1;
        if (g_b.readPfd(in, &fence) != 0) {
            if (outHandle && *outHandle) {
                freeNativeHandle(*outHandle);
                *outHandle = nullptr;
            }
            return false;
        }
        if (keepFence && outFence) {
            *outFence = fence;
        } else if (fence >= 0) {
            close(fence);
        }
    }

    g_b.setPos(in, endPos);
    return true;
}

/* ============================================================================
 * ComposerClient state & callbacks
 * ============================================================================ */

static constexpr char kIComposerDesc[]       = "android.hardware.graphics.composer3.IComposer";
static constexpr char kIComposerInst[]       = "android.hardware.graphics.composer3.IComposer/default";
static constexpr char kIComposerClientDesc[]   = "android.hardware.graphics.composer3.IComposerClient";
static constexpr char kIComposerCallbackDesc[] = "android.hardware.graphics.composer3.IComposerCallback";
static constexpr int32_t kComposer3Version   = 2;
static constexpr char kComposer3Hash[]       = "b6d53bcf537cbe89633b1622e2b065ea17291234";

static AIBinder_Class* g_cbClass = nullptr;

static constexpr int kMaxClientSlots = 64;

struct ComposerClientState {
    volatile int cbLock = 0;
    AIBinder* callback = nullptr;

    volatile int slotLock = 0;
    native_handle_t* clientSlots[kMaxClientSlots] = {};
    int32_t activeVsyncPeriodNs = 16666666;
};

static inline void lock_spin(volatile int* l) {
    while (__atomic_exchange_n(l, 1, __ATOMIC_ACQUIRE) != 0) sched_yield();
}
static inline void unlock_spin(volatile int* l) {
    __atomic_store_n(l, 0, __ATOMIC_RELEASE);
}

static AIBinder* acquireCallback(ComposerClientState* st) {
    lock_spin(&st->cbLock);
    AIBinder* cb = st->callback;
    if (cb) g_b.incStrong(cb);
    unlock_spin(&st->cbLock);
    return cb;
}

/* IComposerCallback transaction codes:
 * 1 = onHotplug(long display, boolean connected) [sync]
 * 2 = onRefresh(long display) [oneway]
 * 3 = onSeamlessPossible(long display) [oneway]
 * 4 = onVsync(long display, long timestamp, int vsyncPeriodNanos) [oneway] */
static void hwcOnHotplug(hwc2_callback_data_t data, hwc2_display_t display, int32_t connected) {
    auto* st = static_cast<ComposerClientState*>(data);
    AIBinder* cb = acquireCallback(st);
    if (!cb) return;
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) == 0 && in) {
        g_b.writeInt64(in, static_cast<int64_t>(display));
        g_b.writeBool(in, connected == 1);
        g_b.transact(cb, 1, &in, &out, 0);
        if (out) {
            AStatus* replySt = nullptr;
            if (g_b.readStatusHeader(out, &replySt) == 0 && replySt) {
                g_b.statusDelete(replySt);
            }
            g_b.parcelDelete(out);
        }
    }
    g_b.decStrong(cb);
}

static void hwcOnRefresh(hwc2_callback_data_t data, hwc2_display_t display) {
    auto* st = static_cast<ComposerClientState*>(data);
    AIBinder* cb = acquireCallback(st);
    if (!cb) return;
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) == 0 && in) {
        g_b.writeInt64(in, static_cast<int64_t>(display));
        g_b.transact(cb, 2, &in, &out, FLAG_ONEWAY_);
        if (out) g_b.parcelDelete(out);
    }
    g_b.decStrong(cb);
}

static void hwcOnVsync(hwc2_callback_data_t data, hwc2_display_t display, int64_t timestamp) {
    auto* st = static_cast<ComposerClientState*>(data);
    AIBinder* cb = acquireCallback(st);
    if (!cb) return;
    int32_t periodNs = __atomic_load_n(&st->activeVsyncPeriodNs, __ATOMIC_RELAXED);
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) == 0 && in) {
        g_b.writeInt64(in, static_cast<int64_t>(display));
        g_b.writeInt64(in, timestamp);
        g_b.writeInt32(in, periodNs);
        g_b.transact(cb, 4, &in, &out, FLAG_ONEWAY_);
        if (out) g_b.parcelDelete(out);
    }
    g_b.decStrong(cb);
}

static void refreshCachedVsyncPeriod(ComposerClientState* st, uint64_t display) {
    hwc2_config_t cfg = 0;
    int32_t val = 16666666;
    if (g_hwc.getActiveConfig(g_hwc.dev, display, &cfg) == HWC2_ERR_NONE &&
        g_hwc.getDisplayAttribute(g_hwc.dev, display, cfg, 3 /* VSYNC_PERIOD */, &val) == HWC2_ERR_NONE &&
        val > 0) {
        __atomic_store_n(&st->activeVsyncPeriodNs, val, __ATOMIC_RELAXED);
    }
}

/* ============================================================================
 * executeCommands payload accumulator
 * ============================================================================ */

struct ChangedEntry {
    int64_t layer;
    int32_t composition;
};

struct ResultItem {
    int32_t tag; /* 0=error, 1=changed, 3=presentFence, 5=presentOrValidate */
    int64_t display;
    int32_t cmdIndex;
    int32_t errCode;
    int32_t povResult; /* 0=Validated, 1=Presented */
    int     presentFence;
    ChangedEntry* changed;
    int32_t numChanged;
};

static void writeResultPayload(AParcel* out, const ResultItem& r) {
    g_b.writeInt32(out, 1); /* non-null CommandResultPayload element */
    g_b.writeInt32(out, r.tag);
    g_b.writeInt32(out, 1); /* non-null arm parcelable */

    int32_t pStart = g_b.getPos(out);
    g_b.writeInt32(out, 0);

    if (r.tag == 0) {
        /* CommandError { int commandIndex; int errorCode; } */
        g_b.writeInt32(out, r.cmdIndex);
        g_b.writeInt32(out, r.errCode);
    } else if (r.tag == 1) {
        /* ChangedCompositionTypes { long display; ChangedCompositionLayer[] layers; } */
        g_b.writeInt64(out, r.display);
        g_b.writeInt32(out, r.numChanged);
        for (int32_t i = 0; i < r.numChanged; ++i) {
            g_b.writeInt32(out, 1);
            int32_t lStart = g_b.getPos(out);
            g_b.writeInt32(out, 0);
            g_b.writeInt64(out, r.changed[i].layer);
            g_b.writeInt32(out, r.changed[i].composition);
            int32_t lEnd = g_b.getPos(out);
            g_b.setPos(out, lStart);
            g_b.writeInt32(out, lEnd - lStart);
            g_b.setPos(out, lEnd);
        }
    } else if (r.tag == 3) {
        /* PresentFence { long display; ParcelFileDescriptor fence; } */
        g_b.writeInt64(out, r.display);
        g_b.writePfd(out, r.presentFence);
    } else if (r.tag == 5) {
        /* PresentOrValidate { long display; Result result; } */
        g_b.writeInt64(out, r.display);
        g_b.writeInt32(out, r.povResult);
    }

    int32_t pEnd = g_b.getPos(out);
    g_b.setPos(out, pStart);
    g_b.writeInt32(out, pEnd - pStart);
    g_b.setPos(out, pEnd);
}

static binder_status_t handleExecuteCommands(ComposerClientState* st,
                                             const AParcel* in, AParcel* out) {
    int32_t numCmds = 0;
    if (g_b.readInt32(in, &numCmds) != 0) return -22;
    if (numCmds < 0) numCmds = 0;

    static constexpr int kMaxResults = 64;
    ResultItem results[kMaxResults];
    int numResults = 0;

    auto pushResult = [&](const ResultItem& item) {
        if (numResults < kMaxResults) {
            results[numResults++] = item;
        } else {
            if (item.presentFence >= 0) close(item.presentFence);
            free(item.changed);
        }
    };

    for (int32_t ci = 0; ci < numCmds; ++ci) {
        int32_t cmdNonNull = 0;
        if (g_b.readInt32(in, &cmdNonNull) != 0) break;
        if (cmdNonNull == 0) continue;

        int32_t cmdStart = g_b.getPos(in);
        int32_t cmdSize = 0;
        if (g_b.readInt32(in, &cmdSize) != 0 || cmdSize < 4) break;
        int32_t cmdEnd = cmdStart + cmdSize;

        int64_t display = 0;
        bool validateDisplay = false;
        bool acceptDisplayChanges = false;
        bool presentDisplay = false;
        bool presentOrValidate = false;

        /* 1. long display */
        if (g_b.getPos(in) < cmdEnd) g_b.readInt64(in, &display);

        /* 2. LayerCommand[] layers */
        if (g_b.getPos(in) < cmdEnd) {
            int32_t numLayers = 0;
            g_b.readInt32(in, &numLayers);
            for (int32_t li = 0; li < numLayers; ++li) {
                int32_t lNonNull = 0;
                if (g_b.readInt32(in, &lNonNull) != 0 || lNonNull == 0) continue;
                int32_t lStart = g_b.getPos(in);
                int32_t lSize = 0;
                if (g_b.readInt32(in, &lSize) != 0 || lSize < 4) break;
                int32_t lEnd = lStart + lSize;

                int64_t layerId = 0;
                if (g_b.getPos(in) < lEnd) g_b.readInt64(in, &layerId);          /* 1. layer */
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 2. cursorPosition */
                if (g_b.getPos(in) < lEnd) {                                     /* 3. buffer (close fds!) */
                    int32_t hasBuf = 0;
                    if (g_b.readInt32(in, &hasBuf) == 0 && hasBuf != 0) {
                        readComposerBuffer(in, false, false, nullptr, nullptr, nullptr);
                    }
                }
                if (g_b.getPos(in) < lEnd) skipNullableParcelableArray(in);      /* 4. damage */
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 5. blendMode */
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 6. color */
                if (g_b.getPos(in) < lEnd) {                                     /* 7. composition */
                    int32_t hasComp = 0;
                    if (g_b.readInt32(in, &hasComp) == 0 && hasComp != 0) {
                        int32_t cStart = g_b.getPos(in);
                        int32_t cSize = 0;
                        if (g_b.readInt32(in, &cSize) == 0 && cSize >= 4) {
                            int32_t compType = 0;
                            if (g_b.getPos(in) < cStart + cSize) {
                                g_b.readInt32(in, &compType);
                                g_hwc.setLayerCompositionType(g_hwc.dev,
                                    static_cast<hwc2_display_t>(display),
                                    static_cast<hwc2_layer_t>(layerId),
                                    compType);
                            }
                            g_b.setPos(in, cStart + cSize);
                        }
                    }
                }
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 8. dataspace */
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 9. displayFrame */
                if (g_b.getPos(in) < lEnd) skipNullableParcelable(in);           /* 10. planeAlpha */
                if (g_b.getPos(in) < lEnd) {                                     /* 11. sidebandStream (close fds!) */
                    int32_t hasSb = 0;
                    if (g_b.readInt32(in, &hasSb) == 0 && hasSb != 0) {
                        readNativeHandle(in, false, nullptr);
                    }
                }
                /* Fields 12..21 contain no FDs; jump cleanly to end of LayerCommand */
                g_b.setPos(in, lEnd);
            }
        }

        /* 3. @nullable float[] colorTransformMatrix */
        if (g_b.getPos(in) < cmdEnd) skipNullableFloatArray(in);
        /* 4. @nullable DisplayBrightness brightness */
        if (g_b.getPos(in) < cmdEnd) skipNullableParcelable(in);

        /* 5. @nullable ClientTarget clientTarget */
        if (g_b.getPos(in) < cmdEnd) {
            int32_t hasCt = 0;
            if (g_b.readInt32(in, &hasCt) == 0 && hasCt != 0) {
                int32_t ctStart = g_b.getPos(in);
                int32_t ctSize = 0;
                if (g_b.readInt32(in, &ctSize) == 0 && ctSize >= 4) {
                    int32_t ctEnd = ctStart + ctSize;
                    int32_t slot = -1;
                    native_handle_t* newHandle = nullptr;
                    int acquireFence = -1;
                    int32_t dataspace = 0;

                    if (g_b.getPos(in) < ctEnd) {
                        int32_t hasBuf = 0;
                        if (g_b.readInt32(in, &hasBuf) == 0 && hasBuf != 0) {
                            readComposerBuffer(in, true, true, &slot, &newHandle, &acquireFence);
                        }
                    }
                    if (g_b.getPos(in) < ctEnd) {
                        g_b.readInt32(in, &dataspace);
                    }
                    g_b.setPos(in, ctEnd);

                    buffer_handle_t targetHandle = nullptr;
                    if (slot >= 0 && slot < kMaxClientSlots) {
                        lock_spin(&st->slotLock);
                        if (newHandle) {
                            freeNativeHandle(st->clientSlots[slot]);
                            st->clientSlots[slot] = newHandle;
                            newHandle = nullptr;
                        }
                        targetHandle = st->clientSlots[slot];
                        unlock_spin(&st->slotLock);
                    }
                    if (newHandle) {
                        /* Slot out of range; still pass temporary handle then free */
                        hwc_region_t dmg{0, nullptr};
                        g_hwc.setClientTarget(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                              newHandle, acquireFence, dataspace, dmg);
                        freeNativeHandle(newHandle);
                    } else if (targetHandle) {
                        hwc_region_t dmg{0, nullptr};
                        g_hwc.setClientTarget(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                              targetHandle, acquireFence, dataspace, dmg);
                    } else if (acquireFence >= 0) {
                        close(acquireFence);
                    }
                }
            }
        }

        /* 6. @nullable Buffer virtualDisplayOutputBuffer (close fds!) */
        if (g_b.getPos(in) < cmdEnd) {
            int32_t hasVdb = 0;
            if (g_b.readInt32(in, &hasVdb) == 0 && hasVdb != 0) {
                readComposerBuffer(in, false, false, nullptr, nullptr, nullptr);
            }
        }
        /* 7. @nullable ClockMonotonicTimestamp expectedPresentTime */
        if (g_b.getPos(in) < cmdEnd) skipNullableParcelable(in);

        /* 8..11. booleans */
        if (g_b.getPos(in) < cmdEnd) g_b.readBool(in, &validateDisplay);
        if (g_b.getPos(in) < cmdEnd) g_b.readBool(in, &acceptDisplayChanges);
        if (g_b.getPos(in) < cmdEnd) g_b.readBool(in, &presentDisplay);
        if (g_b.getPos(in) < cmdEnd) g_b.readBool(in, &presentOrValidate);
        g_b.setPos(in, cmdEnd);

        auto collectChangedTypes = [&]() -> bool {
            uint32_t numTypes = 0, numReqs = 0;
            int32_t rc = g_hwc.validateDisplay(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                               &numTypes, &numReqs);
            if (rc != HWC2_ERR_NONE && rc != HWC2_ERR_HAS_CHANGES) {
                ResultItem errItem{};
                errItem.tag = 0;
                errItem.cmdIndex = ci;
                errItem.errCode = hwcErrToC3(rc);
                errItem.presentFence = -1;
                pushResult(errItem);
                return true;
            }
            if (numTypes > 0) {
                hwc2_layer_t* layers = static_cast<hwc2_layer_t*>(
                    malloc(static_cast<size_t>(numTypes) * sizeof(hwc2_layer_t)));
                int32_t* types = static_cast<int32_t*>(
                    malloc(static_cast<size_t>(numTypes) * sizeof(int32_t)));
                if (layers && types) {
                    uint32_t n = numTypes;
                    g_hwc.getChangedCompositionTypes(g_hwc.dev,
                        static_cast<hwc2_display_t>(display), &n, layers, types);
                    auto* entries = static_cast<ChangedEntry*>(
                        malloc(static_cast<size_t>(n) * sizeof(ChangedEntry)));
                    if (entries) {
                        for (uint32_t i = 0; i < n; ++i) {
                            entries[i].layer = static_cast<int64_t>(layers[i]);
                            entries[i].composition = types[i];
                        }
                        ResultItem ch{};
                        ch.tag = 1;
                        ch.display = display;
                        ch.presentFence = -1;
                        ch.changed = entries;
                        ch.numChanged = static_cast<int32_t>(n);
                        pushResult(ch);
                    }
                }
                free(layers);
                free(types);
                return true;
            }
            return false;
        };

        if (validateDisplay) {
            collectChangedTypes();
        }
        if (acceptDisplayChanges) {
            g_hwc.acceptDisplayChanges(g_hwc.dev, static_cast<hwc2_display_t>(display));
        }
        if (presentOrValidate) {
            bool hasChanges = collectChangedTypes();
            if (hasChanges) {
                ResultItem pov{};
                pov.tag = 5;
                pov.display = display;
                pov.povResult = 0; /* Validated */
                pov.presentFence = -1;
                pushResult(pov);
            } else {
                int32_t pFence = -1;
                int32_t rc = g_hwc.presentDisplay(g_hwc.dev, static_cast<hwc2_display_t>(display), &pFence);
                if (rc != HWC2_ERR_NONE) {
                    if (pFence >= 0) close(pFence);
                    ResultItem errItem{};
                    errItem.tag = 0;
                    errItem.cmdIndex = ci;
                    errItem.errCode = hwcErrToC3(rc);
                    errItem.presentFence = -1;
                    pushResult(errItem);
                } else {
                    ResultItem pov{};
                    pov.tag = 5;
                    pov.display = display;
                    pov.povResult = 1; /* Presented */
                    pov.presentFence = -1;
                    pushResult(pov);
                    if (pFence >= 0) {
                        ResultItem pf{};
                        pf.tag = 3;
                        pf.display = display;
                        pf.presentFence = pFence;
                        pushResult(pf);
                    }
                }
            }
        }
        if (presentDisplay) {
            int32_t pFence = -1;
            int32_t rc = g_hwc.presentDisplay(g_hwc.dev, static_cast<hwc2_display_t>(display), &pFence);
            if (rc != HWC2_ERR_NONE) {
                if (pFence >= 0) close(pFence);
                ResultItem errItem{};
                errItem.tag = 0;
                errItem.cmdIndex = ci;
                errItem.errCode = hwcErrToC3(rc);
                errItem.presentFence = -1;
                pushResult(errItem);
            } else if (pFence >= 0) {
                ResultItem pf{};
                pf.tag = 3;
                pf.display = display;
                pf.presentFence = pFence;
                pushResult(pf);
            }
        }
    }

    writeStatusOk(out);
    g_b.writeInt32(out, numResults);
    for (int i = 0; i < numResults; ++i) {
        writeResultPayload(out, results[i]);
        if (results[i].presentFence >= 0) close(results[i].presentFence);
        free(results[i].changed);
    }
    return 0;
}

/* ============================================================================
 * IComposerClient transaction handler (exact V2 tx codes 1..45)
 * ============================================================================ */

enum ComposerClientTx : uint32_t {
    CC_CREATE_LAYER                              = 1,
    CC_CREATE_VIRTUAL_DISPLAY                    = 2,
    CC_DESTROY_LAYER                             = 3,
    CC_DESTROY_VIRTUAL_DISPLAY                   = 4,
    CC_EXECUTE_COMMANDS                          = 5,
    CC_GET_ACTIVE_CONFIG                         = 6,
    CC_GET_COLOR_MODES                           = 7,
    CC_GET_DATASPACE_SATURATION_MATRIX           = 8,
    CC_GET_DISPLAY_ATTRIBUTE                     = 9,
    CC_GET_DISPLAY_CAPABILITIES                  = 10,
    CC_GET_DISPLAY_CONFIGS                       = 11,
    CC_GET_DISPLAY_CONNECTION_TYPE               = 12,
    CC_GET_DISPLAY_IDENTIFICATION_DATA           = 13,
    CC_GET_DISPLAY_NAME                          = 14,
    CC_GET_DISPLAY_VSYNC_PERIOD                  = 15,
    CC_GET_DISPLAYED_CONTENT_SAMPLE              = 16,
    CC_GET_DISPLAYED_CONTENT_SAMPLING_ATTRIBUTES = 17,
    CC_GET_DISPLAY_PHYSICAL_ORIENTATION          = 18,
    CC_GET_HDR_CAPABILITIES                      = 19,
    CC_GET_MAX_VIRTUAL_DISPLAY_COUNT             = 20,
    CC_GET_PER_FRAME_METADATA_KEYS               = 21,
    CC_GET_READBACK_BUFFER_ATTRIBUTES            = 22,
    CC_GET_READBACK_BUFFER_FENCE                 = 23,
    CC_GET_RENDER_INTENTS                        = 24,
    CC_GET_SUPPORTED_CONTENT_TYPES               = 25,
    CC_GET_DISPLAY_DECORATION_SUPPORT            = 26,
    CC_REGISTER_CALLBACK                         = 27,
    CC_SET_ACTIVE_CONFIG                         = 28,
    CC_SET_ACTIVE_CONFIG_WITH_CONSTRAINTS        = 29,
    CC_SET_BOOT_DISPLAY_CONFIG                   = 30,
    CC_CLEAR_BOOT_DISPLAY_CONFIG                 = 31,
    CC_GET_PREFERRED_BOOT_DISPLAY_CONFIG         = 32,
    CC_SET_AUTO_LOW_LATENCY_MODE                 = 33,
    CC_SET_CLIENT_TARGET_SLOT_COUNT              = 34,
    CC_SET_COLOR_MODE                            = 35,
    CC_SET_CONTENT_TYPE                          = 36,
    CC_SET_DISPLAYED_CONTENT_SAMPLING_ENABLED    = 37,
    CC_SET_POWER_MODE                            = 38,
    CC_SET_READBACK_BUFFER                       = 39,
    CC_SET_VSYNC_ENABLED                         = 40,
    CC_SET_IDLE_TIMER_ENABLED                    = 41,
    CC_GET_OVERLAY_SUPPORT                       = 42,
    CC_GET_HDR_CONVERSION_CAPABILITIES           = 43,
    CC_SET_HDR_CONVERSION_STRATEGY               = 44,
    CC_SET_REFRESH_RATE_CHANGED_CB_DEBUG_ENABLED = 45,
    CC_GET_INTERFACE_HASH                        = 16777214,
    CC_GET_INTERFACE_VERSION                     = 16777215,
};

static void* clientOnCreate(void* args) {
    auto* st = static_cast<ComposerClientState*>(malloc(sizeof(ComposerClientState)));
    if (st) {
        st->cbLock = 0;
        st->callback = nullptr;
        st->slotLock = 0;
        for (int i = 0; i < kMaxClientSlots; ++i) st->clientSlots[i] = nullptr;
        st->activeVsyncPeriodNs = 16666666;
        refreshCachedVsyncPeriod(st, 0);
    }
    (void)args;
    return st;
}

static void clientOnDestroy(void* userData) {
    auto* st = static_cast<ComposerClientState*>(userData);
    if (!st) return;
    g_hwc.registerCallback(g_hwc.dev, HWC2_CB_VSYNC, nullptr, nullptr);
    g_hwc.registerCallback(g_hwc.dev, HWC2_CB_REFRESH, nullptr, nullptr);
    g_hwc.registerCallback(g_hwc.dev, HWC2_CB_HOTPLUG, nullptr, nullptr);
    lock_spin(&st->cbLock);
    AIBinder* oldCb = st->callback;
    st->callback = nullptr;
    unlock_spin(&st->cbLock);
    if (oldCb) g_b.decStrong(oldCb);

    lock_spin(&st->slotLock);
    for (int i = 0; i < kMaxClientSlots; ++i) {
        freeNativeHandle(st->clientSlots[i]);
        st->clientSlots[i] = nullptr;
    }
    unlock_spin(&st->slotLock);
    free(st);
}

static binder_status_t clientOnTransact(AIBinder* binder, transaction_code_t code,
                                        const AParcel* in, AParcel* out) {
    auto* st = static_cast<ComposerClientState*>(g_b.getUserData(binder));
    if (!st) return -22;

    switch (code) {
        case CC_GET_INTERFACE_VERSION:
            writeStatusOk(out);
            return g_b.writeInt32(out, kComposer3Version);

        case CC_GET_INTERFACE_HASH:
            writeStatusOk(out);
            return g_b.writeString(out, kComposer3Hash, 40);

        case CC_CREATE_LAYER: {
            int64_t display = 0;
            int32_t slotCount = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &slotCount);
            hwc2_layer_t layer = 0;
            int32_t rc = g_hwc.createLayer(g_hwc.dev, static_cast<hwc2_display_t>(display), &layer);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            writeStatusOk(out);
            return g_b.writeInt64(out, static_cast<int64_t>(layer));
        }

        case CC_CREATE_VIRTUAL_DISPLAY:
            return writeStatusSse(out, C3_EX_NO_RESOURCES);

        case CC_DESTROY_LAYER: {
            int64_t display = 0, layer = 0;
            g_b.readInt64(in, &display);
            g_b.readInt64(in, &layer);
            int32_t rc = g_hwc.destroyLayer(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                            static_cast<hwc2_layer_t>(layer));
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            return writeStatusOk(out);
        }

        case CC_DESTROY_VIRTUAL_DISPLAY:
            return writeStatusSse(out, C3_EX_BAD_DISPLAY);

        case CC_EXECUTE_COMMANDS:
            return handleExecuteCommands(st, in, out);

        case CC_GET_ACTIVE_CONFIG: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            hwc2_config_t cfg = 0;
            int32_t rc = g_hwc.getActiveConfig(g_hwc.dev, static_cast<hwc2_display_t>(display), &cfg);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            writeStatusOk(out);
            return g_b.writeInt32(out, static_cast<int32_t>(cfg));
        }

        case CC_GET_COLOR_MODES: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            int32_t mode = 0; /* ColorMode::NATIVE */
            writeStatusOk(out);
            return g_b.writeInt32Array(out, &mode, 1);
        }

        case CC_GET_DATASPACE_SATURATION_MATRIX: {
            int32_t ds = 0;
            g_b.readInt32(in, &ds);
            static constexpr float kIdentity[16] = {
                1, 0, 0, 0,
                0, 1, 0, 0,
                0, 0, 1, 0,
                0, 0, 0, 1
            };
            writeStatusOk(out);
            return g_b.writeFloatArray(out, kIdentity, 16);
        }

        case CC_GET_DISPLAY_ATTRIBUTE: {
            int64_t display = 0;
            int32_t config = 0, attr = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &config);
            g_b.readInt32(in, &attr);
            if (attr == 7 /* DisplayAttribute::CONFIG_GROUP */) {
                if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
                writeStatusOk(out);
                return g_b.writeInt32(out, 0);
            }
            int32_t val = 0;
            int32_t rc = g_hwc.getDisplayAttribute(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                                   static_cast<hwc2_config_t>(config), attr, &val);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            writeStatusOk(out);
            return g_b.writeInt32(out, val);
        }

        case CC_GET_DISPLAY_CAPABILITIES: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32Array(out, nullptr, 0);
        }

        case CC_GET_DISPLAY_CONFIGS: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            uint32_t n = 0;
            int32_t rc = g_hwc.getDisplayConfigs(g_hwc.dev, static_cast<hwc2_display_t>(display), &n, nullptr);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            if (n > 16) n = 16;
            hwc2_config_t cfgs[16];
            int32_t outCfgs[16];
            rc = g_hwc.getDisplayConfigs(g_hwc.dev, static_cast<hwc2_display_t>(display), &n, cfgs);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            for (uint32_t i = 0; i < n; ++i) outCfgs[i] = static_cast<int32_t>(cfgs[i]);
            writeStatusOk(out);
            return g_b.writeInt32Array(out, outCfgs, static_cast<int32_t>(n));
        }

        case CC_GET_DISPLAY_CONNECTION_TYPE: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32(out, 0); /* DisplayConnectionType::INTERNAL */
        }

        case CC_GET_DISPLAY_IDENTIFICATION_DATA: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            return writeStatusSse(out, C3_EX_UNSUPPORTED);
        }

        case CC_GET_DISPLAY_NAME: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            char nameBuf[64];
            uint32_t sz = sizeof(nameBuf) - 1;
            int32_t rc = g_hwc.getDisplayName(g_hwc.dev, static_cast<hwc2_display_t>(display), &sz, nameBuf);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            if (sz >= sizeof(nameBuf)) sz = sizeof(nameBuf) - 1;
            nameBuf[sz] = '\0';
            writeStatusOk(out);
            return g_b.writeString(out, nameBuf, static_cast<int32_t>(sz));
        }

        case CC_GET_DISPLAY_VSYNC_PERIOD: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            refreshCachedVsyncPeriod(st, static_cast<uint64_t>(display));
            writeStatusOk(out);
            return g_b.writeInt32(out, __atomic_load_n(&st->activeVsyncPeriodNs, __ATOMIC_RELAXED));
        }

        case CC_GET_DISPLAYED_CONTENT_SAMPLE:
        case CC_GET_DISPLAYED_CONTENT_SAMPLING_ATTRIBUTES:
        case CC_SET_DISPLAYED_CONTENT_SAMPLING_ENABLED:
            return writeStatusSse(out, C3_EX_UNSUPPORTED);

        case CC_GET_DISPLAY_PHYSICAL_ORIENTATION: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32(out, 0); /* Transform::NONE */
        }

        case CC_GET_HDR_CAPABILITIES: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            g_b.writeInt32(out, 1); /* non-null HdrCapabilities */
            int32_t pStart = g_b.getPos(out);
            g_b.writeInt32(out, 0);
            g_b.writeInt32Array(out, nullptr, 0); /* types */
            g_b.writeFloat(out, 0.0f);            /* maxLuminance */
            g_b.writeFloat(out, 0.0f);            /* maxAverageLuminance */
            g_b.writeFloat(out, 0.0f);            /* minLuminance */
            int32_t pEnd = g_b.getPos(out);
            g_b.setPos(out, pStart);
            g_b.writeInt32(out, pEnd - pStart);
            g_b.setPos(out, pEnd);
            return 0;
        }

        case CC_GET_MAX_VIRTUAL_DISPLAY_COUNT:
            writeStatusOk(out);
            return g_b.writeInt32(out, 0);

        case CC_GET_PER_FRAME_METADATA_KEYS: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32Array(out, nullptr, 0);
        }

        case CC_GET_READBACK_BUFFER_ATTRIBUTES:
        case CC_GET_READBACK_BUFFER_FENCE:
            return writeStatusSse(out, C3_EX_UNSUPPORTED);

        case CC_GET_RENDER_INTENTS: {
            int64_t display = 0;
            int32_t mode = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &mode);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            int32_t intent = 0; /* RenderIntent::COLORIMETRIC */
            writeStatusOk(out);
            return g_b.writeInt32Array(out, &intent, 1);
        }

        case CC_GET_SUPPORTED_CONTENT_TYPES: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32Array(out, nullptr, 0);
        }

        case CC_GET_DISPLAY_DECORATION_SUPPORT: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            writeStatusOk(out);
            return g_b.writeInt32(out, 0); /* @nullable -> null */
        }

        case CC_REGISTER_CALLBACK: {
            AIBinder* cb = nullptr;
            if (g_b.readStrongBinder(in, &cb) != 0 || !cb) {
                return writeStatusSse(out, C3_EX_BAD_PARAMETER);
            }
            if (g_cbClass) {
                g_b.associateClass(cb, g_cbClass);
            }
            lock_spin(&st->cbLock);
            AIBinder* old = st->callback;
            st->callback = cb; /* takes ownership of ref from readStrongBinder */
            unlock_spin(&st->cbLock);
            if (old) g_b.decStrong(old);

            /* Register refresh & vsync first, then hotplug (which synchronously invokes
             * onHotplug WITHOUT holding cbLock so re-entrant calls cannot deadlock!) */
            g_hwc.registerCallback(g_hwc.dev, HWC2_CB_REFRESH, st,
                                   reinterpret_cast<hwc2_function_pointer_t>(hwcOnRefresh));
            g_hwc.registerCallback(g_hwc.dev, HWC2_CB_VSYNC, st,
                                   reinterpret_cast<hwc2_function_pointer_t>(hwcOnVsync));
            g_hwc.registerCallback(g_hwc.dev, HWC2_CB_HOTPLUG, st,
                                   reinterpret_cast<hwc2_function_pointer_t>(hwcOnHotplug));
            return writeStatusOk(out);
        }

        case CC_SET_ACTIVE_CONFIG: {
            int64_t display = 0;
            int32_t config = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &config);
            int32_t rc = g_hwc.setActiveConfig(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                               static_cast<hwc2_config_t>(config));
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            refreshCachedVsyncPeriod(st, static_cast<uint64_t>(display));
            return writeStatusOk(out);
        }

        case CC_SET_ACTIVE_CONFIG_WITH_CONSTRAINTS: {
            int64_t display = 0;
            int32_t config = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &config);
            skipNullableParcelable(in); /* VsyncPeriodChangeConstraints */
            int32_t rc = g_hwc.setActiveConfig(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                               static_cast<hwc2_config_t>(config));
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            refreshCachedVsyncPeriod(st, static_cast<uint64_t>(display));
            int64_t now = monotonic_ns();
            writeStatusOk(out);
            g_b.writeInt32(out, 1); /* non-null VsyncPeriodChangeTimeline */
            int32_t pStart = g_b.getPos(out);
            g_b.writeInt32(out, 0);
            g_b.writeInt64(out, now);
            g_b.writeBool(out, false);
            g_b.writeInt64(out, 0);
            int32_t pEnd = g_b.getPos(out);
            g_b.setPos(out, pStart);
            g_b.writeInt32(out, pEnd - pStart);
            g_b.setPos(out, pEnd);
            return 0;
        }

        case CC_SET_BOOT_DISPLAY_CONFIG:
        case CC_CLEAR_BOOT_DISPLAY_CONFIG:
        case CC_GET_PREFERRED_BOOT_DISPLAY_CONFIG:
        case CC_SET_AUTO_LOW_LATENCY_MODE:
        case CC_SET_IDLE_TIMER_ENABLED:
            return writeStatusSse(out, C3_EX_UNSUPPORTED);

        case CC_SET_CLIENT_TARGET_SLOT_COUNT: {
            int64_t display = 0;
            int32_t count = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &count);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            return writeStatusOk(out);
        }

        case CC_SET_COLOR_MODE: {
            int64_t display = 0;
            int32_t mode = 0, intent = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &mode);
            g_b.readInt32(in, &intent);
            int32_t rc = g_hwc.setColorMode(g_hwc.dev, static_cast<hwc2_display_t>(display), mode);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            return writeStatusOk(out);
        }

        case CC_SET_CONTENT_TYPE: {
            int64_t display = 0;
            int32_t type = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &type);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            if (type != 0) return writeStatusSse(out, C3_EX_UNSUPPORTED);
            return writeStatusOk(out);
        }

        case CC_SET_POWER_MODE: {
            int64_t display = 0;
            int32_t mode = 0;
            g_b.readInt64(in, &display);
            g_b.readInt32(in, &mode);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            if (mode == 1 || mode == 3) return writeStatusSse(out, C3_EX_UNSUPPORTED); /* DOZE unsupported */
            int32_t rc = g_hwc.setPowerMode(g_hwc.dev, static_cast<hwc2_display_t>(display), mode);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            return writeStatusOk(out);
        }

        case CC_SET_READBACK_BUFFER: {
            int64_t display = 0;
            g_b.readInt64(in, &display);
            int32_t hasNh = 0;
            if (g_b.readInt32(in, &hasNh) == 0 && hasNh != 0) {
                readNativeHandle(in, false, nullptr);
            }
            int fence = -1;
            if (g_b.readPfd(in, &fence) == 0 && fence >= 0) close(fence);
            return writeStatusSse(out, C3_EX_UNSUPPORTED);
        }

        case CC_SET_VSYNC_ENABLED: {
            int64_t display = 0;
            bool enabled = false;
            g_b.readInt64(in, &display);
            g_b.readBool(in, &enabled);
            int32_t rc = g_hwc.setVsyncEnabled(g_hwc.dev, static_cast<hwc2_display_t>(display),
                                               enabled ? 1 /* ENABLE */ : 2 /* DISABLE */);
            if (rc != HWC2_ERR_NONE) return writeStatusSse(out, hwcErrToC3(rc));
            return writeStatusOk(out);
        }

        case CC_GET_OVERLAY_SUPPORT: {
            writeStatusOk(out);
            g_b.writeInt32(out, 1); /* non-null OverlayProperties */
            int32_t pStart = g_b.getPos(out);
            g_b.writeInt32(out, 0);
            g_b.writeInt32(out, 0);      /* combinations[] len = 0 */
            g_b.writeBool(out, false);   /* supportMixedColorSpaces */
            int32_t pEnd = g_b.getPos(out);
            g_b.setPos(out, pStart);
            g_b.writeInt32(out, pEnd - pStart);
            g_b.setPos(out, pEnd);
            return 0;
        }

        case CC_GET_HDR_CONVERSION_CAPABILITIES: {
            writeStatusOk(out);
            return g_b.writeInt32(out, 0); /* empty parcelable array */
        }

        case CC_SET_HDR_CONVERSION_STRATEGY:
            return writeStatusSse(out, C3_EX_UNSUPPORTED);

        case CC_SET_REFRESH_RATE_CHANGED_CB_DEBUG_ENABLED: {
            int64_t display = 0;
            bool enabled = false;
            g_b.readInt64(in, &display);
            g_b.readBool(in, &enabled);
            if (display != 0) return writeStatusSse(out, C3_EX_BAD_DISPLAY);
            return writeStatusOk(out);
        }

        default:
            return writeStatusSse(out, C3_EX_UNSUPPORTED);
    }
}

/* ============================================================================
 * IComposer root service (createClient + getCapabilities)
 * ============================================================================ */

static AIBinder_Class* g_clientClass = nullptr;

static void* composerOnCreate(void* args) { return args; }
static void  composerOnDestroy(void*) {}

static binder_status_t composerOnTransact(AIBinder*, transaction_code_t code,
                                          const AParcel* /*in*/, AParcel* out) {
    switch (code) {
        case CC_GET_INTERFACE_VERSION:
            writeStatusOk(out);
            return g_b.writeInt32(out, kComposer3Version);

        case CC_GET_INTERFACE_HASH:
            writeStatusOk(out);
            return g_b.writeString(out, kComposer3Hash, 40);

        case 1: { /* createClient() */
            AIBinder* client = g_b.binderNew(g_clientClass, nullptr);
            if (!client) return writeStatusSse(out, C3_EX_NO_RESOURCES);
            g_b.markVintf(client);
            log_str("svbox-composer: createClient() ok\n");
            writeStatusOk(out);
            binder_status_t rc = g_b.writeStrongBinder(out, client);
            g_b.decStrong(client);
            return rc;
        }

        case 2: { /* getCapabilities() */
            writeStatusOk(out);
            return g_b.writeInt32Array(out, nullptr, 0);
        }

        default:
            return -38;
    }
}

extern "C" int main_entry() {
    log_str("svbox-composer: starting AIDL IComposer3 V2 service\n");
    if (!loadBinderApi()) return 1;
    if (!initHwc2Backend()) return 2;

    g_b.setMaxThreads(4);
    g_b.startPool();

    g_cbClass = g_b.classDefine(kIComposerCallbackDesc, composerOnCreate, composerOnDestroy, composerOnTransact);
    g_clientClass = g_b.classDefine(kIComposerClientDesc, clientOnCreate, clientOnDestroy, clientOnTransact);
    AIBinder_Class* rootClass = g_b.classDefine(kIComposerDesc, composerOnCreate, composerOnDestroy, composerOnTransact);
    if (!g_cbClass || !g_clientClass || !rootClass) {
        log_str("svbox-composer: AIBinder_Class_define failed\n");
        return 3;
    }

    AIBinder* binder = g_b.binderNew(rootClass, nullptr);
    if (!binder) {
        log_str("svbox-composer: AIBinder_new failed\n");
        return 4;
    }
    g_b.markVintf(binder);

    binder_status_t st = -1;
    for (int attempt = 0; attempt < 50; ++attempt) {
        st = g_b.addService(binder, kIComposerInst);
        if (st == 0) break;
        sleep_ms(100);
    }
    if (st != 0) {
        log_str("svbox-composer: addService failed st=");
        log_i64(st);
        log_str("\n");
        g_b.decStrong(binder);
        return 5;
    }

    log_str("svbox-composer: registered ");
    log_str(kIComposerInst);
    log_str("\n");
    g_b.joinPool();
    return 0;
}

extern "C" void _start() {
    int rc = main_entry();
    sys6(NR_exit_group, rc, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
