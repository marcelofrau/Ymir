#include "shell.hpp"

#include "shell_log.hpp"

#include <platform/uwp/shell/dot_matrix.hpp>
#include <platform/uwp/shell/file_system.hpp>
#include <platform/uwp/uwp_platform.hpp>

#include <app/events/emu_event_factory.hpp>
#include <app/imgui_data.hpp>
#include <app/profile.hpp>
#include <app/settings.hpp>
#include <app/shared_context.hpp>

#include <app/services/disc_service.hpp>
#include <app/services/file_dialog_service.hpp>
#include <app/services/graphics_service.hpp>
#include <app/services/rom_service.hpp>
#include <app/services/window_manager_service.hpp>

#include <util/rom_loader.hpp>

#include <ymir/media/cd_interface.hpp>
#if Ymir_FF_HOST_CD_DRIVES
    #include <ymir/media/host_cd.hpp>
#endif
#include <ymir/media/saturn_header.hpp>
#include <ymir/util/string.hpp>

#include <SDL3/SDL_events.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <thread>

namespace platform::uwp::shell {

namespace {

    /// @brief How long View must be held in desktop mode to switch back to the shell.
    constexpr std::uint64_t kHoldToReturnNs = 1'000'000'000ull;

    /// @brief How long the "View: menu" hint stays on screen after a game starts, in seconds.
    constexpr double kInGameHintSeconds = 5.0;

    /// @brief The version and UWP build number shown on the bottom-right corner of the shell.
    constexpr std::string_view kVersionText = "v" Ymir_VERSION " build " YMIR_UWP_BUILD_NUMBER;

    std::string ToUtf8(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return {text.begin(), text.end()};
    }

