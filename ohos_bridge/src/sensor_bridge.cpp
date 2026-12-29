/* SPDX-License-Identifier: MIT */
#include "ohos_bridge/sensor_bridge.h"
#include "ohos_bridge/sensor_proto.h"
#include "ohos_bridge/log.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

static_assert(sizeof(SvboxSensorCmd) == 24, "SvboxSensorCmd layout mismatch");
static_assert(sizeof(SvboxSensorSample) == 40, "SvboxSensorSample layout mismatch");

namespace {

/* Mirror HarmonyOS oh_sensor_type.h numeric constants so headless builds
 * compile without requiring NDK sensor headers. */
constexpr int32_t kOhSensorAccelerometer       = 1;
constexpr int32_t kOhSensorGyroscope           = 2;
constexpr int32_t kOhSensorAmbientLight        = 5;
constexpr int32_t kOhSensorMagneticField       = 6;
constexpr int32_t kOhSensorProximity           = 12;
constexpr int32_t kOhSensorGravity             = 257;
constexpr int32_t kOhSensorLinearAcceleration  = 258;
constexpr int32_t kOhSensorRotationVector      = 259;
constexpr int32_t kOhSensorGameRotationVector  = 262;
constexpr int32_t kOhSensorSuccess             = 0;

using FnGetInfos = int32_t (*)(void** infos, uint32_t* count);
using FnCreateInfos = void** (*)(uint32_t count);
using FnDestroyInfos = int32_t (*)(void** infos, uint32_t count);
using FnInfoGetType = int32_t (*)(void* info, int32_t* sensorType);
using FnInfoGetMinInterval = int32_t (*)(void* info, int64_t* minNs);
using FnInfoGetMaxInterval = int32_t (*)(void* info, int64_t* maxNs);

using FnCreateSubId = void* (*)(void);
using FnDestroySubId = int32_t (*)(void* id);
using FnSubIdSetType = int32_t (*)(void* id, int32_t sensorType);

using FnCreateSubAttr = void* (*)(void);
using FnDestroySubAttr = int32_t (*)(void* attr);
using FnSubAttrSetInterval = int32_t (*)(void* attr, int64_t intervalNs);

using FnSensorCallback = void (*)(void* event);
using FnCreateSubscriber = void* (*)(void);
using FnDestroySubscriber = int32_t (*)(void* subscriber);
using FnSubscriberSetCb = int32_t (*)(void* subscriber, FnSensorCallback cb);

using FnSubscribe = int32_t (*)(const void* id, const void* attr, const void* subscriber);
using FnUnsubscribe = int32_t (*)(const void* id, const void* subscriber);

using FnEventGetType = int32_t (*)(void* event, int32_t* sensorType);
using FnEventGetTimestamp = int32_t (*)(void* event, int64_t* ts);
using FnEventGetAccuracy = int32_t (*)(void* event, int32_t* acc);
using FnEventGetData = int32_t (*)(void* event, float** data, uint32_t* length);

struct OhSensorApi {
    FnGetInfos getInfos = nullptr;
    FnCreateInfos createInfos = nullptr;
    FnDestroyInfos destroyInfos = nullptr;
    FnInfoGetType infoGetType = nullptr;
    FnInfoGetMinInterval infoGetMinInterval = nullptr;
    FnInfoGetMaxInterval infoGetMaxInterval = nullptr;
    FnCreateSubId createSubId = nullptr;
    FnDestroySubId destroySubId = nullptr;
    FnSubIdSetType subIdSetType = nullptr;
    FnCreateSubAttr createSubAttr = nullptr;
    FnDestroySubAttr destroySubAttr = nullptr;
    FnSubAttrSetInterval subAttrSetInterval = nullptr;
    FnCreateSubscriber createSubscriber = nullptr;
    FnDestroySubscriber destroySubscriber = nullptr;
    FnSubscriberSetCb subscriberSetCb = nullptr;
    FnSubscribe subscribe = nullptr;
    FnUnsubscribe unsubscribe = nullptr;
    FnEventGetType eventGetType = nullptr;
    FnEventGetTimestamp eventGetTimestamp = nullptr;
    FnEventGetAccuracy eventGetAccuracy = nullptr;
    FnEventGetData eventGetData = nullptr;
};

OhSensorApi g_api;

struct HandleSlot {
    int32_t handle = 0;         /* 1..8 */
    int32_t ohType = 0;         /* Resolved OHOS Sensor_Type (0 = unavailable) */
    bool isOnChange = false;
    bool available = false;
    int64_t minIntervalNs = 10000000LL;
    int64_t maxIntervalNs = 200000000LL;

