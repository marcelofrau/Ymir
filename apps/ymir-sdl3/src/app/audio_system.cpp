#include "audio_system.hpp"

#include "sdl_audio_backend.hpp"

#if YMIR_PLATFORM_UWP
    #include "xaudio2_backend.hpp"
#endif

#include <SDL3/SDL_log.h>

#if YMIR_PLATFORM_UWP
    #include <algorithm>
#endif
#include <cstring>

namespace app {

namespace {

/// @brief Copies frames out of the ring buffer, implementing the crude stretching used when the emulator runs
/// slower than real time.
///
/// This is the callback both backends use to pull audio. It always writes exactly the requested number of frames,
/// repeating whatever is available if the buffer has run dry, which keeps the device fed without introducing
/// clicks from silence.
int RequestFrames(void *userdata, Sample *out, int frameCount) {
    auto *self = static_cast<AudioSystem *>(userdata);
    if (self == nullptr || out == nullptr || frameCount <= 0) {
        return 0;
    }
    return self->FillFrames(out, frameCount);
}

#if YMIR_PLATFORM_UWP
float RequestPlaybackRate(void *userdata) {
    auto *self = static_cast<AudioSystem *>(userdata);
    return self != nullptr ? self->GetPlaybackRate() : 1.0f;
}
#endif

} // namespace

AudioSystem::AudioSystem() = default;

AudioSystem::~AudioSystem() {
    Deinit();
}

bool AudioSystem::Init(int sampleRate, SDL_AudioFormat format, int channels, uint32 bufferSize) {
    (void)format; // The emulator always produces signed 16-bit PCM.

    Deinit();

#if YMIR_PLATFORM_UWP
    auto xaudio2 = std::make_unique<XAudio2Backend>();
    auto *xaudio2Raw = xaudio2.get();
    m_backend = std::move(xaudio2);
#else
    m_backend = std::make_unique<SDLAudioBackend>();
#endif

    if (!m_backend->Init(sampleRate, channels, bufferSize, &RequestFrames, this)) {
        // The backend reports the reason through SDL_GetError(), which the caller displays.
        SDL_LogError(SDL_LOG_CATEGORY_AUDIO, "Failed to initialize the audio backend: %s", SDL_GetError());
        m_backend.reset();
        return false;
    }

#if YMIR_PLATFORM_UWP
    xaudio2Raw->SetRateCallback(&RequestPlaybackRate);
#endif

    m_backend->SetGain(m_gain);
    m_backend->SetMute(m_mute);
    return true;
}

void AudioSystem::Deinit() {
    m_bufferNotFullEvent.Set();
    if (m_backend != nullptr) {
        m_backend->Deinit();
        m_backend.reset();
    }
}

bool AudioSystem::Start() {
    if (m_backend == nullptr) {
        return false;
    }
    return m_backend->Start();
}

bool AudioSystem::Stop() {
    if (m_backend == nullptr) {
        return false;
    }
    const bool result = m_backend->Stop();
    m_bufferNotFullEvent.Set();
    return result;
}

bool AudioSystem::IsRunning() const {
    return m_backend != nullptr && m_backend->IsRunning();
}

bool AudioSystem::GetAudioStreamFormat(int *sampleRate, SDL_AudioFormat *format, int *channels) {
    if (m_backend == nullptr) {
        return false;
    }
    // Both backends play signed 16-bit PCM at the requested rate, so report the configured format directly
    // instead of asking the device.
    *sampleRate = m_sampleRate;
    *format = SDL_AUDIO_S16LE;
    *channels = m_channels;
    return true;
}

int AudioSystem::FillFrames(Sample *out, int frameCount) {
#if YMIR_PLATFORM_UWP
    const size_t cap = m_buffer.size();
    if (m_silent) {
        // Flush any stale audio while silent/paused so resuming starts cleanly with fresh samples.
        const uint32 writePos = m_writePos.load(std::memory_order_acquire);
        m_readPos.store(writePos, std::memory_order_release);
        m_resetRequested.store(false, std::memory_order_relaxed);
        m_lastSample = {0, 0};
        m_priming = true;
        m_rateRatio.store(1.0f, std::memory_order_relaxed);
        std::memset(out, 0, static_cast<size_t>(frameCount) * sizeof(Sample));
        return frameCount;
    }

    uint32 readPos = m_readPos.load(std::memory_order_relaxed);
    const uint32 writePos = m_writePos.load(std::memory_order_acquire);
    if (m_resetRequested.exchange(false, std::memory_order_acq_rel)) {
        readPos = writePos;
        m_readPos.store(readPos, std::memory_order_release);
        m_lastSample = {0, 0};
        m_priming = true;
        m_rateRatio.store(1.0f, std::memory_order_relaxed);
    }

    const uint32 available =
        (writePos >= readPos) ? (writePos - readPos) : (static_cast<uint32>(cap) - (readPos - writePos));

    // After unpausing/booting, wait until ~1 frame (768 stereo samples = 17.4 ms) has accumulated so we start with a
    // clean jitter cushion instead of immediately underrunning on the first callback.
    static constexpr uint32 kPrimeThreshold = 768;
    if (m_priming) {
        if (available < kPrimeThreshold) {
            std::memset(out, 0, static_cast<size_t>(frameCount) * sizeof(Sample));
            return frameCount;
        }
        m_priming = false;
    }

    // Smooth Dynamic Rate Control (DRC): gently nudge XAudio2's playback ratio (+/-1.5% max, ~0.1% at steady 60 Hz)
    // to keep the ring buffer centered around 1536 frames (~35 ms) with zero dropped samples and zero underruns.
    static constexpr float kTargetFill = 1536.0f;
    static constexpr float kMaxRateSkew = 0.015f;
    const float fillError = std::clamp((static_cast<float>(available) - kTargetFill) / kTargetFill, -1.0f, 1.0f);
    const float targetRate = 1.0f + fillError * kMaxRateSkew;
    const float prevRate = m_rateRatio.load(std::memory_order_relaxed);
    m_rateRatio.store(prevRate + (targetRate - prevRate) * 0.08f, std::memory_order_relaxed);

    // Strictly consume only up to `available` frames so m_readPos can NEVER overtake m_writePos and replay stale audio.
    const int toRead = std::min<int>(frameCount, static_cast<int>(available));
    if (toRead > 0) {
        const int len1 = std::min<int>(toRead, static_cast<int>(cap) - static_cast<int>(readPos));
        const int len2 = toRead - len1;
        std::copy(m_buffer.begin() + readPos, m_buffer.begin() + readPos + len1, out);
        if (len2 > 0) {
            std::copy(m_buffer.begin(), m_buffer.begin() + len2, out + len1);
        }
        m_lastSample = out[toRead - 1];
        m_readPos.store((readPos + static_cast<uint32>(toRead)) % static_cast<uint32>(cap), std::memory_order_release);
    }

    if (toRead < frameCount) {
        m_underruns.fetch_add(1, std::memory_order_relaxed);
        // Decay smoothly toward zero instead of repeating stale chunks or holding a DC step (avoids clicks & warble).
        sint32 l = m_lastSample.left;
        sint32 r = m_lastSample.right;
        for (int i = toRead; i < frameCount; ++i) {
            l = (l * 252) >> 8;
            r = (r * 252) >> 8;
            out[i] = {static_cast<sint16>(l), static_cast<sint16>(r)};
        }
        m_lastSample = {static_cast<sint16>(l), static_cast<sint16>(r)};
    }

    m_bufferNotFullEvent.Set();
    return frameCount;
#else
    if (m_silent) {
        std::memset(out, 0, static_cast<size_t>(frameCount) * sizeof(Sample));
        return frameCount;
    }

    const uint32 readPos = m_readPos.load(std::memory_order_acquire);
    const int len1 = std::min<int>(frameCount, m_buffer.size() - readPos);
    const int len2 = std::min<int>(frameCount - len1, readPos);
    std::copy(m_buffer.begin() + readPos, m_buffer.begin() + readPos + len1, out);
    std::copy(m_buffer.begin(), m_buffer.begin() + len2, out + len1);

    // Repeat from the start when the buffer did not hold enough frames. This is the crude stretching that sounds
    // acceptable when the emulator is not running at full speed.
    const int written = len1 + len2;
    for (int i = written; i < frameCount; ++i) {
        out[i] = out[i % (written > 0 ? written : 1)];
    }

    m_readPos.store((readPos + len1 + len2) % m_buffer.size(), std::memory_order_release);
    m_bufferNotFullEvent.Set();
    return frameCount;
#endif
}

void AudioSystem::ReceiveSample(sint16 left, sint16 right) {
    // If we're doing audio sync, wait until the buffer is no longer full.
    // Otherwise, simply overrun the buffer.
    while (m_sync && !m_silent) {
        const uint32 readPos = m_readPos.load(std::memory_order_acquire);
        const uint32 writePos = m_writePos.load(std::memory_order_relaxed);
        const uint32 count = (writePos >= readPos) ? (writePos - readPos) : (m_buffer.size() - (readPos - writePos));
        if (count < m_buffer.size() - 1) {
            break;
        }
#if YMIR_PLATFORM_UWP
        // shortcut: on UWP videoSync paces the frame loop; drop 1 sample (0.02 ms) on overflow instead of blocking the SCSP/emulator thread and causing a 16.6 ms video stutter
        m_overruns.fetch_add(1, std::memory_order_relaxed);
        return;
#else
        m_bufferNotFullEvent.Reset();

        const uint32 recheckReadPos = m_readPos.load(std::memory_order_acquire);
        const uint32 recheckCount = (writePos >= recheckReadPos) ? (writePos - recheckReadPos)
                                                                 : (m_buffer.size() - (recheckReadPos - writePos));
        if (recheckCount < m_buffer.size() - 1) {
            m_bufferNotFullEvent.Set();
            break;
        }

        m_bufferNotFullEvent.Wait();
#endif
    }

    const uint32 writePos = m_writePos.load(std::memory_order_relaxed);
    m_buffer[writePos] = {left, right};
    m_writePos.store((writePos + 1) % m_buffer.size(), std::memory_order_release);
}

void AudioSystem::UpdateGain() {
    if (m_backend != nullptr) {
        m_backend->SetGain(m_gain);
        m_backend->SetMute(m_mute);
    }
}

} // namespace app
