#pragma once

/**
@file
@brief Embedded Winsock2 HTTP/1.1 REST diagnostic & control probe server for Xbox / UWP.

Uses plain Winsock2 (`AF_INET`, `INADDR_ANY`, `SO_REUSEADDR`, fixed TCP port 8765) — the same proven pattern used by
`gopher64` and `dosbox-pure-uwp` on Xbox Dev Mode with the `privateNetworkClientServer` capability.

Exposes live performance, frame pacing, audio, optical CD SCSI telemetry, catalog/cover diagnostics, live probe
benchmarks (`/api/cd/probe`, `/api/catalog/probe`), remote control actions (`/api/control`), and recent logs
(`/api/logs`).

Only compiled when YMIR_PLATFORM_UWP is set.
*/

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace platform::uwp {

/// @brief Live performance snapshot fed by `app::App` on the main loop.
struct PerfSnapshot {
    double speedPercent = 0.0;
    double targetSpeedPercent = 100.0;
    double targetFrameMs = 16.6667;
    double dupGuiFrames = 1.0;
    uint32_t vdp2Fps = 0;
    uint32_t vdp1Fps = 0;
    uint32_t vdp1DrawCalls = 0;
    double guiFps = 0.0;
    uint32_t width = 0;
    uint32_t height = 0;
    bool vsync = false;
    bool videoSync = false;
    bool hwVdp = false;
    bool paused = false;
    uint32_t audioSampleRate = 44100;
    uint32_t audioBufferCount = 0;
    uint32_t audioBufferCapacity = 0;
    bool audioMuted = false;
    bool audioSilent = false;
    uint32_t audioWindowUnderruns = 0;
    uint32_t audioWindowOverruns = 0;
    uint64_t totalAudioUnderruns = 0;
    uint64_t totalAudioOverruns = 0;
    float audioPlaybackRate = 1.0f;
    uint64_t totalStutters = 0;
    uint64_t cddaSectorsReceived = 0;
    uint64_t cddaNonZeroSectors = 0;
    uint32_t cddaPeakInput16 = 0;
    uint64_t cddaSamplesConsumed = 0;
    uint64_t cddaUnderruns = 0;
    uint32_t cddaPeakExts16 = 0;
    uint8_t cddaSlot16Level = 0;
    uint8_t cddaSlot16Pan = 0;
    uint8_t cddaSlot17Level = 0;
    uint8_t cddaSlot17Pan = 0;
    uint8_t scspMasterVolume = 0;
    bool cddaReady = false;
    bool scspThreaded = false;
};

/// @brief Live app/session health snapshot provided via callback.
struct HealthSnapshot {
    std::string uiMode;      // "shell" or "desktop"
    std::string screen;      // "home", "in_game", "paused", "desktop"
    bool paused = false;
    std::string activeBios;
    std::string discSource;  // "none", "image", "optical"
    std::string discPath;
    std::string discTitle;
    std::string profilePath;
};

/// @brief Embedded Winsock2 HTTP/1.1 REST server exposing live diagnostics and remote test controls on Xbox Dev Mode.
class RestProbeServer {
public:
    using HealthCallback = std::function<HealthSnapshot()>;
    using CatalogSnapshotCallback = std::function<nlohmann::json()>;
    using CatalogRefreshCallback = std::function<nlohmann::json(bool forceCovers, bool rescanLibrary)>;
    using CatalogProbeCallback = std::function<nlohmann::json()>;
    using BootCallback = std::function<nlohmann::json()>;
    using ControlCallback = std::function<nlohmann::json(const std::string &action, int index)>;

    RestProbeServer();
    ~RestProbeServer();

    RestProbeServer(const RestProbeServer &) = delete;
    RestProbeServer &operator=(const RestProbeServer &) = delete;

    /// @brief Registers callbacks for live health, catalog, and control endpoints before starting.
    void SetCallbacks(HealthCallback healthCb, CatalogSnapshotCallback catalogSnapCb,
                      CatalogRefreshCallback catalogRefreshCb, CatalogProbeCallback catalogProbeCb = {},
                      ControlCallback controlCb = {});

    /// @brief Registers the callback that builds the `/api/boot` report. Must be set before starting.
    void SetBootCallback(BootCallback bootCb);

    /// @brief Starts listening on the fixed TCP port (default 8765).
    bool Start(uint16_t port = 8765);

    /// @brief Stops the listener cleanly.
    void Stop();

    /// @brief Returns the active TCP port, or 0 if not running.
    [[nodiscard]] uint16_t Port() const {
        return m_port.load(std::memory_order_relaxed);
    }

    /// @brief Returns a human-readable URL hint (or bind error) for display in the Shell UI.
    [[nodiscard]] std::string DisplayEndpoint() const;

    /// @brief Records a single main-loop frame duration in milliseconds.
    void RecordFrameTimeMs(double frameMs);

    /// @brief Records the time spent inside `GraphicsService::Present()` in milliseconds.
    void RecordPresentTimeMs(double presentMs);

    /// @brief Records a single Saturn `RunFrame()` execution duration on the emulator thread in milliseconds.
    void RecordEmuFrameTimeMs(double emuMs);

    /// @brief Updates the 1-second performance summary snapshot.
    void UpdatePerf(const PerfSnapshot &perf);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;

    void DispatchRequest(const std::string &method, const std::string &rawTarget, int &outStatus,
                         std::string &outContentType, std::string &outBody);

    nlohmann::json BuildIndexJson() const;
    nlohmann::json BuildHealthJson() const;
    nlohmann::json BuildPerfJson() const;
    nlohmann::json BuildPacingJson() const;
    nlohmann::json BuildAudioJson() const;
    nlohmann::json BuildCdJson() const;
    nlohmann::json BuildCdProbeJson() const;

    std::atomic<uint16_t> m_port{0};
    std::chrono::steady_clock::time_point m_startTime = std::chrono::steady_clock::now();
    std::vector<std::string> m_localIps;
    std::string m_bindError;
    std::string m_transportName = "none";

    mutable std::mutex m_cbMutex;
    HealthCallback m_healthCb;
    CatalogSnapshotCallback m_catalogSnapCb;
    CatalogRefreshCallback m_catalogRefreshCb;
    CatalogProbeCallback m_catalogProbeCb;
    ControlCallback m_controlCb;
    BootCallback m_bootCb;

    mutable std::mutex m_perfMutex;
    PerfSnapshot m_perf{};
    std::deque<double> m_frameTimesMs;
    std::deque<double> m_presentTimesMs;
    std::deque<double> m_emuFrameTimesMs;
    double m_maxFrameMsSinceReset = 0.0;
    double m_maxPresentMsSinceReset = 0.0;
    double m_maxEmuFrameMsSinceReset = 0.0;
    double m_lastEmuFrameMs = 0.0;
    uint64_t m_stuttersOver20ms = 0;
    uint64_t m_stuttersOver33ms = 0;
    uint64_t m_stuttersOver50ms = 0;
    uint64_t m_stuttersOver100ms = 0;
    double m_audioMinFillPct = 100.0;
    double m_audioMaxFillPct = 0.0;
    bool m_audioFillSampled = false;
};

} // namespace platform::uwp