    bool subscribed = false;
    int64_t desiredPeriodNs = 20000000LL;
    int64_t activeIntervalNs = 0;
    void* subId = nullptr;
    void* subAttr = nullptr;
    void* subscriber = nullptr;
};

HandleSlot g_slots[SVBOX_SENS_HANDLE_MAX];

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

/* Atomically deliver a fixed-size packet on SOCK_STREAM without risking
 * partial-frame desynchronization. Drops the whole frame if EAGAIN before any
 * byte is written; if a partial write occurs, finishes remaining bytes within
 * 5ms or shuts down the socket so the guest cleanly reconnects. */
bool SendPacketAtomic(int fd, const void* buf, size_t len) {
    const uint8_t* p = static_cast<const uint8_t*>(buf);
    ssize_t n = send(fd, p, len, MSG_DONTWAIT | MSG_NOSIGNAL);
    if (n == static_cast<ssize_t>(len)) {
        return true;
    }
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return false;
        }
        return false;
    }
    if (n == 0) return false;

    size_t sent = static_cast<size_t>(n);
    for (int retry = 0; retry < 5 && sent < len; ++retry) {
        struct pollfd pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        if (poll(&pfd, 1, 1) <= 0) continue;
        ssize_t m = send(fd, p + sent, len - sent, MSG_DONTWAIT | MSG_NOSIGNAL);
        if (m > 0) {
            sent += static_cast<size_t>(m);
        } else if (m < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
            continue;
        } else {
            break;
        }
    }
    if (sent < len) {
        shutdown(fd, SHUT_RDWR);
        return false;
    }
    return true;
}

int HandleIndexForOhType(int32_t ohType) {
    for (int i = 0; i < SVBOX_SENS_HANDLE_MAX; ++i) {
        if (g_slots[i].available && g_slots[i].ohType == ohType) {
            return i;
        }
    }
    return -1;
}

int64_t ClampSamplingInterval(const HandleSlot& slot, int64_t desiredNs) {
    if (desiredNs <= 0) {
        desiredNs = slot.isOnChange ? 200000000LL : 20000000LL;
    }
    int64_t lo = slot.minIntervalNs > 0 ? slot.minIntervalNs : 10000000LL;
    if (lo < 10000000LL) lo = 10000000LL; /* cap host rate at 100 Hz */
    int64_t hi = slot.maxIntervalNs > 0 ? slot.maxIntervalNs : 200000000LL;
    if (hi > 200000000LL) hi = 200000000LL;
    if (hi < lo) hi = lo;
    if (desiredNs < lo) return lo;
    if (desiredNs > hi) return hi;
    return desiredNs;
}

void InitSlotTableDefaults() {
    for (int i = 0; i < SVBOX_SENS_HANDLE_MAX; ++i) {
        g_slots[i] = HandleSlot{};
        g_slots[i].handle = i + 1;
    }
    g_slots[SVBOX_SENS_HANDLE_LIGHT - 1].isOnChange = true;
    g_slots[SVBOX_SENS_HANDLE_PROXIMITY - 1].isOnChange = true;
}

} // namespace

SensorBridge& SensorBridge::Instance() {
    static SensorBridge inst;
    return inst;
}

SensorBridge::~SensorBridge() {
    Stop();
}

