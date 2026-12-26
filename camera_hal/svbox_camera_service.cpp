/* SPDX-License-Identifier: MIT */
/* svbox-camera-service: Pre-signed Android 14 AIDL V2 Camera Provider HAL
 * (android.hardware.camera.provider.ICameraProvider/internal/0) bridging
 * Android 14 cameraserver (Camera2 & legacy Camera1 API) to HarmonyOS
 * Camera Kit (OH_Camera + OH_ImageReceiverNative) over /ipc/camera.sock.
 *
 * Built freestanding (-nostdlib, zero STL ABI mismatch) against Android 14
 * Bionic libc.so + libdl.so; dynamically loads libbinder_ndk.so,
 * libcamera_metadata.so, and libhardware.so (gralloc). */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "../ohos_bridge/include/ohos_bridge/camera_proto.h"

extern "C" {
void* dlopen(const char* filename, int flags);
void* dlsym(void* handle, const char* symbol);
const char* dlerror(void);
void* malloc(size_t sz);
void  free(void* p);
int   pthread_create(unsigned long* thread, const void* attr,
                     void* (*start_routine)(void*), void* arg);
int   pthread_join(unsigned long thread, void** retval);
}

#define RTLD_NOW    0x0002
#define RTLD_GLOBAL 0x0100

/* Raw AArch64 Linux syscalls */
#define NR_close         57
#define NR_write         64
#define NR_exit_group    94
#define NR_nanosleep     101
#define NR_clock_gettime 113
#define NR_socket        198
#define NR_connect       203
#define NR_sendto        206
#define NR_recvfrom      207
#define NR_shutdown      210
#define NR_recvmsg       212
#define NR_munmap        215
#define NR_mmap          222
#define NR_dup           23

#define CLOCK_BOOTTIME_  7
#define CLOCK_MONOTONIC_ 1
#define AF_UNIX_         1
#define SOCK_STREAM_     1
#define SOCK_CLOEXEC_    02000000
#define MSG_NOSIGNAL_    0x4000
#define SOL_SOCKET_      1
#define SCM_RIGHTS_      1
#define PROT_READ_       1
#define MAP_SHARED_      1
#define EINTR_           4

#define HAL_PIXEL_FORMAT_RGBA_8888              1
#define HAL_PIXEL_FORMAT_BLOB                   33 /* 0x21 */
#define HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED 34 /* 0x22 */
#define HAL_PIXEL_FORMAT_YCbCr_420_888          35 /* 0x23 */

#define GRALLOC_USAGE_SW_WRITE_OFTEN            0x00000030ULL
#define DATASPACE_V0_JFIF                       0x08C20000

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

static int cstrcmp(const char* a, const char* b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    while (*a && *b && *a == *b) { ++a; ++b; }
    return static_cast<int>(static_cast<unsigned char>(*a)) -
           static_cast<int>(static_cast<unsigned char>(*b));
}

static void mem_zero(void* dst, size_t n) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) p[i] = 0;
}

static void mem_copy(void* dst, const void* src, size_t n) {
    uint8_t* d = static_cast<uint8_t*>(dst);
    const uint8_t* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) d[i] = s[i];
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

static int64_t boottime_ns() {
    struct { int64_t sec; int64_t nsec; } ts = {0, 0};
    if (sys6(NR_clock_gettime, CLOCK_BOOTTIME_, reinterpret_cast<long>(&ts), 0, 0, 0, 0) != 0) {
        sys6(NR_clock_gettime, CLOCK_MONOTONIC_, reinterpret_cast<long>(&ts), 0, 0, 0, 0);
    }
    return ts.sec * 1000000000LL + ts.nsec;
}

static void sleep_ms(int64_t ms) {
    if (ms <= 0) return;
    struct { int64_t sec; int64_t nsec; } req = { ms / 1000LL, (ms % 1000LL) * 1000000LL };
    sys6(NR_nanosleep, reinterpret_cast<long>(&req), 0, 0, 0, 0, 0);
}

/* ============================================================================
 * libbinder_ndk.so C ABI (Android 14 stable NDK)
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
using FnStrAlloc   = bool (*)(void*, int32_t, char**);
using FnByteAlloc  = bool (*)(void*, int32_t, int8_t**);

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
    binder_status_t (*readString)(const AParcel*, void*, FnStrAlloc) = nullptr;
    binder_status_t (*readByteArray)(const AParcel*, void*, FnByteAlloc) = nullptr;
    binder_status_t (*readStrongBinder)(const AParcel*, AIBinder**) = nullptr;
    binder_status_t (*readPfd)(const AParcel*, int*) = nullptr;

    binder_status_t (*writeInt32)(AParcel*, int32_t) = nullptr;
    binder_status_t (*writeInt64)(AParcel*, int64_t) = nullptr;
    binder_status_t (*writeBool)(AParcel*, bool) = nullptr;
    binder_status_t (*writeString)(AParcel*, const char*, int32_t) = nullptr;
    binder_status_t (*writeByteArray)(AParcel*, const int8_t*, int32_t) = nullptr;
    binder_status_t (*writeStrongBinder)(AParcel*, AIBinder*) = nullptr;
    binder_status_t (*writePfd)(AParcel*, int) = nullptr;

    AStatus*        (*statusNewOk)() = nullptr;
    AStatus*        (*statusFromSSE)(int32_t) = nullptr;
    binder_status_t (*writeStatusHeader)(AParcel*, const AStatus*) = nullptr;
    binder_status_t (*readStatusHeader)(const AParcel*, AStatus**) = nullptr;
    void            (*statusDelete)(AStatus*) = nullptr;
};
static BinderApi g_b;

/* ============================================================================
 * libcamera_metadata.so C ABI
 * ============================================================================ */

struct camera_metadata_t;
struct MetaApi {
    camera_metadata_t* (*alloc)(size_t entries, size_t data_bytes) = nullptr;
    void               (*freeMeta)(camera_metadata_t*) = nullptr;
    int                (*addEntry)(camera_metadata_t*, uint32_t tag, const void* data, size_t count) = nullptr;
    size_t             (*getSize)(const camera_metadata_t*) = nullptr;
    size_t             (*getCompactSize)(const camera_metadata_t*) = nullptr;
    camera_metadata_t* (*copyMeta)(void* dst, size_t dst_size, const camera_metadata_t* src) = nullptr;
    int                (*sortMeta)(camera_metadata_t*) = nullptr;
    const char*        (*getSectionName)(uint32_t tag) = nullptr;
    const char*        (*getTagName)(uint32_t tag) = nullptr;
    int                (*getTagType)(uint32_t tag) = nullptr;
};
static MetaApi g_meta;

/* Resolved camera_metadata_tag_t values (looked up dynamically from libcamera_metadata.so!) */
struct CamTags {
    uint32_t info_supportedHardwareLevel;
    uint32_t lens_facing;
    uint32_t lens_state;
    uint32_t lens_focalLength;
    uint32_t lens_aperture;
    uint32_t lens_filterDensity;
    uint32_t lens_opticalStabilizationMode;
    uint32_t lens_info_availableFocalLengths;
    uint32_t lens_info_availableApertures;
    uint32_t lens_info_minimumFocusDistance;
    uint32_t lens_info_hyperfocalDistance;
    uint32_t lens_info_focusDistanceCalibration;
    uint32_t lens_info_availableFilterDensities;
    uint32_t lens_info_availableOpticalStabilization;
    uint32_t sensor_orientation;
    uint32_t sensor_timestamp;
    uint32_t sensor_exposureTime;
    uint32_t sensor_frameDuration;
    uint32_t sensor_sensitivity;
    uint32_t sensor_maxAnalogSensitivity;
    uint32_t sensor_availableTestPatternModes;
    uint32_t sensor_info_activeArraySize;
    uint32_t sensor_info_pixelArraySize;
    uint32_t sensor_info_preCorrectionActiveArraySize;
    uint32_t sensor_info_physicalSize;
    uint32_t sensor_info_timestampSource;
    uint32_t sensor_info_maxFrameDuration;
    uint32_t scaler_availableStreamConfigurations;
    uint32_t scaler_availableMinFrameDurations;
    uint32_t scaler_availableStallDurations;
    uint32_t scaler_availableMaxDigitalZoom;
    uint32_t scaler_croppingType;
    uint32_t scaler_cropRegion;
    uint32_t control_aeAvailableAntibandingModes;
    uint32_t control_aeAvailableModes;
    uint32_t control_aeAvailableTargetFpsRanges;
    uint32_t control_aeCompensationRange;
    uint32_t control_aeCompensationStep;
    uint32_t control_aeLockAvailable;
    uint32_t control_afAvailableModes;
    uint32_t control_awbAvailableModes;
    uint32_t control_awbLockAvailable;
    uint32_t control_availableEffects;
    uint32_t control_availableModes;
    uint32_t control_availableSceneModes;
    uint32_t control_availableVideoStabilizationModes;
    uint32_t control_maxRegions;
    uint32_t control_zoomRatioRange;
    uint32_t control_captureIntent;
    uint32_t control_aeMode;
    uint32_t control_aeState;
    uint32_t control_aeTargetFpsRange;
    uint32_t control_afMode;
    uint32_t control_afState;
    uint32_t control_awbMode;
    uint32_t control_awbState;
    uint32_t control_mode;
    uint32_t control_aeAntibandingMode;
    uint32_t control_effectMode;
    uint32_t control_sceneMode;
    uint32_t control_videoStabilizationMode;
    uint32_t control_zoomRatio;
    uint32_t control_aeExposureCompensation;
    uint32_t control_aeLock;
    uint32_t control_awbLock;
    uint32_t control_aePrecaptureTrigger;
    uint32_t control_afTrigger;
    uint32_t flash_info_available;
    uint32_t flash_mode;
    uint32_t flash_state;
    uint32_t jpeg_availableThumbnailSizes;
    uint32_t jpeg_maxSize;
    uint32_t jpeg_quality;
    uint32_t jpeg_orientation;
    uint32_t jpeg_thumbnailSize;
    uint32_t jpeg_thumbnailQuality;
    uint32_t request_availableCapabilities;
    uint32_t request_maxNumOutputStreams;
    uint32_t request_maxNumInputStreams;
    uint32_t request_partialResultCount;
    uint32_t request_pipelineMaxDepth;
    uint32_t request_pipelineDepth;
    uint32_t request_availableCharacteristicsKeys;
    uint32_t request_availableRequestKeys;
    uint32_t request_availableResultKeys;
    uint32_t sync_maxLatency;
    uint32_t statistics_info_availableFaceDetectModes;
    uint32_t statistics_info_maxFaceCount;
    uint32_t statistics_faceDetectMode;
    uint32_t statistics_sceneFlicker;
    uint32_t noiseReduction_availableNoiseReductionModes;
    uint32_t noiseReduction_mode;
    uint32_t edge_availableEdgeModes;
    uint32_t edge_mode;
    uint32_t colorCorrection_availableAberrationModes;
    uint32_t colorCorrection_aberrationMode;
    uint32_t shading_availableModes;
    uint32_t shading_mode;
    uint32_t hotPixel_availableHotPixelModes;
    uint32_t hotPixel_mode;
    uint32_t distortionCorrection_availableModes;
};
static CamTags g_tags;

static uint32_t lookup_meta_tag(const char* sec, const char* name) {
    /* Standard AOSP camera metadata sections span 0..48 (each section = sec_id << 16) */
    for (uint32_t s = 0; s < 48; ++s) {
        uint32_t base = s << 16;
        const char* sname = g_meta.getSectionName(base);
        if (!sname || cstrcmp(sname, sec) != 0) continue;
        for (uint32_t off = 0; off < 512; ++off) {
            const char* tname = g_meta.getTagName(base + off);
            if (!tname) break;
            if (cstrcmp(tname, name) == 0) return base + off;
        }
    }
    return 0xFFFFFFFFu;
}

