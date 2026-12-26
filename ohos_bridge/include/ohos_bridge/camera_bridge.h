/* SPDX-License-Identifier: MIT */
/* HarmonyOS Camera Kit (OH_Camera + OH_ImageReceiverNative) host bridge.
 * Serves /ipc/camera.sock to Android 14's svbox-camera-service with zero-copy
 * shared-memory NV21 preview frames and on-demand JPEG still encoding.
 * Dynamically loads libohcamera.so / libimage_receiver.so / libohimage.so /
 * libnative_buffer.so so headless and older-API builds compile cleanly. */
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class CameraBridge {
public:
    static CameraBridge& Instance();

    bool Start(const std::string& sockPath);
    void Stop();

    bool IsRunning() const { return running_.load(); }
    bool IsStreaming() const { return streaming_.load(); }
    bool HasBackend() const { return backendAvailable_.load(); }
    bool PermissionDenied() const { return permissionDenied_.load(); }
    uint32_t CameraCount() const { return cameraCount_.load(); }
    uint64_t FramesCaptured() const { return framesCaptured_.load(); }

private:
    CameraBridge() = default;
    ~CameraBridge();

    void AcceptLoop();
    void HandleClient(int clientFd);
    bool EnsureOhCameraLoaded();

    std::atomic<bool> running_{false};
    std::atomic<bool> streaming_{false};
    std::atomic<bool> backendAvailable_{false};
    std::atomic<bool> permissionDenied_{false};
    std::atomic<uint32_t> cameraCount_{0};
    std::atomic<uint64_t> framesCaptured_{0};
    std::atomic<int> activeWorkers_{0};

    std::string sockPath_;
    std::string ipcDir_;
    int listenFd_ = -1;
    std::thread acceptThread_;

    std::mutex apiMu_;
    bool loadTried_ = false;
    void* libCamera_ = nullptr;
    void* libImgRecv_ = nullptr;
    void* libOhImage_ = nullptr;
    void* libNativeBuf_ = nullptr;
};