bool SensorBridge::EnsureOhSensorLoaded() {
#if defined(OHOS_BRIDGE_HEADLESS)
    return false;
#else
    std::lock_guard<std::mutex> lk(apiMu_);
    if (loadTried_) {
        return backendAvailable_.load();
    }
    loadTried_ = true;

    libSensor_ = dlopen("libohsensor.so", RTLD_NOW | RTLD_LOCAL);
    if (!libSensor_) {
        OB_LOG_WARN("SvboxSensor", "dlopen(libohsensor.so) unavailable: %s", dlerror() ? dlerror() : "unknown");
        return false;
    }

    auto sym = [this](const char* name) -> void* {
        return dlsym(libSensor_, name);
    };

    g_api.getInfos = reinterpret_cast<FnGetInfos>(sym("OH_Sensor_GetInfos"));
    g_api.createInfos = reinterpret_cast<FnCreateInfos>(sym("OH_Sensor_CreateInfos"));
    g_api.destroyInfos = reinterpret_cast<FnDestroyInfos>(sym("OH_Sensor_DestroyInfos"));
    g_api.infoGetType = reinterpret_cast<FnInfoGetType>(sym("OH_SensorInfo_GetType"));
    g_api.infoGetMinInterval = reinterpret_cast<FnInfoGetMinInterval>(sym("OH_SensorInfo_GetMinSamplingInterval"));
    g_api.infoGetMaxInterval = reinterpret_cast<FnInfoGetMaxInterval>(sym("OH_SensorInfo_GetMaxSamplingInterval"));
    g_api.createSubId = reinterpret_cast<FnCreateSubId>(sym("OH_Sensor_CreateSubscriptionId"));
    g_api.destroySubId = reinterpret_cast<FnDestroySubId>(sym("OH_Sensor_DestroySubscriptionId"));
    g_api.subIdSetType = reinterpret_cast<FnSubIdSetType>(sym("OH_SensorSubscriptionId_SetType"));
    g_api.createSubAttr = reinterpret_cast<FnCreateSubAttr>(sym("OH_Sensor_CreateSubscriptionAttribute"));
    g_api.destroySubAttr = reinterpret_cast<FnDestroySubAttr>(sym("OH_Sensor_DestroySubscriptionAttribute"));
    g_api.subAttrSetInterval = reinterpret_cast<FnSubAttrSetInterval>(sym("OH_SensorSubscriptionAttribute_SetSamplingInterval"));
    g_api.createSubscriber = reinterpret_cast<FnCreateSubscriber>(sym("OH_Sensor_CreateSubscriber"));
    g_api.destroySubscriber = reinterpret_cast<FnDestroySubscriber>(sym("OH_Sensor_DestroySubscriber"));
    g_api.subscriberSetCb = reinterpret_cast<FnSubscriberSetCb>(sym("OH_SensorSubscriber_SetCallback"));
    g_api.subscribe = reinterpret_cast<FnSubscribe>(sym("OH_Sensor_Subscribe"));
    g_api.unsubscribe = reinterpret_cast<FnUnsubscribe>(sym("OH_Sensor_Unsubscribe"));
    g_api.eventGetType = reinterpret_cast<FnEventGetType>(sym("OH_SensorEvent_GetType"));
    g_api.eventGetTimestamp = reinterpret_cast<FnEventGetTimestamp>(sym("OH_SensorEvent_GetTimestamp"));
    g_api.eventGetAccuracy = reinterpret_cast<FnEventGetAccuracy>(sym("OH_SensorEvent_GetAccuracy"));
    g_api.eventGetData = reinterpret_cast<FnEventGetData>(sym("OH_SensorEvent_GetData"));

    bool ok = g_api.getInfos && g_api.createInfos && g_api.destroyInfos &&
              g_api.infoGetType && g_api.createSubId && g_api.destroySubId &&
              g_api.subIdSetType && g_api.createSubAttr && g_api.destroySubAttr &&
              g_api.subAttrSetInterval && g_api.createSubscriber && g_api.destroySubscriber &&
              g_api.subscriberSetCb && g_api.subscribe && g_api.unsubscribe &&
              g_api.eventGetType && g_api.eventGetData;

    backendAvailable_.store(ok);
    OB_LOG_INFO("SvboxSensor", "libohsensor.so loaded ok=%d", ok ? 1 : 0);
    return ok;
#endif
}