static void init_cam_tags() {
    g_tags.info_supportedHardwareLevel              = lookup_meta_tag("android.info", "supportedHardwareLevel");
    g_tags.lens_facing                              = lookup_meta_tag("android.lens", "facing");
    g_tags.lens_state                               = lookup_meta_tag("android.lens", "state");
    g_tags.lens_focalLength                         = lookup_meta_tag("android.lens", "focalLength");
    g_tags.lens_aperture                            = lookup_meta_tag("android.lens", "aperture");
    g_tags.lens_filterDensity                       = lookup_meta_tag("android.lens", "filterDensity");
    g_tags.lens_opticalStabilizationMode            = lookup_meta_tag("android.lens", "opticalStabilizationMode");
    g_tags.lens_info_availableFocalLengths          = lookup_meta_tag("android.lens.info", "availableFocalLengths");
    g_tags.lens_info_availableApertures             = lookup_meta_tag("android.lens.info", "availableApertures");
    g_tags.lens_info_minimumFocusDistance           = lookup_meta_tag("android.lens.info", "minimumFocusDistance");
    g_tags.lens_info_hyperfocalDistance             = lookup_meta_tag("android.lens.info", "hyperfocalDistance");
    g_tags.lens_info_focusDistanceCalibration       = lookup_meta_tag("android.lens.info", "focusDistanceCalibration");
    g_tags.lens_info_availableFilterDensities       = lookup_meta_tag("android.lens.info", "availableFilterDensities");
    g_tags.lens_info_availableOpticalStabilization  = lookup_meta_tag("android.lens.info", "availableOpticalStabilization");
    g_tags.sensor_orientation                       = lookup_meta_tag("android.sensor", "orientation");
    g_tags.sensor_timestamp                         = lookup_meta_tag("android.sensor", "timestamp");
    g_tags.sensor_exposureTime                      = lookup_meta_tag("android.sensor", "exposureTime");
    g_tags.sensor_frameDuration                     = lookup_meta_tag("android.sensor", "frameDuration");
    g_tags.sensor_sensitivity                       = lookup_meta_tag("android.sensor", "sensitivity");
    g_tags.sensor_maxAnalogSensitivity              = lookup_meta_tag("android.sensor", "maxAnalogSensitivity");
    g_tags.sensor_availableTestPatternModes         = lookup_meta_tag("android.sensor", "availableTestPatternModes");
    g_tags.sensor_info_activeArraySize              = lookup_meta_tag("android.sensor.info", "activeArraySize");
    g_tags.sensor_info_pixelArraySize               = lookup_meta_tag("android.sensor.info", "pixelArraySize");
    g_tags.sensor_info_preCorrectionActiveArraySize = lookup_meta_tag("android.sensor.info", "preCorrectionActiveArraySize");
    g_tags.sensor_info_physicalSize                 = lookup_meta_tag("android.sensor.info", "physicalSize");
    g_tags.sensor_info_timestampSource              = lookup_meta_tag("android.sensor.info", "timestampSource");
    g_tags.sensor_info_maxFrameDuration             = lookup_meta_tag("android.sensor.info", "maxFrameDuration");
    g_tags.scaler_availableStreamConfigurations     = lookup_meta_tag("android.scaler", "availableStreamConfigurations");
    g_tags.scaler_availableMinFrameDurations        = lookup_meta_tag("android.scaler", "availableMinFrameDurations");
    g_tags.scaler_availableStallDurations           = lookup_meta_tag("android.scaler", "availableStallDurations");
    g_tags.scaler_availableMaxDigitalZoom           = lookup_meta_tag("android.scaler", "availableMaxDigitalZoom");
    g_tags.scaler_croppingType                      = lookup_meta_tag("android.scaler", "croppingType");
    g_tags.scaler_cropRegion                        = lookup_meta_tag("android.scaler", "cropRegion");
    g_tags.control_aeAvailableAntibandingModes      = lookup_meta_tag("android.control", "aeAvailableAntibandingModes");
    g_tags.control_aeAvailableModes                 = lookup_meta_tag("android.control", "aeAvailableModes");
    g_tags.control_aeAvailableTargetFpsRanges       = lookup_meta_tag("android.control", "aeAvailableTargetFpsRanges");
    g_tags.control_aeCompensationRange              = lookup_meta_tag("android.control", "aeCompensationRange");
    g_tags.control_aeCompensationStep               = lookup_meta_tag("android.control", "aeCompensationStep");
    g_tags.control_aeLockAvailable                  = lookup_meta_tag("android.control", "aeLockAvailable");
    g_tags.control_afAvailableModes                 = lookup_meta_tag("android.control", "afAvailableModes");
    g_tags.control_awbAvailableModes                = lookup_meta_tag("android.control", "awbAvailableModes");
    g_tags.control_awbLockAvailable                 = lookup_meta_tag("android.control", "awbLockAvailable");
    g_tags.control_availableEffects                 = lookup_meta_tag("android.control", "availableEffects");
    g_tags.control_availableModes                   = lookup_meta_tag("android.control", "availableModes");
    g_tags.control_availableSceneModes              = lookup_meta_tag("android.control", "availableSceneModes");
    g_tags.control_availableVideoStabilizationModes = lookup_meta_tag("android.control", "availableVideoStabilizationModes");
    g_tags.control_maxRegions                       = lookup_meta_tag("android.control", "maxRegions");
    g_tags.control_zoomRatioRange                   = lookup_meta_tag("android.control", "zoomRatioRange");
    g_tags.control_captureIntent                    = lookup_meta_tag("android.control", "captureIntent");
    g_tags.control_aeMode                           = lookup_meta_tag("android.control", "aeMode");
    g_tags.control_aeState                          = lookup_meta_tag("android.control", "aeState");
    g_tags.control_aeTargetFpsRange                 = lookup_meta_tag("android.control", "aeTargetFpsRange");
    g_tags.control_afMode                           = lookup_meta_tag("android.control", "afMode");
    g_tags.control_afState                          = lookup_meta_tag("android.control", "afState");
    g_tags.control_awbMode                          = lookup_meta_tag("android.control", "awbMode");
    g_tags.control_awbState                         = lookup_meta_tag("android.control", "awbState");
    g_tags.control_mode                             = lookup_meta_tag("android.control", "mode");
    g_tags.control_aeAntibandingMode                = lookup_meta_tag("android.control", "aeAntibandingMode");
    g_tags.control_effectMode                       = lookup_meta_tag("android.control", "effectMode");
    g_tags.control_sceneMode                        = lookup_meta_tag("android.control", "sceneMode");
    g_tags.control_videoStabilizationMode           = lookup_meta_tag("android.control", "videoStabilizationMode");
    g_tags.control_zoomRatio                        = lookup_meta_tag("android.control", "zoomRatio");
    g_tags.control_aeExposureCompensation           = lookup_meta_tag("android.control", "aeExposureCompensation");
    g_tags.control_aeLock                           = lookup_meta_tag("android.control", "aeLock");
    g_tags.control_awbLock                          = lookup_meta_tag("android.control", "awbLock");
    g_tags.control_aePrecaptureTrigger              = lookup_meta_tag("android.control", "aePrecaptureTrigger");
    g_tags.control_afTrigger                        = lookup_meta_tag("android.control", "afTrigger");
    g_tags.flash_info_available                     = lookup_meta_tag("android.flash.info", "available");
    g_tags.flash_mode                               = lookup_meta_tag("android.flash", "mode");
    g_tags.flash_state                              = lookup_meta_tag("android.flash", "state");
    g_tags.jpeg_availableThumbnailSizes             = lookup_meta_tag("android.jpeg", "availableThumbnailSizes");
    g_tags.jpeg_maxSize                             = lookup_meta_tag("android.jpeg", "maxSize");
    g_tags.jpeg_quality                             = lookup_meta_tag("android.jpeg", "quality");
    g_tags.jpeg_orientation                         = lookup_meta_tag("android.jpeg", "orientation");
    g_tags.jpeg_thumbnailSize                       = lookup_meta_tag("android.jpeg", "thumbnailSize");
    g_tags.jpeg_thumbnailQuality                    = lookup_meta_tag("android.jpeg", "thumbnailQuality");
    g_tags.request_availableCapabilities            = lookup_meta_tag("android.request", "availableCapabilities");
    g_tags.request_maxNumOutputStreams              = lookup_meta_tag("android.request", "maxNumOutputStreams");
    g_tags.request_maxNumInputStreams               = lookup_meta_tag("android.request", "maxNumInputStreams");
    g_tags.request_partialResultCount               = lookup_meta_tag("android.request", "partialResultCount");
    g_tags.request_pipelineMaxDepth                 = lookup_meta_tag("android.request", "pipelineMaxDepth");
    g_tags.request_pipelineDepth                    = lookup_meta_tag("android.request", "pipelineDepth");
    g_tags.request_availableCharacteristicsKeys     = lookup_meta_tag("android.request", "availableCharacteristicsKeys");
    g_tags.request_availableRequestKeys             = lookup_meta_tag("android.request", "availableRequestKeys");
    g_tags.request_availableResultKeys              = lookup_meta_tag("android.request", "availableResultKeys");
    g_tags.sync_maxLatency                          = lookup_meta_tag("android.sync", "maxLatency");
    g_tags.statistics_info_availableFaceDetectModes = lookup_meta_tag("android.statistics.info", "availableFaceDetectModes");
    g_tags.statistics_info_maxFaceCount             = lookup_meta_tag("android.statistics.info", "maxFaceCount");
    g_tags.statistics_faceDetectMode                = lookup_meta_tag("android.statistics", "faceDetectMode");
    g_tags.statistics_sceneFlicker                  = lookup_meta_tag("android.statistics", "sceneFlicker");
    g_tags.noiseReduction_availableNoiseReductionModes = lookup_meta_tag("android.noiseReduction", "availableNoiseReductionModes");
    g_tags.noiseReduction_mode                      = lookup_meta_tag("android.noiseReduction", "mode");
    g_tags.edge_availableEdgeModes                  = lookup_meta_tag("android.edge", "availableEdgeModes");
    g_tags.edge_mode                                = lookup_meta_tag("android.edge", "mode");
    g_tags.colorCorrection_availableAberrationModes = lookup_meta_tag("android.colorCorrection", "availableAberrationModes");
    g_tags.colorCorrection_aberrationMode           = lookup_meta_tag("android.colorCorrection", "aberrationMode");
    g_tags.shading_availableModes                   = lookup_meta_tag("android.shading", "availableModes");
    g_tags.shading_mode                             = lookup_meta_tag("android.shading", "mode");
    g_tags.hotPixel_availableHotPixelModes          = lookup_meta_tag("android.hotPixel", "availableHotPixelModes");
    g_tags.hotPixel_mode                            = lookup_meta_tag("android.hotPixel", "mode");
    g_tags.distortionCorrection_availableModes      = lookup_meta_tag("android.distortionCorrection", "availableModes");
}

static void add_tag(camera_metadata_t* m, uint32_t tag, const void* data, size_t count) {
    if (tag == 0xFFFFFFFFu || !m) return;
    g_meta.addEntry(m, tag, data, count);
}

/* ============================================================================
 * libhardware.so Gralloc 0.2/0.3 module (works for gralloc.ranchu & gralloc.redroid)
 * ============================================================================ */

struct native_handle_t {
    int version; /* sizeof(native_handle_t) = 12 */
    int numFds;
    int numInts;
    int data[1];
};

struct android_ycbcr {
    void*    y;
    void*    cb;
    void*    cr;
    size_t   ystride;
    size_t   cstride;
    size_t   chroma_step;
    uint32_t reserved[8];
};

struct hw_module_t_lp64 {
    uint32_t    tag;
    uint16_t    module_api_version;
    uint16_t    hal_api_version;
    const char* id;
    const char* name;
    const char* author;
    void*       methods;
    void*       dso;
    uint64_t    reserved[25]; /* total 248 bytes */
};
static_assert(sizeof(hw_module_t_lp64) == 248, "hw_module_t LP64 size");

struct gralloc_module_t {
    hw_module_t_lp64 common;
    int (*registerBuffer)(const gralloc_module_t*, const native_handle_t*);
    int (*unregisterBuffer)(const gralloc_module_t*, const native_handle_t*);
    int (*lock)(const gralloc_module_t*, const native_handle_t*, int usage, int l, int t, int w, int h, void** vaddr);
    int (*unlock)(const gralloc_module_t*, const native_handle_t*);
    int (*perform)(const gralloc_module_t*, int op, ...);
    int (*lock_ycbcr)(const gralloc_module_t*, const native_handle_t*, int usage, int l, int t, int w, int h, android_ycbcr* ycbcr);
};

static const gralloc_module_t* g_gralloc = nullptr;

/* ============================================================================
 * Raw AF_UNIX + SCM_RIGHTS client for /ipc/camera.sock
 * ============================================================================ */

struct SockAddrUn { uint16_t sun_family; char sun_path[108]; };
struct IoVec { void* iov_base; size_t iov_len; };
struct MsgHdr {
    void* msg_name; uint32_t msg_namelen; uint32_t _pad0;
    IoVec* msg_iov; size_t msg_iovlen;
    void* msg_control; size_t msg_controllen;
    int32_t msg_flags; int32_t _pad1;
};
struct CMsgHdr { size_t cmsg_len; int32_t cmsg_level; int32_t cmsg_type; };

