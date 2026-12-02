/* SPDX-License-Identifier: MIT */
/* HarmonyOS GPU / gfxstream host bridge: dynamically loads libgfxstream_host.so
 * and binds an OHNativeWindow for hardware-accelerated Vulkan/GLES presentation. */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#ifndef OHOS_BRIDGE_HEADLESS
#include <native_window/external_window.h>
#else
struct NativeWindow;
using OHNativeWindow = NativeWindow;
#endif

#include "svbox_gfxstream_capi.h"

class GfxstreamBridge {
public:
    static GfxstreamBridge& Instance();

    bool Start(const std::string& sockPath, int32_t width, int32_t height, SvboxGfxMode mode);
    void Stop();

    void SetWindow(OHNativeWindow* window, int32_t surfaceW, int32_t surfaceH);
    void ClearWindow();
    void SetVisible(bool visible);
    void SetRefreshRate(int32_t hz);

    // Multi-display zero-copy presentation (displaySlot 0 = primary, 1..8 = secondary)
    void SetDisplayWindow(int32_t displaySlot, OHNativeWindow* window, int32_t surfaceW, int32_t surfaceH);
    void ClearDisplayWindow(int32_t displaySlot);
    void SetDisplayVisible(int32_t displaySlot, bool visible);
    SvboxGfxDisplayStats GetDisplayStats(int32_t displaySlot) const;
    bool ReadDisplayRgba(int32_t displaySlot, void* outRgba, uint32_t bufBytes,
                         int32_t* outW, int32_t* outH) const;

    bool IsActive() const { return active_.load(); }
    bool IsConnected() const;
    uint64_t FrameCount() const;
    int32_t Fps() const;
    int32_t FrameWidth() const;
    int32_t FrameHeight() const;
    std::string RendererName() const;
    std::string LastError() const;

private:
    GfxstreamBridge() = default;
    ~GfxstreamBridge();
    bool EnsureLoadedLocked();
    void EnsureWinWorkerLocked();
    void WinWorkerLoop();
    void ClearPendingWindowLocked();
    void SetPendingWindowLocked(OHNativeWindow* window, int32_t w, int32_t h);
    void ClearPendingDisplayWindowLocked(int32_t slot);
    void SetPendingDisplayWindowLocked(int32_t slot, OHNativeWindow* window, int32_t w, int32_t h);

    struct PendingDisplayWindow {
        OHNativeWindow* window = nullptr;
        int32_t w = 0;
        int32_t h = 0;
    };

    struct WindowOp {
        enum class Kind { Set, Clear };
        Kind kind = Kind::Clear;
        int32_t slot = 0;
        OHNativeWindow* window = nullptr;
        int32_t w = 0;
        int32_t h = 0;
        std::shared_ptr<std::promise<void>> done;
    };
    void EnqueueWindowOp(WindowOp op, int32_t waitTimeoutMs);

    mutable std::mutex mu_;
    void* dlHandle_ = nullptr;
    int (*fnInit_)(int32_t, int32_t, int, const char*) = nullptr;
    int (*fnSetWindow_)(void*, int32_t, int32_t) = nullptr;
    void (*fnClearWindow_)(void) = nullptr;
    void (*fnRepaint_)(void) = nullptr;
    void (*fnSetVisible_)(int) = nullptr;
    void (*fnSetVsyncHz_)(int32_t) = nullptr;
    void (*fnStop_)(void) = nullptr;
    void (*fnGetStats_)(SvboxGfxStats*) = nullptr;
    int (*fnSetDisplayWindow_)(int32_t, void*, int32_t, int32_t) = nullptr;
    void (*fnClearDisplayWindow_)(int32_t) = nullptr;
    void (*fnSetDisplayVisible_)(int32_t, int) = nullptr;
    void (*fnGetDisplayStats_)(int32_t, SvboxGfxDisplayStats*) = nullptr;
    int (*fnReadDisplayRgba_)(int32_t, void*, uint32_t, int32_t*, int32_t*) = nullptr;

    std::atomic<void (*)(int)> fnSetVisibleAtomic_{nullptr};
    std::atomic<void (*)(int32_t, int)> fnSetDisplayVisibleAtomic_{nullptr};
    std::atomic<void (*)(SvboxGfxStats*)> fnGetStatsAtomic_{nullptr};
    std::atomic<void (*)(int32_t, SvboxGfxDisplayStats*)> fnGetDisplayStatsAtomic_{nullptr};

    std::mutex winMu_;
    std::condition_variable winCv_;
    std::deque<WindowOp> winQueue_;
    bool winWorkerStarted_ = false;
    bool winWorkerStop_ = false;
    std::thread winWorker_;

    std::atomic<bool> active_{false};
    OHNativeWindow* pendingWindow_ = nullptr;
    int32_t pendingW_ = 0;
    int32_t pendingH_ = 0;
    PendingDisplayWindow pendingDisplayWindows_[SVBOX_GFX_MAX_DISPLAYS];
    std::atomic<int32_t> fbW_{720};
    std::atomic<int32_t> fbH_{1280};
    int32_t targetHz_ = 60;
    mutable std::mutex metaMu_;
    std::string lastError_;
};