void SensorBridge::ProbeHardwareSensors() {
    std::lock_guard<std::mutex> lk(subMu_);
    if (probed_) return;
    probed_ = true;
    InitSlotTableDefaults();

    if (!EnsureOhSensorLoaded()) {
        availMask_.store(0);
        return;
    }

    uint32_t count = 0;
    int32_t rc = g_api.getInfos(nullptr, &count);
    if (rc != kOhSensorSuccess || count == 0 || count > 256) {
        OB_LOG_INFO("SvboxSensor", "OH_Sensor_GetInfos count=%u rc=%d (no physical sensors)", count, rc);
        availMask_.store(0);
        return;
    }

    void** infos = g_api.createInfos(count);
    if (!infos) {
        availMask_.store(0);
        return;
    }
    rc = g_api.getInfos(infos, &count);
    if (rc != kOhSensorSuccess) {
        OB_LOG_WARN("SvboxSensor", "OH_Sensor_GetInfos fill failed rc=%d", rc);
        g_api.destroyInfos(infos, count);
        availMask_.store(0);
        return;
    }

    bool hasRotVecFallback = false;
    int64_t rotVecMin = 10000000LL;
    int64_t rotVecMax = 200000000LL;

    auto registerSlot = [](int handle, int32_t ohType, int64_t minNs, int64_t maxNs) {
        int idx = handle - 1;
        if (idx < 0 || idx >= SVBOX_SENS_HANDLE_MAX) return;
        g_slots[idx].ohType = ohType;
        g_slots[idx].available = true;
        g_slots[idx].minIntervalNs = minNs;
        g_slots[idx].maxIntervalNs = maxNs;
    };

    for (uint32_t i = 0; i < count; ++i) {
        if (!infos[i]) continue;
        int32_t stype = 0;
        if (g_api.infoGetType(infos[i], &stype) != kOhSensorSuccess) continue;
        int64_t minNs = 10000000LL;
        int64_t maxNs = 200000000LL;
        if (g_api.infoGetMinInterval) g_api.infoGetMinInterval(infos[i], &minNs);
        if (g_api.infoGetMaxInterval) g_api.infoGetMaxInterval(infos[i], &maxNs);

        switch (stype) {
        case kOhSensorAccelerometer:
            registerSlot(SVBOX_SENS_HANDLE_ACCEL, stype, minNs, maxNs);
            break;
        case kOhSensorMagneticField:
            registerSlot(SVBOX_SENS_HANDLE_MAG, stype, minNs, maxNs);
            break;
        case kOhSensorGyroscope:
            registerSlot(SVBOX_SENS_HANDLE_GYRO, stype, minNs, maxNs);
            break;
        case kOhSensorAmbientLight:
            registerSlot(SVBOX_SENS_HANDLE_LIGHT, stype, minNs, maxNs);
            break;
        case kOhSensorProximity:
            registerSlot(SVBOX_SENS_HANDLE_PROXIMITY, stype, minNs, maxNs);
            break;
        case kOhSensorGravity:
            registerSlot(SVBOX_SENS_HANDLE_GRAVITY, stype, minNs, maxNs);
            break;
        case kOhSensorLinearAcceleration:
            registerSlot(SVBOX_SENS_HANDLE_LINEAR_ACCEL, stype, minNs, maxNs);
            break;
        case kOhSensorGameRotationVector:
            registerSlot(SVBOX_SENS_HANDLE_GAME_ROT_VEC, stype, minNs, maxNs);
            break;
        case kOhSensorRotationVector:
            hasRotVecFallback = true;
            rotVecMin = minNs;
            rotVecMax = maxNs;
            break;
        default:
            break;
        }
    }

    if (!g_slots[SVBOX_SENS_HANDLE_GAME_ROT_VEC - 1].available && hasRotVecFallback) {
        registerSlot(SVBOX_SENS_HANDLE_GAME_ROT_VEC, kOhSensorRotationVector, rotVecMin, rotVecMax);
    }

    g_api.destroyInfos(infos, count);

    uint32_t mask = 0;
    int mapped = 0;
    for (int i = 0; i < SVBOX_SENS_HANDLE_MAX; ++i) {
        if (g_slots[i].available) {
            mask |= (1u << i);
            mapped++;
        }
    }
    availMask_.store(mask);
    OB_LOG_INFO("SvboxSensor", "Probed %u OHOS sensors -> mapped %d hardware handles (mask=0x%02x)",
                count, mapped, mask);
}

