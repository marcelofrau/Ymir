#pragma once

#include "audio_backend.hpp"

#include <ymir/core/types.hpp>

#include <ymir/util/event.hpp>

#include <SDL3/SDL_audio.h>

#if YMIR_PLATFORM_UWP
    #include <algorithm>
#endif
#include <array>
#include <atomic>
#include <memory>
#include <span>

namespace app {

class AudioSystem {
public:
    AudioSystem();
    ~AudioSystem();

    AudioSystem(const AudioSystem &) = delete;
    AudioSystem &operator=(const AudioSystem &) = delete;

    bool Init(int sampleRate, SDL_AudioFormat format, int channels, uint32 bufferSize);
    void Deinit();

    bool Start();
    bool Stop();
    bool IsRunning() const;

    bool GetAudioStreamFormat(int *sampleRate, SDL_AudioFormat *format, int *channels);

    void ReceiveSample(sint16 left, sint16 right);

    void Snapshot(std::span<Sample, 2048> out) const {
        const uint32 readPos = m_readPos.load(std::memory_order_relaxed);
#if YMIR_PLATFORM_UWP
        const size_t cap = m_buffer.size();
        const size_t first = std::min<size_t>(out.size(), cap - readPos);
        std::copy(m_buffer.begin() + readPos, m_buffer.begin() + readPos + first, out.begin());
        if (first < out.size()) {
            std::copy(m_buffer.begin(), m_buffer.begin() + (out.size() - first), out.begin() + first);
        }
#else
        std::copy(m_buffer.begin() + readPos, m_buffer.end(), out.begin());
        std::copy(m_buffer.begin(), m_buffer.begin() + readPos, out.begin() + out.size() - readPos);
#endif
    }

    void SetGain(float gain) {
        m_gain = gain;
        UpdateGain();
    }

    float GetGain() const {
        return m_gain;
    }

    void SetMute(bool mute) {
        m_mute = mute;
        UpdateGain();
    }

    bool IsMute() const {
        return m_mute;
    }

    void SetSync(bool sync) {
        m_sync = sync;
        if (!sync) {
            m_bufferNotFullEvent.Set();
        }
    }

    bool IsSync() const {
        return m_sync;
    }

    void SetSilent(bool silent) {
        m_silent = silent;
        if (silent) {
#if YMIR_PLATFORM_UWP
            m_resetRequested.store(true, std::memory_order_release);
#endif
            m_bufferNotFullEvent.Set();
        }
    }

    bool IsSilent() const {
        return m_silent;
    }

    uint32 GetBufferCount() const {
        const uint32 readPos = m_readPos.load(std::memory_order_relaxed);
        const uint32 writePos = m_writePos.load(std::memory_order_relaxed);
        return (writePos >= readPos) ? (writePos - readPos) : (m_buffer.size() - (readPos - writePos));
    }

    uint32 GetBufferCapacity() const {
        return m_buffer.size();
    }

    /// @brief Pulls frames from the owner and submits the buffer. Called when the pool runs dry.
    int FillFrames(Sample *out, int frameCount);

#if YMIR_PLATFORM_UWP
    uint32 TakeUnderrunCount() {
        return m_underruns.exchange(0, std::memory_order_relaxed);
    }
    uint32 TakeOverrunCount() {
        return m_overruns.exchange(0, std::memory_order_relaxed);
    }
    float GetPlaybackRate() const {
        return m_rateRatio.load(std::memory_order_relaxed);
    }
#endif

private:
    std::unique_ptr<AudioBackend> m_backend;

    int m_sampleRate = 44100;
    int m_channels = 2;

#if YMIR_PLATFORM_UWP
    // 4096 stereo frames (~93 ms at 44.1 kHz) gives generous headroom against transient Xbox frame/IO spikes while
    // XAudio2 dynamic rate control keeps steady-state fill centered around ~1536 frames (~35 ms).
    std::array<Sample, 4096> m_buffer{};
#else
    std::array<Sample, 2048> m_buffer{};
#endif
    std::atomic_uint32_t m_readPos = 0;
    std::atomic_uint32_t m_writePos = 0;
    util::Event m_bufferNotFullEvent{true};

    std::atomic_bool m_sync = true;
    std::atomic_bool m_silent = false;
#if YMIR_PLATFORM_UWP
    std::atomic_uint32_t m_underruns = 0;
    std::atomic_uint32_t m_overruns = 0;
    std::atomic_bool m_resetRequested{true};
    std::atomic<float> m_rateRatio{1.0f};
    Sample m_lastSample{0, 0};
    bool m_priming = true;
#endif

    float m_gain = 0.8f;
    bool m_mute = false;

    void UpdateGain();
};

} // namespace app