static bool sock_write_all(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    size_t sent = 0;
    while (sent < len) {
        long n = sys6(NR_sendto, fd, reinterpret_cast<long>(p + sent),
                      static_cast<long>(len - sent), MSG_NOSIGNAL_, 0, 0);
        if (n == -EINTR_) continue;
        if (n <= 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

static bool sock_read_all(int fd, void* buf, size_t len) {
    uint8_t* p = static_cast<uint8_t*>(buf);
    size_t got = 0;
    while (got < len) {
        long n = sys6(NR_recvfrom, fd, reinterpret_cast<long>(p + got),
                      static_cast<long>(len - got), 0, 0, 0);
        if (n == -EINTR_) continue;
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

static bool sock_recv_resp_with_fd(int fd, SvboxCamResp* resp, int* outFd) {
    *outFd = -1;
    IoVec iov{resp, sizeof(*resp)};
    alignas(8) uint8_t cbuf[64];
    mem_zero(cbuf, sizeof(cbuf));
    MsgHdr msg{};
    msg.msg_iov = &iov;
    msg.msg_iovlen = 1;
    msg.msg_control = cbuf;
    msg.msg_controllen = sizeof(cbuf);
    long n = 0;
    do {
        n = sys6(NR_recvmsg, fd, reinterpret_cast<long>(&msg), 0, 0, 0, 0);
    } while (n == -EINTR_);
    if (n <= 0) return false;
    if (msg.msg_controllen >= sizeof(CMsgHdr) + sizeof(int)) {
        auto* cm = reinterpret_cast<CMsgHdr*>(cbuf);
        if (cm->cmsg_level == SOL_SOCKET_ && cm->cmsg_type == SCM_RIGHTS_ &&
            cm->cmsg_len >= sizeof(CMsgHdr) + sizeof(int)) {
            mem_copy(outFd, cbuf + sizeof(CMsgHdr), sizeof(int));
        }
    }
    if (static_cast<size_t>(n) < sizeof(*resp)) {
        return sock_read_all(fd, reinterpret_cast<uint8_t*>(resp) + n,
                             sizeof(*resp) - static_cast<size_t>(n));
    }
    return true;
}

static int connect_cam_sock() {
    int fd = static_cast<int>(sys6(NR_socket, AF_UNIX_, SOCK_STREAM_ | SOCK_CLOEXEC_, 0, 0, 0, 0));
    if (fd < 0) return -1;
    SockAddrUn addr{};
    addr.sun_family = AF_UNIX_;
    const char* path = "/ipc/camera.sock";
    mem_copy(addr.sun_path, path, cstrlen(path) + 1);
    if (sys6(NR_connect, fd, reinterpret_cast<long>(&addr), sizeof(addr), 0, 0, 0) < 0) {
        sys6(NR_close, fd, 0, 0, 0, 0, 0);
        return -1;
    }
    return fd;
}

/* ============================================================================
 * AIDL Parcel Helpers (Binary-verified against Android 14 camera-V2-ndk.so)
 * ============================================================================ */

static void write_ok_status(AParcel* out) {
    AStatus* st = g_b.statusNewOk();
    g_b.writeStatusHeader(out, st);
    g_b.statusDelete(st);
}

static void write_sse_status(AParcel* out, int32_t code) {
    AStatus* st = g_b.statusFromSSE(code);
    g_b.writeStatusHeader(out, st);
    g_b.statusDelete(st);
}

static int32_t parcelable_begin(AParcel* out) {
    int32_t start = g_b.getPos(out);
    g_b.writeInt32(out, 0);
    return start;
}

static void parcelable_end(AParcel* out, int32_t start) {
    int32_t end = g_b.getPos(out);
    g_b.setPos(out, start);
    g_b.writeInt32(out, end - start);
    g_b.setPos(out, end);
}

struct StrBuf { char data[128]; int32_t len; };
static bool str_buf_alloc(void* user, int32_t len, char** outBuf) {
    auto* sb = static_cast<StrBuf*>(user);
    if (len < 0) {
        sb->data[0] = '\0';
        sb->len = 0;
        *outBuf = nullptr;
        return true;
    }
    if (len >= static_cast<int32_t>(sizeof(sb->data))) {
        char* heap = static_cast<char*>(malloc(static_cast<size_t>(len) + 1u));
        if (!heap) return false;
        *outBuf = heap;
        sb->len = len;
        return true;
    }
    sb->len = len;
    *outBuf = sb->data;
    return true;
}

static void read_str_into(const AParcel* in, char* dst, size_t dstCap) {
    StrBuf sb{};
    sb.data[0] = '\0';
    g_b.readString(in, &sb, &str_buf_alloc);
    if (sb.len >= static_cast<int32_t>(sizeof(sb.data))) {
        dst[0] = '\0';
        return;
    }
    size_t copyN = cstrlen(sb.data);
    if (copyN >= dstCap) copyN = dstCap - 1u;
    mem_copy(dst, sb.data, copyN);
    dst[copyN] = '\0';
}

static void skip_parcelable(const AParcel* in) {
    int32_t nonNull = 0;
    if (g_b.readInt32(in, &nonNull) != 0 || !nonNull) return;
    int32_t start = g_b.getPos(in);
    int32_t sz = 0;
    if (g_b.readInt32(in, &sz) == 0 && sz >= 4) {
        g_b.setPos(in, start + sz);
    }
}

static void write_empty_native_handle(AParcel* out) {
    g_b.writeInt32(out, 1); /* non-null NativeHandle */
    int32_t st = parcelable_begin(out);
    g_b.writeInt32(out, 0); /* fds.length = 0 */
    g_b.writeInt32(out, 0); /* ints.length = 0 */
    parcelable_end(out, st);
}

static void write_camera_metadata(AParcel* out, camera_metadata_t* meta) {
    g_b.writeInt32(out, 1); /* non-null CameraMetadata */
    int32_t st = parcelable_begin(out);
    if (meta) {
        if (g_meta.sortMeta) g_meta.sortMeta(meta);
        size_t sz = g_meta.getCompactSize(meta);
        void* buf = malloc(sz);
        if (buf) {
            g_meta.copyMeta(buf, sz, meta);
            g_b.writeByteArray(out, static_cast<const int8_t*>(buf), static_cast<int32_t>(sz));
            free(buf);
        } else {
            g_b.writeByteArray(out, nullptr, 0);
        }
    } else {
        g_b.writeByteArray(out, nullptr, 0);
    }
    parcelable_end(out, st);
}

static void write_empty_mq_descriptor(AParcel* out) {
    g_b.writeInt32(out, 1); /* non-null MQDescriptor */
    int32_t st = parcelable_begin(out);
    g_b.writeInt32(out, 0); /* grantors[] = empty */
    write_empty_native_handle(out);
    g_b.writeInt32(out, 0); /* quantum = 0 */
    g_b.writeInt32(out, 0); /* flags = 0 */
    parcelable_end(out, st);
}

/* Read android.hardware.common.NativeHandle into a heap-allocated native_handle_t*
 * (returns nullptr if handle is empty). Caller owns returned handle and its dup'd fds. */
static native_handle_t* read_native_handle(const AParcel* in) {
    int32_t nonNull = 0;
    if (g_b.readInt32(in, &nonNull) != 0 || !nonNull) return nullptr;
    int32_t start = g_b.getPos(in);
    int32_t sz = 0;
    if (g_b.readInt32(in, &sz) != 0 || sz < 4) return nullptr;

    int fds[16];
    int32_t nfds = 0;
    int32_t rawNfds = 0;
    if (g_b.readInt32(in, &rawNfds) == 0 && rawNfds > 0) {
        for (int32_t i = 0; i < rawNfds; ++i) {
            int fd = -1;
            if (g_b.readPfd(in, &fd) == 0 && fd >= 0) {
                if (nfds < 16) fds[nfds++] = fd;
                else sys6(NR_close, fd, 0, 0, 0, 0, 0);
            }
        }
    }
    int32_t nints = 0;
    int32_t ints[128];
    int32_t keptInts = 0;
    if (g_b.getPos(in) - start < sz && g_b.readInt32(in, &nints) == 0 && nints > 0) {
        for (int32_t i = 0; i < nints; ++i) {
            int32_t v = 0;
            g_b.readInt32(in, &v);
            if (keptInts < 128) ints[keptInts++] = v;
        }
    }
    g_b.setPos(in, start + sz);

    if (nfds == 0 && keptInts == 0) return nullptr;

    size_t allocSz = sizeof(int) * static_cast<size_t>(3 + nfds + keptInts);
    auto* nh = static_cast<native_handle_t*>(malloc(allocSz));
    if (!nh) {
        for (int i = 0; i < nfds; ++i) sys6(NR_close, fds[i], 0, 0, 0, 0, 0);
        return nullptr;
    }
    nh->version = 12; /* sizeof(native_handle_t) header */
    nh->numFds = nfds;
    nh->numInts = keptInts;
    for (int i = 0; i < nfds; ++i) nh->data[i] = fds[i];
    for (int i = 0; i < keptInts; ++i) nh->data[nfds + i] = ints[i];
    return nh;
}

static void free_native_handle(native_handle_t* nh, bool unregister) {
    if (!nh) return;
    if (unregister && g_gralloc && g_gralloc->unregisterBuffer) {
        g_gralloc->unregisterBuffer(g_gralloc, nh);
    }
    for (int i = 0; i < nh->numFds; ++i) {
        if (nh->data[i] >= 0) sys6(NR_close, nh->data[i], 0, 0, 0, 0, 0);
    }
    free(nh);
}

/* ============================================================================
 * Pixel Format Fillers (NV21 -> Android YCbCr_420_888 / RGBA_8888 / BLOB JPEG)
 * ============================================================================ */

static void fill_ycbcr_from_nv21(const uint8_t* srcNv21, uint32_t srcW, uint32_t srcH,
                                 const android_ycbcr& dst, uint32_t dstW, uint32_t dstH) {
    if (!srcNv21 || !dst.y || !dst.cb || !dst.cr || srcW < 2 || srcH < 2 || dstW < 2 || dstH < 2) return;
    const uint8_t* srcY = srcNv21;
    const uint8_t* srcVU = srcNv21 + static_cast<size_t>(srcW) * srcH;
    uint8_t* dstY = static_cast<uint8_t*>(dst.y);
    uint8_t* dstCb = static_cast<uint8_t*>(dst.cb);
    uint8_t* dstCr = static_cast<uint8_t*>(dst.cr);

    if (srcW == dstW && srcH == dstH) {
        for (uint32_t y = 0; y < dstH; ++y) {
            mem_copy(dstY + y * dst.ystride, srcY + static_cast<size_t>(y) * srcW, dstW);
        }
        const uint32_t cw = dstW / 2u, ch = dstH / 2u;
        if (dst.chroma_step == 2 && dstCr + 1 == dstCb) {
            /* Direct NV21 -> NV21 */
            for (uint32_t y = 0; y < ch; ++y) {
                mem_copy(dstCr + y * dst.cstride, srcVU + static_cast<size_t>(y) * srcW, dstW);
            }
        } else {
            for (uint32_t y = 0; y < ch; ++y) {
                const uint8_t* sRow = srcVU + static_cast<size_t>(y) * srcW;
                uint8_t* dCb = dstCb + y * dst.cstride;
                uint8_t* dCr = dstCr + y * dst.cstride;
                for (uint32_t x = 0; x < cw; ++x) {
                    dCr[x * dst.chroma_step] = sRow[x * 2u];
                    dCb[x * dst.chroma_step] = sRow[x * 2u + 1u];
                }
            }
        }
        return;
    }

    /* Fast nearest-neighbor scaling when stream size != OH_Camera active profile */
    for (uint32_t y = 0; y < dstH; ++y) {
        uint32_t sy = (y * srcH) / dstH;
        const uint8_t* sRow = srcY + static_cast<size_t>(sy) * srcW;
        uint8_t* dRow = dstY + y * dst.ystride;
        for (uint32_t x = 0; x < dstW; ++x) {
            dRow[x] = sRow[(x * srcW) / dstW];
        }
    }
    const uint32_t cw = dstW / 2u, ch = dstH / 2u;
    const uint32_t scw = srcW / 2u, sch = srcH / 2u;
    for (uint32_t y = 0; y < ch; ++y) {
        uint32_t sy = (y * sch) / ch;
        const uint8_t* sRow = srcVU + static_cast<size_t>(sy) * srcW;
        uint8_t* dCb = dstCb + y * dst.cstride;
        uint8_t* dCr = dstCr + y * dst.cstride;
        for (uint32_t x = 0; x < cw; ++x) {
            uint32_t sx = (x * scw) / cw;
            dCr[x * dst.chroma_step] = sRow[sx * 2u];
            dCb[x * dst.chroma_step] = sRow[sx * 2u + 1u];
        }
    }
}

static inline uint8_t clamp_u8(int v) {
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static void fill_rgba_from_nv21(const uint8_t* srcNv21, uint32_t srcW, uint32_t srcH,
                                uint8_t* dstRgba, uint32_t dstW, uint32_t dstH) {
    if (!srcNv21 || !dstRgba || srcW < 2 || srcH < 2 || dstW < 2 || dstH < 2) return;
    const uint8_t* srcY = srcNv21;
    const uint8_t* srcVU = srcNv21 + static_cast<size_t>(srcW) * srcH;
    for (uint32_t y = 0; y < dstH; ++y) {
        uint32_t sy = (y * srcH) / dstH;
        const uint8_t* yRow = srcY + static_cast<size_t>(sy) * srcW;
        const uint8_t* vuRow = srcVU + static_cast<size_t>(sy >> 1) * srcW;
        uint8_t* out = dstRgba + static_cast<size_t>(y) * dstW * 4u;
        for (uint32_t x = 0; x < dstW; ++x) {
            uint32_t sx = (x * srcW) / dstW;
            int Y = static_cast<int>(yRow[sx]);
            int V = static_cast<int>(vuRow[(sx & ~1u)]) - 128;
            int U = static_cast<int>(vuRow[(sx & ~1u) + 1u]) - 128;
            int R = Y + ((359 * V) >> 8);
            int G = Y - ((88 * U + 183 * V) >> 8);
            int B = Y + ((454 * U) >> 8);
            out[x * 4u + 0] = clamp_u8(R);
            out[x * 4u + 1] = clamp_u8(G);
            out[x * 4u + 2] = clamp_u8(B);
            out[x * 4u + 3] = 255;
        }
    }
}

/* ============================================================================
 * Global Discovered Cameras & AIDL Binder Classes
 * ============================================================================ */

static SvboxCamInfo g_cams[SVBOX_CAM_MAX_CAMERAS];
static uint32_t g_camCount = 0;

static AIBinder_Class* g_clsProvider = nullptr;
static AIBinder_Class* g_clsDevice   = nullptr;
static AIBinder_Class* g_clsSession  = nullptr;
static AIBinder_Class* g_clsCallback = nullptr;

static void refresh_camera_list() {
    int fd = connect_cam_sock();
    if (fd >= 0) {
        SvboxCamReq req{ SVBOX_CAM_MAGIC, SVBOX_CAM_CMD_LIST, 0, 0, 0, 0 };
        SvboxCamResp resp{};
        if (sock_write_all(fd, &req, sizeof(req)) &&
            sock_read_all(fd, &resp, sizeof(resp)) &&
            resp.magic == SVBOX_CAM_MAGIC && resp.status == 0 && resp.count > 0) {
            uint32_t n = resp.count > SVBOX_CAM_MAX_CAMERAS ? SVBOX_CAM_MAX_CAMERAS : resp.count;
            uint32_t ok = 0;
            for (uint32_t i = 0; i < n; ++i) {
                if (sock_read_all(fd, &g_cams[i], sizeof(SvboxCamInfo))) {
                    ok++;
                }
            }
            if (ok > 0) g_camCount = ok;
        }
        sys6(NR_close, fd, 0, 0, 0, 0, 0);
    }
    if (g_camCount == 0) {
        /* Fallback default single camera if CameraBridge isn't up yet */
        g_camCount = 1;
        mem_zero(&g_cams[0], sizeof(g_cams[0]));
        g_cams[0].camera_idx = 0;
        g_cams[0].facing = SVBOX_CAM_FACING_FRONT;
        g_cams[0].orientation = 0;
        g_cams[0].native_w = 1280;
        g_cams[0].native_h = 720;
        g_cams[0].num_sizes = 2;
        g_cams[0].widths[0] = 1280; g_cams[0].heights[0] = 720;
        g_cams[0].widths[1] = 640;  g_cams[0].heights[1] = 480;
    }
}

/* Build full valid Android 14 LIMITED-level CameraCharacteristics metadata */
static camera_metadata_t* build_characteristics(const SvboxCamInfo& cam) {
    camera_metadata_t* m = g_meta.alloc(128, 8192);
    if (!m) return nullptr;

    uint32_t maxW = cam.native_w ? cam.native_w : 1280u;
    uint32_t maxH = cam.native_h ? cam.native_h : 720u;
    uint32_t nsizes = cam.num_sizes ? cam.num_sizes : 2u;
    if (nsizes > SVBOX_CAM_MAX_SIZES) nsizes = SVBOX_CAM_MAX_SIZES;
    for (uint32_t i = 0; i < nsizes; ++i) {
        if (cam.widths[i] > maxW) maxW = cam.widths[i];
        if (cam.heights[i] > maxH) maxH = cam.heights[i];
    }

    uint8_t hwLevel = 0; /* ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED */
    add_tag(m, g_tags.info_supportedHardwareLevel, &hwLevel, 1);

    uint8_t facing = static_cast<uint8_t>(cam.facing <= 2u ? cam.facing : 0u);
    add_tag(m, g_tags.lens_facing, &facing, 1);

    float focal = 3.5f;
    float aperture = 2.0f;
    float minFocus = 0.0f;
    float hyperfocal = 0.0f;
    float filtDens = 0.0f;
    uint8_t focusCal = 0;
    uint8_t ois = 0;
    add_tag(m, g_tags.lens_info_availableFocalLengths, &focal, 1);
    add_tag(m, g_tags.lens_info_availableApertures, &aperture, 1);
    add_tag(m, g_tags.lens_info_minimumFocusDistance, &minFocus, 1);
    add_tag(m, g_tags.lens_info_hyperfocalDistance, &hyperfocal, 1);
    add_tag(m, g_tags.lens_info_focusDistanceCalibration, &focusCal, 1);
    add_tag(m, g_tags.lens_info_availableFilterDensities, &filtDens, 1);
    add_tag(m, g_tags.lens_info_availableOpticalStabilization, &ois, 1);

    int32_t orient = static_cast<int32_t>(cam.orientation);
    add_tag(m, g_tags.sensor_orientation, &orient, 1);
    int32_t activeArr[4] = { 0, 0, static_cast<int32_t>(maxW), static_cast<int32_t>(maxH) };
    int32_t pixelArr[2] = { static_cast<int32_t>(maxW), static_cast<int32_t>(maxH) };
    float physSize[2] = { 4.8f, 3.6f };
    uint8_t tsSrc = 1; /* REALTIME (CLOCK_BOOTTIME) */
    int64_t maxDur = 100000000LL;
    int32_t maxIso = 800;
    int32_t testPat = 0;
    add_tag(m, g_tags.sensor_info_activeArraySize, activeArr, 4);
    add_tag(m, g_tags.sensor_info_pixelArraySize, pixelArr, 2);
    add_tag(m, g_tags.sensor_info_preCorrectionActiveArraySize, activeArr, 4);
    add_tag(m, g_tags.sensor_info_physicalSize, physSize, 2);
    add_tag(m, g_tags.sensor_info_timestampSource, &tsSrc, 1);
    add_tag(m, g_tags.sensor_info_maxFrameDuration, &maxDur, 1);
    add_tag(m, g_tags.sensor_maxAnalogSensitivity, &maxIso, 1);
    add_tag(m, g_tags.sensor_availableTestPatternModes, &testPat, 1);

    /* Stream configurations: IMPLEMENTATION_DEFINED, YCbCr_420_888, BLOB for each size */
    int32_t streamCfgs[SVBOX_CAM_MAX_SIZES * 3 * 4];
    int64_t minDurs[SVBOX_CAM_MAX_SIZES * 3 * 4];
    int64_t stallDurs[SVBOX_CAM_MAX_SIZES * 3 * 4];
    size_t cfgCount = 0;
    static const int32_t kFmts[3] = {
        HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED,
        HAL_PIXEL_FORMAT_YCbCr_420_888,
        HAL_PIXEL_FORMAT_BLOB
    };
    for (uint32_t i = 0; i < nsizes; ++i) {
        int32_t w = static_cast<int32_t>(cam.widths[i] ? cam.widths[i] : 640u);
        int32_t h = static_cast<int32_t>(cam.heights[i] ? cam.heights[i] : 480u);
        for (int f = 0; f < 3; ++f) {
            streamCfgs[cfgCount * 4 + 0] = kFmts[f];
            streamCfgs[cfgCount * 4 + 1] = w;
            streamCfgs[cfgCount * 4 + 2] = h;
            streamCfgs[cfgCount * 4 + 3] = 0; /* OUTPUT */

            minDurs[cfgCount * 4 + 0] = kFmts[f];
            minDurs[cfgCount * 4 + 1] = w;
            minDurs[cfgCount * 4 + 2] = h;
            minDurs[cfgCount * 4 + 3] = 33333333LL; /* 30 fps */

            stallDurs[cfgCount * 4 + 0] = kFmts[f];
            stallDurs[cfgCount * 4 + 1] = w;
            stallDurs[cfgCount * 4 + 2] = h;
            stallDurs[cfgCount * 4 + 3] = (kFmts[f] == HAL_PIXEL_FORMAT_BLOB) ? 33333333LL : 0LL;
            cfgCount++;
        }
    }
    add_tag(m, g_tags.scaler_availableStreamConfigurations, streamCfgs, cfgCount * 4);
    add_tag(m, g_tags.scaler_availableMinFrameDurations, minDurs, cfgCount * 4);
    add_tag(m, g_tags.scaler_availableStallDurations, stallDurs, cfgCount * 4);
    float maxZoom = 4.0f;
    uint8_t cropType = 0;
    add_tag(m, g_tags.scaler_availableMaxDigitalZoom, &maxZoom, 1);
    add_tag(m, g_tags.scaler_croppingType, &cropType, 1);

    uint8_t abModes[2] = { 0, 3 };
    uint8_t aeModes[2] = { 0, 1 };
    int32_t fpsRanges[4] = { 15, 30, 30, 30 };
    int32_t aeCompRange[2] = { 0, 0 };
    int32_t aeCompStep[2] = { 0, 1 };
    uint8_t zeroByte = 0;
    uint8_t afModes[3] = { 0, 1, 4 };
    uint8_t awbModes[2] = { 0, 1 };
    uint8_t ctrlModes[2] = { 0, 1 };
    int32_t maxRegions[3] = { 0, 0, 0 };
    float zoomRange[2] = { 1.0f, 4.0f };
    add_tag(m, g_tags.control_aeAvailableAntibandingModes, abModes, 2);
    add_tag(m, g_tags.control_aeAvailableModes, aeModes, 2);
    add_tag(m, g_tags.control_aeAvailableTargetFpsRanges, fpsRanges, 4);
    add_tag(m, g_tags.control_aeCompensationRange, aeCompRange, 2);
    add_tag(m, g_tags.control_aeCompensationStep, aeCompStep, 1); /* 1 rational = 2 int32s */
    add_tag(m, g_tags.control_aeLockAvailable, &zeroByte, 1);
    add_tag(m, g_tags.control_afAvailableModes, afModes, 3);
    add_tag(m, g_tags.control_awbAvailableModes, awbModes, 2);
    add_tag(m, g_tags.control_awbLockAvailable, &zeroByte, 1);
    add_tag(m, g_tags.control_availableEffects, &zeroByte, 1);
    add_tag(m, g_tags.control_availableModes, ctrlModes, 2);
    add_tag(m, g_tags.control_availableSceneModes, &zeroByte, 1);
    add_tag(m, g_tags.control_availableVideoStabilizationModes, &zeroByte, 1);
    add_tag(m, g_tags.control_maxRegions, maxRegions, 3);
    add_tag(m, g_tags.control_zoomRatioRange, zoomRange, 2);

    add_tag(m, g_tags.flash_info_available, &zeroByte, 1);

    int32_t thumbSizes[4] = { 0, 0, 160, 120 };
    int32_t jpegMaxSz = 4 * 1024 * 1024;
    add_tag(m, g_tags.jpeg_availableThumbnailSizes, thumbSizes, 4);
    add_tag(m, g_tags.jpeg_maxSize, &jpegMaxSz, 1);

    uint8_t capBackward = 0; /* BACKWARD_COMPATIBLE */
    int32_t maxOutStreams[3] = { 0, 2, 1 };
    int32_t maxInStreams = 0;
    int32_t partialCnt = 1;
    uint8_t pipeDepth = 4;
    int32_t syncLat = -1; /* UNKNOWN */
    int32_t maxFaces = 0;
    uint8_t nrModes[2] = { 0, 1 };
    add_tag(m, g_tags.request_availableCapabilities, &capBackward, 1);
    add_tag(m, g_tags.request_maxNumOutputStreams, maxOutStreams, 3);
    add_tag(m, g_tags.request_maxNumInputStreams, &maxInStreams, 1);
    add_tag(m, g_tags.request_partialResultCount, &partialCnt, 1);
    add_tag(m, g_tags.request_pipelineMaxDepth, &pipeDepth, 1);
    add_tag(m, g_tags.sync_maxLatency, &syncLat, 1);
    add_tag(m, g_tags.statistics_info_availableFaceDetectModes, &zeroByte, 1);
    add_tag(m, g_tags.statistics_info_maxFaceCount, &maxFaces, 1);
    add_tag(m, g_tags.noiseReduction_availableNoiseReductionModes, nrModes, 2);
    add_tag(m, g_tags.edge_availableEdgeModes, &zeroByte, 1);
    add_tag(m, g_tags.colorCorrection_availableAberrationModes, &zeroByte, 1);
    add_tag(m, g_tags.shading_availableModes, &zeroByte, 1);
    add_tag(m, g_tags.hotPixel_availableHotPixelModes, &zeroByte, 1);
    add_tag(m, g_tags.distortionCorrection_availableModes, &zeroByte, 1);

    int32_t reqKeys[] = {
        static_cast<int32_t>(g_tags.control_captureIntent),
        static_cast<int32_t>(g_tags.control_aeMode),
        static_cast<int32_t>(g_tags.control_aeTargetFpsRange),
        static_cast<int32_t>(g_tags.control_afMode),
        static_cast<int32_t>(g_tags.control_awbMode),
        static_cast<int32_t>(g_tags.control_mode),
        static_cast<int32_t>(g_tags.control_aeAntibandingMode),
        static_cast<int32_t>(g_tags.control_effectMode),
        static_cast<int32_t>(g_tags.control_sceneMode),
        static_cast<int32_t>(g_tags.control_videoStabilizationMode),
        static_cast<int32_t>(g_tags.control_zoomRatio),
        static_cast<int32_t>(g_tags.flash_mode),
        static_cast<int32_t>(g_tags.jpeg_quality),
        static_cast<int32_t>(g_tags.jpeg_orientation),
        static_cast<int32_t>(g_tags.jpeg_thumbnailSize),
        static_cast<int32_t>(g_tags.jpeg_thumbnailQuality),
        static_cast<int32_t>(g_tags.noiseReduction_mode),
        static_cast<int32_t>(g_tags.statistics_faceDetectMode),
    };
    add_tag(m, g_tags.request_availableRequestKeys, reqKeys, sizeof(reqKeys) / sizeof(reqKeys[0]));

    int32_t resKeys[] = {
        static_cast<int32_t>(g_tags.sensor_timestamp),
        static_cast<int32_t>(g_tags.sensor_exposureTime),
        static_cast<int32_t>(g_tags.sensor_frameDuration),
        static_cast<int32_t>(g_tags.sensor_sensitivity),
        static_cast<int32_t>(g_tags.control_aeMode),
        static_cast<int32_t>(g_tags.control_aeState),
        static_cast<int32_t>(g_tags.control_aeTargetFpsRange),
        static_cast<int32_t>(g_tags.control_aeExposureCompensation),
        static_cast<int32_t>(g_tags.control_aeLock),
        static_cast<int32_t>(g_tags.control_afMode),
        static_cast<int32_t>(g_tags.control_afState),
        static_cast<int32_t>(g_tags.control_awbMode),
        static_cast<int32_t>(g_tags.control_awbState),
        static_cast<int32_t>(g_tags.control_awbLock),
        static_cast<int32_t>(g_tags.control_mode),
        static_cast<int32_t>(g_tags.control_captureIntent),
        static_cast<int32_t>(g_tags.control_zoomRatio),
        static_cast<int32_t>(g_tags.flash_mode),
        static_cast<int32_t>(g_tags.flash_state),
        static_cast<int32_t>(g_tags.lens_state),
        static_cast<int32_t>(g_tags.lens_focalLength),
        static_cast<int32_t>(g_tags.lens_aperture),
        static_cast<int32_t>(g_tags.scaler_cropRegion),
        static_cast<int32_t>(g_tags.jpeg_quality),
        static_cast<int32_t>(g_tags.jpeg_orientation),
        static_cast<int32_t>(g_tags.request_pipelineDepth),
        static_cast<int32_t>(g_tags.statistics_faceDetectMode),
        static_cast<int32_t>(g_tags.statistics_sceneFlicker),
    };
    add_tag(m, g_tags.request_availableResultKeys, resKeys, sizeof(resKeys) / sizeof(resKeys[0]));

    int32_t charKeys[] = {
        static_cast<int32_t>(g_tags.info_supportedHardwareLevel),
        static_cast<int32_t>(g_tags.lens_facing),
        static_cast<int32_t>(g_tags.sensor_orientation),
        static_cast<int32_t>(g_tags.sensor_info_activeArraySize),
        static_cast<int32_t>(g_tags.sensor_info_pixelArraySize),
        static_cast<int32_t>(g_tags.scaler_availableStreamConfigurations),
        static_cast<int32_t>(g_tags.scaler_availableMinFrameDurations),
        static_cast<int32_t>(g_tags.scaler_availableStallDurations),
        static_cast<int32_t>(g_tags.control_aeAvailableModes),
        static_cast<int32_t>(g_tags.control_aeAvailableTargetFpsRanges),
        static_cast<int32_t>(g_tags.control_afAvailableModes),
        static_cast<int32_t>(g_tags.control_awbAvailableModes),
        static_cast<int32_t>(g_tags.request_availableCapabilities),
        static_cast<int32_t>(g_tags.request_maxNumOutputStreams),
        static_cast<int32_t>(g_tags.jpeg_maxSize),
    };
    add_tag(m, g_tags.request_availableCharacteristicsKeys, charKeys, sizeof(charKeys) / sizeof(charKeys[0]));
    return m;
}

static camera_metadata_t* build_default_request(int32_t templateId, const SvboxCamInfo& cam) {
    camera_metadata_t* m = g_meta.alloc(48, 1024);
    if (!m) return nullptr;
    uint32_t maxW = cam.native_w ? cam.native_w : 1280u;
    uint32_t maxH = cam.native_h ? cam.native_h : 720u;
    uint32_t nsizes = cam.num_sizes ? cam.num_sizes : 2u;
    if (nsizes > SVBOX_CAM_MAX_SIZES) nsizes = SVBOX_CAM_MAX_SIZES;
    for (uint32_t i = 0; i < nsizes; ++i) {
        if (cam.widths[i] > maxW) maxW = cam.widths[i];
        if (cam.heights[i] > maxH) maxH = cam.heights[i];
    }

    uint8_t intent = 1; /* PREVIEW */
    if (templateId == 2) intent = 2; /* STILL_CAPTURE */
    else if (templateId == 3) intent = 3; /* VIDEO_RECORD */
    else if (templateId == 4) intent = 4; /* VIDEO_SNAPSHOT */
    else if (templateId == 5) intent = 5; /* ZERO_SHUTTER_LAG */

    uint8_t one = 1, zero = 0, afCont = 4, abAuto = 3, jpegQ = 85;
    int32_t fps[2] = { 15, 30 };
    int32_t orient = 0;
    int32_t thumbSz[2] = { 0, 0 };
    int32_t aeComp = 0;
    int32_t crop[4] = { 0, 0, static_cast<int32_t>(maxW), static_cast<int32_t>(maxH) };
    float zoom = 1.0f;
    float focal = 3.5f;
    float aperture = 2.0f;
    float filtDens = 0.0f;
    add_tag(m, g_tags.control_captureIntent, &intent, 1);
    add_tag(m, g_tags.control_mode, &one, 1);
    add_tag(m, g_tags.control_aeMode, &one, 1);
    add_tag(m, g_tags.control_aeTargetFpsRange, fps, 2);
    add_tag(m, g_tags.control_aeAntibandingMode, &abAuto, 1);
    add_tag(m, g_tags.control_aeExposureCompensation, &aeComp, 1);
    add_tag(m, g_tags.control_aeLock, &zero, 1);
    add_tag(m, g_tags.control_aePrecaptureTrigger, &zero, 1);
    add_tag(m, g_tags.control_afMode, &afCont, 1);
    add_tag(m, g_tags.control_afTrigger, &zero, 1);
    add_tag(m, g_tags.control_awbMode, &one, 1);
    add_tag(m, g_tags.control_awbLock, &zero, 1);
    add_tag(m, g_tags.control_effectMode, &zero, 1);
    add_tag(m, g_tags.control_sceneMode, &zero, 1);
    add_tag(m, g_tags.control_videoStabilizationMode, &zero, 1);
    add_tag(m, g_tags.control_zoomRatio, &zoom, 1);
    add_tag(m, g_tags.lens_focalLength, &focal, 1);
    add_tag(m, g_tags.lens_aperture, &aperture, 1);
    add_tag(m, g_tags.lens_filterDensity, &filtDens, 1);
    add_tag(m, g_tags.lens_opticalStabilizationMode, &zero, 1);
    add_tag(m, g_tags.scaler_cropRegion, crop, 4);
    add_tag(m, g_tags.flash_mode, &zero, 1);
    add_tag(m, g_tags.jpeg_quality, &jpegQ, 1);
    add_tag(m, g_tags.jpeg_orientation, &orient, 1);
    add_tag(m, g_tags.jpeg_thumbnailSize, thumbSz, 2);
    add_tag(m, g_tags.jpeg_thumbnailQuality, &jpegQ, 1);
    add_tag(m, g_tags.noiseReduction_mode, &one, 1);
    add_tag(m, g_tags.edge_mode, &zero, 1);
    add_tag(m, g_tags.colorCorrection_aberrationMode, &zero, 1);
    add_tag(m, g_tags.shading_mode, &zero, 1);
    add_tag(m, g_tags.hotPixel_mode, &zero, 1);
    add_tag(m, g_tags.statistics_faceDetectMode, &zero, 1);
    return m;
}

static camera_metadata_t* build_result_metadata(int64_t tsNs, bool isStill, const SvboxCamInfo& cam) {
    camera_metadata_t* m = g_meta.alloc(48, 1024);
    if (!m) return nullptr;
    uint32_t maxW = cam.native_w ? cam.native_w : 1280u;
    uint32_t maxH = cam.native_h ? cam.native_h : 720u;
    uint32_t nsizes = cam.num_sizes ? cam.num_sizes : 2u;
    if (nsizes > SVBOX_CAM_MAX_SIZES) nsizes = SVBOX_CAM_MAX_SIZES;
    for (uint32_t i = 0; i < nsizes; ++i) {
        if (cam.widths[i] > maxW) maxW = cam.widths[i];
        if (cam.heights[i] > maxH) maxH = cam.heights[i];
    }

    uint8_t one = 1, two = 2, zero = 0, abAuto = 3, afCont = 4, afFocused = 4, jpegQ = 85;
    uint8_t intent = isStill ? 2 : 1;
    int32_t fps[2] = { 15, 30 };
    int32_t aeComp = 0;
    int32_t iso = 200;
    int32_t orient = 0;
    int32_t thumbSz[2] = { 0, 0 };
    int32_t crop[4] = { 0, 0, static_cast<int32_t>(maxW), static_cast<int32_t>(maxH) };
    int64_t expNs = 16666666LL;
    int64_t frameDurNs = 33333333LL;
    float focal = 3.5f, aperture = 2.0f, zoom = 1.0f, filtDens = 0.0f;
    add_tag(m, g_tags.sensor_timestamp, &tsNs, 1);
    add_tag(m, g_tags.sensor_exposureTime, &expNs, 1);
    add_tag(m, g_tags.sensor_frameDuration, &frameDurNs, 1);
    add_tag(m, g_tags.sensor_sensitivity, &iso, 1);
    add_tag(m, g_tags.control_mode, &one, 1);
    add_tag(m, g_tags.control_captureIntent, &intent, 1);
    add_tag(m, g_tags.control_aeMode, &one, 1);
    add_tag(m, g_tags.control_aeState, &two, 1); /* CONVERGED */
    add_tag(m, g_tags.control_aeTargetFpsRange, fps, 2);
    add_tag(m, g_tags.control_aeAntibandingMode, &abAuto, 1);
    add_tag(m, g_tags.control_aeExposureCompensation, &aeComp, 1);
    add_tag(m, g_tags.control_aeLock, &zero, 1);
    add_tag(m, g_tags.control_aePrecaptureTrigger, &zero, 1);
    add_tag(m, g_tags.control_afMode, &afCont, 1);
    add_tag(m, g_tags.control_afState, &afFocused, 1);
    add_tag(m, g_tags.control_afTrigger, &zero, 1);
    add_tag(m, g_tags.control_awbMode, &one, 1);
    add_tag(m, g_tags.control_awbState, &two, 1); /* CONVERGED */
    add_tag(m, g_tags.control_awbLock, &zero, 1);
    add_tag(m, g_tags.control_effectMode, &zero, 1);
    add_tag(m, g_tags.control_sceneMode, &zero, 1);
    add_tag(m, g_tags.control_videoStabilizationMode, &zero, 1);
    add_tag(m, g_tags.control_zoomRatio, &zoom, 1);
    add_tag(m, g_tags.flash_mode, &zero, 1);
    add_tag(m, g_tags.flash_state, &zero, 1);
    add_tag(m, g_tags.lens_state, &zero, 1);
    add_tag(m, g_tags.lens_focalLength, &focal, 1);
    add_tag(m, g_tags.lens_aperture, &aperture, 1);
    add_tag(m, g_tags.lens_filterDensity, &filtDens, 1);
    add_tag(m, g_tags.lens_opticalStabilizationMode, &zero, 1);
    add_tag(m, g_tags.scaler_cropRegion, crop, 4);
    add_tag(m, g_tags.jpeg_quality, &jpegQ, 1);
    add_tag(m, g_tags.jpeg_orientation, &orient, 1);
    add_tag(m, g_tags.jpeg_thumbnailSize, thumbSz, 2);
    add_tag(m, g_tags.jpeg_thumbnailQuality, &jpegQ, 1);
    add_tag(m, g_tags.noiseReduction_mode, &one, 1);
    add_tag(m, g_tags.edge_mode, &zero, 1);
    add_tag(m, g_tags.colorCorrection_aberrationMode, &zero, 1);
    add_tag(m, g_tags.shading_mode, &zero, 1);
    add_tag(m, g_tags.hotPixel_mode, &zero, 1);
    add_tag(m, g_tags.request_pipelineDepth, &two, 1);
    add_tag(m, g_tags.statistics_faceDetectMode, &zero, 1);
    add_tag(m, g_tags.statistics_sceneFlicker, &zero, 1);
    return m;
}

/* ============================================================================
 * CameraDeviceSession State & Async Capture Worker
 * ============================================================================ */

constexpr int kMaxStreams = 8;
constexpr int kMaxCachedBufs = 64;
constexpr int kMaxQueuedReqs = 16;

struct ConfigStream {
    int32_t id;
    int32_t width;
    int32_t height;
    int32_t reqFormat;
    int32_t outFormat;
    int32_t dataSpace;
    int32_t bufferSize;
    bool    active;
};

struct CachedBuf {
    int32_t          streamId;
    int64_t          bufferId;
    native_handle_t* handle;
    bool             used;
};

struct ReqOutBuf {
    int32_t streamId;
    int64_t bufferId;
};

struct QueuedReq {
    int32_t   frameNumber;
    int       numOut;
    ReqOutBuf out[kMaxStreams];
};

struct CamSessionState {
    volatile int lock;
    uint32_t     camIdx;
    AIBinder*    callback;

    ConfigStream streams[kMaxStreams];
    CachedBuf    cache[kMaxCachedBufs];

    int          ipcFd;
    int          shmFd;
    uint8_t*     shmMap;
    size_t       shmBytes;
    uint32_t     hostW;
    uint32_t     hostH;
    uint32_t     lastSeq;
    int64_t      lastTsNs;

    QueuedReq    queue[kMaxQueuedReqs];
    int          qHead;
    int          qTail;
    int          qCount;
    volatile int stopFlag;
    volatile int flushFlag;
    unsigned long workerTid;
    bool         workerStarted;
};

static inline void spin_lock(volatile int* l) {
    while (__sync_lock_test_and_set(l, 1)) __asm__ volatile("yield" ::: "memory");
}
static inline void spin_unlock(volatile int* l) {
    __sync_lock_release(l);
}

static void session_clear_cache_locked(CamSessionState* s) {
    for (int i = 0; i < kMaxCachedBufs; ++i) {
        if (s->cache[i].used) {
            free_native_handle(s->cache[i].handle, true);
            s->cache[i].handle = nullptr;
            s->cache[i].used = false;
        }
    }
}

static native_handle_t* session_find_or_store_buf_locked(CamSessionState* s,
                                                         int32_t streamId, int64_t bufferId,
                                                         native_handle_t* incoming) {
    for (int i = 0; i < kMaxCachedBufs; ++i) {
        if (s->cache[i].used && s->cache[i].streamId == streamId && s->cache[i].bufferId == bufferId) {
            if (incoming) {
                free_native_handle(s->cache[i].handle, true);
                if (g_gralloc && g_gralloc->registerBuffer) {
                    g_gralloc->registerBuffer(g_gralloc, incoming);
                }
                s->cache[i].handle = incoming;
            }
            return s->cache[i].handle;
        }
    }
    if (!incoming) return nullptr;
    if (g_gralloc && g_gralloc->registerBuffer) {
        g_gralloc->registerBuffer(g_gralloc, incoming);
    }
    int slot = -1;
    for (int i = 0; i < kMaxCachedBufs; ++i) {
        if (!s->cache[i].used) { slot = i; break; }
    }
    if (slot < 0) {
        free_native_handle(s->cache[0].handle, true);
        slot = 0;
    }
    s->cache[slot].streamId = streamId;
    s->cache[slot].bufferId = bufferId;
    s->cache[slot].handle = incoming;
    s->cache[slot].used = true;
    return incoming;
}

static void session_remove_cache_locked(CamSessionState* s, int32_t streamId, int64_t bufferId) {
    for (int i = 0; i < kMaxCachedBufs; ++i) {
        if (s->cache[i].used && s->cache[i].streamId == streamId && s->cache[i].bufferId == bufferId) {
            free_native_handle(s->cache[i].handle, true);
            s->cache[i].handle = nullptr;
            s->cache[i].used = false;
        }
    }
}

static void session_close_ipc(CamSessionState* s) {
    if (s->ipcFd >= 0) {
        SvboxCamReq req{ SVBOX_CAM_MAGIC, SVBOX_CAM_CMD_CLOSE, 0, 0, 0, 0 };
        sock_write_all(s->ipcFd, &req, sizeof(req));
        sys6(NR_close, s->ipcFd, 0, 0, 0, 0, 0);
        s->ipcFd = -1;
    }
    if (s->shmMap) {
        sys6(NR_munmap, reinterpret_cast<long>(s->shmMap), static_cast<long>(s->shmBytes), 0, 0, 0, 0);
        s->shmMap = nullptr;
    }
    if (s->shmFd >= 0) {
        sys6(NR_close, s->shmFd, 0, 0, 0, 0, 0);
        s->shmFd = -1;
    }
    s->lastSeq = 0;
}

static bool session_open_ipc(CamSessionState* s, uint32_t reqW, uint32_t reqH) {
    session_close_ipc(s);
    int fd = connect_cam_sock();
    if (fd < 0) return false;
    SvboxCamReq req{ SVBOX_CAM_MAGIC, SVBOX_CAM_CMD_OPEN, s->camIdx, reqW, reqH, 30u };
    if (!sock_write_all(fd, &req, sizeof(req))) {
        sys6(NR_close, fd, 0, 0, 0, 0, 0);
        return false;
    }
    SvboxCamResp resp{};
    int shmFd = -1;
    if (!sock_recv_resp_with_fd(fd, &resp, &shmFd) ||
        resp.magic != SVBOX_CAM_MAGIC || resp.status != 0 || shmFd < 0 || resp.data_bytes == 0) {
        if (shmFd >= 0) sys6(NR_close, shmFd, 0, 0, 0, 0, 0);
        sys6(NR_close, fd, 0, 0, 0, 0, 0);
        return false;
    }
    long mapped = sys6(NR_mmap, 0, static_cast<long>(resp.data_bytes), PROT_READ_, MAP_SHARED_, shmFd, 0);
    if (mapped < 0 && mapped > -4096) {
        sys6(NR_close, shmFd, 0, 0, 0, 0, 0);
        sys6(NR_close, fd, 0, 0, 0, 0, 0);
        return false;
    }
    s->ipcFd = fd;
    s->shmFd = shmFd;
    s->shmMap = reinterpret_cast<uint8_t*>(mapped);
    s->shmBytes = resp.data_bytes;
    s->hostW = resp.width;
    s->hostH = resp.height;
    s->lastSeq = 0;
    log_str("[svbox-camera] host stream OPEN cam=");
    log_i64(s->camIdx);
    log_str(" ");
    log_i64(s->hostW);
    log_str("x");
    log_i64(s->hostH);
    log_str(" real=");
    log_i64(resp.is_real);
    log_str(" permDenied=");
    log_i64(resp.perm_denied);
    log_str("\n");
    return true;
}

/* Callback helper: ICameraDeviceCallback::notify([ShutterMsg]) (tx=1) */
static void send_shutter_notify(AIBinder* cb, int32_t frameNumber, int64_t tsNs) {
    if (!cb) return;
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) != 0 || !in) return;
    g_b.writeInt32(in, 1); /* NotifyMsg[].length = 1 */
    g_b.writeInt32(in, 1); /* element non-null */
    g_b.writeInt32(in, 1); /* NotifyMsg tag = 1 (shutter) */
    g_b.writeInt32(in, 1); /* ShutterMsg non-null */
    int32_t st = parcelable_begin(in);
    g_b.writeInt32(in, frameNumber);
    g_b.writeInt64(in, tsNs);
    g_b.writeInt64(in, tsNs); /* readoutTimestamp */
    parcelable_end(in, st);
    if (g_b.transact(cb, 1 /* notify */, &in, &out, 0) == 0 && out) {
        g_b.parcelDelete(out);
    }
}

/* Callback helper: ICameraDeviceCallback::notify([ErrorMsg]) (tx=1) */
static void send_error_notify(AIBinder* cb, int32_t frameNumber, int32_t streamId, int32_t errCode) {
    if (!cb) return;
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) != 0 || !in) return;
    g_b.writeInt32(in, 1); /* NotifyMsg[].length = 1 */
    g_b.writeInt32(in, 1); /* element non-null */
    g_b.writeInt32(in, 0); /* NotifyMsg tag = 0 (error) */
    g_b.writeInt32(in, 1); /* ErrorMsg non-null */
    int32_t st = parcelable_begin(in);
    g_b.writeInt32(in, frameNumber);
    g_b.writeInt32(in, streamId);
    g_b.writeInt32(in, errCode);
    parcelable_end(in, st);
    if (g_b.transact(cb, 1 /* notify */, &in, &out, 0) == 0 && out) {
        g_b.parcelDelete(out);
    }
}

static void write_result_stream_buffer(AParcel* p, int32_t streamId, int64_t bufferId, int32_t status) {
    g_b.writeInt32(p, 1); /* non-null StreamBuffer */
    int32_t st = parcelable_begin(p);
    g_b.writeInt32(p, streamId);
    g_b.writeInt64(p, bufferId);
    write_empty_native_handle(p); /* buffer (already owned by cameraserver) */
    g_b.writeInt32(p, status);    /* 0 = OK, 1 = ERROR */
    write_empty_native_handle(p); /* acquireFence */
    write_empty_native_handle(p); /* releaseFence */
    parcelable_end(p, st);
}

/* Callback helper: ICameraDeviceCallback::processCaptureResult([CaptureResult]) (tx=2) */
static void send_capture_result(AIBinder* cb, int32_t frameNumber, camera_metadata_t* meta,
                                const ReqOutBuf* bufs, const int32_t* statuses, int numBufs) {
    if (!cb) return;
    AParcel* in = nullptr;
    AParcel* out = nullptr;
    if (g_b.prepareTx(cb, &in) != 0 || !in) return;
    g_b.writeInt32(in, 1); /* CaptureResult[].length = 1 */
    g_b.writeInt32(in, 1); /* element non-null */
    int32_t st = parcelable_begin(in);
    g_b.writeInt32(in, frameNumber);
    g_b.writeInt64(in, 0); /* fmqResultSize = 0 (inline metadata) */
    write_camera_metadata(in, meta);
    g_b.writeInt32(in, numBufs); /* outputBuffers.length */
    for (int i = 0; i < numBufs; ++i) {
        write_result_stream_buffer(in, bufs[i].streamId, bufs[i].bufferId, statuses[i]);
    }
    /* inputBuffer (unused: streamId = -1) */
    write_result_stream_buffer(in, -1, 0, 0);
    g_b.writeInt32(in, 1); /* partialResult = 1 (final) */
    g_b.writeInt32(in, 0); /* physicalCameraMetadata[].length = 0 */
    parcelable_end(in, st);
    if (g_b.transact(cb, 2 /* processCaptureResult */, &in, &out, 0) == 0 && out) {
        g_b.parcelDelete(out);
    }
}

static void* session_worker_main(void* arg) {
    auto* s = static_cast<CamSessionState*>(arg);
    while (!s->stopFlag) {
        QueuedReq req{};
        bool haveReq = false;
        bool flushing = false;
        spin_lock(&s->lock);
        flushing = (s->flushFlag != 0);
        if (s->qCount > 0) {
            req = s->queue[s->qHead];
            s->qHead = (s->qHead + 1) % kMaxQueuedReqs;
            s->qCount--;
            haveReq = true;
        }
        spin_unlock(&s->lock);

        if (!haveReq) {
            sleep_ms(4);
            continue;
        }

        if (flushing || s->stopFlag) {
            int32_t errs[kMaxStreams];
            for (int i = 0; i < req.numOut; ++i) errs[i] = 1; /* ERROR */
            send_error_notify(s->callback, req.frameNumber, -1, 3 /* ERROR_REQUEST */);
            send_capture_result(s->callback, req.frameNumber, nullptr, req.out, errs, req.numOut);
            continue;
        }

        /* Pull latest live NV21 frame from host CameraBridge */
        SvboxCamResp fresp{};
        bool gotFrame = false;
        if (s->ipcFd >= 0 && s->shmMap) {
            SvboxCamReq freq{ SVBOX_CAM_MAGIC, SVBOX_CAM_CMD_GET_FRAME, 120u, s->lastSeq, 0, 0 };
            if (sock_write_all(s->ipcFd, &freq, sizeof(freq)) &&
                sock_read_all(s->ipcFd, &fresp, sizeof(fresp)) &&
                fresp.magic == SVBOX_CAM_MAGIC && fresp.status == 0 &&
                fresp.count < SVBOX_CAM_LIVE_SLOTS) {
                gotFrame = true;
                if (fresp.seq > s->lastSeq) s->lastSeq = fresp.seq;
            }
        }
        int64_t tsNs = (gotFrame && fresp.timestamp_ns > 0) ? fresp.timestamp_ns : boottime_ns();
        if (tsNs <= s->lastTsNs) tsNs = s->lastTsNs + 1000000LL;
        s->lastTsNs = tsNs;
        send_shutter_notify(s->callback, req.frameNumber, tsNs);

        int32_t statuses[kMaxStreams];
        bool hasBlob = false;
        for (int i = 0; i < req.numOut; ++i) {
            statuses[i] = 1; /* ERROR unless filled */
            ConfigStream cs{};
            native_handle_t* nh = nullptr;
            spin_lock(&s->lock);
            for (int k = 0; k < kMaxStreams; ++k) {
                if (s->streams[k].active && s->streams[k].id == req.out[i].streamId) {
                    cs = s->streams[k];
                    break;
                }
            }
            nh = session_find_or_store_buf_locked(s, req.out[i].streamId, req.out[i].bufferId, nullptr);
            spin_unlock(&s->lock);

            if (!cs.active || !nh || !g_gralloc) continue;

            if (cs.outFormat == HAL_PIXEL_FORMAT_BLOB) {
                hasBlob = true;
                int32_t blobCap = cs.bufferSize > 0 ? cs.bufferSize : (4 * 1024 * 1024);
                void* vaddr = nullptr;
                if (g_gralloc->lock &&
                    g_gralloc->lock(g_gralloc, nh, static_cast<int>(GRALLOC_USAGE_SW_WRITE_OFTEN),
                                    0, 0, blobCap, 1, &vaddr) == 0 && vaddr) {
                    SvboxCamReq jreq{ SVBOX_CAM_MAGIC, SVBOX_CAM_CMD_GET_JPEG,
                                      static_cast<uint32_t>(cs.width), static_cast<uint32_t>(cs.height), 85u, 0 };
                    SvboxCamResp jresp{};
                    if (s->ipcFd >= 0 && s->shmMap &&
                        sock_write_all(s->ipcFd, &jreq, sizeof(jreq)) &&
                        sock_read_all(s->ipcFd, &jresp, sizeof(jresp)) &&
                        jresp.magic == SVBOX_CAM_MAGIC && jresp.status == 0 &&
                        jresp.data_bytes > 0 && static_cast<int32_t>(jresp.data_bytes + 8u) <= blobCap) {
                        const uint8_t* jsrc = s->shmMap + static_cast<size_t>(SVBOX_CAM_JPEG_SLOT) * SVBOX_CAM_SLOT_BYTES;
                        mem_copy(vaddr, jsrc, jresp.data_bytes);
                        /* Android camera3_jpeg_blob_t (8 bytes at end of BLOB buffer):
                         * uint16_t jpeg_blob_id = 0x00FF; uint16_t pad = 0; uint32_t jpeg_size; */
                        uint8_t* tail = static_cast<uint8_t*>(vaddr) + (blobCap - 8);
                        uint16_t id = 0x00FFu;
                        uint16_t pad = 0u;
                        uint32_t jsz = jresp.data_bytes;
                        mem_copy(tail + 0, &id, 2);
                        mem_copy(tail + 2, &pad, 2);
                        mem_copy(tail + 4, &jsz, 4);
                        statuses[i] = 0; /* OK */
                    }
                    if (g_gralloc->unlock) g_gralloc->unlock(g_gralloc, nh);
                }
            } else {
                const uint8_t* srcNv21 = (gotFrame && s->shmMap)
                    ? (s->shmMap + static_cast<size_t>(fresp.count) * SVBOX_CAM_SLOT_BYTES)
                    : nullptr;
                uint32_t srcW = gotFrame ? fresp.width : s->hostW;
                uint32_t srcH = gotFrame ? fresp.height : s->hostH;

                android_ycbcr ycbcr{};
                bool filled = false;
                if (cs.outFormat != HAL_PIXEL_FORMAT_RGBA_8888 && g_gralloc->lock_ycbcr &&
                    g_gralloc->lock_ycbcr(g_gralloc, nh, static_cast<int>(GRALLOC_USAGE_SW_WRITE_OFTEN),
                                          0, 0, cs.width, cs.height, &ycbcr) == 0 && ycbcr.y) {
                    if (srcNv21) {
                        fill_ycbcr_from_nv21(srcNv21, srcW, srcH, ycbcr,
                                             static_cast<uint32_t>(cs.width), static_cast<uint32_t>(cs.height));
                    }
                    if (g_gralloc->unlock) g_gralloc->unlock(g_gralloc, nh);
                    filled = true;
                } else if (g_gralloc->lock) {
                    void* vaddr = nullptr;
                    if (g_gralloc->lock(g_gralloc, nh, static_cast<int>(GRALLOC_USAGE_SW_WRITE_OFTEN),
                                        0, 0, cs.width, cs.height, &vaddr) == 0 && vaddr) {
                        if (srcNv21) {
                            fill_rgba_from_nv21(srcNv21, srcW, srcH, static_cast<uint8_t*>(vaddr),
                                                static_cast<uint32_t>(cs.width), static_cast<uint32_t>(cs.height));
                        }
                        if (g_gralloc->unlock) g_gralloc->unlock(g_gralloc, nh);
                        filled = true;
                    }
                }
                if (filled) statuses[i] = 0; /* OK */
            }
        }

        uint32_t cidx = (s->camIdx < g_camCount) ? s->camIdx : 0u;
        camera_metadata_t* rmeta = build_result_metadata(tsNs, hasBlob, g_cams[cidx]);
        send_capture_result(s->callback, req.frameNumber, rmeta, req.out, statuses, req.numOut);
        if (rmeta) g_meta.freeMeta(rmeta);
    }
    return nullptr;
}

static void session_stop_and_close(CamSessionState* s) {
    if (!s) return;
    s->stopFlag = 1;
    if (s->ipcFd >= 0) {
        sys6(NR_shutdown, s->ipcFd, 2 /* SHUT_RDWR */, 0, 0, 0, 0);
    }
    if (s->workerStarted) {
        pthread_join(s->workerTid, nullptr);
        s->workerStarted = false;
    }
    session_close_ipc(s);
    spin_lock(&s->lock);
    session_clear_cache_locked(s);
    for (int i = 0; i < kMaxStreams; ++i) s->streams[i].active = false;
    s->qHead = s->qTail = s->qCount = 0;
    spin_unlock(&s->lock);
    if (s->callback) {
        g_b.decStrong(s->callback);
        s->callback = nullptr;
    }
}

/* ============================================================================
 * AIDL V2 onTransact: ICameraDeviceSession
 * ============================================================================ */

static void* session_onCreate(void* args) { return args; }
static void session_onDestroy(void* userData) {
    auto* s = static_cast<CamSessionState*>(userData);
    if (!s) return;
    session_stop_and_close(s);
    free(s);
}

static binder_status_t session_onTransact(AIBinder* binder, transaction_code_t code,
                                          const AParcel* in, AParcel* out) {
    auto* s = static_cast<CamSessionState*>(g_b.getUserData(binder));
    if (!s) { write_sse_status(out, 6 /* INTERNAL_ERROR */); return 0; }

    switch (code) {
    case 1: { /* close() */
        log_str("[svbox-camera] Session::close\n");
        session_stop_and_close(s);
        write_ok_status(out);
        return 0;
    }
    case 2: { /* configureStreams(StreamConfiguration) -> HalStream[] */
        int32_t nonNull = 0;
        if (g_b.readInt32(in, &nonNull) != 0 || !nonNull) {
            write_sse_status(out, 1 /* ILLEGAL_ARGUMENT */);
            return 0;
        }
        int32_t cfgStart = g_b.getPos(in);
        int32_t cfgSz = 0;
        g_b.readInt32(in, &cfgSz);

        int32_t nstreams = 0;
        g_b.readInt32(in, &nstreams);
        if (nstreams < 0 || nstreams > kMaxStreams) {
            g_b.setPos(in, cfgStart + cfgSz);
            write_sse_status(out, 1);
            return 0;
        }

        spin_lock(&s->lock);
        session_clear_cache_locked(s);
        for (int i = 0; i < kMaxStreams; ++i) s->streams[i].active = false;
        spin_unlock(&s->lock);

        uint32_t bestW = 640, bestH = 480;
        uint64_t bestArea = 0;
        ConfigStream parsed[kMaxStreams];
        int validCnt = 0;

        for (int32_t i = 0; i < nstreams; ++i) {
            int32_t sNonNull = 0;
            g_b.readInt32(in, &sNonNull);
            if (!sNonNull) continue;
            int32_t ss = g_b.getPos(in);
            int32_t ssz = 0;
            g_b.readInt32(in, &ssz);

            int32_t id = 0, stype = 0, w = 640, h = 480, fmt = 0, ds = 0, rot = 0, bsz = 0;
            int64_t usage = 0;
            char physId[64] = {};
            g_b.readInt32(in, &id);
            g_b.readInt32(in, &stype);
            g_b.readInt32(in, &w);
            g_b.readInt32(in, &h);
            g_b.readInt32(in, &fmt);
            g_b.readInt64(in, &usage);
            g_b.readInt32(in, &ds);
            g_b.readInt32(in, &rot);
            if (g_b.getPos(in) - ss < ssz) read_str_into(in, physId, sizeof(physId));
            if (g_b.getPos(in) - ss < ssz) g_b.readInt32(in, &bsz);
            g_b.setPos(in, ss + ssz);

            ConfigStream cs{};
            cs.id = id;
            cs.width = w;
            cs.height = h;
            cs.reqFormat = fmt;
            cs.outFormat = (fmt == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED)
                ? HAL_PIXEL_FORMAT_YCbCr_420_888
                : fmt;
            cs.dataSpace = (cs.outFormat == HAL_PIXEL_FORMAT_BLOB && ds == 0) ? DATASPACE_V0_JFIF : ds;
            cs.bufferSize = bsz;
            cs.active = true;
            parsed[validCnt++] = cs;

            if (cs.outFormat != HAL_PIXEL_FORMAT_BLOB) {
                uint64_t area = static_cast<uint64_t>(w) * static_cast<uint64_t>(h);
                if (area > bestArea) {
                    bestArea = area;
                    bestW = static_cast<uint32_t>(w);
                    bestH = static_cast<uint32_t>(h);
                }
            }
        }
        g_b.setPos(in, cfgStart + cfgSz);

        spin_lock(&s->lock);
        for (int i = 0; i < validCnt; ++i) s->streams[i] = parsed[i];
        spin_unlock(&s->lock);

        /* Open live HarmonyOS OH_Camera stream matching requested preview size */
        session_open_ipc(s, bestW, bestH);

        /* Write HalStream[] */
        write_ok_status(out);
        g_b.writeInt32(out, validCnt);
        for (int i = 0; i < validCnt; ++i) {
            g_b.writeInt32(out, 1); /* non-null HalStream */
            int32_t hs = parcelable_begin(out);
            g_b.writeInt32(out, parsed[i].id);
            g_b.writeInt32(out, parsed[i].outFormat);
            g_b.writeInt64(out, static_cast<int64_t>(GRALLOC_USAGE_SW_WRITE_OFTEN)); /* producerUsage */
            g_b.writeInt64(out, 0); /* consumerUsage */
            g_b.writeInt32(out, parsed[i].outFormat == HAL_PIXEL_FORMAT_BLOB ? 2 : 4); /* maxBuffers */
            g_b.writeInt32(out, parsed[i].dataSpace);
            g_b.writeString(out, "", 0); /* physicalCameraId */
            g_b.writeBool(out, false);   /* supportOffline */
            parcelable_end(out, hs);
        }
        log_str("[svbox-camera] configureStreams OK count=");
        log_i64(validCnt);
        log_str("\n");
        return 0;
    }
    case 3: { /* constructDefaultRequestSettings(RequestTemplate) -> CameraMetadata */
        int32_t tpl = 1;
        g_b.readInt32(in, &tpl);
        uint32_t cidx = (s->camIdx < g_camCount) ? s->camIdx : 0u;
        camera_metadata_t* meta = build_default_request(tpl, g_cams[cidx]);
        write_ok_status(out);
        write_camera_metadata(out, meta);
        if (meta) g_meta.freeMeta(meta);
        return 0;
    }
    case 4: { /* flush() */
        s->flushFlag = 1;
        for (int i = 0; i < 50; ++i) {
            spin_lock(&s->lock);
            int rem = s->qCount;
            spin_unlock(&s->lock);
            if (rem == 0) break;
            sleep_ms(4);
        }
        s->flushFlag = 0;
        write_ok_status(out);
        return 0;
    }
    case 5:   /* getCaptureRequestMetadataQueue() */
    case 6: { /* getCaptureResultMetadataQueue() */
        write_ok_status(out);
        write_empty_mq_descriptor(out);
        return 0;
    }
    case 7: { /* isReconfigurationRequired(oldParams, newParams) -> bool */
        skip_parcelable(in);
        skip_parcelable(in);
        write_ok_status(out);
        g_b.writeBool(out, false);
        return 0;
    }
    case 8: { /* processCaptureRequest(CaptureRequest[], BufferCache[]) -> int32 */
        int32_t nreqs = 0;
        g_b.readInt32(in, &nreqs);
        int32_t processed = 0;
        for (int32_t r = 0; r < nreqs; ++r) {
            int32_t rn = 0;
            g_b.readInt32(in, &rn);
            if (!rn) continue;
            int32_t rs = g_b.getPos(in);
            int32_t rsz = 0;
            g_b.readInt32(in, &rsz);

            int32_t frameNum = 0;
            int64_t fmqSz = 0;
            g_b.readInt32(in, &frameNum);
            g_b.readInt64(in, &fmqSz);
            skip_parcelable(in); /* settings (CameraMetadata) */
            skip_parcelable(in); /* inputBuffer (StreamBuffer) */
            int32_t inW = 0, inH = 0;
            g_b.readInt32(in, &inW);
            g_b.readInt32(in, &inH);

            int32_t nout = 0;
            g_b.readInt32(in, &nout);
            QueuedReq qr{};
            qr.frameNumber = frameNum;
            qr.numOut = 0;

            for (int32_t b = 0; b < nout; ++b) {
                int32_t bn = 0;
                g_b.readInt32(in, &bn);
                if (!bn) continue;
                int32_t bs = g_b.getPos(in);
                int32_t bsz = 0;
                g_b.readInt32(in, &bsz);

                int32_t sid = -1;
                int64_t bid = 0;
                g_b.readInt32(in, &sid);
                g_b.readInt64(in, &bid);
                native_handle_t* nh = read_native_handle(in);
                int32_t bst = 0;
                g_b.readInt32(in, &bst);
                /* acquireFence & releaseFence: read & close any fence fds */
                native_handle_t* acq = read_native_handle(in);
                free_native_handle(acq, false);
                native_handle_t* rel = read_native_handle(in);
                free_native_handle(rel, false);
                g_b.setPos(in, bs + bsz);

                spin_lock(&s->lock);
                session_find_or_store_buf_locked(s, sid, bid, nh);
                spin_unlock(&s->lock);

                if (qr.numOut < kMaxStreams) {
                    qr.out[qr.numOut++] = ReqOutBuf{sid, bid};
                }
            }
            g_b.setPos(in, rs + rsz);

            /* Enqueue request for async worker (backpressure if queue full) */
            bool enqueued = false;
            for (int tries = 0; tries < 50 && !s->stopFlag; ++tries) {
                spin_lock(&s->lock);
                if (s->qCount < kMaxQueuedReqs) {
                    s->queue[s->qTail] = qr;
                    s->qTail = (s->qTail + 1) % kMaxQueuedReqs;
                    s->qCount++;
                    enqueued = true;
                }
                spin_unlock(&s->lock);
                if (enqueued) break;
                sleep_ms(4);
            }
            if (enqueued) processed++;
        }

        /* BufferCache[] cachesToRemove */
        int32_t ncaches = 0;
        if (g_b.readInt32(in, &ncaches) == 0 && ncaches > 0) {
            for (int32_t c = 0; c < ncaches; ++c) {
                int32_t cn = 0;
                g_b.readInt32(in, &cn);
                if (!cn) continue;
                int32_t cs = g_b.getPos(in);
                int32_t csz = 0;
                g_b.readInt32(in, &csz);
                int32_t sid = -1;
                int64_t bid = 0;
                g_b.readInt32(in, &sid);
                g_b.readInt64(in, &bid);
                g_b.setPos(in, cs + csz);
                spin_lock(&s->lock);
                session_remove_cache_locked(s, sid, bid);
                spin_unlock(&s->lock);
            }
        }

        write_ok_status(out);
        g_b.writeInt32(out, processed);
        return 0;
    }
    case 9:   /* signalStreamFlush */
    case 11: { /* repeatingRequestEnd */
        write_ok_status(out);
        return 0;
    }
    case 10: { /* switchToOffline */
        write_sse_status(out, 2 /* OPERATION_NOT_SUPPORTED */);
        return 0;
    }
    case 16777215: { /* getInterfaceVersion */
        write_ok_status(out);
        g_b.writeInt32(out, 2);
        return 0;
    }
    case 16777214: { /* getInterfaceHash */
        static const char kDevHash[] = "c03791dc9ced356c793cc487d0de3266dcb06ac9";
        write_ok_status(out);
        g_b.writeString(out, kDevHash, static_cast<int32_t>(sizeof(kDevHash) - 1));
        return 0;
    }
    default:
        return -2; /* STATUS_UNKNOWN_TRANSACTION */
    }
}

/* ============================================================================
 * AIDL V2 onTransact: ICameraDevice
 * ============================================================================ */

struct CamDevData {
    uint32_t camIdx;
};

static void* dev_onCreate(void* args) { return args; }
static void dev_onDestroy(void* userData) { free(userData); }

static binder_status_t dev_onTransact(AIBinder* binder, transaction_code_t code,
                                      const AParcel* in, AParcel* out) {
    auto* d = static_cast<CamDevData*>(g_b.getUserData(binder));
    uint32_t idx = (d && d->camIdx < g_camCount) ? d->camIdx : 0u;

    switch (code) {
    case 1: { /* getCameraCharacteristics() -> CameraMetadata */
        camera_metadata_t* meta = build_characteristics(g_cams[idx]);
        write_ok_status(out);
        write_camera_metadata(out, meta);
        if (meta) g_meta.freeMeta(meta);
        return 0;
    }
    case 2: { /* getPhysicalCameraCharacteristics(physicalId) */
        write_sse_status(out, 1 /* ILLEGAL_ARGUMENT */);
        return 0;
    }
    case 3: { /* getResourceCost() -> CameraResourceCost */
        write_ok_status(out);
        g_b.writeInt32(out, 1); /* non-null CameraResourceCost */
        int32_t st = parcelable_begin(out);
        g_b.writeInt32(out, 100); /* resourceCost = 100 */
        g_b.writeInt32(out, 0);   /* conflictingDevices = [] */
        parcelable_end(out, st);
        return 0;
    }
    case 4: { /* isStreamCombinationSupported(StreamConfiguration) -> bool */
        skip_parcelable(in);
        write_ok_status(out);
        g_b.writeBool(out, true);
        return 0;
    }
    case 5: { /* open(ICameraDeviceCallback) -> ICameraDeviceSession */
        AIBinder* cb = nullptr;
        g_b.readStrongBinder(in, &cb);
        if (cb && g_b.associateClass && g_clsCallback) {
            g_b.associateClass(cb, g_clsCallback);
        }
        auto* sess = static_cast<CamSessionState*>(malloc(sizeof(CamSessionState)));
        if (!sess) {
            if (cb) g_b.decStrong(cb);
            write_sse_status(out, 6 /* INTERNAL_ERROR */);
            return 0;
        }
        mem_zero(sess, sizeof(CamSessionState));
        sess->camIdx = idx;
        sess->callback = cb; /* takes ownership of ref from readStrongBinder */
        sess->ipcFd = -1;
        sess->shmFd = -1;
        if (pthread_create(&sess->workerTid, nullptr, &session_worker_main, sess) == 0) {
            sess->workerStarted = true;
        }

        AIBinder* sb = g_b.binderNew(g_clsSession, sess);
        if (g_b.markVintf) g_b.markVintf(sb);
        write_ok_status(out);
        g_b.writeStrongBinder(out, sb);
        g_b.decStrong(sb);
        log_str("[svbox-camera] Device::open cam=");
        log_i64(idx);
        log_str("\n");
        return 0;
    }
    case 6:   /* openInjectionSession */
    case 7:   /* setTorchMode */
    case 8:   /* turnOnTorchWithStrengthLevel */
    case 9: { /* getTorchStrengthLevel */
        write_sse_status(out, 2 /* OPERATION_NOT_SUPPORTED */);
        return 0;
    }
    case 16777215: { /* getInterfaceVersion */
        write_ok_status(out);
        g_b.writeInt32(out, 2);
        return 0;
    }
    case 16777214: { /* getInterfaceHash */
        static const char kDevHash[] = "c03791dc9ced356c793cc487d0de3266dcb06ac9";
        write_ok_status(out);
        g_b.writeString(out, kDevHash, static_cast<int32_t>(sizeof(kDevHash) - 1));
        return 0;
    }
    default:
        return -2;
    }
}

/* ============================================================================
 * AIDL V2 onTransact: ICameraProvider
 * ============================================================================ */

static void* prov_onCreate(void* args) { return args; }
static void prov_onDestroy(void*) {}
static binder_status_t cb_noop_onTransact(AIBinder*, transaction_code_t, const AParcel*, AParcel*) { return -2; }

static binder_status_t prov_onTransact(AIBinder*, transaction_code_t code,
                                       const AParcel* in, AParcel* out) {
    switch (code) {
    case 1: { /* setCallback(ICameraProviderCallback) */
        AIBinder* cb = nullptr;
        g_b.readStrongBinder(in, &cb);
        if (cb) g_b.decStrong(cb);
        write_ok_status(out);
        return 0;
    }
    case 2: { /* getVendorTags() -> VendorTagSection[] */
        write_ok_status(out);
        g_b.writeInt32(out, 0);
        return 0;
    }
    case 3: { /* getCameraIdList() -> string[] */
        refresh_camera_list();
        write_ok_status(out);
        g_b.writeInt32(out, static_cast<int32_t>(g_camCount));
        for (uint32_t i = 0; i < g_camCount; ++i) {
            char name[32] = "device@1.1/internal/0";
            name[20] = static_cast<char>('0' + (i % 10u));
            g_b.writeString(out, name, 21);
        }
        log_str("[svbox-camera] getCameraIdList count=");
        log_i64(g_camCount);
        log_str("\n");
        return 0;
    }
    case 4: { /* getCameraDeviceInterface(string name) -> ICameraDevice */
        char devName[64] = {};
        read_str_into(in, devName, sizeof(devName));
        uint32_t idx = 0;
        size_t len = cstrlen(devName);
        if (len > 0 && devName[len - 1] >= '0' && devName[len - 1] <= '9') {
            idx = static_cast<uint32_t>(devName[len - 1] - '0');
        }
        if (idx >= g_camCount) {
            write_sse_status(out, 1 /* ILLEGAL_ARGUMENT */);
            return 0;
        }
        auto* dd = static_cast<CamDevData*>(malloc(sizeof(CamDevData)));
        dd->camIdx = idx;
        AIBinder* db = g_b.binderNew(g_clsDevice, dd);
        if (g_b.markVintf) g_b.markVintf(db);
        write_ok_status(out);
        g_b.writeStrongBinder(out, db);
        g_b.decStrong(db);
        return 0;
    }
    case 5: { /* notifyDeviceStateChange(long) */
        int64_t st = 0;
        g_b.readInt64(in, &st);
        write_ok_status(out);
        return 0;
    }
    case 6: { /* getConcurrentCameraIds() -> ConcurrentCameraIdCombination[] */
        write_ok_status(out);
        g_b.writeInt32(out, 0);
        return 0;
    }
    case 7: { /* isConcurrentStreamCombinationSupported(...) -> bool */
        write_ok_status(out);
        g_b.writeBool(out, false);
        return 0;
    }
    case 16777215: { /* getInterfaceVersion */
        write_ok_status(out);
        g_b.writeInt32(out, 2);
        return 0;
    }
    case 16777214: { /* getInterfaceHash */
        static const char kProvHash[] = "5c3de5da344a2cf7f68e1078a9ed9d6770e59136";
        write_ok_status(out);
        g_b.writeString(out, kProvHash, static_cast<int32_t>(sizeof(kProvHash) - 1));
        return 0;
    }
    default:
        return -2;
    }
}

/* ============================================================================
 * Service Entrypoint
 * ============================================================================ */

static void* must_dlopen(const char* name) {
    void* h = dlopen(name, RTLD_NOW | RTLD_GLOBAL);
    if (!h) {
        log_str("[svbox-camera] dlopen failed: ");
        log_str(name);
        log_str(" err=");
        log_str(dlerror());
        log_str("\n");
        sys6(NR_exit_group, 1, 0, 0, 0, 0, 0);
    }
    return h;
}

template <typename T>
static T must_dlsym(void* lib, const char* sym) {
    void* p = dlsym(lib, sym);
    if (!p) {
        log_str("[svbox-camera] dlsym missing: ");
        log_str(sym);
        log_str("\n");
        sys6(NR_exit_group, 2, 0, 0, 0, 0, 0);
    }
    return reinterpret_cast<T>(p);
}

extern "C" __attribute__((noreturn)) void _start() {
    log_str("[svbox-camera] starting Android 14 AIDL V2 Camera Provider HAL -> HarmonyOS OH_Camera\n");

    void* libb = must_dlopen("libbinder_ndk.so");
    void* libm = must_dlopen("libcamera_metadata.so");
    void* libh = dlopen("libhardware.so", RTLD_NOW | RTLD_GLOBAL);

    g_b.classDefine       = must_dlsym<decltype(g_b.classDefine)>(libb, "AIBinder_Class_define");
    g_b.associateClass    = must_dlsym<decltype(g_b.associateClass)>(libb, "AIBinder_associateClass");
    g_b.binderNew         = must_dlsym<decltype(g_b.binderNew)>(libb, "AIBinder_new");
    g_b.getUserData       = must_dlsym<decltype(g_b.getUserData)>(libb, "AIBinder_getUserData");
    g_b.incStrong         = must_dlsym<decltype(g_b.incStrong)>(libb, "AIBinder_incStrong");
    g_b.decStrong         = must_dlsym<decltype(g_b.decStrong)>(libb, "AIBinder_decStrong");
    g_b.markVintf         = reinterpret_cast<decltype(g_b.markVintf)>(dlsym(libb, "AIBinder_markVintfStability"));
    g_b.prepareTx         = must_dlsym<decltype(g_b.prepareTx)>(libb, "AIBinder_prepareTransaction");
    g_b.transact          = must_dlsym<decltype(g_b.transact)>(libb, "AIBinder_transact");
    g_b.parcelDelete      = must_dlsym<decltype(g_b.parcelDelete)>(libb, "AParcel_delete");
    g_b.addService        = must_dlsym<decltype(g_b.addService)>(libb, "AServiceManager_addService");
    g_b.setMaxThreads     = reinterpret_cast<decltype(g_b.setMaxThreads)>(dlsym(libb, "ABinderProcess_setThreadPoolMaxThreadCount"));
    g_b.startPool         = reinterpret_cast<decltype(g_b.startPool)>(dlsym(libb, "ABinderProcess_startThreadPool"));
    g_b.joinPool          = must_dlsym<decltype(g_b.joinPool)>(libb, "ABinderProcess_joinThreadPool");

    g_b.getPos            = must_dlsym<decltype(g_b.getPos)>(libb, "AParcel_getDataPosition");
    g_b.setPos            = must_dlsym<decltype(g_b.setPos)>(libb, "AParcel_setDataPosition");
    g_b.readInt32         = must_dlsym<decltype(g_b.readInt32)>(libb, "AParcel_readInt32");
    g_b.readInt64         = must_dlsym<decltype(g_b.readInt64)>(libb, "AParcel_readInt64");
    g_b.readBool          = must_dlsym<decltype(g_b.readBool)>(libb, "AParcel_readBool");
    g_b.readString        = must_dlsym<decltype(g_b.readString)>(libb, "AParcel_readString");
    g_b.readByteArray     = must_dlsym<decltype(g_b.readByteArray)>(libb, "AParcel_readByteArray");
    g_b.readStrongBinder  = must_dlsym<decltype(g_b.readStrongBinder)>(libb, "AParcel_readStrongBinder");
    g_b.readPfd           = must_dlsym<decltype(g_b.readPfd)>(libb, "AParcel_readParcelFileDescriptor");

    g_b.writeInt32        = must_dlsym<decltype(g_b.writeInt32)>(libb, "AParcel_writeInt32");
    g_b.writeInt64        = must_dlsym<decltype(g_b.writeInt64)>(libb, "AParcel_writeInt64");
    g_b.writeBool         = must_dlsym<decltype(g_b.writeBool)>(libb, "AParcel_writeBool");
    g_b.writeString       = must_dlsym<decltype(g_b.writeString)>(libb, "AParcel_writeString");
    g_b.writeByteArray    = must_dlsym<decltype(g_b.writeByteArray)>(libb, "AParcel_writeByteArray");
    g_b.writeStrongBinder = must_dlsym<decltype(g_b.writeStrongBinder)>(libb, "AParcel_writeStrongBinder");
    g_b.writePfd          = must_dlsym<decltype(g_b.writePfd)>(libb, "AParcel_writeParcelFileDescriptor");

    g_b.statusNewOk       = must_dlsym<decltype(g_b.statusNewOk)>(libb, "AStatus_newOk");
    g_b.statusFromSSE     = must_dlsym<decltype(g_b.statusFromSSE)>(libb, "AStatus_fromServiceSpecificError");
    g_b.writeStatusHeader = must_dlsym<decltype(g_b.writeStatusHeader)>(libb, "AParcel_writeStatusHeader");
    g_b.readStatusHeader  = must_dlsym<decltype(g_b.readStatusHeader)>(libb, "AParcel_readStatusHeader");
    g_b.statusDelete      = must_dlsym<decltype(g_b.statusDelete)>(libb, "AStatus_delete");

    g_meta.alloc          = must_dlsym<decltype(g_meta.alloc)>(libm, "allocate_camera_metadata");
    g_meta.freeMeta       = must_dlsym<decltype(g_meta.freeMeta)>(libm, "free_camera_metadata");
    g_meta.addEntry       = must_dlsym<decltype(g_meta.addEntry)>(libm, "add_camera_metadata_entry");
    g_meta.getSize        = must_dlsym<decltype(g_meta.getSize)>(libm, "get_camera_metadata_size");
    g_meta.getCompactSize = must_dlsym<decltype(g_meta.getCompactSize)>(libm, "get_camera_metadata_compact_size");
    g_meta.copyMeta       = must_dlsym<decltype(g_meta.copyMeta)>(libm, "copy_camera_metadata");
    g_meta.sortMeta       = reinterpret_cast<decltype(g_meta.sortMeta)>(dlsym(libm, "sort_camera_metadata"));
    g_meta.getSectionName = must_dlsym<decltype(g_meta.getSectionName)>(libm, "get_camera_metadata_section_name");
    g_meta.getTagName     = must_dlsym<decltype(g_meta.getTagName)>(libm, "get_camera_metadata_tag_name");
    g_meta.getTagType     = must_dlsym<decltype(g_meta.getTagType)>(libm, "get_camera_metadata_tag_type");
    init_cam_tags();

    if (libh) {
        using HwGetModFn = int (*)(const char*, const void**);
        auto hwGetMod = reinterpret_cast<HwGetModFn>(dlsym(libh, "hw_get_module"));
        if (hwGetMod) {
            const void* mod = nullptr;
            if (hwGetMod("gralloc", &mod) == 0 && mod) {
                g_gralloc = static_cast<const gralloc_module_t*>(mod);
                log_str("[svbox-camera] loaded gralloc module: ");
                log_str(g_gralloc->common.name ? g_gralloc->common.name : "unknown");
                log_str("\n");
            }
        }
    }

    refresh_camera_list();
    log_str("[svbox-camera] discovered cameras=");
    log_i64(g_camCount);
    log_str("\n");

    if (g_b.setMaxThreads) g_b.setMaxThreads(4);
    if (g_b.startPool) g_b.startPool();

    g_clsProvider = g_b.classDefine("android.hardware.camera.provider.ICameraProvider",
                                    &prov_onCreate, &prov_onDestroy, &prov_onTransact);
    g_clsDevice   = g_b.classDefine("android.hardware.camera.device.ICameraDevice",
                                    &dev_onCreate, &dev_onDestroy, &dev_onTransact);
    g_clsSession  = g_b.classDefine("android.hardware.camera.device.ICameraDeviceSession",
                                    &session_onCreate, &session_onDestroy, &session_onTransact);
    g_clsCallback = g_b.classDefine("android.hardware.camera.device.ICameraDeviceCallback",
                                    &prov_onCreate, &prov_onDestroy, &cb_noop_onTransact);

    AIBinder* provBinder = g_b.binderNew(g_clsProvider, nullptr);
    if (g_b.markVintf) g_b.markVintf(provBinder);

    static const char kSvcName[] = "android.hardware.camera.provider.ICameraProvider/internal/0";
    binder_status_t rc = g_b.addService(provBinder, kSvcName);
    log_str("[svbox-camera] addService(");
    log_str(kSvcName);
    log_str(") rc=");
    log_i64(rc);
    log_str("\n");

    g_b.joinPool();
    sys6(NR_exit_group, 0, 0, 0, 0, 0, 0);
    __builtin_unreachable();
}