void SensorBridge::UnsubscribeSlotLocked(int idx) {
    if (idx < 0 || idx >= SVBOX_SENS_HANDLE_MAX) return;
    HandleSlot& slot = g_slots[idx];
    if (slot.subscribed && slot.subId && slot.subscriber && g_api.unsubscribe) {
        int32_t rc = g_api.unsubscribe(slot.subId, slot.subscriber);
        if (rc != kOhSensorSuccess) {
            OB_LOG_WARN("SvboxSensor", "Unsubscribe handle=%d ohType=%d rc=%d",
                        slot.handle, slot.ohType, rc);
        }
    }
    slot.subscribed = false;
    slot.activeIntervalNs = 0;
    if (slot.subId && g_api.destroySubId) {
        g_api.destroySubId(slot.subId);
        slot.subId = nullptr;
    }
    if (slot.subAttr && g_api.destroySubAttr) {
        g_api.destroySubAttr(slot.subAttr);
        slot.subAttr = nullptr;
    }
    if (slot.subscriber && g_api.destroySubscriber) {
        g_api.destroySubscriber(slot.subscriber);
        slot.subscriber = nullptr;
    }
}

bool SensorBridge::SubscribeSlotLocked(int idx, int64_t desiredPeriodNs) {
    if (idx < 0 || idx >= SVBOX_SENS_HANDLE_MAX) return false;
    HandleSlot& slot = g_slots[idx];
    if (!slot.available || slot.ohType == 0 || !backendAvailable_.load()) return false;

    const int64_t intervalNs = ClampSamplingInterval(slot, desiredPeriodNs);
    if (slot.subscribed && slot.activeIntervalNs == intervalNs) {
        return true;
    }
    if (slot.subscribed) {
        UnsubscribeSlotLocked(idx);
    }

    void* subId = g_api.createSubId();
    void* subAttr = g_api.createSubAttr();
    void* subscriber = g_api.createSubscriber();
    if (!subId || !subAttr || !subscriber) {
        if (subId) g_api.destroySubId(subId);
        if (subAttr) g_api.destroySubAttr(subAttr);
        if (subscriber) g_api.destroySubscriber(subscriber);
        return false;
    }

    g_api.subIdSetType(subId, slot.ohType);
    g_api.subAttrSetInterval(subAttr, intervalNs);
    g_api.subscriberSetCb(subscriber, &SensorBridge::OnSensorEventStatic);

    int32_t rc = g_api.subscribe(subId, subAttr, subscriber);
    if (rc != kOhSensorSuccess) {
        OB_LOG_WARN("SvboxSensor", "Subscribe handle=%d ohType=%d interval=%lldms failed rc=%d (virtual fallback active)",
                    slot.handle, slot.ohType, static_cast<long long>(intervalNs / 1000000LL), rc);
        g_api.destroySubId(subId);
        g_api.destroySubAttr(subAttr);
        g_api.destroySubscriber(subscriber);
        return false;
    }

    slot.subId = subId;
    slot.subAttr = subAttr;
    slot.subscriber = subscriber;
    slot.subscribed = true;
    slot.activeIntervalNs = intervalNs;
    OB_LOG_INFO("SvboxSensor", "Subscribed handle=%d ohType=%d interval=%lldms",
                slot.handle, slot.ohType, static_cast<long long>(intervalNs / 1000000LL));
    return true;
}

void SensorBridge::UnsubscribeAll() {
    std::lock_guard<std::mutex> lk(subMu_);
    for (int i = 0; i < SVBOX_SENS_HANDLE_MAX; ++i) {
        UnsubscribeSlotLocked(i);
    }
}

void SensorBridge::ApplyActivate(int32_t handle, bool enabled, int64_t periodNs) {
    if (handle == 0 && !enabled) {
        UnsubscribeAll();
        return;
    }
    int idx = handle - 1;
    if (idx < 0 || idx >= SVBOX_SENS_HANDLE_MAX) return;

    std::lock_guard<std::mutex> lk(subMu_);
    if (periodNs > 0) {
        g_slots[idx].desiredPeriodNs = periodNs;
    }
    if (enabled) {
        SubscribeSlotLocked(idx, g_slots[idx].desiredPeriodNs);
    } else {
        UnsubscribeSlotLocked(idx);
    }
}

