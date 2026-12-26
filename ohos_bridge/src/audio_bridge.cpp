/* SPDX-License-Identifier: MIT */
#include "ohos_bridge/audio_bridge.h"
#include "ohos_bridge/log.h"
#include "ohos_bridge/sched_qos.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace {

constexpr uint32_t kAudioPlaybackMagic = 0x55415653u; /* "SVAU" */
constexpr uint32_t kAudioCaptureMagic  = 0x434D5653u; /* "SVMC" */
constexpr size_t kRingCapacity = 65536u;              /* 64 KiB scratch ring (latency-capped dynamically) */

/* HarmonyOS OHAudio ABI constants (matching <ohaudio/native_audiostream_base.h>) */
constexpr int32_t kAudioStreamSuccess = 0;
constexpr int32_t kAudioStreamTypeRenderer = 1;
constexpr int32_t kAudioStreamTypeCapturer = 2;
constexpr int32_t kAudioSampleS16LE = 1;
constexpr int32_t kAudioEncodingRaw = 0;
constexpr int32_t kAudioUsageMusic = 1;
constexpr int32_t kAudioSourceMic = 0;
constexpr int32_t kAudioLatencyNormal = 0;
constexpr int32_t kAudioLatencyFast = 1;
constexpr int32_t kAudioFastStatusFast = 1;
constexpr int32_t kAudioDataCallbackInvalid = -1;
constexpr int32_t kAudioDataCallbackValid = 0;
constexpr int32_t kAudioStatePrepared = 1;
constexpr int32_t kAudioStateRunning = 2;
constexpr int32_t kAudioStateStopped = 3;
constexpr int32_t kAudioStateReleased = 4;
constexpr int32_t kAudioStatePaused = 5;
constexpr int32_t kAudioInterruptHintResume = 1;
constexpr int32_t kAudioInterruptHintPause = 2;
constexpr int32_t kAudioInterruptHintStop = 3;

using WriteDataCb = int32_t (*)(void* renderer, void* userData, void* audioData, int32_t audioDataSize);
using InterruptCbV20 = void (*)(void* renderer, void* userData, int32_t type, int32_t hint);
using ErrorCbV20 = void (*)(void* renderer, void* userData, int32_t error);
using ReadDataCbV20 = void (*)(void* capturer, void* userData, void* audioData, int32_t audioDataSize);

/* Legacy API 10+ OH_AudioCapturer_Callbacks_Struct for API < 20 compatibility */
struct LegacyCapturerCallbacks {
    int32_t (*onReadData)(void* capturer, void* userData, void* buffer, int32_t length);
    int32_t (*onStreamEvent)(void* capturer, void* userData, int32_t event);
    int32_t (*onInterruptEvent)(void* capturer, void* userData, int32_t type, int32_t hint);
    int32_t (*onError)(void* capturer, void* userData, int32_t error);
};

struct OhAudioApi {
    /* Builder common */
    int32_t (*builderCreate)(void** builder, int32_t type) = nullptr;
    int32_t (*builderDestroy)(void* builder) = nullptr;
    int32_t (*setSamplingRate)(void* builder, int32_t rate) = nullptr;
    int32_t (*setChannelCount)(void* builder, int32_t channels) = nullptr;
    int32_t (*setSampleFormat)(void* builder, int32_t fmt) = nullptr;
    int32_t (*setEncodingType)(void* builder, int32_t enc) = nullptr;
    int32_t (*setLatencyMode)(void* builder, int32_t mode) = nullptr;
    int32_t (*setFrameSizeInCb)(void* builder, int32_t frameSize) = nullptr;

    /* Renderer */
    int32_t (*setRendererInfo)(void* builder, int32_t usage) = nullptr;
    int32_t (*setWriteDataCb)(void* builder, WriteDataCb cb, void* userData) = nullptr;
    int32_t (*setInterruptCb)(void* builder, InterruptCbV20 cb, void* userData) = nullptr;
    int32_t (*setErrorCb)(void* builder, ErrorCbV20 cb, void* userData) = nullptr;
    int32_t (*generateRenderer)(void* builder, void** renderer) = nullptr;
    int32_t (*rendererStart)(void* renderer) = nullptr;
    int32_t (*rendererPause)(void* renderer) = nullptr;
    int32_t (*rendererStop)(void* renderer) = nullptr;
    int32_t (*rendererFlush)(void* renderer) = nullptr;
    int32_t (*rendererRelease)(void* renderer) = nullptr;
    int32_t (*rendererGetCurrentState)(void* renderer, int32_t* state) = nullptr;
    int32_t (*rendererGetFastStatus)(void* renderer, int32_t* status) = nullptr;
    int32_t (*rendererGetFrameSize)(void* renderer, int32_t* frameSize) = nullptr;

    /* Capturer */
    int32_t (*setCapturerInfo)(void* builder, int32_t sourceType) = nullptr;
    int32_t (*setCapturerReadCb)(void* builder, ReadDataCbV20 cb, void* userData) = nullptr;
    int32_t (*setCapturerLegacyCb)(void* builder, LegacyCapturerCallbacks cbs, void* userData) = nullptr;
    int32_t (*generateCapturer)(void* builder, void** capturer) = nullptr;
    int32_t (*capturerStart)(void* capturer) = nullptr;
    int32_t (*capturerStop)(void* capturer) = nullptr;
    int32_t (*capturerRelease)(void* capturer) = nullptr;
    int32_t (*capturerGetSamplingRate)(void* capturer, int32_t* rate) = nullptr;
    int32_t (*capturerGetChannelCount)(void* capturer, int32_t* channels) = nullptr;
    int32_t (*capturerGetFastStatus)(void* capturer, int32_t* status) = nullptr;
};

OhAudioApi g_ohAudio;

struct AudioStreamHdr {
    uint32_t magic;
    uint32_t sample_rate;
    uint32_t channels;
    uint32_t bits_per_sample;
};

