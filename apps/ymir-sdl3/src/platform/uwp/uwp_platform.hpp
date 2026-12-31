#pragma once

/**
@file
@brief UWP (Xbox Dev Mode / Windows) platform integration for the SDL3 frontend.

Only compiled when YMIR_PLATFORM_UWP is set. Implemented with C++/WinRT; callers only need standard and SDL types.
*/

#include <SDL3/SDL_dialog.h>

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace platform::uwp {

/// @brief Name of the folder that users create at the root of a drive to store the Ymir profile there.
inline constexpr const char *kExternalProfileFolderName = "Ymir";

/// @brief Looks for a writable `<drive>:\Ymir` folder on drives D: to Z: (e.g. a USB drive on Xbox).
/// The folder must already exist; creating it is how users opt into storing the profile outside of LocalState.
/// @return the path to the external profile folder, or an empty path if none was found
std::filesystem::path FindExternalProfilePath();

/// @brief Redirects stdout and stderr (where Ymir's development log is printed) to `ymir-uwp.log` in the
/// app's LocalState folder, since UWP apps have no console.
///
/// The output is also mirrored to the debugger through `OutputDebugStringA`, so that the log shows up in the
/// Visual Studio Output window while debugging and can be copied straight out of there. Mirroring is skipped
/// when no debugger is attached, in which case the writes only go to the file.
///
/// @return the path to the log file, or an empty path if the redirection failed
std::filesystem::path RedirectStdioToLogFile();

/// @brief Flushes stdout/stderr, closes the redirection pipe and waits for the log pump thread to write everything
/// that is still in flight to the log file. Call it right before `main()` returns; anything printed afterwards is
/// lost. Safe to call when the redirection failed or was never set up.
void ShutdownLogRedirect();

/// @brief Writes a diagnostic line straight to the log file and to the debugger.
///
/// Unlike the development log, which travels through the redirection pipe and the pump thread, this writes
/// synchronously from the calling thread, so the line survives a crash right after the call. It is what the
/// temporary startup traces use, and it works when the app is launched from the tile (no debugger attached), where
/// `OutputDebugStringA` alone goes nowhere. A trailing newline is appended if missing. Before
/// `RedirectStdioToLogFile()` and after `ShutdownLogRedirect()` the line only goes to the debugger.
/// @param[in] message the line to write
void Trace(std::string_view message);

/// @brief Makes the app use the whole CoreWindow instead of the TV-safe area on Xbox, which would otherwise leave
/// black borders around the screen. Must be called from the UI thread after the CoreWindow is created (any time
/// inside `main()` on UWP).
void UseFullCoreWindowBounds();

/// @brief Shows a WinRT file or folder picker. Replaces `SDL_ShowFileDialogWithProperties`, which SDL3-uwp does not
/// implement in its CMake build.
///
/// Must be called from the UI thread (the thread that runs `main()` on UWP). Returns immediately; `callback` is
/// invoked later with the same semantics as SDL's dialog callbacks: a null-terminated list of UTF-8 paths, an empty
/// list if the user cancelled, or `nullptr` on error.
///
/// @param[in] type the dialog type
/// @param[in] callback the function to invoke with the selected paths
/// @param[in] userdata the user data pointer to pass to `callback`
/// @param[in] filters the file type filters (ignored for folder dialogs)
/// @param[in] numFilters the number of entries in `filters`
/// @param[in] allowMany whether multiple files can be selected (open file dialogs only)
void ShowFileDialog(SDL_FileDialogType type, SDL_DialogFileCallback callback, void *userdata,
                    const SDL_DialogFileFilter *filters, int numFilters, bool allowMany);

/// @brief Returns the most recent lines captured from stdout/stderr and `Trace()` (oldest first).
std::vector<std::string> GetRecentLogLines(std::size_t maxLines = 200);

/// @brief Returns the console/host's local IPv4 addresses (for displaying the REST diagnostic probe URL).
std::vector<std::string> GetLocalIPv4Addresses();

/// @brief Result of inspecting the UWP URI protocol activation that launched the app.
struct ProtocolActivation {
    std::filesystem::path discPath;
    std::string launchOnExit;
    bool forceExit = false;
};

/// @brief Extracts a disc image path from a UWP protocol `cmd` query value (e.g. `ymir.exe "E:\Games\Game.chd"`).
std::string ParseProtocolCommandLine(std::string_view cmd);

/// @brief Captures cold-start UWP protocol activation via AppInstance::GetActivatedEventArgs() and hooks
/// CoreApplicationView::Activated (warm launches) and CoreApplication::Suspending (Guide Quit return to frontend).
ProtocolActivation InitializeProtocolActivation();

/// @brief Returns true when the app was started via URI protocol with a disc image path.
bool WasLaunchedWithProtocolDisc();

/// @brief Returns true when a frontend `launchOnExit` URI is active.
bool HasLaunchOnExit();

/// @brief Consumes a disc path received from a warm protocol re-activation while the app was already running.
std::filesystem::path TakePendingProtocolDisc();

/// @brief Launches the `launchOnExit` frontend URI (if set), waits briefly for completion, and exits the app.
void ReturnToFrontendOnExit();

} // namespace platform::uwp
