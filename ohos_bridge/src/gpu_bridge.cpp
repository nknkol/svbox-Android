/* SPDX-License-Identifier: MIT */
#include "ohos_bridge/gpu_bridge.h"
#include "ohos_bridge/log.h"

#include <chrono>
#include <dlfcn.h>

namespace {

using FnWinRef = int32_t (*)(void*);
using FnWinUnref = int32_t (*)(void*);

struct NativeWinRefApi {
    FnWinRef ref = nullptr;
    FnWinUnref unref = nullptr;
    NativeWinRefApi() {
        void* h = dlopen("libnative_window.so", RTLD_LAZY | RTLD_LOCAL);
        if (!h) h = RTLD_DEFAULT;
        ref = reinterpret_cast<FnWinRef>(dlsym(h, "OH_NativeWindow_NativeObjectReference"));
        unref = reinterpret_cast<FnWinUnref>(dlsym(h, "OH_NativeWindow_NativeObjectUnreference"));
    }
};

const NativeWinRefApi& WinRefApi() {
    static NativeWinRefApi api;
    return api;
}

void NativeWinRef(OHNativeWindow* win) {
    if (!win) return;
    if (auto fn = WinRefApi().ref) fn(win);
}

void NativeWinUnref(OHNativeWindow* win) {
    if (!win) return;
    if (auto fn = WinRefApi().unref) fn(win);
}

} // namespace

GfxstreamBridge& GfxstreamBridge::Instance() {
    static GfxstreamBridge inst;
    return inst;
}

GfxstreamBridge::~GfxstreamBridge() {
    {
        std::lock_guard<std::mutex> wlk(winMu_);
        winWorkerStop_ = true;
        while (!winQueue_.empty()) {
            auto op = std::move(winQueue_.front());
            winQueue_.pop_front();
            NativeWinUnref(op.window);
            if (op.done) op.done->set_value();
        }
    }
    winCv_.notify_all();
    if (winWorker_.joinable()) {
        winWorker_.join();
    }
    std::lock_guard<std::mutex> lk(mu_);
    ClearPendingWindowLocked();
    for (int32_t i = 1; i < SVBOX_GFX_MAX_DISPLAYS; ++i) {
        ClearPendingDisplayWindowLocked(i);
    }
}

void GfxstreamBridge::ClearPendingWindowLocked() {
    if (pendingWindow_) {
        NativeWinUnref(pendingWindow_);
        pendingWindow_ = nullptr;
    }
    pendingW_ = 0;
    pendingH_ = 0;
}

void GfxstreamBridge::SetPendingWindowLocked(OHNativeWindow* window, int32_t w, int32_t h) {
    if (pendingWindow_ != window) {
        NativeWinRef(window);
        NativeWinUnref(pendingWindow_);
        pendingWindow_ = window;
    }
    pendingW_ = w;
    pendingH_ = h;
}

void GfxstreamBridge::ClearPendingDisplayWindowLocked(int32_t slot) {
    if (slot < 1 || slot >= SVBOX_GFX_MAX_DISPLAYS) return;
    auto& p = pendingDisplayWindows_[slot];
    if (p.window) {
        NativeWinUnref(p.window);
        p.window = nullptr;
    }
    p.w = 0;
    p.h = 0;
}

void GfxstreamBridge::SetPendingDisplayWindowLocked(int32_t slot, OHNativeWindow* window,
                                                    int32_t w, int32_t h) {
    if (slot < 1 || slot >= SVBOX_GFX_MAX_DISPLAYS) return;
    auto& p = pendingDisplayWindows_[slot];
    if (p.window != window) {
        NativeWinRef(window);
        NativeWinUnref(p.window);
        p.window = window;
    }
    p.w = w;
    p.h = h;
}

void GfxstreamBridge::EnsureWinWorkerLocked() {
    if (!winWorkerStarted_) {
        winWorkerStarted_ = true;
        winWorkerStop_ = false;
        winWorker_ = std::thread(&GfxstreamBridge::WinWorkerLoop, this);
    }
}