bool RecvExact(int fd, void* dst, size_t n, const std::atomic<bool>& running) {
    uint8_t* p = static_cast<uint8_t*>(dst);
    size_t got = 0;
    while (got < n && running.load()) {
        struct pollfd pfd = { fd, POLLIN, 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        ssize_t r = recv(fd, p + got, n - got, 0);
        if (r > 0) {
            got += static_cast<size_t>(r);
            continue;
        }
        if (r < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        return false;
    }
    return got == n;
}

bool SendAll(int fd, const void* src, size_t n, const std::atomic<bool>& running) {
    const uint8_t* p = static_cast<const uint8_t*>(src);
    size_t sent = 0;
    while (sent < n && running.load()) {
        struct pollfd pfd = { fd, POLLOUT, 0 };
        int pr = poll(&pfd, 1, 200);
        if (pr == 0) continue;
        if (pr < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
        ssize_t w = send(fd, p + sent, n - sent, MSG_NOSIGNAL);
        if (w > 0) {
            sent += static_cast<size_t>(w);
            continue;
        }
        if (w < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        return false;
    }
    return sent == n;
}

bool HasNonSilentSamples(const uint8_t* data, size_t len) {
    const int16_t* s = reinterpret_cast<const int16_t*>(data);
    size_t n = len / 2u;
    for (size_t i = 0; i < n; i += 4) {
        if (s[i] > 8 || s[i] < -8) return true;
    }
    return false;
}

/* Per-client microphone capture state bridging OH_AudioCapturer callback -> socket sender */
struct MicCaptureState {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<uint8_t> ring;
    size_t head = 0;
    size_t tail = 0;
    size_t used = 0;
    size_t frameBytes = 2;
    size_t maxBytes = 19200; /* ~100ms cap */
    bool closed = false;

    void Init(uint32_t rate, uint32_t ch) {
        frameBytes = std::max<size_t>(2u, static_cast<size_t>(ch) * 2u);
        size_t bytesPerMs = (static_cast<size_t>(rate) * frameBytes) / 1000u;
        if (bytesPerMs < frameBytes) bytesPerMs = frameBytes;
        maxBytes = ((bytesPerMs * 100u) / frameBytes) * frameBytes;
        if (maxBytes < 4096u) maxBytes = 4096u;
        ring.assign(maxBytes * 2u, 0);
        head = tail = used = 0;
        closed = false;
    }

    void Push(const uint8_t* data, size_t len) {
        if (!data || len == 0) return;
        std::lock_guard<std::mutex> lk(mu);
        if (closed || ring.empty()) return;
        const size_t cap = ring.size();
        len = (len / frameBytes) * frameBytes;
        if (len == 0) return;
        if (len >= cap) {
            data += (len - cap);
            len = cap;
            head = tail = used = 0;
        }
        if (used + len > cap) {
            size_t drop = ((used + len - cap + frameBytes - 1u) / frameBytes) * frameBytes;
            if (drop > used) drop = used;
            head = (head + drop) % cap;
            used -= drop;
        }
        size_t first = std::min(len, cap - tail);
        std::memcpy(ring.data() + tail, data, first);
        if (len > first) {
            std::memcpy(ring.data(), data + first, len - first);
        }
        tail = (tail + len) % cap;
        used += len;
        if (used > maxBytes) {
            size_t target = ((maxBytes / 2u) / frameBytes) * frameBytes;
            size_t drop = ((used - target) / frameBytes) * frameBytes;
            if (drop > used) drop = used;
            head = (head + drop) % cap;
            used -= drop;
        }
        cv.notify_one();
    }

    size_t PopWait(uint8_t* dst, size_t maxLen, int timeoutMs) {
        std::unique_lock<std::mutex> lk(mu);
        if (used == 0 && !closed) {
            cv.wait_for(lk, std::chrono::milliseconds(timeoutMs), [&]() {
                return used > 0 || closed;
            });
        }
        if (used == 0 || ring.empty()) return 0;
        const size_t cap = ring.size();
        size_t take = std::min(maxLen, used);
        take = (take / frameBytes) * frameBytes;
        if (take == 0) return 0;
        size_t first = std::min(take, cap - head);
        std::memcpy(dst, ring.data() + head, first);
        if (take > first) {
            std::memcpy(dst + first, ring.data(), take - first);
        }
        head = (head + take) % cap;
        used -= take;
        return take;
    }

    void Close() {
        {
            std::lock_guard<std::mutex> lk(mu);
            closed = true;
        }
        cv.notify_all();
    }
};

void OnCaptureReadV20(void*, void* userData, void* audioData, int32_t audioDataSize) {
    auto* st = static_cast<MicCaptureState*>(userData);
    if (!st || !audioData || audioDataSize <= 0) return;
    st->Push(static_cast<const uint8_t*>(audioData), static_cast<size_t>(audioDataSize));
}

int32_t OnCaptureReadLegacy(void*, void* userData, void* buffer, int32_t length) {
    auto* st = static_cast<MicCaptureState*>(userData);
    if (!st || !buffer || length <= 0) return 0;
    st->Push(static_cast<const uint8_t*>(buffer), static_cast<size_t>(length));
    return 0;
}

/* Convert captured S16LE frames (inRate, inCh) -> guest format (outRate, outCh) */
void ResampleAndRemix(const int16_t* in, size_t inFrames, uint32_t inRate, uint32_t inCh,
                      uint32_t outRate, uint32_t outCh, double& phase,
                      std::vector<int16_t>& outBuf) {
    outBuf.clear();
    if (inFrames == 0 || inRate == 0 || outRate == 0) return;

    if (inRate == outRate && inCh == outCh) {
        outBuf.assign(in, in + inFrames * inCh);
        return;
    }

    const double step = static_cast<double>(inRate) / static_cast<double>(outRate);
    size_t estOut = static_cast<size_t>(static_cast<double>(inFrames) / step) + 4u;
    outBuf.reserve(estOut * outCh);

    while (phase < static_cast<double>(inFrames)) {
        size_t idx0 = static_cast<size_t>(phase);
        size_t idx1 = (idx0 + 1u < inFrames) ? (idx0 + 1u) : idx0;
        double frac = phase - static_cast<double>(idx0);

        auto sampleAt = [&](size_t idx, uint32_t ch) -> double {
            if (inCh == 1u) {
                return static_cast<double>(in[idx]);
            }
            if (outCh == 1u) {
                return 0.5 * (static_cast<double>(in[idx * 2u]) + static_cast<double>(in[idx * 2u + 1u]));
            }
            return static_cast<double>(in[idx * inCh + (ch % inCh)]);
        };

        for (uint32_t c = 0; c < outCh; ++c) {
            double v = sampleAt(idx0, c) * (1.0 - frac) + sampleAt(idx1, c) * frac;
            if (v > 32767.0) v = 32767.0;
            else if (v < -32768.0) v = -32768.0;
            outBuf.push_back(static_cast<int16_t>(v));
        }
        phase += step;
    }
    phase -= static_cast<double>(inFrames);
    if (phase < 0.0) phase = 0.0;
}

} // namespace

AudioBridge& AudioBridge::Instance() {
    static AudioBridge inst;
    return inst;
}

bool AudioBridge::EnsureOhAudioLoaded() {
    if (ohLoadTried_) {
        return backendAvailable_.load();
    }
    ohLoadTried_ = true;
    ohLib_ = dlopen("libohaudio.so", RTLD_NOW | RTLD_LOCAL);
    if (!ohLib_) {
        OB_LOG_WARN("SvboxAudio", "dlopen(libohaudio.so) unavailable: running in sink-only mode");
        backendAvailable_.store(false);
        return false;
    }
    auto loadSym = [this](const char* name) { return dlsym(ohLib_, name); };
    g_ohAudio.builderCreate = reinterpret_cast<decltype(g_ohAudio.builderCreate)>(loadSym("OH_AudioStreamBuilder_Create"));
    g_ohAudio.builderDestroy = reinterpret_cast<decltype(g_ohAudio.builderDestroy)>(loadSym("OH_AudioStreamBuilder_Destroy"));
    g_ohAudio.setSamplingRate = reinterpret_cast<decltype(g_ohAudio.setSamplingRate)>(loadSym("OH_AudioStreamBuilder_SetSamplingRate"));
    g_ohAudio.setChannelCount = reinterpret_cast<decltype(g_ohAudio.setChannelCount)>(loadSym("OH_AudioStreamBuilder_SetChannelCount"));
    g_ohAudio.setSampleFormat = reinterpret_cast<decltype(g_ohAudio.setSampleFormat)>(loadSym("OH_AudioStreamBuilder_SetSampleFormat"));
    g_ohAudio.setEncodingType = reinterpret_cast<decltype(g_ohAudio.setEncodingType)>(loadSym("OH_AudioStreamBuilder_SetEncodingType"));
    g_ohAudio.setLatencyMode = reinterpret_cast<decltype(g_ohAudio.setLatencyMode)>(loadSym("OH_AudioStreamBuilder_SetLatencyMode"));
    g_ohAudio.setFrameSizeInCb = reinterpret_cast<decltype(g_ohAudio.setFrameSizeInCb)>(loadSym("OH_AudioStreamBuilder_SetFrameSizeInCallback"));

    g_ohAudio.setRendererInfo = reinterpret_cast<decltype(g_ohAudio.setRendererInfo)>(loadSym("OH_AudioStreamBuilder_SetRendererInfo"));
    g_ohAudio.setWriteDataCb = reinterpret_cast<decltype(g_ohAudio.setWriteDataCb)>(loadSym("OH_AudioStreamBuilder_SetRendererWriteDataCallback"));
    g_ohAudio.setInterruptCb = reinterpret_cast<decltype(g_ohAudio.setInterruptCb)>(loadSym("OH_AudioStreamBuilder_SetRendererInterruptCallback"));
    g_ohAudio.setErrorCb = reinterpret_cast<decltype(g_ohAudio.setErrorCb)>(loadSym("OH_AudioStreamBuilder_SetRendererErrorCallback"));
    g_ohAudio.generateRenderer = reinterpret_cast<decltype(g_ohAudio.generateRenderer)>(loadSym("OH_AudioStreamBuilder_GenerateRenderer"));
    g_ohAudio.rendererStart = reinterpret_cast<decltype(g_ohAudio.rendererStart)>(loadSym("OH_AudioRenderer_Start"));
    g_ohAudio.rendererPause = reinterpret_cast<decltype(g_ohAudio.rendererPause)>(loadSym("OH_AudioRenderer_Pause"));
    g_ohAudio.rendererStop = reinterpret_cast<decltype(g_ohAudio.rendererStop)>(loadSym("OH_AudioRenderer_Stop"));
    g_ohAudio.rendererFlush = reinterpret_cast<decltype(g_ohAudio.rendererFlush)>(loadSym("OH_AudioRenderer_Flush"));
    g_ohAudio.rendererRelease = reinterpret_cast<decltype(g_ohAudio.rendererRelease)>(loadSym("OH_AudioRenderer_Release"));
    g_ohAudio.rendererGetCurrentState = reinterpret_cast<decltype(g_ohAudio.rendererGetCurrentState)>(loadSym("OH_AudioRenderer_GetCurrentState"));
    g_ohAudio.rendererGetFastStatus = reinterpret_cast<decltype(g_ohAudio.rendererGetFastStatus)>(loadSym("OH_AudioRenderer_GetFastStatus"));
    g_ohAudio.rendererGetFrameSize = reinterpret_cast<decltype(g_ohAudio.rendererGetFrameSize)>(loadSym("OH_AudioRenderer_GetFrameSizeInCallback"));

    g_ohAudio.setCapturerInfo = reinterpret_cast<decltype(g_ohAudio.setCapturerInfo)>(loadSym("OH_AudioStreamBuilder_SetCapturerInfo"));
    g_ohAudio.setCapturerReadCb = reinterpret_cast<decltype(g_ohAudio.setCapturerReadCb)>(loadSym("OH_AudioStreamBuilder_SetCapturerReadDataCallback"));
    g_ohAudio.setCapturerLegacyCb = reinterpret_cast<decltype(g_ohAudio.setCapturerLegacyCb)>(loadSym("OH_AudioStreamBuilder_SetCapturerCallback"));
    g_ohAudio.generateCapturer = reinterpret_cast<decltype(g_ohAudio.generateCapturer)>(loadSym("OH_AudioStreamBuilder_GenerateCapturer"));
    g_ohAudio.capturerStart = reinterpret_cast<decltype(g_ohAudio.capturerStart)>(loadSym("OH_AudioCapturer_Start"));
    g_ohAudio.capturerStop = reinterpret_cast<decltype(g_ohAudio.capturerStop)>(loadSym("OH_AudioCapturer_Stop"));
    g_ohAudio.capturerRelease = reinterpret_cast<decltype(g_ohAudio.capturerRelease)>(loadSym("OH_AudioCapturer_Release"));
    g_ohAudio.capturerGetSamplingRate = reinterpret_cast<decltype(g_ohAudio.capturerGetSamplingRate)>(loadSym("OH_AudioCapturer_GetSamplingRate"));
    g_ohAudio.capturerGetChannelCount = reinterpret_cast<decltype(g_ohAudio.capturerGetChannelCount)>(loadSym("OH_AudioCapturer_GetChannelCount"));
    g_ohAudio.capturerGetFastStatus = reinterpret_cast<decltype(g_ohAudio.capturerGetFastStatus)>(loadSym("OH_AudioCapturer_GetFastStatus"));

    bool ok = g_ohAudio.builderCreate && g_ohAudio.builderDestroy &&
              g_ohAudio.setSamplingRate && g_ohAudio.setChannelCount &&
              g_ohAudio.setSampleFormat && g_ohAudio.setEncodingType &&
              g_ohAudio.setRendererInfo && g_ohAudio.setLatencyMode &&
              g_ohAudio.setWriteDataCb && g_ohAudio.generateRenderer &&
              g_ohAudio.rendererStart && g_ohAudio.rendererPause &&
              g_ohAudio.rendererStop && g_ohAudio.rendererRelease;
    backendAvailable_.store(ok);
    if (!ok) {
        OB_LOG_WARN("SvboxAudio", "libohaudio.so missing required symbols");
    }
    return ok;
}

void AudioBridge::TrackClientFd(int fd) {
    std::lock_guard<std::mutex> lk(clientFdsMu_);
    clientFds_.push_back(fd);
}

void AudioBridge::UntrackClientFd(int fd) {
    std::lock_guard<std::mutex> lk(clientFdsMu_);
    clientFds_.erase(std::remove(clientFds_.begin(), clientFds_.end(), fd), clientFds_.end());
}

void AudioBridge::CloseAllClientFds() {
    std::lock_guard<std::mutex> lk(clientFdsMu_);
    for (int fd : clientFds_) {
        if (fd >= 0) shutdown(fd, SHUT_RDWR);
    }
}

void AudioBridge::Start(const std::string& sockPath) {
    Stop();
    sockPath_ = sockPath;
    {
        std::lock_guard<std::mutex> lk(ringMu_);
        ring_.assign(kRingCapacity, 0);
        rHead_ = rTail_ = rUsed_ = 0;
        emptyCallbacks_ = 0;
    }
    bytesPlayed_.store(0);
    bytesReceived_.store(0);
    bytesCaptured_.store(0);
    active_.store(false);
    rendererInterrupted_.store(false);
    rendererFaulted_.store(false);
    micActive_.store(false);
    fastMode_.store(false);
    micPermissionDenied_.store(false);
    running_.store(true);
    serverThread_ = std::thread(&AudioBridge::ServerLoop, this);
}

void AudioBridge::Stop() {
    running_.store(false);
    if (listenFd_ >= 0) {
        shutdown(listenFd_, SHUT_RDWR);
        close(listenFd_);
        listenFd_ = -1;
    }
    CloseAllClientFds();
    if (serverThread_.joinable()) {
        serverThread_.join();
    }
    /* Wait briefly for detached client threads to unwind before releasing renderer */
    for (int i = 0; i < 40 && activeWorkers_.load() > 0; ++i) {
        usleep(10000);
    }
    ReleaseRenderer();
    if (!sockPath_.empty()) {
        unlink(sockPath_.c_str());
    }
    active_.store(false);
    rendererInterrupted_.store(false);
    rendererFaulted_.store(false);
    micActive_.store(false);
}

void AudioBridge::ClearRing() {
    std::lock_guard<std::mutex> lk(ringMu_);
    rHead_ = rTail_ = rUsed_ = 0;
    emptyCallbacks_ = 0;
}

void AudioBridge::PushPcm(const uint8_t* data, size_t len) {
    std::lock_guard<std::mutex> lk(ringMu_);
    if (ring_.empty() || len == 0) return;
    const size_t cap = ring_.size();
    const size_t fb = std::max<size_t>(2u, ringFrameBytes_);
    len = (len / fb) * fb;
    if (len == 0) return;

    if (len >= cap) {
        size_t keep = (cap / fb) * fb;
        data += (len - keep);
        len = keep;
        rHead_ = rTail_ = rUsed_ = 0;
    }
    if (rUsed_ + len > cap) {
        size_t drop = ((rUsed_ + len - cap + fb - 1u) / fb) * fb;
        if (drop > rUsed_) drop = rUsed_;
        rHead_ = (rHead_ + drop) % cap;
        rUsed_ -= drop;
    }
    size_t first = std::min(len, cap - rTail_);
    std::memcpy(ring_.data() + rTail_, data, first);
    if (len > first) {
        std::memcpy(ring_.data(), data + first, len - first);
    }
    rTail_ = (rTail_ + len) % cap;
    rUsed_ += len;

    /* Latency watermark cap: prevent host ring buffer from drifting above ~45ms */
    if (ringHighWater_ > 0 && rUsed_ > ringHighWater_) {
        size_t target = std::min(ringTargetLevel_, ringHighWater_);
        size_t drop = ((rUsed_ - target) / fb) * fb;
        if (drop > rUsed_) drop = rUsed_;
        rHead_ = (rHead_ + drop) % cap;
        rUsed_ -= drop;
    }
    emptyCallbacks_ = 0;
}

size_t AudioBridge::PopPcm(uint8_t* dst, size_t len) {
    std::lock_guard<std::mutex> lk(ringMu_);
    if (ring_.empty() || rUsed_ == 0) {
        emptyCallbacks_++;
        return 0;
    }
    const size_t cap = ring_.size();
    const size_t fb = std::max<size_t>(2u, ringFrameBytes_);
    size_t take = std::min(len, rUsed_);
    take = (take / fb) * fb;
    if (take == 0) return 0;
    size_t first = std::min(take, cap - rHead_);
    std::memcpy(dst, ring_.data() + rHead_, first);
    if (take > first) {
        std::memcpy(dst + first, ring_.data(), take - first);
    }
    rHead_ = (rHead_ + take) % cap;
    rUsed_ -= take;
    emptyCallbacks_ = 0;
    return take;
}

int32_t AudioBridge::OnWriteData(void*, void* userData,
                                 void* audioData, int32_t audioDataSize) {
    auto* self = static_cast<AudioBridge*>(userData);
    if (!self || !audioData || audioDataSize <= 0) {
        return kAudioDataCallbackInvalid;
    }
    uint8_t* dst = static_cast<uint8_t*>(audioData);
    size_t need = static_cast<size_t>(audioDataSize);
    size_t got = self->PopPcm(dst, need);
    if (got < need) {
        std::memset(dst + got, 0, need - got);
    }
    if (self->muted_.load()) {
        std::memset(dst, 0, need);
    } else if (got > 0) {
        self->bytesPlayed_.fetch_add(got);
    }
    return kAudioDataCallbackValid;
}

void AudioBridge::OnInterruptEvent(void*, void* userData, int32_t /*type*/, int32_t hint) {
    auto* self = static_cast<AudioBridge*>(userData);
    if (!self) return;
    /* Never call OH_AudioRenderer control APIs from inside OHAudio callbacks!
     * Just flag state so HandlePlaybackClient cleanly resumes/recreates off-thread. */
    if (hint == kAudioInterruptHintPause || hint == kAudioInterruptHintStop) {
        self->rendererInterrupted_.store(true, std::memory_order_release);
        self->active_.store(false, std::memory_order_release);
    } else if (hint == kAudioInterruptHintResume) {
        self->rendererInterrupted_.store(true, std::memory_order_release);
    }
}

void AudioBridge::OnRendererError(void*, void* userData, int32_t /*error*/) {
    auto* self = static_cast<AudioBridge*>(userData);
    if (!self) return;
    self->rendererFaulted_.store(true, std::memory_order_release);
    self->active_.store(false, std::memory_order_release);
}

void AudioBridge::PauseRenderer() {
    std::lock_guard<std::mutex> lk(ohMu_);
    if (renderer_ && rendererStarted_ && g_ohAudio.rendererPause) {
        int32_t st = kAudioStateRunning;
        if (g_ohAudio.rendererGetCurrentState &&
            g_ohAudio.rendererGetCurrentState(renderer_, &st) == kAudioStreamSuccess &&
            st != kAudioStateRunning) {
            rendererStarted_ = false;
            active_.store(false);
            return;
        }
        g_ohAudio.rendererPause(renderer_);
        rendererStarted_ = false;
        active_.store(false);
    }
}

bool AudioBridge::EnsureRenderer(uint32_t sampleRate, uint32_t channels) {
    std::lock_guard<std::mutex> lk(ohMu_);
    if (!EnsureOhAudioLoaded()) {
        return false;
    }
    bool needRecreate = rendererFaulted_.exchange(false, std::memory_order_acq_rel);
    bool wasInterrupted = rendererInterrupted_.exchange(false, std::memory_order_acq_rel);
    if (renderer_ && !needRecreate && curRate_ == sampleRate && curChannels_ == channels) {
        int32_t st = rendererStarted_ ? kAudioStateRunning : kAudioStatePaused;
        if (g_ohAudio.rendererGetCurrentState &&
            g_ohAudio.rendererGetCurrentState(renderer_, &st) == kAudioStreamSuccess) {
            if (st == kAudioStateReleased || st < 0) {
                needRecreate = true;
            } else if (st == kAudioStateRunning) {
                rendererStarted_ = true;
                active_.store(true);
                return true;
            } else {
                rendererStarted_ = false;
            }
        } else if (wasInterrupted) {
            rendererStarted_ = false;
        }
        if (!needRecreate) {
            if (!rendererStarted_) {
                ClearRing();
                /* Flush is only legal in PAUSED or STOPPED state per OHAudio contract. */
                if (g_ohAudio.rendererFlush && (st == kAudioStatePaused || st == kAudioStateStopped)) {
                    g_ohAudio.rendererFlush(renderer_);
                }
                if (g_ohAudio.rendererStart(renderer_) == kAudioStreamSuccess) {
                    rendererStarted_ = true;
                    active_.store(true);
                    return true;
                }
                /* Restart failed (e.g. session invalidated after phone audio interrupt): recreate. */
                needRecreate = true;
            } else {
                active_.store(true);
                return true;
            }
        }
    }
    if (renderer_) {
        g_ohAudio.rendererStop(renderer_);
        g_ohAudio.rendererRelease(renderer_);
        renderer_ = nullptr;
        rendererStarted_ = false;
    }
    if (builder_) {
        g_ohAudio.builderDestroy(builder_);
        builder_ = nullptr;
    }

    auto tryCreate = [&](int32_t latencyMode) -> bool {
        void* b = nullptr;
        if (g_ohAudio.builderCreate(&b, kAudioStreamTypeRenderer) != kAudioStreamSuccess || !b) {
            return false;
        }
        g_ohAudio.setSamplingRate(b, static_cast<int32_t>(sampleRate));
        g_ohAudio.setChannelCount(b, static_cast<int32_t>(channels));
        g_ohAudio.setSampleFormat(b, kAudioSampleS16LE);
        g_ohAudio.setEncodingType(b, kAudioEncodingRaw);
        g_ohAudio.setRendererInfo(b, kAudioUsageMusic);
        g_ohAudio.setLatencyMode(b, latencyMode);
        g_ohAudio.setWriteDataCb(b, &AudioBridge::OnWriteData, this);
        if (g_ohAudio.setInterruptCb) {
            g_ohAudio.setInterruptCb(b, &AudioBridge::OnInterruptEvent, this);
        }
        if (g_ohAudio.setErrorCb) {
            g_ohAudio.setErrorCb(b, &AudioBridge::OnRendererError, this);
        }

        void* r = nullptr;
        int32_t rc = g_ohAudio.generateRenderer(b, &r);
        if (rc != kAudioStreamSuccess || !r) {
            OB_LOG_WARN("SvboxAudio", "GenerateRenderer(rate=%u ch=%u latency=%d) failed: %d",
                        sampleRate, channels, latencyMode, rc);
            g_ohAudio.builderDestroy(b);
            return false;
        }
        builder_ = b;
        renderer_ = r;
        return true;
    };

    bool requestedFast = true;
    if (!tryCreate(kAudioLatencyFast)) {
        requestedFast = false;
        if (!tryCreate(kAudioLatencyNormal)) {
            return false;
        }
    }

    int32_t fastSt = requestedFast ? kAudioFastStatusFast : 0;
    if (g_ohAudio.rendererGetFastStatus) {
        int32_t queried = 0;
        if (g_ohAudio.rendererGetFastStatus(renderer_, &queried) == kAudioStreamSuccess) {
            fastSt = queried;
        }
    }
    int32_t cbFrames = 0;
    if (g_ohAudio.rendererGetFrameSize) {
        g_ohAudio.rendererGetFrameSize(renderer_, &cbFrames);
    }
    bool isFast = (fastSt == kAudioFastStatusFast);
    fastMode_.store(isFast);

    /* Configure tight latency watermarks based on actual FAST vs NORMAL path */
    {
        std::lock_guard<std::mutex> rlk(ringMu_);
        size_t fb = std::max<size_t>(2u, static_cast<size_t>(channels) * 2u);
        size_t bytesPerMs = (static_cast<size_t>(sampleRate) * fb) / 1000u;
        if (bytesPerMs < fb) bytesPerMs = fb;
        size_t cbBytes = (cbFrames > 0) ? (static_cast<size_t>(cbFrames) * fb) : (bytesPerMs * 10u);
        size_t targetMs = isFast ? 18u : 28u;
        size_t highMs = isFast ? 42u : 60u;
        size_t target = ((bytesPerMs * targetMs) / fb) * fb;
        size_t high = ((bytesPerMs * highMs) / fb) * fb;
        /* Keep at least 2.5 callback periods in target & 4 periods in high water to prevent underruns */
        if (target < cbBytes * 2u) target = cbBytes * 2u;
        if (high < cbBytes * 4u) high = cbBytes * 4u;
        if (high > kRingCapacity - fb) high = ((kRingCapacity - fb) / fb) * fb;
        if (target > high) target = high;
        ringFrameBytes_ = fb;
        ringTargetLevel_ = target;
        ringHighWater_ = high;
        rHead_ = rTail_ = rUsed_ = 0;
        emptyCallbacks_ = 0;
    }

    curRate_ = sampleRate;
    curChannels_ = channels;
    int32_t startRc = g_ohAudio.rendererStart(renderer_);
    if (startRc != kAudioStreamSuccess && requestedFast) {
        OB_LOG_WARN("SvboxAudio", "OHAudio FAST rendererStart failed (%d), falling back to NORMAL", startRc);
        g_ohAudio.rendererStop(renderer_);
        g_ohAudio.rendererRelease(renderer_);
        renderer_ = nullptr;
        if (builder_) {
            g_ohAudio.builderDestroy(builder_);
            builder_ = nullptr;
        }
        requestedFast = false;
        if (!tryCreate(kAudioLatencyNormal)) {
            return false;
        }
        fastMode_.store(false);
        startRc = g_ohAudio.rendererStart(renderer_);
    }
    if (startRc == kAudioStreamSuccess) {
        rendererStarted_ = true;
        active_.store(true);
        OB_LOG_WARN("SvboxAudio",
                    "OHAudio renderer started: %{public}u Hz %{public}u ch fast=%{public}d cbFrames=%{public}d ringCap=%{public}zuB target=%{public}zuB",
                    sampleRate, channels, fastMode_.load() ? 1 : 0, cbFrames, ringHighWater_, ringTargetLevel_);
        return true;
    }
    OB_LOG_WARN("SvboxAudio", "OHAudio rendererStart failed: %d", startRc);
    return false;
}

void AudioBridge::ReleaseRenderer() {
    std::lock_guard<std::mutex> lk(ohMu_);
    if (renderer_ && g_ohAudio.rendererStop && g_ohAudio.rendererRelease) {
        g_ohAudio.rendererStop(renderer_);
        g_ohAudio.rendererRelease(renderer_);
        renderer_ = nullptr;
    }
    if (builder_ && g_ohAudio.builderDestroy) {
        g_ohAudio.builderDestroy(builder_);
        builder_ = nullptr;
    }
    rendererStarted_ = false;
    curRate_ = 0;
    curChannels_ = 0;
    active_.store(false);
    fastMode_.store(false);
}

void AudioBridge::ServerLoop() {
    SchedQos::SetCurrentThreadQoS(SchedQos::Level::UserInitiated, "audio-bridge");
    unlink(sockPath_.c_str());
    int sfd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (sfd < 0) return;

    struct sockaddr_un sa = {};
    sa.sun_family = AF_UNIX;
    std::strncpy(sa.sun_path, sockPath_.c_str(), sizeof(sa.sun_path) - 1);
    if (bind(sfd, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) < 0 ||
        listen(sfd, 16) < 0) {
        close(sfd);
        return;
    }
    chmod(sockPath_.c_str(), 0666);
    listenFd_ = sfd;
    OB_LOG_WARN("SvboxAudio", "AudioBridge listening on %s (full-duplex playback + mic)", sockPath_.c_str());

    while (running_.load()) {
        struct pollfd pfd = { sfd, POLLIN, 0 };
        int r = poll(&pfd, 1, 250);
        if (r <= 0) {
            continue;
        }
        int cfd = accept4(sfd, nullptr, nullptr, SOCK_CLOEXEC);
        if (cfd < 0) continue;

        activeWorkers_.fetch_add(1);
        TrackClientFd(cfd);
        std::thread([this, cfd]() {
            HandleClient(cfd);
            UntrackClientFd(cfd);
            close(cfd);
            activeWorkers_.fetch_sub(1);
        }).detach();
    }
}

void AudioBridge::HandleClient(int fd) {
    AudioStreamHdr hdr = {};
    if (!RecvExact(fd, &hdr, sizeof(hdr), running_)) {
        return;
    }
    uint32_t rate = (hdr.sample_rate >= 8000 && hdr.sample_rate <= 96000) ? hdr.sample_rate : 48000u;
    uint32_t ch = (hdr.channels >= 1 && hdr.channels <= 2) ? hdr.channels : 2u;

    if (hdr.magic == kAudioPlaybackMagic) {
        HandlePlaybackClient(fd, rate, ch);
    } else if (hdr.magic == kAudioCaptureMagic) {
        HandleCaptureClient(fd, rate, ch);
    } else {
        OB_LOG_WARN("SvboxAudio", "Unknown audio stream magic: 0x%08x", hdr.magic);
    }
}

void AudioBridge::HandlePlaybackClient(int fd, uint32_t rate, uint32_t ch) {
    SchedQos::SetCurrentThreadQoS(SchedQos::Level::UserInitiated, "audio-play");
    const uint64_t myGen = playbackGen_.fetch_add(1) + 1;

    /* Clamp kernel Unix socket receive buffer so kernel never queues >~40ms of stale PCM */
    int rcvBuf = 16384;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rcvBuf, sizeof(rcvBuf));

    OB_LOG_WARN("SvboxAudio", "Playback stream connected: %{public}u Hz %{public}u ch (gen=%{public}llu)",
                rate, ch, static_cast<unsigned long long>(myGen));

    uint8_t buf[4096];
    auto lastAudioAt = std::chrono::steady_clock::now();
    bool everHeardAudio = false;

    while (running_.load() && playbackGen_.load() == myGen) {
        struct pollfd pfd = { fd, POLLIN, 0 };
        int r = poll(&pfd, 1, 150);
        if (r == 0) {
            if (active_.load()) {
                auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - lastAudioAt).count();
                if (idleMs >= 5000) {
                    PauseRenderer();
                }
            }
            continue;
        }
        if (r < 0) {
            if (errno == EINTR) continue;
            break;
        }
        ssize_t n = recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) break;
        bytesReceived_.fetch_add(static_cast<uint64_t>(n));

        if (HasNonSilentSamples(buf, static_cast<size_t>(n))) {
            lastAudioAt = std::chrono::steady_clock::now();
            everHeardAudio = true;
            if (!active_.load() ||
                rendererInterrupted_.load(std::memory_order_acquire) ||
                rendererFaulted_.load(std::memory_order_acquire)) {
                EnsureRenderer(rate, ch);
            }
            PushPcm(buf, static_cast<size_t>(n));
        } else if (active_.load() && everHeardAudio) {
            PushPcm(buf, static_cast<size_t>(n));
            auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - lastAudioAt).count();
            if (idleMs >= 5000) {
                PauseRenderer();
            }
        }
    }

    if (playbackGen_.load() == myGen) {
        PauseRenderer();
    }
}