void SensorBridge::ApplyBatch(int32_t handle, int64_t periodNs) {
    int idx = handle - 1;
    if (idx < 0 || idx >= SVBOX_SENS_HANDLE_MAX || periodNs <= 0) return;

    std::lock_guard<std::mutex> lk(subMu_);
    g_slots[idx].desiredPeriodNs = periodNs;
    if (g_slots[idx].subscribed) {
        const int64_t nextInterval = ClampSamplingInterval(g_slots[idx], periodNs);
        if (nextInterval != g_slots[idx].activeIntervalNs) {
            SubscribeSlotLocked(idx, periodNs);
        }
    }
}

void SensorBridge::OnSensorEventStatic(void* event) {
    SensorBridge::Instance().OnSensorEvent(event);
}

void SensorBridge::OnSensorEvent(void* event) {
    if (!event || !running_.load(std::memory_order_relaxed)) return;
    int fd = clientFd_.load(std::memory_order_acquire);
    if (fd < 0) return;

    int32_t ohType = 0;
    if (g_api.eventGetType(event, &ohType) != kOhSensorSuccess) return;
    int idx = HandleIndexForOhType(ohType);
    if (idx < 0) return;

    float* data = nullptr;
    uint32_t len = 0;
    if (g_api.eventGetData(event, &data, &len) != kOhSensorSuccess || !data || len == 0) return;

    int64_t ts = 0;
    if (!g_api.eventGetTimestamp || g_api.eventGetTimestamp(event, &ts) != kOhSensorSuccess || ts <= 0) {
        ts = NowBoottimeNs();
    }
    int32_t acc = 3;
    if (g_api.eventGetAccuracy) {
        int32_t a = 3;
        if (g_api.eventGetAccuracy(event, &a) == kOhSensorSuccess && a >= 0 && a <= 3) {
            acc = a;
        }
    }

    SvboxSensorSample pkt{};
    pkt.magic = SVBOX_SENS_MAGIC;
    pkt.kind = SVBOX_SENS_KIND_SAMPLE;
    pkt.accuracy = static_cast<uint16_t>(acc);
    pkt.handle = idx + 1;
    pkt.flags = 1;
    pkt.timestamp_ns = ts;

    if (pkt.handle == SVBOX_SENS_HANDLE_PROXIMITY) {
        /* HarmonyOS: 0 == near, >0 == far. Android HAL expects distance in cm (0 vs 5cm). */
        pkt.v[0] = (data[0] <= 0.01f) ? 0.0f : 5.0f;
    } else if (pkt.handle == SVBOX_SENS_HANDLE_LIGHT) {
        pkt.v[0] = std::max(0.0f, data[0]);
    } else if (pkt.handle == SVBOX_SENS_HANDLE_GAME_ROT_VEC) {
        pkt.v[0] = len >= 1 ? data[0] : 0.0f;
        pkt.v[1] = len >= 2 ? data[1] : 0.0f;
        pkt.v[2] = len >= 3 ? data[2] : 0.0f;
        if (len >= 4) {
            pkt.v[3] = data[3];
        } else {
            float s = 1.0f - (pkt.v[0] * pkt.v[0] + pkt.v[1] * pkt.v[1] + pkt.v[2] * pkt.v[2]);
            pkt.v[3] = s > 0.0f ? std::sqrt(s) : 0.0f;
        }
    } else {
        pkt.v[0] = len >= 1 ? data[0] : 0.0f;
        pkt.v[1] = len >= 2 ? data[1] : 0.0f;
        pkt.v[2] = len >= 3 ? data[2] : 0.0f;
        pkt.v[3] = len >= 4 ? data[3] : 0.0f;
    }

    /* Non-blocking send so HarmonyOS sensor service callback thread never stalls. */
    std::unique_lock<std::mutex> slk(sendMu_, std::try_to_lock);
    if (!slk.owns_lock()) return;
    int curFd = clientFd_.load(std::memory_order_acquire);
    if (curFd < 0) return;
    if (SendPacketAtomic(curFd, &pkt, sizeof(pkt))) {
        samplesSent_.fetch_add(1, std::memory_order_relaxed);
    }
}

