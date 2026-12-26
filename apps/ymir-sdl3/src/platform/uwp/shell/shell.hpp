#pragma once

/**
@file
@brief The Xbox shell: a gamepad-first user interface themed after the Sega Saturn BIOS.

The shell replaces the desktop ImGui interface on the console. It is a self-contained module owned by `app::App`
and wired in through a handful of guarded one-line hooks, so the desktop interface and the upstream code around it
stay untouched. The desktop interface remains reachable as an advanced mode.

Screens:
- **Home**: the game library as a hologram grid floating over the starfield, the action spheres on the cockpit
  console, the audio-reactive cubes on the pods, the dot-matrix LCD and the controller legend. The emulation is
  paused and the background music plays.
- **In game**: the shell is hidden and the gamepad drives the emulated Saturn. View opens the pause menu.
- **Paused**: the pause menu as an overlay over the frozen game (save states, reset, change disc, settings...).

Settings and every other tool are overlay windows (see `Overlay`) opened from the home screen or the pause menu.

In desktop mode the shell draws nothing and only watches for View being held for one second, which switches back.

See `docs/uwp/shell/README.md` for the architecture and the decisions behind it.

Only compiled when YMIR_PLATFORM_UWP is set.
*/

#include <platform/uwp/shell/audio_cube.hpp>
#include <platform/uwp/shell/cover_cache.hpp>
#include <platform/uwp/shell/file_system.hpp>
#include <platform/uwp/shell/game_library.hpp>
#include <platform/uwp/shell/layout.hpp>
#include <platform/uwp/shell/marquee.hpp>
#include <platform/uwp/shell/disc_watcher.hpp>
#include <platform/uwp/shell/music_player.hpp>
#include <platform/uwp/shell/overlay.hpp>
#include <platform/uwp/shell/screens/home_screen.hpp>
#include <platform/uwp/shell/shell_config.hpp>
#include <platform/uwp/shell/starfield.hpp>
#include <platform/uwp/shell/theme.hpp>
#include <platform/uwp/shell/widgets.hpp>

#include <SDL3/SDL_gamepad.h>

#include <ymir/media/cd_defs.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace app {

struct SharedContext;

} // namespace app

namespace platform::uwp::shell {

/// @brief The gamepad-first user interface of the Xbox build.
class Shell {
public:
    /// @brief Creates the shell. Nothing is loaded until `LoadConfig()` and `Init()` are called.
    /// @param[in] context the shared application context, used to reach the services and the emulator
    explicit Shell(app::SharedContext &context);

    Shell(const Shell &) = delete;
    Shell &operator=(const Shell &) = delete;

    /// @brief Loads `shell.toml` from the profile. Call once the profile path is known, before `IsActive()` is used.
    void LoadConfig();

    /// @brief Loads the theme, the library cache and the music. Call once the graphics context and the ImGui fonts
    /// are ready.
    void Init();

    /// @brief Determines whether the shell is the active interface, as opposed to the desktop interface.
    [[nodiscard]] bool IsActive() const {
        return m_config.mode == UIMode::Shell;
    }

    /// @brief Returns the current persisted shell configuration (including Xbox display filter and CRT settings).
    [[nodiscard]] const ShellConfig &GetConfig() const {
        return m_config;
    }

    /// @brief Determines whether the gamepad drives the shell rather than the emulated Saturn.
    [[nodiscard]] bool OwnsGamepad() const {
        return IsActive() && m_screen != Screen::InGame;
    }

    /// @brief Handles a gamepad button event. Called by the app for every button event, before routing it.
    /// @param[in] button the button
    /// @param[in] down `true` if the button was pressed, `false` if it was released
    /// @param[in] timestampNs the event timestamp in nanoseconds
    void OnGamepadButton(SDL_GamepadButton button, bool down, std::uint64_t timestampNs);

    /// @brief Draws the shell. Call every frame between `ImGui::NewFrame()` and the desktop windows, so the desktop
    /// windows and modals opened from the shell stay on top of it.
    void Draw();

    /// @brief Outcome of attempting to open and boot a physical CD from the host optical drive.
    enum class HostDriveStatus {
        Booted,     // disc present and Saturn reset to boot it
        NoDisc,     // optical drive opened, but no disc is inserted
        OpenFailed, // optical drive could not be opened or timed out
    };

    /// @brief Notifies the shell that a disc was loaded, so it can switch to the game.
    /// Safe to call from the emulator thread.
    void OnDiscLoaded();