void AudioBridge::HandleCaptureClient(int fd, uint32_t reqRate, uint32_t reqCh) {
    SchedQos::SetCurrentThreadQoS(SchedQos::Level::UserInitiated, "audio-mic");
    int sndBuf = 16384;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &sndBuf, sizeof(sndBuf));

    OB_LOG_WARN("SvboxAudio", "Microphone stream connected: requested %{public}u Hz %{public}u ch", reqRate, reqCh);

    bool ohOk = false;
    {
        std::lock_guard<std::mutex> lk(ohMu_);
        ohOk = EnsureOhAudioLoaded();
    }

    bool hasCapturerApi = ohOk && g_ohAudio.builderCreate && g_ohAudio.builderDestroy &&
                          g_ohAudio.setSamplingRate && g_ohAudio.setChannelCount &&
                          g_ohAudio.setSampleFormat && g_ohAudio.setEncodingType &&
                          g_ohAudio.setCapturerInfo && g_ohAudio.generateCapturer &&
                          g_ohAudio.capturerStart && g_ohAudio.capturerStop &&
                          g_ohAudio.capturerRelease &&
                          (g_ohAudio.setCapturerReadCb || g_ohAudio.setCapturerLegacyCb);

    MicCaptureState capState;
    void* capBuilder = nullptr;
    void* capturer = nullptr;
    uint32_t capRate = reqRate;
    uint32_t capCh = reqCh;

    auto tryOpenCapturer = [&](uint32_t r, uint32_t c, int32_t latencyMode) -> bool {
        capState.Init(r, c);
        void* b = nullptr;
        if (g_ohAudio.builderCreate(&b, kAudioStreamTypeCapturer) != kAudioStreamSuccess || !b) {
            return false;
        }
        g_ohAudio.setSamplingRate(b, static_cast<int32_t>(r));
        g_ohAudio.setChannelCount(b, static_cast<int32_t>(c));
        g_ohAudio.setSampleFormat(b, kAudioSampleS16LE);
        g_ohAudio.setEncodingType(b, kAudioEncodingRaw);
        g_ohAudio.setCapturerInfo(b, kAudioSourceMic);
        if (g_ohAudio.setLatencyMode) {
            g_ohAudio.setLatencyMode(b, latencyMode);
        }
        if (g_ohAudio.setCapturerReadCb) {
            g_ohAudio.setCapturerReadCb(b, &OnCaptureReadV20, &capState);
        } else {
            LegacyCapturerCallbacks lc = {};
            lc.onReadData = &OnCaptureReadLegacy;
            g_ohAudio.setCapturerLegacyCb(b, lc, &capState);
        }
        void* cap = nullptr;
        int32_t rc = g_ohAudio.generateCapturer(b, &cap);
        if (rc != kAudioStreamSuccess || !cap) {
            OB_LOG_WARN("SvboxAudio", "GenerateCapturer(%uHz %uch lat=%d) failed: %d",
                        r, c, latencyMode, rc);
            g_ohAudio.builderDestroy(b);
            return false;
        }
        int32_t startRc = g_ohAudio.capturerStart(cap);
        if (startRc != kAudioStreamSuccess) {
            OB_LOG_WARN("SvboxAudio", "OH_AudioCapturer_Start(%uHz %uch lat=%d) failed: %d",
                        r, c, latencyMode, startRc);
            g_ohAudio.capturerRelease(cap);
            g_ohAudio.builderDestroy(b);
            return false;
        }
        capBuilder = b;
        capturer = cap;
        capRate = r;
        capCh = c;
        if (g_ohAudio.capturerGetSamplingRate) {
            int32_t actualR = 0;
            if (g_ohAudio.capturerGetSamplingRate(cap, &actualR) == kAudioStreamSuccess && actualR >= 8000) {
                capRate = static_cast<uint32_t>(actualR);
            }
        }
        if (g_ohAudio.capturerGetChannelCount) {
            int32_t actualC = 0;
            if (g_ohAudio.capturerGetChannelCount(cap, &actualC) == kAudioStreamSuccess && actualC >= 1 && actualC <= 2) {
                capCh = static_cast<uint32_t>(actualC);
            }
        }
        int32_t fastSt = 0;
        if (g_ohAudio.capturerGetFastStatus) {
            g_ohAudio.capturerGetFastStatus(cap, &fastSt);
        }
        OB_LOG_WARN("SvboxAudio", "OHAudio capturer started: actual=%{public}uHz %{public}uch (req=%{public}uHz %{public}uch) fast=%{public}d",
                    capRate, capCh, reqRate, reqCh, fastSt);
        return true;
    };

    if (hasCapturerApi) {
        /* Try requested format first (FAST then NORMAL), then fall back to native 48kHz mono/stereo */
        bool opened = tryOpenCapturer(reqRate, reqCh, kAudioLatencyFast) ||
                      tryOpenCapturer(reqRate, reqCh, kAudioLatencyNormal);
        if (!opened && (reqRate != 48000u || reqCh != 1u)) {
            opened = tryOpenCapturer(48000u, 1u, kAudioLatencyFast) ||
                     tryOpenCapturer(48000u, 1u, kAudioLatencyNormal);
        }
        if (!opened && (reqRate != 48000u || reqCh != 2u)) {
            opened = tryOpenCapturer(48000u, 2u, kAudioLatencyNormal);
        }
        if (!opened) {
            micPermissionDenied_.store(true);
            OB_LOG_WARN("SvboxAudio",
                        "OHAudio capturer unavailable (missing MICROPHONE permission or hardware?); streaming silence");
        } else {
            micPermissionDenied_.store(false);
        }
    }

    if (capturer) {
        micActive_.store(true);
        std::vector<uint8_t> rawBuf(4096);
        std::vector<int16_t> outSamples;
        double phase = 0.0;

        while (running_.load()) {
            /* Detect guest close early even when waiting for mic frames */
            struct pollfd hpfd = { fd, POLLIN, 0 };
            if (poll(&hpfd, 1, 0) > 0 && (hpfd.revents & (POLLHUP | POLLERR | POLLNVAL))) {
                break;
            }
            size_t got = capState.PopWait(rawBuf.data(), rawBuf.size(), 50);
            if (got == 0) continue;

            size_t inFrameBytes = static_cast<size_t>(capCh) * 2u;
            size_t inFrames = got / inFrameBytes;
            if (inFrames == 0) continue;

            ResampleAndRemix(reinterpret_cast<const int16_t*>(rawBuf.data()),
                             inFrames, capRate, capCh, reqRate, reqCh, phase, outSamples);
            if (outSamples.empty()) continue;

            size_t outBytes = outSamples.size() * sizeof(int16_t);
            if (!SendAll(fd, outSamples.data(), outBytes, running_)) {
                break;
            }
            bytesCaptured_.fetch_add(outBytes);
        }

        capState.Close();
        g_ohAudio.capturerStop(capturer);
        g_ohAudio.capturerRelease(capturer);
        g_ohAudio.builderDestroy(capBuilder);
        micActive_.store(false);
        OB_LOG_WARN("SvboxAudio", "OHAudio capturer stopped & released");
    } else {
        /* Paced silence fallback so Android AudioRecord remains healthy without hanging */
        const size_t chunkFrames = std::max<size_t>(160u, reqRate / 50u); /* 20ms */
        const size_t chunkBytes = chunkFrames * reqCh * 2u;
        std::vector<uint8_t> zeros(chunkBytes, 0);
        while (running_.load()) {
            struct pollfd hpfd = { fd, POLLIN, 0 };
            if (poll(&hpfd, 1, 0) > 0 && (hpfd.revents & (POLLHUP | POLLERR | POLLNVAL))) {
                break;
            }
            if (!SendAll(fd, zeros.data(), zeros.size(), running_)) {
                break;
            }
            usleep(20000);
        }
    }
}