bool SensorBridge::Start(const std::string& sockPath) {
    Stop();
    sockPath_ = sockPath;
    unlink(sockPath.c_str());

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        OB_LOG_WARN("SvboxSensor", "socket() failed: errno=%d", errno);
        return false;
    }

    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    if (sockPath.size() >= sizeof(addr.sun_path)) {
        close(fd);
        return false;
    }
    std::strncpy(addr.sun_path, sockPath.c_str(), sizeof(addr.sun_path) - 1);

    if (bind(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        OB_LOG_WARN("SvboxSensor", "bind(%s) failed: errno=%d", sockPath.c_str(), errno);
        close(fd);
        return false;
    }
    chmod(sockPath.c_str(), 0666);

    if (listen(fd, 4) != 0) {
        OB_LOG_WARN("SvboxSensor", "listen(%s) failed: errno=%d", sockPath.c_str(), errno);
        close(fd);
        unlink(sockPath.c_str());
        return false;
    }

    listenFd_ = fd;
    running_.store(true);
    acceptThread_ = std::thread(&SensorBridge::AcceptLoop, this);
    OB_LOG_INFO("SvboxSensor", "SensorBridge listening on %s", sockPath.c_str());
    return true;
}

void SensorBridge::Stop() {
    running_.store(false);
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        int cfd = clientFd_.exchange(-1, std::memory_order_acq_rel);
        if (cfd >= 0) {
            shutdown(cfd, SHUT_RDWR);
            close(cfd);
        }
    }
    if (listenFd_ >= 0) {
        int lfd = listenFd_;
        listenFd_ = -1;
        shutdown(lfd, SHUT_RDWR);
        close(lfd);
    }
    if (acceptThread_.joinable()) {
        acceptThread_.join();
    }
    UnsubscribeAll();
    if (!sockPath_.empty()) {
        unlink(sockPath_.c_str());
        sockPath_.clear();
    }
}

void SensorBridge::AcceptLoop() {
    while (running_.load()) {
        struct pollfd pfd{};
        pfd.fd = listenFd_;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, 250);
        if (pr <= 0) continue;

        int cfd = accept(listenFd_, nullptr, nullptr);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            if (!running_.load()) break;
            continue;
        }
        int sndBuf = 65536;
        setsockopt(cfd, SOL_SOCKET, SO_SNDBUF, &sndBuf, sizeof(sndBuf));
        HandleClient(cfd);
    }
}

void SensorBridge::HandleClient(int cfd) {
    ProbeHardwareSensors();

    {
        std::lock_guard<std::mutex> slk(sendMu_);
        int prev = clientFd_.exchange(cfd, std::memory_order_acq_rel);
        if (prev >= 0 && prev != cfd) {
            shutdown(prev, SHUT_RDWR);
            close(prev);
        }
        SvboxSensorSample st{};
        st.magic = SVBOX_SENS_MAGIC;
        st.kind = SVBOX_SENS_KIND_STATUS;
        st.handle = static_cast<int32_t>(availMask_.load());
        st.timestamp_ns = NowBoottimeNs();
        (void)SendPacketAtomic(cfd, &st, sizeof(st));
    }

    OB_LOG_INFO("SvboxSensor", "Guest svbox-sensors-service connected (availMask=0x%02x)",
                availMask_.load());

    while (running_.load()) {
        SvboxSensorCmd cmd{};
        if (!ReadFull(cfd, &cmd, sizeof(cmd))) {
            break;
        }
        if (cmd.magic != SVBOX_SENS_MAGIC) {
            OB_LOG_WARN("SvboxSensor", "Bad command magic 0x%08x, disconnecting client", cmd.magic);
            break;
        }
        if (cmd.cmd == SVBOX_SENS_CMD_ACTIVATE) {
            ApplyActivate(cmd.handle, cmd.enabled != 0, cmd.period_ns);
        } else if (cmd.cmd == SVBOX_SENS_CMD_BATCH) {
            ApplyBatch(cmd.handle, cmd.period_ns);
        }
    }

    UnsubscribeAll();
    {
        std::lock_guard<std::mutex> slk(sendMu_);
        int expected = cfd;
        if (clientFd_.compare_exchange_strong(expected, -1)) {
            close(cfd);
        }
    }
    OB_LOG_INFO("SvboxSensor", "Guest svbox-sensors-service disconnected (all sensors unsubscribed)");
}