    /// @brief Stores the first path of a file dialog selection into a slot guarded by a mutex.
    void StorePick(std::mutex &mutex, std::optional<std::filesystem::path> &slot, const char *const *filelist) {
        if (filelist == nullptr || *filelist == nullptr) {
            return; // cancelled or failed
        }
        const std::string file = *filelist;
        std::scoped_lock lock{mutex};
        slot = std::filesystem::path{std::u8string{file.begin(), file.end()}};
    }

} // namespace

Shell::Shell(app::SharedContext &context)
    : m_context(context) {}

void Shell::LoadConfig() {
    m_configPath = m_context.profile.GetPath(app::ProfilePath::Root) / "shell.toml";
    if (!m_config.Load(m_configPath)) {
        // First launch on this console: write the defaults so the file can be inspected through the Device Portal
        SaveConfig();
    }
    devlog::info<grp::shell>("Interface mode: {}", IsActive() ? "shell" : "desktop");
}

void Shell::Init() {
    if (m_initialized) {
        return;
    }
    m_initialized = true;

    const std::filesystem::path root = m_context.profile.GetPath(app::ProfilePath::Root);
    auto &graphics = m_context.serviceLocator.GetRequired<app::services::GraphicsService>();
    m_theme.Load(graphics, root / "shell-theme");

    // The marquee shows what happens from now on; the startup chatter before the shell existed is skipped
    m_lastMessageTime = std::chrono::steady_clock::now();

    // The library shows the results of the last scan right away; nothing is scanned until the user asks for it
    m_library = std::make_unique<GameLibrary>(m_context.profile.GetPath(app::ProfilePath::PersistentState) /
                                              "shell_library.toml");
    m_library->LoadCache();

    // Covers and background music are the user's own files in the profile. The folders are created here so they
    // show up in the Device Portal file explorer
    const std::filesystem::path coversFolder = root / "covers";
    const std::filesystem::path musicFolder = root / "music";
    fs::CreateDirectories(coversFolder);
    fs::CreateDirectories(musicFolder);
    m_covers = std::make_unique<CoverCache>(coversFolder, m_context.profile.GetPath(app::ProfilePath::PersistentState) /
                                                              "shell_metadata.toml");
    m_music.Start(musicFolder, m_config.musicShuffle);
    m_music.SetVolume(m_config.musicVolume);

    if (IsActive()) {
        if (platform::uwp::WasLaunchedWithProtocolDisc() && !m_context.state.loadedDiscImagePath.empty() &&
            !m_context.iplRomPath.empty()) {
            m_music.PlaySfx(Sfx::Boot);
            EnterGame();
        } else {
            ShowHome();
            m_music.PlaySfx(Sfx::Boot);
        }
    }
}

// -----------------------------------------------------------------------------
// Input

void Shell::OnGamepadButton(SDL_GamepadButton button, bool down, std::uint64_t timestampNs) {
    (void)timestampNs;
    if (!IsActive()) {
        // Desktop mode (Original GUI): pressing View returns to the Xbox shell
        if (button == SDL_GAMEPAD_BUTTON_BACK && down) {
            m_viewDownTimestamp.reset();
            m_music.PlaySfx(Sfx::Scroll);
            m_lastScrollSfxTime = m_time;
            SetMode(UIMode::Shell);
            ShowHome();
        }
        return;
    }

    if (!down || m_launchingDisc) {
        return;
    }

    // Any button pressed while the shell owns the gamepad plays the scroll/button sound
    if (m_screen != Screen::InGame) {
        m_music.PlaySfx(Sfx::Scroll);
        m_lastScrollSfxTime = m_time;
    }

    const bool isMenuButton = button == SDL_GAMEPAD_BUTTON_BACK || button == SDL_GAMEPAD_BUTTON_LEFT_STICK ||
                              button == SDL_GAMEPAD_BUTTON_RIGHT_STICK;
    if (!isMenuButton) {
        return;
    }

    // View, L3 or R3 opens the pause menu in game and closes it again; on the home screen View goes back to a started
    // game. None of these buttons exist on the 8-button Saturn control pad, so no game input is lost
    switch (m_screen) {
    case Screen::InGame:
        m_music.PlaySfx(Sfx::Scroll);
        m_lastScrollSfxTime = m_time;
        OpenPause();
        break;
    case Screen::Paused: EnterGame(); break;
    case Screen::Home:
        if (button == SDL_GAMEPAD_BUTTON_BACK && m_sessionStarted && !m_overlay.IsOpen()) {
            EnterGame();
        }
        break;
    }
}

void Shell::OnDiscLoaded() {
    // Runs on the emulator thread; the GUI thread picks it up on the next frame
    m_discLoaded = true;
}

void Shell::OnDiscLoadFailed(std::string detail) {
    // Runs on the emulator thread; the GUI thread picks it up on the next frame
    std::scoped_lock lock{m_discLoadErrorMutex};
    m_pendingDiscLoadError = std::move(detail);
}

void Shell::OnHostDriveResult(HostDriveStatus status, std::string detail) {
    {
        std::scoped_lock lock{m_opticalResultMutex};
        m_pendingHostDriveResult = PendingHostDriveResult{status, std::move(detail)};
    }
    if (status == HostDriveStatus::Booted) {
        m_discLoaded = true;
    }
}

void Shell::SetRestProbeEndpoint(std::string endpoint) {
    m_restProbeEndpoint = std::move(endpoint);
}

std::string Shell::GetScreenName() const {
    if (!IsActive()) {
        return "desktop";
    }
    switch (m_screen) {
    case Screen::Home: return "home";
    case Screen::InGame: return "in_game";
    case Screen::Paused: return "paused";
    }
    return "unknown";
}

nlohmann::json Shell::GetCatalogDiagnosticsJson() const {
    const std::vector<GameEntry> games = m_library != nullptr ? m_library->Games() : std::vector<GameEntry>{};
    const std::vector<SkippedGameEntry> skipped =
        m_library != nullptr ? m_library->SkippedFiles() : std::vector<SkippedGameEntry>{};
    nlohmann::json skippedArr = nlohmann::json::array();
    for (const auto &s : skipped) {
        skippedArr.push_back({{"path", s.path}, {"reason", s.reason}});
    }
    nlohmann::json result{
        {"scanning", m_library != nullptr && m_library->Scanning()},
        {"scanProgress", m_library != nullptr ? m_library->ScanProgress() : 0},
        {"lastCandidateCount", m_library != nullptr ? m_library->LastCandidateCount() : 0},
        {"gameCount", games.size()},
        {"skippedCount", skipped.size()},
        {"skippedFiles", std::move(skippedArr)},
    };
    if (m_covers != nullptr) {
        nlohmann::json coverDiag = m_covers->GetDiagnosticsJson(games);
        for (auto it = coverDiag.begin(); it != coverDiag.end(); ++it) {
            result[it.key()] = std::move(it.value());
        }
    }
    return result;
}

nlohmann::json Shell::RefreshCatalogFromProbe(bool forceCovers, bool rescanLibrary) {
    if (m_covers != nullptr) {
        m_covers->Refresh(forceCovers);
        if (!rescanLibrary && m_library != nullptr) {
            m_covers->PrefetchGames(m_library->Games());
        }
    }
    if (rescanLibrary) {
        m_pendingProbeRescan.store(true, std::memory_order_release);
    }
    return {
        {"ok", true},
        {"forceCovers", forceCovers},
        {"rescanLibrary", rescanLibrary},
    };
}

nlohmann::json Shell::RunCatalogProbeJson() {
    if (m_covers == nullptr) {
        return {{"ok", false}, {"error", "cover_cache_not_initialized"}};
    }
    const std::vector<GameEntry> games = m_library != nullptr ? m_library->Games() : std::vector<GameEntry>{};
    return m_covers->RunNetworkProbe(games);
}

nlohmann::json Shell::EnqueueRemoteControl(const std::string &action, int index) {
    {
        std::scoped_lock lk{m_remoteCmdMutex};
        m_remoteCommands.push_back(RemoteCommand{.action = action, .index = index});
    }
    return {{"ok", true}, {"queued", action}, {"index", index}};
}

void Shell::ProcessRemoteCommands() {
    std::vector<RemoteCommand> pending;
    {
        std::scoped_lock lk{m_remoteCmdMutex};
        pending.swap(m_remoteCommands);
    }
    for (const auto &cmd : pending) {
        if (cmd.action == "home") {
            if (!IsActive()) {
                SetMode(UIMode::Shell);
            }
            ShowMainMenu();
        } else if (cmd.action == "library") {
            if (!IsActive()) {
                SetMode(UIMode::Shell);
            }
            ShowGameLibrary();
        } else if (cmd.action == "load_disc") {
            if (!IsActive()) {
                SetMode(UIMode::Shell);
            }
            ShowMainMenu();
            OpenLoadDisc();
        } else if (cmd.action == "desktop") {
            SwitchToDesktop();
        } else if (cmd.action == "pause") {
            OpenPause();
        } else if (cmd.action == "resume") {
            EnterGame();
        } else if (cmd.action == "reset") {
            m_context.EnqueueEvent(app::events::emu::SoftReset());
        } else if (cmd.action == "hard_reset") {
            m_context.EnqueueEvent(app::events::emu::HardReset());
        } else if (cmd.action == "boot_cd") {
#if Ymir_FF_HOST_CD_DRIVES
            const auto drives = ymir::media::host::EnumerateHostCDDrives();
            if (!drives.empty()) {
                BootPhysicalDisc(drives.front().path, drives.front().GetDisplayPath());
            } else {
                BootPhysicalDisc("", "Optical Drive");
            }
#endif
        } else if (cmd.action == "launch") {
            if (cmd.index >= 0 && static_cast<std::size_t>(cmd.index) < m_games.size()) {
                LaunchGame(m_games[static_cast<std::size_t>(cmd.index)].path);
            }
        }
    }
}

// -----------------------------------------------------------------------------
// Screens

void Shell::PauseEmulation() {
    // The shell owns the gamepad from now on: release whatever the Saturn was holding
    m_context.inputContext.ResetAllGamepadInputs();
    if (!m_context.paused) {
        m_context.EnqueueEvent(app::events::emu::SetPaused(true));
        m_pausedByShell = true;
    }
}

void Shell::ShowHome() {
    m_screen = Screen::Home;
    m_overlay.CloseAll();
    m_focusWindow = true;
    m_home.RequestFocus();
    m_starfield.Warp();
    m_music.SetPlaying(m_config.musicEnabled);
    PauseEmulation();
}

void Shell::ShowMainMenu() {
    m_home.ShowSpheres();
    ShowHome();
}

void Shell::ShowGameLibrary() {
    m_home.ShowLibrary();
    ShowHome();
}

void Shell::OpenPause() {
    m_screen = Screen::Paused;
    PauseEmulation();
    m_overlay.CloseAll();
    m_overlay.Push(BuildPauseScreen());
}

void Shell::EnterGame() {
    m_screen = Screen::InGame;
    m_sessionStarted = true;
    m_gameEnteredTime = m_time;
    m_launchingDisc = false;
    m_launchingTitle.clear();
    m_overlay.CloseAll();
    m_music.SetPlaying(false);

    // The button that confirmed the choice is still down; make sure the Saturn does not see a stale press
    m_context.inputContext.ResetAllGamepadInputs();

    // Always unpause when explicitly entering the game from the shell, even if m_pausedByShell fell out of sync
    // across startup or screen transitions.
    if (m_pausedByShell || m_context.paused) {
        m_context.EnqueueEvent(app::events::emu::SetPaused(false));
        m_pausedByShell = false;
    }
}

void Shell::StartBiosSetup() {
    m_context.serviceLocator.GetRequired<app::services::WindowManagerService>().SettingsWindow().Open = false;
    m_context.EnqueueEvent(app::events::emu::EjectDisc());
    m_context.EnqueueEvent(app::events::emu::HardReset());
    m_marquee.Post("Booting Saturn BIOS. Finish setup, then press View to load a game.");
    m_context.DisplayMessage("Saturn BIOS booting. Finish setup, then press View to load a game.");

    // The user explicitly asked to boot BIOS, even if startup or the previous screen left the emulator paused.
    m_context.EnqueueEvent(app::events::emu::SetPaused(false));
    m_pausedByShell = false;
    EnterGame();
}

void Shell::SetMode(UIMode mode) {
    if (m_config.mode == mode) {
        return;
    }
    m_config.mode = mode;
    SaveConfig();
    devlog::info<grp::shell>("Switched to the {} interface", mode == UIMode::Shell ? "shell" : "desktop");
}

void Shell::SaveConfig() const {
    if (m_configPath.empty()) {
        return;
    }
    if (!m_config.Save(m_configPath)) {
        devlog::warn<grp::shell>("Could not save {}", m_configPath);
    }
}

void Shell::ResetAllSavedData() {
    // Stop any background library scan before deleting files in the profile
    m_library.reset();

    const auto clearDirectoryContents = [](const std::filesystem::path &dir) {
        std::error_code ec;
        if (!std::filesystem::exists(dir, ec)) {
            return;
        }
        for (const auto &entry : std::filesystem::directory_iterator(dir, ec)) {
            std::error_code removeEc;
            std::filesystem::remove_all(entry.path(), removeEc);
        }
    };

    clearDirectoryContents(m_context.profile.GetPath(app::ProfilePath::PersistentState));
    clearDirectoryContents(m_context.profile.GetPath(app::ProfilePath::SaveStates));
    clearDirectoryContents(m_context.profile.GetPath(app::ProfilePath::BackupMemory));

    std::error_code folderEc;
    m_context.profile.CreateFolders(folderEc);

    auto &settings = m_context.serviceLocator.GetRequired<app::Settings>();
    settings.ResetToDefaults();
    settings.Save();

    m_config = ShellConfig{};
    SaveConfig();
    m_music.SetVolume(m_config.musicVolume);

    {
        std::unique_lock lock{m_context.locks.disc};
        m_context.state.recentDiscs.clear();
    }

    m_library = std::make_unique<GameLibrary>(m_context.profile.GetPath(app::ProfilePath::PersistentState) /
                                              "shell_library.toml");
    m_library->LoadCache();
    m_libraryVersion = 0;
    m_games.clear();
    m_recent.clear();
    if (m_covers != nullptr) {
        m_covers->Clear();
    }

    m_sessionStarted = false;
    auto &romService = m_context.serviceLocator.GetRequired<app::services::ROMService>();
    romService.ScanIPLROMs();
    if (!romService.LoadIPLROM().succeeded) {
        m_context.iplRomPath.clear();
    }
    m_context.EnqueueEvent(app::events::emu::EjectDisc());
    m_context.EnqueueEvent(app::events::emu::FactoryReset());

    ShowMainMenu();
    m_marquee.Post("All saved data reset to initial state");
}

// -----------------------------------------------------------------------------
// Actions

void Shell::HandleHomeAction(const HomeResult &result) {
    switch (result.action) {
    case HomeAction::None: break;
    case HomeAction::BrowseGames: m_starfield.Warp(); break;
    case HomeAction::Start:
        m_music.PlaySfx(Sfx::Select);
        EnterGame();
        break;
    case HomeAction::LoadDisc: OpenLoadDisc(); break;
    case HomeAction::LaunchGame:
        m_music.PlaySfx(Sfx::Select);
        LaunchGame(result.game);
        break;
    case HomeAction::AddFolder: OpenFolderPicker(); break;
    case HomeAction::Rescan: StartLibraryScan(); break;
    case HomeAction::SelectBios: OpenBiosPicker(); break;
    case HomeAction::RescanBios: RescanBios(); break;
    case HomeAction::CompleteWizard:
        m_config.wizardCompleted = true;
        SaveConfig();
        m_starfield.Warp();
        ShowMainMenu();
        break;
    case HomeAction::Settings: m_overlay.Push(BuildSettingsScreen()); break;
    case HomeAction::Desktop: SwitchToDesktop(); break;
    case HomeAction::Quit: Quit(); break;
    }
}

void Shell::LaunchGame(const std::filesystem::path &path) {
    if (m_launchingDisc) {
        return;
    }
    if (m_context.iplRomPath.empty()) {
        m_marquee.Post("Select a Saturn BIOS before launching a game");
        devlog::warn<grp::shell>("Cannot launch {}: no IPL ROM configured", path);
        return;
    }

    // Resolve a friendly display title for the loading banner
    std::string title = ToUtf8(path.stem());
    for (const GameEntry &game : m_games) {
        if (game.path == path) {
            if (m_covers != nullptr) {
                const std::string displayTitle = m_covers->FindDisplayTitle(game);
                if (!displayTitle.empty()) {
                    title = displayTitle;
                    break;
                }
            }
            if (!game.title.empty()) {
                title = game.title;
            }
            break;
        }
    }

    // The shell switches to the game once the emulator thread reports the disc as loaded
    m_overlay.CloseAll();
    m_launchingDisc = true;
    m_launchingTitle = title;
    m_launchingStartTime = m_time;
    devlog::info<grp::shell>("Launching disc: {} ({})", title, path);
    m_marquee.Post("Loading " + title);
    m_context.EnqueueEvent(app::events::emu::LoadDisc(path));
}

void Shell::ProcessDiscLoadFailure() {
    std::optional<std::string> failedDetail;
    {
        std::scoped_lock lock{m_discLoadErrorMutex};
        failedDetail.swap(m_pendingDiscLoadError);
    }
    if (!failedDetail) {
        return;
    }

    const std::string label = !m_launchingTitle.empty() ? m_launchingTitle : *failedDetail;
    m_launchingDisc = false;
    m_launchingTitle.clear();
    m_focusWindow = true;
    m_marquee.Post("Could not load " + label);
    devlog::warn<grp::shell>("Disc launch failed for {}", label);
}

void Shell::OpenFilePicker(FilePickerMode mode, std::filesystem::path initialDir) {
    m_pickerMode = mode;
    m_pickerDir = std::move(initialDir);
    StartPickerLoad(m_pickerDir);
    m_overlay.Push(BuildFilePickerScreen());
}

void Shell::StartPickerLoad(std::filesystem::path directory) {
    auto state = std::make_shared<PickerLoadState>();
    m_pickerLoad = state;
    m_pickerEntries.clear();
    m_pickerLoading = true;
    m_pickerReadFailed = false;

    // The worker owns its shared result, so closing the picker never makes the UI thread wait for slow removable media.
    std::thread([state = std::move(state), directory = std::move(directory)] {
        std::vector<fs::DirectoryEntry> entries;
        bool succeeded = true;
        if (directory.empty()) {
            for (const std::filesystem::path &drive : fs::ListDrives()) {
                entries.push_back({.path = drive, .isDirectory = true});
            }
        } else {
            succeeded = fs::ListDirectory(directory, entries);
            std::sort(entries.begin(), entries.end(), [](const fs::DirectoryEntry &a, const fs::DirectoryEntry &b) {
                if (a.isDirectory != b.isDirectory) {
                    return a.isDirectory;
                }
                return a.path.filename().native() < b.path.filename().native();
            });
        }

        std::scoped_lock lock{state->mutex};
        state->entries = std::move(entries);
        state->succeeded = succeeded;
        state->complete = true;
    }).detach();
}

void Shell::ProcessPickerLoad() {
    const std::shared_ptr<PickerLoadState> state = m_pickerLoad;
    if (!state) {
        return;
    }

    {
        std::scoped_lock lock{state->mutex};
        if (!state->complete) {
            return;
        }
        m_pickerEntries = std::move(state->entries);
        m_pickerReadFailed = !state->succeeded;
    }
    m_pickerLoad.reset();
    m_pickerLoading = false;

    const std::string_view expectedTitle = m_pickerMode == FilePickerMode::Disc   ? "LOAD DISC IMAGE"
                                           : m_pickerMode == FilePickerMode::Bios ? "SELECT SATURN BIOS (IPL ROM)"
                                                                                  : "SELECT GAMES LIBRARY FOLDER";
    if (m_overlay.TopScreenTitle() == expectedTitle) {
        m_overlay.Replace(BuildFilePickerScreen(), true);
    }
}

void Shell::OpenLoadDisc() {
    // Reopening the menu while the drive is still being opened must not allow a second request, nor start a scan that
    // would wait for the first one
    if (!m_opticalBooting) {
        m_opticalStatusMessage.clear();
        m_opticalStatusIsError = false;
        StartOpticalDriveScan();
    }
    m_overlay.Push(BuildLoadDiscScreen());
}

void Shell::OpenDiscImagePicker() {
    // Open the custom shell file picker starting in the first library folder (or the drives root)
    const std::filesystem::path startDir =
        !m_config.libraryFolders.empty() ? m_config.libraryFolders.front() : std::filesystem::path{};
    OpenFilePicker(FilePickerMode::Disc, startDir);
}

void Shell::StartOpticalDriveScan() {
#if Ymir_FF_HOST_CD_DRIVES
    auto state = std::make_shared<OpticalScanState>();
    m_opticalScan = state;
    m_opticalScanning = true;

    // Snapshot any drive already held open by the Saturn so the probe does not steal or close its active handle.
    std::string activeDrivePath;
    ymir::media::DriveState activeDriveState = ymir::media::DriveState::Unknown;
    {
        std::unique_lock lock{m_context.locks.disc};
        activeDrivePath = ToUtf8(m_context.state.loadedDiscDrivePath);
        if (!activeDrivePath.empty()) {
            activeDriveState = m_context.saturn.GetCDInterface().GetDriveState();
        }
    }

    std::thread([state = std::move(state), activeDrivePath = std::move(activeDrivePath), activeDriveState] {
        std::vector<OpticalDriveEntry> entries;
        const auto drives = ymir::media::host::EnumerateHostCDDrives();
        for (const auto &info : drives) {
            OpticalDriveEntry entry{};
            entry.path = info.path;
            entry.displayName = info.GetDisplayPath();
            if (!activeDrivePath.empty() &&
                (info.path == activeDrivePath || entry.displayName == activeDrivePath)) {
                entry.state = activeDriveState;
            } else {
                const ymir::media::host::DeviceHandle handle = ymir::media::host::OpenCDDrive(info.path);
                if (handle != ymir::media::host::kInvalidDeviceHandle) {
                    entry.state = ymir::media::host::PollDriveState(handle);
                    ymir::media::host::CloseDeviceHandle(handle);
                } else {
                    entry.state = ymir::media::DriveState::Unknown;
                }
            }
            entries.push_back(std::move(entry));
        }

        std::scoped_lock lock{state->mutex};
        state->drives = std::move(entries);
        state->complete = true;
    }).detach();
#else
    m_opticalDrives.clear();
    m_opticalScanning = false;
#endif
}

void Shell::ProcessOpticalDriveScan() {
    const std::shared_ptr<OpticalScanState> state = m_opticalScan;
    if (!state) {
        return;
    }

    {
        std::scoped_lock lock{state->mutex};
        if (!state->complete) {
            return;
        }
        m_opticalDrives = std::move(state->drives);
    }
    m_opticalScan.reset();
    m_opticalScanning = false;

    if (m_overlay.TopScreenTitle() == "LOAD DISC") {
        m_overlay.Replace(BuildLoadDiscScreen(), false);
    }
}

void Shell::ProcessOpticalDriveResult() {
    std::optional<PendingHostDriveResult> result;
    {
        std::scoped_lock lock{m_opticalResultMutex};
        result.swap(m_pendingHostDriveResult);
    }
    if (!result) {
        return;
    }

    m_opticalBooting = false;
    switch (result->status) {
    case HostDriveStatus::Booted:
        m_opticalStatusMessage.clear();
        m_opticalStatusIsError = false;
        m_marquee.Post(result->detail.empty() ? std::string{"Booting CD from optical drive"}
                                              : ("Booting " + result->detail + " from optical drive"));
        return;
    case HostDriveStatus::NoDisc:
        m_opticalStatusMessage = result->detail;
        m_opticalStatusIsError = true;
        for (auto &drive : m_opticalDrives) {
            drive.state = ymir::media::DriveState::NoDisc;
        }
        m_marquee.Post("No disc in optical drive");
        break;
    case HostDriveStatus::OpenFailed:
        m_opticalStatusMessage = result->detail;
        m_opticalStatusIsError = true;
        m_marquee.Post("Could not open optical drive");
        break;
    }

    if (m_overlay.TopScreenTitle() == "LOAD DISC") {
        m_overlay.Replace(BuildLoadDiscScreen(), false);
    }
}

void Shell::ProcessDetectedDisc() {
#if Ymir_FF_HOST_CD_DRIVES
    // Leave the drive to the emulator while a game is open or about to be
    m_discWatcher.SetEnabled(m_screen == Screen::Home && !m_opticalBooting && !m_launchingDisc);

    if (!m_discWatcher.TakeChange(m_detectedDisc)) {
        return;
    }

    ymir::media::DriveState state = ymir::media::DriveState::MediaPresent;
    switch (m_detectedDisc.kind) {
    case DetectedDisc::Kind::None: state = ymir::media::DriveState::NoDisc; break;
    case DetectedDisc::Kind::Saturn: {
        const std::string areas = DiscAreasToString(m_detectedDisc.areas);
        devlog::info<grp::shell>("Disc detected in the optical drive: {} [{}]", m_detectedDisc.title, areas);
        m_marquee.Post(areas.empty() ? "Disc detected: " + m_detectedDisc.title
                                     : fmt::format("Disc detected: {} ({})", m_detectedDisc.title, areas));
        break;
    }
    case DetectedDisc::Kind::NotSaturn:
        devlog::info<grp::shell>("The disc in the optical drive is not a Saturn disc");
        m_marquee.Post("The disc in the drive is not a Sega Saturn disc");
        break;
    }

    if (m_opticalDrives.size() == 1) {
        m_opticalDrives.front().state = state;
    }
    if (!m_opticalBooting && state == ymir::media::DriveState::MediaPresent) {
        m_opticalStatusMessage.clear(); // an earlier "no disc" error no longer applies
        m_opticalStatusIsError = false;
    }
    if (m_overlay.TopScreenTitle() == "LOAD DISC") {
        m_overlay.Replace(BuildLoadDiscScreen(), false);
    }
#endif
}

void Shell::BootPhysicalDisc(const std::string &drivePath, const std::string &displayName) {
    if (m_opticalBooting) {
        return;
    }
    if (m_context.iplRomPath.empty()) {
        m_opticalStatusMessage = "A Sega Saturn BIOS (IPL ROM) is required before booting a physical disc.";
        m_opticalStatusIsError = true;
        m_marquee.Post("Select a Saturn BIOS before booting a disc");
        if (m_overlay.TopScreenTitle() == "LOAD DISC") {
            m_overlay.Replace(BuildLoadDiscScreen(), false);
        }
        return;
    }

    m_music.PlaySfx(Sfx::Select);
    m_opticalBooting = true;
    m_opticalStatusMessage =
        displayName.empty() ? "Opening optical drive and reading disc..."
                            : ("Opening " + displayName + " and checking disc...");
    m_opticalStatusIsError = false;
    m_marquee.Post("Checking optical drive...");
    m_context.EnqueueEvent(app::events::emu::OpenHostDevice(drivePath));

    if (m_overlay.TopScreenTitle() == "LOAD DISC") {
        m_overlay.Replace(BuildLoadDiscScreen(), false);
    }
}

void Shell::OpenBiosPicker() {
    // Open the custom shell file picker at the drives & shortcuts view so the user can browse USB or LocalState
    OpenFilePicker(FilePickerMode::Bios, {});
}

void Shell::ProcessPickedBios() {
    std::optional<std::filesystem::path> picked;
    {
        std::scoped_lock lock{m_pickMutex};
        picked.swap(m_pickedBios);
    }
    if (!picked) {
        return;
    }

    // Copy the picked BIOS into <profile>/roms/ipl/ when chosen from an external drive so it stays in LocalState
    std::filesystem::path targetPath = *picked;
    const std::filesystem::path iplDir = m_context.profile.GetPath(app::ProfilePath::IPLROMImages);
    if (!iplDir.empty() && !picked->filename().empty()) {
        const std::filesystem::path localCopy = iplDir / picked->filename();
        std::error_code ec{};
        if (!std::filesystem::equivalent(*picked, localCopy, ec)) {
            if (fs::CopyFileTo(*picked, localCopy, 4ull * 1024 * 1024)) {
                targetPath = localCopy;
            }
        }
    }

    // Validate the file, make it the configured IPL ROM, load it and restart the Saturn with it
    const ::util::ROMLoadResult result = ::util::LoadIPLROM(targetPath, *m_context.saturn.instance);
    if (!result.succeeded) {
        m_marquee.Post("Invalid BIOS file: " + ToUtf8(targetPath.filename()));
        m_context.serviceLocator.GetRequired<app::services::WindowManagerService>().OpenSimpleErrorModal(
            fmt::format("The file {} is not a valid IPL ROM: {}", targetPath, result.errorMessage));
        return;
    }

    auto &settings = m_context.serviceLocator.GetRequired<app::Settings>();
    settings.system.ipl.overrideImage = true;
    settings.system.ipl.path = targetPath;
    settings.MakeDirty();
    auto &romService = m_context.serviceLocator.GetRequired<app::services::ROMService>();
    romService.ScanIPLROMs();
    const ::util::ROMLoadResult configured = romService.LoadIPLROM();
    if (!configured.succeeded) {
        m_context.serviceLocator.GetRequired<app::services::WindowManagerService>().OpenSimpleErrorModal(
            fmt::format("Could not load the selected BIOS: {}", configured.errorMessage));
        return;
    }
    StartBiosSetup();
}

void Shell::RescanBios() {
    auto &romService = m_context.serviceLocator.GetRequired<app::services::ROMService>();
    romService.ScanIPLROMs();
    if (romService.LoadIPLROM().succeeded) {
        StartBiosSetup();
    } else {
        m_marquee.Post("No IPL ROM found in ROMs folder");
        m_context.DisplayMessage("No IPL ROM found");
    }
}

void Shell::OpenFolderPicker() {
    OpenFilePicker(FilePickerMode::Folder, {});
}

void Shell::ProcessPickedFolder() {
    std::optional<std::filesystem::path> picked;
    {
        std::scoped_lock lock{m_pickMutex};
        picked.swap(m_pickedFolder);
    }
    if (!picked) {
        return;
    }
    if (std::find(m_config.libraryFolders.begin(), m_config.libraryFolders.end(), *picked) ==
        m_config.libraryFolders.end()) {
        m_config.libraryFolders.push_back(*picked);
        SaveConfig();
    }
    m_marquee.Post("Library folder added: " + ToUtf8(*picked));
    StartLibraryScan();
}

void Shell::StartLibraryScan() {
    if (m_config.libraryFolders.empty()) {
        // Nothing to scan yet: ask for a folder first
        OpenFolderPicker();
        return;
    }
    if (m_library != nullptr && !m_library->Scanning()) {
        m_marquee.Post("Scanning the game library...");
        m_library->StartScan(m_config.libraryFolders);
    }
}

void Shell::SwitchToDesktop() {
    // The desktop interface shows the Saturn screen right away, so let it run
    m_overlay.CloseAll();
    if (m_pausedByShell) {
        m_context.EnqueueEvent(app::events::emu::SetPaused(false));
        m_pausedByShell = false;
    }
    m_context.inputContext.ResetAllGamepadInputs();
    m_music.SetPlaying(false);
    m_screen = Screen::Home;
    SetMode(UIMode::Desktop);
}

void Shell::Quit() {
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
}

// -----------------------------------------------------------------------------
// Per-frame

DrawContext Shell::MakeContext(ImDrawList *drawList) {
    auto &graphics = m_context.serviceLocator.GetRequired<app::services::GraphicsService>();
    return DrawContext{drawList, m_layout, m_theme, graphics, m_shapes, m_time, ImGui::GetIO().DeltaTime};
}

void Shell::RefreshLibrary() {
    if (m_library == nullptr) {
        return;
    }
    if (m_library->Version() != m_libraryVersion) {
        m_libraryVersion = m_library->Version();
        m_games = m_library->Games();
        if (m_covers != nullptr && !m_games.empty()) {
            m_covers->PrefetchGames(m_games);
        }
    }
    const bool scanning = m_library->Scanning();
    if (m_wasScanning && !scanning) {
        m_marquee.Post(fmt::format("Library ready: {} games", m_games.size()));
    }
    m_wasScanning = scanning;

    // Recent discs, newest first, with the library's title when the disc is known. The list is updated by the
    // emulator thread when a disc loads, hence the lock. Skip the refresh if it is busy, for instance opening the
    // optical drive, which can take many seconds
    std::unique_lock lock{m_context.locks.disc, std::try_to_lock};
    if (!lock.owns_lock()) {
        return;
    }
    m_recent.clear();
    for (const std::filesystem::path &path : m_context.state.recentDiscs) {
        auto it =
            std::find_if(m_games.begin(), m_games.end(), [&](const GameEntry &game) { return game.path == path; });
        if (it != m_games.end()) {
            m_recent.push_back(*it);
        } else {
            GameEntry entry{};
            entry.path = path;
            entry.title = ToUtf8(path.stem());
            m_recent.push_back(std::move(entry));
        }
    }
}

HomeModel Shell::BuildHomeModel(bool inputEnabled) {
    HomeModel model{};
    model.biosMissing = m_context.iplRomPath.empty();
    model.showWizard = model.biosMissing || !m_config.wizardCompleted;
    model.sessionActive = m_sessionStarted;
    model.biosName = model.biosMissing ? std::string{} : ToUtf8(m_context.iplRomPath.filename());
    model.iplFolder = fmt::format("{}", m_context.profile.GetPath(app::ProfilePath::IPLROMImages));
    model.folderCount = m_config.libraryFolders.size();
    model.games = &m_games;
    model.recent = &m_recent;
    model.scanning = m_library != nullptr && m_library->Scanning();
    model.scanProgress = m_library != nullptr ? m_library->ScanProgress() : 0;
    model.inputEnabled = inputEnabled;
    model.covers = m_covers.get();

    // The emulator thread holds this lock while it opens the optical drive, which can take many seconds. Keep the last
    // known title instead of freezing the interface.
    if (std::unique_lock lock{m_context.locks.disc, std::try_to_lock}; lock.owns_lock()) {
        m_homeDiscTitle.clear();
        const ymir::media::CDInterface &cdif = m_context.saturn.GetCDInterface();
        if (cdif.HasDisc()) {
            const ymir::media::SaturnHeader &header = cdif.GetDiscHeader();
            m_homeDiscTitle = header.gameTitle.empty() ? std::string{"Unnamed game"}
                                                       : ::util::TranslateSaturnString(header.gameTitle);
        }
    }
    model.discTitle = m_homeDiscTitle;
    return model;
}

void Shell::Draw() {
    // Runs in every mode so a fade out that started before switching to the desktop interface still completes
    m_music.Update();

    if (m_initialized) {
        ProcessRemoteCommands();
    }

    if (!IsActive() || !m_initialized) {
        // A disc loaded from the desktop interface must not throw the shell into the game the next time it is
        // shown
        m_discLoaded = false;
        return;
    }

    const ImGuiIO &io = ImGui::GetIO();
    m_time += io.DeltaTime;
    m_layout.Update(io.DisplaySize.x, io.DisplaySize.y, m_config.safeArea);

    if (m_discLoaded.exchange(false)) {
        EnterGame();
    }
    if (m_screen != Screen::InGame) {
        if (const auto warmDisc = platform::uwp::TakePendingProtocolDisc(); !warmDisc.empty()) {
            LaunchGame(warmDisc);
        }
    }
    ProcessDiscLoadFailure();
    ProcessPickedBios();
    ProcessPickedFolder();
    ProcessPickerLoad();
    ProcessOpticalDriveScan();
    ProcessOpticalDriveResult();
    ProcessDetectedDisc();
    if (m_pendingProbeRescan.exchange(false, std::memory_order_acq_rel)) {
        StartLibraryScan();
    }
    RefreshLibrary();

    switch (m_screen) {
    case Screen::InGame:
        m_lastFocusId = 0;
        DrawInGameHint();
        break;
    case Screen::Paused: DrawPaused(); break;
    case Screen::Home:
        m_starfield.Update(io.DeltaTime);
        DrawHome();
        break;
    }

    if (m_screen != Screen::InGame) {
        const ImGuiID focusId = ImGui::GetFocusID();
        if (focusId != 0 && m_lastFocusId != 0 && focusId != m_lastFocusId && m_time - m_lastScrollSfxTime > 0.08) {
            m_music.PlaySfx(Sfx::Scroll);
            m_lastScrollSfxTime = m_time;
        }
        m_lastFocusId = focusId;
    }
}

void Shell::DrawHome() {
    // Closing an overlay gives the focus back to the shell window
    const bool overlayOpen = m_overlay.IsOpen();
    if (m_overlayWasOpen && !overlayOpen) {
        m_focusWindow = true;
    }
    m_overlayWasOpen = overlayOpen;

    // If nothing has the focus (for instance after a desktop window opened from the shell was closed), take it back
    // so the gamepad navigation keeps working
    if (!overlayOpen && !ImGui::IsWindowFocused(ImGuiFocusedFlags_AnyWindow)) {
        m_focusWindow = true;
    }

    const Rect display = m_layout.Display();
    ImGui::SetNextWindowPos(ToImVec2(display.pos));
    ImGui::SetNextWindowSize(ToImVec2(display.size));
    if (m_focusWindow && !overlayOpen) {
        ImGui::SetNextWindowFocus();
        m_home.RequestFocus();
        m_focusWindow = false;
    }

    // The widgets draw their own focus effect, so ImGui's rectangular navigation cursor is hidden
    ImGui::PushStyleColor(ImGuiCol_NavCursor, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

    constexpr ImGuiWindowFlags kFlags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                        ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse |
                                        ImGuiWindowFlags_NoDocking;

    HomeResult result{};
    bool windowFocused = false;
    std::vector<ButtonHint> legend;
    if (ImGui::Begin("##ymir_shell", nullptr, kFlags)) {
        windowFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
        const DrawContext ctx = MakeContext(ImGui::GetWindowDrawList());
        const HomeModel model = BuildHomeModel(windowFocused && !overlayOpen && !m_launchingDisc);
        UpdateMarquee(ctx, model);
        if (m_covers != nullptr) {
            m_covers->BeginFrame();
        }

        // Back to front: the sky, the bottom and top dashboards, the audio-reactive cubes on the pods, the home
        // screen contents (spheres, wizard or library + game details card) in front of the bottom dashboard, and the
        // legend/version/scanline finish over everything
        DrawSpaceBackground(ctx, m_starfield, m_starScratch);
        DrawBottomDashboard(ctx);
        DrawCubes(ctx);
        DrawTopDashboard(ctx, m_marquee);
        result = m_home.Draw(ctx, model);
        DrawVersionLabel(ctx, kVersionText);
        if (!overlayOpen && !m_launchingDisc) {
            legend = m_home.Legend(model);
            DrawLegend(ctx, legend);
        }
        if (m_config.scanlines) {
            DrawScanlines(ctx);
        }
    }
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    if (m_launchingDisc) {
        DrawLoadingBanner(MakeContext(ImGui::GetForegroundDrawList()));
        return;
    }

    // Overlays (settings...) over the home screen, with their own legend on top of the dimmed screen
    if (overlayOpen) {
        m_overlay.Draw(MakeContext(nullptr), true);
        const std::vector<ButtonHint> overlayLegend = m_overlay.Legend();
        DrawLegend(MakeContext(ImGui::GetForegroundDrawList()), overlayLegend);
        return;
    }

    // B goes back to the game from the sphere menu. Only while the shell window has the focus, so B still closes a
    // desktop window or dialog opened on top of the shell
    if (result.action == HomeAction::None && windowFocused && m_sessionStarted && !m_home.InLibraryView() &&
        ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false)) {
        result.action = HomeAction::Start;
    }

    HandleHomeAction(result);
}

void Shell::DrawLoadingBanner(const DrawContext &ctx) {
    const Rect display = ctx.layout.Display();
    ImDrawList *dl = ctx.drawList;
    dl->AddRectFilled(ToImVec2(display.pos),
                      ImVec2(display.pos.x + display.size.x, display.pos.y + display.size.y),
                      IM_COL32(2, 6, 16, 175));

    const Rect panel{ctx.layout.CanvasPoint({520.0f, 410.0f}),
                     {ctx.layout.Scale(880.0f), ctx.layout.Scale(230.0f)}};
    const ImVec2 p0 = ToImVec2(panel.pos);
    const ImVec2 p1(panel.pos.x + panel.size.x, panel.pos.y + panel.size.y);
    const float rounding = ctx.layout.Scale(14.0f);
    const float line = std::max(1.5f, ctx.layout.Scale(2.0f));
    const float pulse = 0.65f + 0.35f * std::sin(static_cast<float>(m_time - m_launchingStartTime) * 6.0f);

    dl->AddRectFilled(p0, p1, IM_COL32(6, 18, 42, 240), rounding);
    dl->AddRect(p0, p1, IM_COL32(90, 220, 255, static_cast<int>(220 * pulse)), rounding, 0, line);

    const float centerX = panel.pos.x + panel.size.x * 0.5f;
    DrawDotTextCentered(ctx, {centerX, panel.pos.y + ctx.layout.Scale(46.0f)}, 4.2f, "LOADING DISC",
                        IM_COL32(140, 235, 255, 255));

    ImFont *nerdFont = ctx.theme.GetFont() != nullptr ? ctx.theme.GetFont() : ImGui::GetFont();
    const std::string title = m_launchingTitle.empty() ? std::string{"Sega Saturn Disc"} : m_launchingTitle;
    DrawLabelCentered(ctx, nerdFont, 28.0f, {centerX, panel.pos.y + ctx.layout.Scale(106.0f)},
                      IM_COL32(245, 250, 255, 255), title);

    // Animated indeterminate progress bar
    const float barW = panel.size.x - ctx.layout.Scale(120.0f);
    const float barH = ctx.layout.Scale(10.0f);
    const float barX = centerX - barW * 0.5f;
    const float barY = panel.pos.y + ctx.layout.Scale(148.0f);
    dl->AddRectFilled(ImVec2(barX, barY), ImVec2(barX + barW, barY + barH), IM_COL32(20, 55, 95, 210), barH * 0.5f);
    const float segW = barW * 0.28f;
    const float t = static_cast<float>(std::fmod((m_time - m_launchingStartTime) * 0.85, 1.0));
    const float segX = barX + (barW - segW) * (0.5f - 0.5f * std::cos(t * 6.2831853f));
    dl->AddRectFilled(ImVec2(segX, barY), ImVec2(segX + segW, barY + barH), IM_COL32(95, 230, 255, 255), barH * 0.5f);

    DrawLabelCentered(ctx, nerdFont, 18.0f, {centerX, panel.pos.y + ctx.layout.Scale(192.0f)},
                      IM_COL32(160, 210, 240, 230), "Reading disc image and preparing Sega Saturn...");
}

void Shell::DrawPaused() {
    if (m_launchingDisc) {
        DrawLoadingBanner(MakeContext(ImGui::GetForegroundDrawList()));
        return;
    }
    // The pause menu floats over the frozen game; closing it with B resumes the game
    if (!m_overlay.IsOpen()) {
        EnterGame();
        return;
    }
    m_overlay.Draw(MakeContext(nullptr), true);
    if (m_launchingDisc) {
        DrawLoadingBanner(MakeContext(ImGui::GetForegroundDrawList()));
        return;
    }
    if (!m_overlay.IsOpen() && m_screen == Screen::Paused) {
        EnterGame();
        return;
    }
    const std::vector<ButtonHint> legend = m_overlay.Legend();
    DrawLegend(MakeContext(ImGui::GetForegroundDrawList()), legend);
}

void Shell::DrawInGameHint() {
    const double elapsed = m_time - m_gameEnteredTime;
    if (elapsed >= kInGameHintSeconds) {
        return;
    }

    // Fade out over the last second
    const float alpha = static_cast<float>(std::min(1.0, kInGameHintSeconds - elapsed));
    const DrawContext ctx = MakeContext(ImGui::GetForegroundDrawList());

    const Rect safe = m_layout.SafeArea();
    const Vec2 size{m_layout.Scale(330.0f), m_layout.Scale(64.0f)};
    const Vec2 pos{safe.pos.x + safe.size.x - size.x, safe.pos.y + safe.size.y - size.y};
    ctx.drawList->AddRectFilled(ToImVec2(pos), ImVec2(pos.x + size.x, pos.y + size.y),
                                IM_COL32(10, 16, 36, static_cast<int>(200 * alpha)), m_layout.Scale(32.0f));
    DrawGlyph(ctx, Glyph::View, {pos.x + m_layout.Scale(62.0f), pos.y + size.y * 0.5f}, 18.0f);
    const Vec2 textSize = MeasureDotText(ctx, 3.4f, "Ymir menu");
    DrawDotText(ctx, {pos.x + m_layout.Scale(118.0f), pos.y + (size.y - textSize.y) * 0.5f}, 3.4f, "Ymir menu",
                IM_COL32(220, 230, 255, static_cast<int>(255 * alpha)));
}

void Shell::DrawCubes(const DrawContext &ctx) {
    // Pastel green on the left, pastel red on the right, each following its own channel of the music
    constexpr ImU32 kLeftColor = IM_COL32(168, 230, 176, 255);
    constexpr ImU32 kRightColor = IM_COL32(244, 167, 167, 255);
    const ThemeLayout &anchors = m_theme.GetLayout();
    m_cubes[0].Update(ctx.deltaTime, m_music.Levels(0));
    m_cubes[1].Update(ctx.deltaTime, m_music.Levels(1));
    DrawAudioCube(ctx, anchors.podLeft, m_cubes[0], kLeftColor, 0.0f);
    DrawAudioCube(ctx, anchors.podRight, m_cubes[1], kRightColor, 1.7f);
}

void Shell::UpdateMarquee(const DrawContext &ctx, const HomeModel &model) {
    // A new music track is announced like any other event
    if (std::optional<std::string> track = m_music.TakeTrackChange()) {
        m_marquee.Post("\xE2\x99\xAA " + *track);
    }

    // Messages the app reported since the last frame (resets, disc and BIOS loads...) become marquee events. They
    // are read newest first from the ring buffer and posted oldest first
    {
        std::vector<std::string> fresh;
        std::unique_lock lock{m_context.locks.messages};
        const auto &messages = m_context.messages;
        auto newest = m_lastMessageTime;
        for (std::size_t i = messages.Count(); i > 0; --i) {
            const app::Message *message = messages.Get(i - 1);
            if (message == nullptr || message->timestamp <= m_lastMessageTime) {
                break;
            }
            newest = std::max(newest, message->timestamp);
            fresh.push_back(message->message);
        }
        m_lastMessageTime = newest;
        lock.unlock();
        for (auto it = fresh.rbegin(); it != fresh.rend(); ++it) {
            m_marquee.Post(std::move(*it));
        }
    }

    const std::string tray = model.biosMissing         ? std::string{"No BIOS: choose one below to get started"}
                             : model.discTitle.empty() ? std::string{"No disc inserted"}
                                                       : "Disc: " + model.discTitle;
    // The idle texts are rebuilt when what they describe changes: the tray, the library size or the music
    const std::string inserted =
        m_detectedDisc.kind == DetectedDisc::Kind::Saturn && m_detectedDisc.title != model.discTitle
            ? "In the drive: " + m_detectedDisc.title
            : std::string{};
    const std::string idleKey = fmt::format("{}|{}|{}|{}", tray, inserted, m_games.size(), m_music.TrackCount());
    if (idleKey != m_idleTray) {
        m_idleTray = idleKey;
        std::vector<std::string> idle{tray};
        if (!inserted.empty()) {
            if (model.discTitle.empty() && !model.biosMissing) {
                idle.clear(); // "No disc inserted" would contradict it
            }
            idle.push_back(inserted);
        }
        if (m_games.empty()) {
            idle.emplace_back("Press X to add the folder with your disc images");
        } else {
            idle.push_back(fmt::format("{} games in your library", m_games.size()));
        }
        if (m_music.TrackCount() == 0) {
            idle.emplace_back("Copy music files to the music folder of your profile for background music");
        }
        idle.emplace_back("Press View in game to open the menu");
        m_marquee.SetIdleTexts(std::move(idle));
    }

    // The marquee is measured in LCD dot columns and moves a whole column at a time
    constexpr float kColumnsPerSecond = 22.0f;
    m_marquee.Update(ctx.deltaTime, static_cast<float>(MarqueeColumns(ctx)), kColumnsPerSecond,
                     [](std::string_view text) { return static_cast<float>(dotmatrix::TextColumns(text)); });
}

} // namespace platform::uwp::shell