void GfxstreamBridge::WinWorkerLoop() {
    for (;;) {
        WindowOp op;
        {
            std::unique_lock<std::mutex> wlk(winMu_);
            winCv_.wait(wlk, [this]() { return winWorkerStop_ || !winQueue_.empty(); });
            if (winWorkerStop_ && winQueue_.empty()) {
                return;
            }
            op = std::move(winQueue_.front());
            winQueue_.pop_front();
        }

        {
            std::lock_guard<std::mutex> lk(mu_);
            if (op.slot == 0) {
                if (op.kind == WindowOp::Kind::Set) {
                    SetPendingWindowLocked(op.window, op.w, op.h);
                    if (active_.load(std::memory_order_acquire) && fnSetWindow_ && op.window) {
                        int rc = fnSetWindow_(
                            op.window,
                            op.w > 0 ? op.w : fbW_.load(std::memory_order_acquire),
                            op.h > 0 ? op.h : fbH_.load(std::memory_order_acquire));
                        OB_LOG_INFO("SvboxGfxBridge", "gfxstream SetWindow(%p, %dx%d) -> %d",
                                    static_cast<void*>(op.window), op.w, op.h, rc);
                    }
                } else {
                    ClearPendingWindowLocked();
                    if (active_.load(std::memory_order_acquire) && fnClearWindow_) {
                        fnClearWindow_();
                        OB_LOG_INFO("SvboxGfxBridge", "gfxstream ClearWindow done");
                    }
                }
            } else if (op.slot >= 1 && op.slot < SVBOX_GFX_MAX_DISPLAYS) {
                if (op.kind == WindowOp::Kind::Set) {
                    SetPendingDisplayWindowLocked(op.slot, op.window, op.w, op.h);
                    if (active_.load(std::memory_order_acquire) && EnsureLoadedLocked() &&
                        fnSetDisplayWindow_ && op.window) {
                        int rc = fnSetDisplayWindow_(op.slot, op.window, op.w, op.h);
                        OB_LOG_INFO("SvboxGfxBridge", "gfxstream SetDisplayWindow(slot=%d, %p, %dx%d) -> %d",
                                    op.slot, static_cast<void*>(op.window), op.w, op.h, rc);
                    } else if (op.window) {
                        OB_LOG_INFO("SvboxGfxBridge",
                                    "gfxstream queued pending SetDisplayWindow(slot=%d, %p, %dx%d) until Start()",
                                    op.slot, static_cast<void*>(op.window), op.w, op.h);
                    }
                } else {
                    ClearPendingDisplayWindowLocked(op.slot);
                    if (active_.load(std::memory_order_acquire) && fnClearDisplayWindow_) {
                        fnClearDisplayWindow_(op.slot);
                        OB_LOG_INFO("SvboxGfxBridge", "gfxstream ClearDisplayWindow(slot=%d) done", op.slot);
                    }
                }
            }
        }

        NativeWinUnref(op.window);
        if (op.done) {
            op.done->set_value();
        }
    }
}

void GfxstreamBridge::EnqueueWindowOp(WindowOp op, int32_t waitTimeoutMs) {
    auto done = std::make_shared<std::promise<void>>();
    std::future<void> fut = done->get_future();
    op.done = done;

    {
        std::lock_guard<std::mutex> wlk(winMu_);
        EnsureWinWorkerLocked();
        // Coalesce superseded queued operations for the same display slot so rapid
        // resize / create+destroy bursts never pile up behind a slow GPU frame.
        for (auto it = winQueue_.begin(); it != winQueue_.end(); ) {
            if (it->slot == op.slot) {
                NativeWinUnref(it->window);
                if (it->done) it->done->set_value();
                it = winQueue_.erase(it);
            } else {
                ++it;
            }
        }
        winQueue_.push_back(std::move(op));
    }
    winCv_.notify_one();

    if (waitTimeoutMs > 0) {
        auto status = fut.wait_for(std::chrono::milliseconds(waitTimeoutMs));
        if (status == std::future_status::timeout) {
            OB_LOG_INFO("SvboxGfxBridge",
                        "Window op deferred off UI thread after %dms wait to prevent appfreeze",
                        waitTimeoutMs);
        }
    }
}

