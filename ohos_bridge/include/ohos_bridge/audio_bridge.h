/* SPDX-License-Identifier: MIT */
/* HarmonyOS OHAudio full-duplex PCM bridge:
 *  - Playback ("SVAU" header + raw S16LE frames): low-latency OH_AudioRenderer
 *    (AUDIOSTREAM_LATENCY_MODE_FAST with automatic NORMAL fallback) and
 *    latency-bounded ring buffer to prevent A/V drift and playback lag.
 *  - Microphone ("SVMC" header -> host streams raw S16LE frames back):
 *    live OH_AudioCapturer with automatic sample-rate/channel resampling and
 *    graceful silence fallback when MICROPHONE permission is not yet granted.
 *
 * Dynamically loads libohaudio.so so both HAP and standalone CLI tools link cleanly. */
#pragma once

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class AudioBridge {
public:
    static AudioBridge& Instance();

    void Start(const std::string& sockPath);
    void Stop();
    void SetMuted(bool muted) { muted_.store(muted); }
    bool IsMuted() const { return muted_.load(); }
    bool IsActive() const { return active_.load(); }
    bool IsMicActive() const { return micActive_.load(); }
    bool IsFastMode() const { return fastMode_.load(); }
    bool HasBackend() const { return backendAvailable_.load(); }
    bool MicPermissionDenied() const { return micPermissionDenied_.load(); }
    uint64_t BytesPlayed() const { return bytesPlayed_.load(); }
    uint64_t BytesReceived() const { return bytesReceived_.load(); }
    uint64_t BytesCaptured() const { return bytesCaptured_.load(); }

private:
    AudioBridge() = default;

    void ServerLoop();
    void HandleClient(int fd);
    void HandlePlaybackClient(int fd, uint32_t sampleRate, uint32_t channels);
    void HandleCaptureClient(int fd, uint32_t reqRate, uint32_t reqChannels);
    void TrackClientFd(int fd);
    void UntrackClientFd(int fd);
    void CloseAllClientFds();

    bool EnsureOhAudioLoaded();
    bool EnsureRenderer(uint32_t sampleRate, uint32_t channels);
    void PauseRenderer();
    void ReleaseRenderer();
    void ClearRing();
    void PushPcm(const uint8_t* data, size_t len);
    size_t PopPcm(uint8_t* dst, size_t len);

    static int32_t OnWriteData(void* renderer, void* userData,
                               void* audioData, int32_t audioDataSize);
    static void OnInterruptEvent(void* renderer, void* userData,
                                 int32_t type, int32_t hint);
    static void OnRendererError(void* renderer, void* userData,
                                int32_t error);

    std::atomic<bool> running_{false};
    std::atomic<bool> muted_{false};
    std::atomic<bool> active_{false};
    std::atomic<bool> rendererInterrupted_{false};
    std::atomic<bool> rendererFaulted_{false};
    std::atomic<bool> micActive_{false};
    std::atomic<bool> fastMode_{false};
    std::atomic<bool> backendAvailable_{false};
    std::atomic<bool> micPermissionDenied_{false};
    std::atomic<uint64_t> bytesPlayed_{0};
    std::atomic<uint64_t> bytesReceived_{0};
    std::atomic<uint64_t> bytesCaptured_{0};
    std::atomic<uint64_t> playbackGen_{0};
    std::atomic<int> activeWorkers_{0};

    std::string sockPath_;
    int listenFd_ = -1;
    std::thread serverThread_;

    std::mutex clientFdsMu_;
    std::vector<int> clientFds_;

    std::mutex ringMu_;
    std::vector<uint8_t> ring_;
    size_t rHead_ = 0;
    size_t rTail_ = 0;
    size_t rUsed_ = 0;
    uint32_t emptyCallbacks_ = 0;
    size_t ringFrameBytes_ = 4;
    size_t ringHighWater_ = 8640;   /* ~45ms @ 48kHz stereo S16LE */
    size_t ringTargetLevel_ = 3456; /* ~18ms @ 48kHz stereo S16LE */

    std::mutex ohMu_;
    void* ohLib_ = nullptr;
    bool ohLoadTried_ = false;
    void* builder_ = nullptr;
    void* renderer_ = nullptr;
    uint32_t curRate_ = 0;
    uint32_t curChannels_ = 0;
    bool rendererStarted_ = false;
};
