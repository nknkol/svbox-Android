/* SPDX-License-Identifier: MIT */
/* HarmonyOS SensorServiceKit (OH_Sensor NDK) host bridge.
 * Serves /ipc/sensors.sock to Android 14's svbox-sensors-service with
 * on-demand hardware sensor passthrough (0% idle power when no Android
 * listener is active, seamless fallback to virtual defaults on devices
 * lacking a physical sensor). */
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

class SensorBridge {
public:
    static SensorBridge& Instance();

    bool Start(const std::string& sockPath);
    void Stop();

    bool IsRunning() const { return running_.load(); }
    bool HasBackend() const { return backendAvailable_.load(); }
    uint32_t AvailableMask() const { return availMask_.load(); }
    uint64_t SamplesSent() const { return samplesSent_.load(); }

private:
    SensorBridge() = default;
    ~SensorBridge();

    void AcceptLoop();
    void HandleClient(int clientFd);
    bool EnsureOhSensorLoaded();
    void ProbeHardwareSensors();
    void ApplyActivate(int32_t handle, bool enabled, int64_t periodNs);
    void ApplyBatch(int32_t handle, int64_t periodNs);
    void UnsubscribeAll();
    void UnsubscribeSlotLocked(int idx);
    bool SubscribeSlotLocked(int idx, int64_t desiredPeriodNs);

    static void OnSensorEventStatic(void* event);
    void OnSensorEvent(void* event);

    std::atomic<bool> running_{false};
    std::atomic<bool> backendAvailable_{false};
    std::atomic<uint32_t> availMask_{0};
    std::atomic<uint64_t> samplesSent_{0};
    std::atomic<int> clientFd_{-1};

    std::string sockPath_;
    int listenFd_ = -1;
    std::thread acceptThread_;

    std::mutex apiMu_;
    bool loadTried_ = false;
    bool probed_ = false;
    void* libSensor_ = nullptr;

    std::mutex subMu_;
    std::mutex sendMu_;
};