bool GfxstreamBridge::EnsureLoadedLocked() {
    if (dlHandle_ && fnInit_ && fnSetWindow_ && fnClearWindow_ && fnStop_ && fnGetStats_) {
        return true;
    }
    dlHandle_ = dlopen("libgfxstream_host.so", RTLD_NOW | RTLD_LOCAL);
    if (!dlHandle_) {
        const char* err = dlerror();
        std::string msg = std::string("dlopen(libgfxstream_host.so) failed: ") + (err ? err : "unknown");
        {
            std::lock_guard<std::mutex> mlk(metaMu_);
            lastError_ = msg;
        }
        OB_LOG_ERROR("SvboxGfxBridge", "%s", msg.c_str());
        return false;
    }
    fnInit_ = reinterpret_cast<int (*)(int32_t, int32_t, int, const char*)>(
        dlsym(dlHandle_, "svbox_gfx_init"));
    fnSetWindow_ = reinterpret_cast<int (*)(void*, int32_t, int32_t)>(
        dlsym(dlHandle_, "svbox_gfx_set_window"));
    fnClearWindow_ = reinterpret_cast<void (*)(void)>(
        dlsym(dlHandle_, "svbox_gfx_clear_window"));
    fnRepaint_ = reinterpret_cast<void (*)(void)>(
        dlsym(dlHandle_, "svbox_gfx_repaint"));
    fnSetVisible_ = reinterpret_cast<void (*)(int)>(
        dlsym(dlHandle_, "svbox_gfx_set_visible"));
    fnSetVsyncHz_ = reinterpret_cast<void (*)(int32_t)>(
        dlsym(dlHandle_, "svbox_gfx_set_vsync_hz"));
    fnStop_ = reinterpret_cast<void (*)(void)>(
        dlsym(dlHandle_, "svbox_gfx_stop"));
    fnGetStats_ = reinterpret_cast<void (*)(SvboxGfxStats*)>(
        dlsym(dlHandle_, "svbox_gfx_get_stats"));
    fnSetDisplayWindow_ = reinterpret_cast<int (*)(int32_t, void*, int32_t, int32_t)>(
        dlsym(dlHandle_, "svbox_gfx_set_display_window"));
    fnClearDisplayWindow_ = reinterpret_cast<void (*)(int32_t)>(
        dlsym(dlHandle_, "svbox_gfx_clear_display_window"));
    fnSetDisplayVisible_ = reinterpret_cast<void (*)(int32_t, int)>(
        dlsym(dlHandle_, "svbox_gfx_set_display_visible"));
    fnGetDisplayStats_ = reinterpret_cast<void (*)(int32_t, SvboxGfxDisplayStats*)>(
        dlsym(dlHandle_, "svbox_gfx_get_display_stats"));
    fnReadDisplayRgba_ = reinterpret_cast<int (*)(int32_t, void*, uint32_t, int32_t*, int32_t*)>(
        dlsym(dlHandle_, "svbox_gfx_read_display_rgba"));

    if (!fnInit_ || !fnSetWindow_ || !fnClearWindow_ || !fnStop_ || !fnGetStats_) {
        const char* msg = "Missing svbox_gfx_* symbols in libgfxstream_host.so";
        {
            std::lock_guard<std::mutex> mlk(metaMu_);
            lastError_ = msg;
        }
        OB_LOG_ERROR("SvboxGfxBridge", "%s", msg);
        dlclose(dlHandle_);
        dlHandle_ = nullptr;
        return false;
    }
    fnSetVisibleAtomic_.store(fnSetVisible_, std::memory_order_release);
    fnSetDisplayVisibleAtomic_.store(fnSetDisplayVisible_, std::memory_order_release);
    fnGetStatsAtomic_.store(fnGetStats_, std::memory_order_release);
    fnGetDisplayStatsAtomic_.store(fnGetDisplayStats_, std::memory_order_release);
    OB_LOG_INFO("SvboxGfxBridge", "Loaded libgfxstream_host.so successfully");
    return true;
}

