#pragma once

/**
@file
@brief Tells whether the emulated Saturn booted, is loading, or hung, and where.

The emulator thread feeds the monitor once per frame; the REST probe server reads it through `BuildJson()`
(`GET /api/boot`). `BuildJson()` also samples the SH-2 program counters from outside of the emulator thread, so it still
works when a frame never finishes.

Only compiled when YMIR_PLATFORM_UWP is set.
*/

#include <ymir/hw/cdblock/cdblock.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace ymir {
struct Saturn;
}

namespace platform::uwp {

/// @brief How far the boot got since the last reset.
enum class BootPhase { NoDisc, Bios, LoadingProgram, Game };

/// @brief What the Saturn appears to be doing.
enum class BootVerdict {
    NotStarted,      ///< No frame was emulated yet
    Paused,          ///< Emulation is paused
    InterfaceFrozen, ///< The app's own main loop stopped
    EmulatorFrozen,  ///< A single emulated frame has been running for seconds
    EmulatorBusy,    ///< The emulator thread is busy outside of emulation, e.g. opening the drive
    NoDisc,          ///< No disc in the emulated drive
    DiscReadError,   ///< The CD block stopped on a read error
    SeekStuck,       ///< The drive never finished seeking
    Hung,            ///< Nothing changes and the program does not read the controller either
    StaticScreen,    ///< Nothing changes, but the program still reads the controller
    LoadingTooLong,  ///< Reading the disc for a long time with a static screen
    Booting,         ///< Still in the BIOS, with activity
    Loading,         ///< Reading the disc, with a static screen or before the game starts
    Running,         ///< The game is running
};

/// @brief State of the emulated system, published by the emulator thread. "Idle" values are in emulated frames.
struct BootSnapshot {
    bool valid = false;
    uint64_t frames = 0; ///< Frames since the last reset
    BootPhase phase = BootPhase::NoDisc;
    bool hasDisc = false;
    bool cdblockLLE = false;

    uint64_t screenIdle = 0;    ///< Since video memory last changed
    uint64_t padIdle = 0;       ///< Since the program last read the controllers
    uint64_t sectorIdle = 0;    ///< Since the last sector was read
    uint64_t cdCommandIdle = 0; ///< Since the last CD block command
    uint64_t cdStatusIdle = 0;  ///< Since the CD block status last changed
    bool displayEnabled = false;

    uint8_t cdStatus = 0;
    uint32_t cdFAD = 0;
    uint8_t cdTrack = 0;
    std::string currentFile;
    std::string lastFile;
    bool filesystemValid = false;
    uint32_t firstReadAddress = 0;
    uint32_t masterPC = 0;
    ymir::cdblock::CDBlock::Diagnostics cd;

    std::vector<std::pair<uint64_t, std::string>> timeline; ///< Frame number and event
};

/// @brief State of the host app, measured when the verdict is requested.
struct BootHostState {
    bool paused = false;
    bool insideFrame = false;
    double emulatorAgeMs = 0.0;
    double guiAgeMs = 0.0;
};

/// @brief Decides what the emulated system is doing. Pure function, for testing.
[[nodiscard]] BootVerdict ClassifyBoot(const BootSnapshot &snap, const BootHostState &host);

[[nodiscard]] std::string_view BootPhaseName(BootPhase phase);
[[nodiscard]] std::string_view BootVerdictName(BootVerdict verdict);

class BootMonitor {
public:
    /// @brief Marks the start of an emulated frame. Emulator thread only.
    void BeginFrame();

    /// @brief Marks the end of an emulated frame and samples the system. Emulator thread only.
    void EndFrame(ymir::Saturn &saturn);

    /// @brief Marks a main loop iteration. GUI thread only.
    void OnGuiFrame();

    /// @brief Builds the full report. Blocks for about a quarter of a second to sample the CPUs.
    [[nodiscard]] nlohmann::json BuildJson(ymir::Saturn &saturn, bool paused);

private:
    using clk = std::chrono::steady_clock;

    void Publish(ymir::Saturn &saturn);
    void AddEvent(std::string text);

    std::atomic<int64_t> m_lastEmuTick{0};
    std::atomic<int64_t> m_lastGuiTick{0};
    std::atomic<bool> m_insideFrame{false};

    // Emulator thread only
    BootSnapshot m_work{};
    BootVerdict m_lastVerdict = BootVerdict::NotStarted;
    uint32_t m_gameCodeFrames = 0;
    uint64_t m_screenHash = 0;
    uint64_t m_lastScreenFrame = 0;
    uint64_t m_lastPadFrame = 0;
    uint64_t m_lastPadReads = 0;
    uint64_t m_lastSectorFrame = 0;
    uint64_t m_lastCommandFrame = 0;
    uint64_t m_lastStatusFrame = 0;

    std::mutex m_mutex;
    BootSnapshot m_published{};
};

} // namespace platform::uwp