    /// @brief Notifies the shell that loading a disc image failed, so it can clear the loading banner.
    /// Safe to call from the emulator thread.
    void OnDiscLoadFailed(std::string detail = {});

    /// @brief Reports the outcome of an `OpenHostDevice` attempt from the emulator thread.
    /// Safe to call from the emulator thread.
    void OnHostDriveResult(HostDriveStatus status, std::string detail = {});

    /// @brief Boots the loaded IPL ROM with the disc tray empty for initial BIOS setup.
    void StartBiosSetup();

    /// @brief Stores the REST diagnostic probe endpoint URL for display in the Shell About screen.
    void SetRestProbeEndpoint(std::string endpoint);

    /// @brief Returns the active screen name (`"home"`, `"in_game"`, `"paused"`, `"desktop"`). Thread-safe.
    [[nodiscard]] std::string GetScreenName() const;

    /// @brief Returns a thread-safe JSON snapshot of the library and cover/metadata fetcher for `/api/catalog`.
    [[nodiscard]] nlohmann::json GetCatalogDiagnosticsJson() const;

    /// @brief Requests a cover/metadata refresh (and optional library rescan) from the REST probe thread.
    nlohmann::json RefreshCatalogFromProbe(bool forceCovers, bool rescanLibrary);

    /// @brief Runs the live HTTPS + storage + matching probe on behalf of `POST /api/catalog/probe`.
    nlohmann::json RunCatalogProbeJson();

    /// @brief Queues a remote control action (`home`, `library`, `load_disc`, `desktop`, `pause`, `resume`, `reset`,
    /// `hard_reset`, `boot_cd`, `launch`) to run safely on the UI thread next frame.
    nlohmann::json EnqueueRemoteControl(const std::string &action, int index = 0);

private:
    enum class Screen {
        Home,   // the library and the action spheres; the emulation is paused
        InGame, // the shell is hidden and the gamepad drives the Saturn
        Paused, // the pause menu over the frozen game
    };

    enum class FilePickerMode {
        Disc,   // pick a disc image (.cue, .chd, .iso, .ccd, .mds) to boot
        Bios,   // pick a Saturn IPL ROM (.bin, .rom, .ic17)
        Folder, // pick a directory to add to the game library
    };

    // Screens and transitions
    void ShowHome();
    void ShowMainMenu();
    void ShowGameLibrary();
    void EnterGame();
    void OpenPause();
    void PauseEmulation();
    void SetMode(UIMode mode);
    void SaveConfig() const;
    void ResetAllSavedData();

    // Home actions
    void HandleHomeAction(const HomeResult &result);
    void LaunchGame(const std::filesystem::path &path);
    void OpenFilePicker(FilePickerMode mode, std::filesystem::path initialDir = {});
    void OpenLoadDisc();
    void OpenDiscImagePicker();
    void StartOpticalDriveScan();
    void ProcessOpticalDriveScan();
    void ProcessOpticalDriveResult();
    void ProcessDetectedDisc();
    void BootPhysicalDisc(const std::string &drivePath, const std::string &displayName);
    void OpenBiosPicker();
    void ProcessPickedBios();
    void RescanBios();
    void OpenFolderPicker();
    void ProcessPickedFolder();
    void StartPickerLoad(std::filesystem::path directory);
    void ProcessPickerLoad();
    void StartLibraryScan();
    void SwitchToDesktop();
    void Quit();

    // Overlays (settings_pages.cpp)
    [[nodiscard]] OverlayScreen BuildSettingsScreen();
    [[nodiscard]] OverlayScreen BuildCrtFilterScreen();
    [[nodiscard]] OverlayScreen BuildResetConfirmScreen();
    [[nodiscard]] OverlayScreen BuildPauseScreen();
    [[nodiscard]] OverlayScreen BuildLoadDiscScreen();
    [[nodiscard]] OverlayScreen BuildFilePickerScreen();

    // Per-frame
    [[nodiscard]] HomeModel BuildHomeModel(bool inputEnabled);
    void RefreshLibrary();
    void DrawHome();
    void DrawLoadingBanner(const DrawContext &ctx);
    void DrawPaused();
    void DrawInGameHint();
    void DrawCubes(const DrawContext &ctx);
    void UpdateMarquee(const DrawContext &ctx, const HomeModel &model);
    void ProcessDiscLoadFailure();
    [[nodiscard]] DrawContext MakeContext(ImDrawList *drawList);