bool GfxstreamBridge::Start(const std::string& sockPath, int32_t width, int32_t height,
                            SvboxGfxMode mode) {
    Stop();
    std::lock_guard<std::mutex> lk(mu_);
    {
        std::lock_guard<std::mutex> mlk(metaMu_);
        lastError_.clear();
    }
    if (!EnsureLoadedLocked()) {
        return false;
    }
    fbW_.store(width, std::memory_order_release);
    fbH_.store(height, std::memory_order_release);

    if (pendingWindow_) {
        fnSetWindow_(pendingWindow_, pendingW_ > 0 ? pendingW_ : width,
                     pendingH_ > 0 ? pendingH_ : height);
    }
    if (fnSetVsyncHz_) {
        fnSetVsyncHz_(targetHz_);
    }

    int rc = fnInit_(width, height, static_cast<int>(mode), sockPath.c_str());
    if (rc != 0) {
        std::string msg = "svbox_gfx_init failed rc=" + std::to_string(rc);
        {
            std::lock_guard<std::mutex> mlk(metaMu_);
            lastError_ = msg;
        }
        OB_LOG_ERROR("SvboxGfxBridge", "%s (mode=%d sock=%s)",
                     msg.c_str(), static_cast<int>(mode), sockPath.c_str());
        return false;
    }

    active_.store(true, std::memory_order_release);
    if (fnSetDisplayWindow_) {
        for (int32_t slot = 1; slot < SVBOX_GFX_MAX_DISPLAYS; ++slot) {
            const auto& p = pendingDisplayWindows_[slot];
            if (p.window) {
                int drc = fnSetDisplayWindow_(slot, p.window, p.w, p.h);
                OB_LOG_INFO("SvboxGfxBridge",
                            "Replayed pending SetDisplayWindow(slot=%d, %p, %dx%d) -> %d",
                            slot, static_cast<void*>(p.window), p.w, p.h, drc);
            }
        }
    }
    SvboxGfxStats st{};
    fnGetStats_(&st);
    OB_LOG_INFO("SvboxGfxBridge", "gfxstream started: mode=%d renderer=%s version=%s",
                static_cast<int>(mode), st.renderer, st.version);
    return true;
}

void GfxstreamBridge::Stop() {
    if (!active_.load(std::memory_order_acquire)) {
        return;
    }
    if (auto fn = fnSetVisibleAtomic_.load(std::memory_order_acquire)) {
        fn(0);
    }
    {
        // Drop any pending queued window ops before acquiring mu_ so Stop() doesn't
        // wait behind queued SetWindow ops.
        std::lock_guard<std::mutex> wlk(winMu_);
        while (!winQueue_.empty()) {
            auto op = std::move(winQueue_.front());
            winQueue_.pop_front();
            NativeWinUnref(op.window);
            if (op.done) op.done->set_value();
        }
    }
    std::lock_guard<std::mutex> lk(mu_);
    if (!active_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    ClearPendingWindowLocked();
    if (fnStop_) fnStop_();
    OB_LOG_INFO("SvboxGfxBridge", "gfxstream stopped");
}

void GfxstreamBridge::SetWindow(OHNativeWindow* window, int32_t surfaceW, int32_t surfaceH) {
    NativeWinRef(window);
    WindowOp op;
    op.kind = WindowOp::Kind::Set;
    op.slot = 0;
    op.window = window;
    op.w = surfaceW;
    op.h = surfaceH;
    EnqueueWindowOp(std::move(op), 120);
}

void GfxstreamBridge::ClearWindow() {
    // Immediately stop new DisplayVk posts lock-free so PostWorker never blocks
    // waiting on a dying XComponent surface.
    if (active_.load(std::memory_order_acquire)) {
        if (auto fn = fnSetVisibleAtomic_.load(std::memory_order_acquire)) {
            fn(0);
        }
    }
    WindowOp op;
    op.kind = WindowOp::Kind::Clear;
    op.slot = 0;
    EnqueueWindowOp(std::move(op), 150);
}

void GfxstreamBridge::SetVisible(bool visible) {
    if (!active_.load(std::memory_order_acquire)) return;
    if (auto fn = fnSetVisibleAtomic_.load(std::memory_order_acquire)) {
        fn(visible ? 1 : 0);
    }
}

void GfxstreamBridge::SetRefreshRate(int32_t hz) {
    if (hz != 30 && hz != 45 && hz != 60 && hz != 90 && hz != 120) hz = 60;
    std::lock_guard<std::mutex> lk(mu_);
    targetHz_ = hz;
    if (active_.load(std::memory_order_acquire) && fnSetVsyncHz_) {
        fnSetVsyncHz_(hz);
    }
}

void GfxstreamBridge::SetDisplayWindow(int32_t displaySlot, OHNativeWindow* window,
                                       int32_t surfaceW, int32_t surfaceH) {
    if (displaySlot == 0) {
        SetWindow(window, surfaceW, surfaceH);
        return;
    }
    if (displaySlot < 1 || displaySlot >= SVBOX_GFX_MAX_DISPLAYS) return;
    NativeWinRef(window);
    WindowOp op;
    op.kind = WindowOp::Kind::Set;
    op.slot = displaySlot;
    op.window = window;
    op.w = surfaceW;
    op.h = surfaceH;
    EnqueueWindowOp(std::move(op), 120);
}

void GfxstreamBridge::ClearDisplayWindow(int32_t displaySlot) {
    if (displaySlot == 0) {
        ClearWindow();
        return;
    }
    if (displaySlot < 1 || displaySlot >= SVBOX_GFX_MAX_DISPLAYS) return;
    if (active_.load(std::memory_order_acquire)) {
        if (auto fn = fnSetDisplayVisibleAtomic_.load(std::memory_order_acquire)) {
            fn(displaySlot, 0);
        }
    }
    WindowOp op;
    op.kind = WindowOp::Kind::Clear;
    op.slot = displaySlot;
    EnqueueWindowOp(std::move(op), 150);
}

void GfxstreamBridge::SetDisplayVisible(int32_t displaySlot, bool visible) {
    if (displaySlot == 0) {
        SetVisible(visible);
        return;
    }
    if (displaySlot < 1 || displaySlot >= SVBOX_GFX_MAX_DISPLAYS) return;
    if (!active_.load(std::memory_order_acquire)) return;
    if (auto fn = fnSetDisplayVisibleAtomic_.load(std::memory_order_acquire)) {
        fn(displaySlot, visible ? 1 : 0);
    }
}

SvboxGfxDisplayStats GfxstreamBridge::GetDisplayStats(int32_t displaySlot) const {
    SvboxGfxDisplayStats st{};
    st.displaySlot = displaySlot;
    if (!active_.load(std::memory_order_acquire)) return st;
    if (auto fn = fnGetDisplayStatsAtomic_.load(std::memory_order_acquire)) {
        fn(displaySlot, &st);
    }
    return st;
}

bool GfxstreamBridge::ReadDisplayRgba(int32_t displaySlot, void* outRgba, uint32_t bufBytes,
                                      int32_t* outW, int32_t* outH) const {
    if (!active_.load(std::memory_order_acquire) || !outRgba) return false;
    std::lock_guard<std::mutex> lk(mu_);
    if (!fnReadDisplayRgba_) return false;
    return fnReadDisplayRgba_(displaySlot, outRgba, bufBytes, outW, outH) == 0;
}

bool GfxstreamBridge::IsConnected() const {
    if (!active_.load(std::memory_order_acquire)) return false;
    auto fn = fnGetStatsAtomic_.load(std::memory_order_acquire);
    if (!fn) return false;
    SvboxGfxStats st{};
    fn(&st);
    return st.initialized != 0 && (st.framesPosted > 0 || st.activeChannels > 0);
}

uint64_t GfxstreamBridge::FrameCount() const {
    if (!active_.load(std::memory_order_acquire)) return 0;
    auto fn = fnGetStatsAtomic_.load(std::memory_order_acquire);
    if (!fn) return 0;
    SvboxGfxStats st{};
    fn(&st);
    return st.framesPosted;
}

int32_t GfxstreamBridge::Fps() const {
    if (!active_.load(std::memory_order_acquire)) return 0;
    auto fn = fnGetStatsAtomic_.load(std::memory_order_acquire);
    if (!fn) return 0;
    SvboxGfxStats st{};
    fn(&st);
    return st.fps;
}

int32_t GfxstreamBridge::FrameWidth() const {
    return fbW_.load(std::memory_order_acquire);
}

int32_t GfxstreamBridge::FrameHeight() const {
    return fbH_.load(std::memory_order_acquire);
}

std::string GfxstreamBridge::RendererName() const {
    if (!active_.load(std::memory_order_acquire)) return "";
    auto fn = fnGetStatsAtomic_.load(std::memory_order_acquire);
    if (!fn) return "";
    SvboxGfxStats st{};
    fn(&st);
    return st.renderer;
}

std::string GfxstreamBridge::LastError() const {
    std::lock_guard<std::mutex> mlk(metaMu_);
    return lastError_;
}