    app::SharedContext &m_context;

    ShellConfig m_config;
    std::filesystem::path m_configPath;
    bool m_initialized = false;

    Layout m_layout;
    Starfield m_starfield;
    std::vector<ProjectedStar> m_starScratch;
    Theme m_theme;
    ShapeCache m_shapes;
    HomeScreen m_home;
    Overlay m_overlay;

    MusicPlayer m_music;
    AudioCube m_cubes[2]; // left and right pod, following the left and right music channels

    std::unique_ptr<GameLibrary> m_library;
    std::unique_ptr<CoverCache> m_covers;
    std::vector<GameEntry> m_games;  // copy of the library, refreshed when it changes
    std::vector<GameEntry> m_recent; // recently loaded discs, newest first
    std::uint64_t m_libraryVersion = ~std::uint64_t{0};
    bool m_wasScanning = false;

    Marquee m_marquee;
    std::chrono::steady_clock::time_point m_lastMessageTime{}; // newest app message already sent to the marquee
    std::string m_idleTray;                                    // tray status the idle marquee texts were built for

    Screen m_screen = Screen::Home;
    bool m_sessionStarted = false; // the Saturn has been started at least once since launch
    bool m_pausedByShell = false;  // the shell paused the emulation and must resume it when leaving
    bool m_focusWindow = true;     // give the shell window the ImGui focus on the next frame
    bool m_overlayWasOpen = false;
    double m_time = 0.0; // animation clock, in seconds
    double m_gameEnteredTime = 0.0;
    double m_lastScrollSfxTime = -1.0;
    ImGuiID m_lastFocusId = 0;
    std::size_t m_pauseSlot = 0; // save state slot selected in the pause menu

    std::atomic_bool m_discLoaded{false};
    bool m_launchingDisc = false;
    std::string m_launchingTitle;
    double m_launchingStartTime = 0.0;
    std::mutex m_discLoadErrorMutex;
    std::optional<std::string> m_pendingDiscLoadError;

    std::optional<std::uint64_t> m_viewDownTimestamp; // desktop mode: when View was pressed

    // Written by the file and folder picker callbacks
    std::mutex m_pickMutex;
    std::optional<std::filesystem::path> m_pickedBios;
    std::optional<std::filesystem::path> m_pickedFolder;
    FilePickerMode m_pickerMode = FilePickerMode::Disc;
    std::filesystem::path m_pickerDir;
    struct PickerLoadState {
        std::mutex mutex;
        std::vector<fs::DirectoryEntry> entries;
        bool complete = false;
        bool succeeded = true;
    };
    std::shared_ptr<PickerLoadState> m_pickerLoad;
    std::vector<fs::DirectoryEntry> m_pickerEntries;
    bool m_pickerLoading = false;
    bool m_pickerReadFailed = false;

    // Optical CD drive scan and boot state (used by BuildLoadDiscScreen)
    struct OpticalDriveEntry {
        std::string path;
        std::string displayName;
        ymir::media::DriveState state = ymir::media::DriveState::Unknown;
    };
    struct OpticalScanState {
        std::mutex mutex;
        std::vector<OpticalDriveEntry> drives;
        bool complete = false;
    };
    std::shared_ptr<OpticalScanState> m_opticalScan;
    std::vector<OpticalDriveEntry> m_opticalDrives;
    bool m_opticalScanning = false;
    bool m_opticalBooting = false;

    DiscWatcher m_discWatcher;
    DetectedDisc m_detectedDisc; // latest disc reported by the watcher

    /// @brief Title of the current disc, kept for when the emulator thread is busy opening a drive.
    std::string m_homeDiscTitle;
    std::string m_opticalStatusMessage;
    bool m_opticalStatusIsError = false;

    struct PendingHostDriveResult {
        HostDriveStatus status = HostDriveStatus::OpenFailed;
        std::string detail;
    };
    std::mutex m_opticalResultMutex;
    std::optional<PendingHostDriveResult> m_pendingHostDriveResult;

    std::string m_restProbeEndpoint;
    std::atomic_bool m_pendingProbeRescan{false};

    struct RemoteCommand {
        std::string action;
        int index = 0;
    };
    std::mutex m_remoteCmdMutex;
    std::vector<RemoteCommand> m_remoteCommands;
    void ProcessRemoteCommands();
};

} // namespace platform::uwp::shell
