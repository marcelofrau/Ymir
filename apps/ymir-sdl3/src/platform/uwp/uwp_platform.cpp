#include "uwp_platform.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_timer.h>

// C++/WinRT conflicts with the GetCurrentTime macro from the Windows headers
#ifdef GetCurrentTime
    #undef GetCurrentTime
#endif
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Networking.h>
#include <winrt/Windows.Storage.Pickers.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <deque>
#include <fstream>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include <fmt/format.h>

#include <fcntl.h>
#include <io.h>
#include <process.h>
#include <windows.h>

namespace platform::uwp {

using namespace winrt;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage;
using namespace winrt::Windows::Storage::Pickers;

// -----------------------------------------------------------------------------
// Logging

namespace {

/// @brief Size of the pipe that carries the redirected stdout/stderr to the log pump thread.
/// Large enough to absorb a burst of log lines while the pump thread is writing to the file.
constexpr int kPipeBufferSize = 64 * 1024;

/// @brief The thread that drains the redirection pipe into the log file. Joined by ShutdownLogRedirect().
/// Intentionally heap-allocated and never deleted: a joinable std::thread with static storage would call
/// std::terminate() from its destructor if the process exits through a path that skips ShutdownLogRedirect().
std::thread *g_logPumpThread = nullptr;

/// @brief The log file written by the pump thread. Closed by ShutdownLogRedirect().
FILE *g_logFile = nullptr;

/// @brief In-memory ring buffer of recent log lines for the REST diagnostic probe (`/api/logs`).
constexpr std::size_t kMaxLogRingLines = 512;
std::mutex g_logRingMutex;
std::deque<std::string> g_logRing;

void PushLogRingLine(std::string_view text) {
    while (!text.empty() && (text.back() == '\n' || text.back() == '\r')) {
        text.remove_suffix(1);
    }
    if (text.empty()) {
        return;
    }
    std::scoped_lock lk{g_logRingMutex};
    if (g_logRing.size() >= kMaxLogRingLines) {
        g_logRing.pop_front();
    }
    g_logRing.emplace_back(text);
}

/// @brief Formats the current local date and time with millisecond precision (`[YYYY-MM-DD HH:MM:SS.mmm] `).
std::string FormatLogTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    return fmt::format("[{:04d}-{:02d}-{:02d} {:02d}:{:02d}:{:02d}.{:03d}] ", st.wYear, st.wMonth, st.wDay, st.wHour,
                       st.wMinute, st.wSecond, st.wMilliseconds);
}

} // namespace

// -----------------------------------------------------------------------------
// Storage

static bool IsWritableDirectory(const std::filesystem::path &path) {
    std::error_code error{};
    if (!std::filesystem::is_directory(path, error)) {
        return false;
    }

    // Actually write a file: some drives are listed but read-only for the app container (missing ACLs)
    const auto probePath = path / ".ymir-write-probe";
    {
        std::ofstream probe{probePath, std::ios::binary | std::ios::trunc};
        if (!probe) {
            return false;
        }
        probe << "ymir";
        if (!probe) {
            return false;
        }
    }
    std::filesystem::remove(probePath, error);
    return true;
}

std::filesystem::path FindExternalProfilePath() {
    for (char drive = 'D'; drive <= 'Z'; ++drive) {
        const std::filesystem::path candidate = std::string{drive} + ":\\" + kExternalProfileFolderName;
        if (IsWritableDirectory(candidate)) {
            return candidate;
        }
    }
    return {};
}

std::filesystem::path RedirectStdioToLogFile() {
    char *prefPath = SDL_GetPrefPath(Ymir_ORGANIZATION_NAME, Ymir_APP_NAME);
    if (prefPath == nullptr) {
        return {};
    }
    std::string prefPathStr = prefPath;
    SDL_free(prefPath);

    const std::filesystem::path logPath = std::filesystem::path{std::u8string{prefPathStr.begin(), prefPathStr.end()}} /
                                          "ymir-uwp.log";

    FILE *logFile = nullptr;
    if (_wfopen_s(&logFile, logPath.c_str(), L"w") != 0 || logFile == nullptr) {
        OutputDebugStringA("[Ymir boot] RedirectStdioToLogFile: _wfopen_s FAILED\n");
        return {};
    }

    // Temporary diagnostics: prove each step of the redirection independently, so a failure is never silent again.
    std::fputs("[Ymir boot] direct file write OK (before redirect)\n", logFile);
    std::fflush(logFile);
    OutputDebugStringA("[Ymir boot] direct file write OK (before redirect)\n");

    // Redirect stdout and stderr into a pipe instead of straight into the file so that a pump thread can mirror
    // every line to the debugger, which is the only way to read the log from the Visual Studio Output window on
    // UWP. Without this, everything written after the redirection is visible only in the log file.
    //
    // The CRT's _pipe is not available to UWP apps, so the pipe comes from the Win32 API and its ends are
    // wrapped in file descriptors for use with the CRT.
    SECURITY_ATTRIBUTES securityAttributes{.nLength = sizeof(SECURITY_ATTRIBUTES), .lpSecurityDescriptor = nullptr,
                                           .bInheritHandle = FALSE};
    HANDLE pipeReadHandle = nullptr;
    HANDLE pipeWriteHandle = nullptr;
    if (!CreatePipe(&pipeReadHandle, &pipeWriteHandle, &securityAttributes, kPipeBufferSize)) {
        OutputDebugStringA("[Ymir boot] RedirectStdioToLogFile: CreatePipe FAILED\n");
        std::fclose(logFile);
        return {};
    }

    const int pipeRead = _open_osfhandle(reinterpret_cast<intptr_t>(pipeReadHandle), _O_RDONLY | _O_BINARY);
    const int pipeWrite = _open_osfhandle(reinterpret_cast<intptr_t>(pipeWriteHandle), _O_WRONLY | _O_BINARY);
    if (pipeRead == -1 || pipeWrite == -1) {
        OutputDebugStringA("[Ymir boot] RedirectStdioToLogFile: _open_osfhandle FAILED\n");
        if (pipeRead != -1) {
            _close(pipeRead);
        } else {
            CloseHandle(pipeReadHandle);
        }
        if (pipeWrite != -1) {
            _close(pipeWrite);
        } else {
            CloseHandle(pipeWriteHandle);
        }
        std::fclose(logFile);
        return {};
    }

    OutputDebugStringA(fmt::format("[Ymir boot] RedirectStdioToLogFile: fds read={} write={} stdout={} stderr={}\n",
                                   pipeRead, pipeWrite, _fileno(stdout), _fileno(stderr))
                           .c_str());

    if (_dup2(pipeWrite, _fileno(stdout)) != 0 || _dup2(pipeWrite, _fileno(stderr)) != 0) {
        OutputDebugStringA("[Ymir boot] RedirectStdioToLogFile: _dup2 FAILED\n");
        _close(pipeRead);
        _close(pipeWrite);
        std::fclose(logFile);
        return {};
    }

    OutputDebugStringA("[Ymir boot] RedirectStdioToLogFile: _dup2 OK\n");

    // The pipe handles are inherited by the redirect; the originals are no longer needed by this process
    _close(pipeWrite);

    // Disable buffering so every line reaches the pipe as soon as it is printed, which keeps the log useful when the
    // app crashes or bails out early. Note that the MSVC CRT does not implement line buffering: _IOLBF behaves like
    // _IOFBF, which kept whole blocks of the log stuck in the buffer and lost them on early exits.
    setvbuf(stdout, nullptr, _IONBF, 0);
    setvbuf(stderr, nullptr, _IONBF, 0);

    // The pump thread runs until every write end of the pipe is closed, which ShutdownLogRedirect() does right
    // before main() returns. It must be joined there instead of detached: a detached thread is killed at process
    // exit before it drains the pipe, which loses the last lines of the log -- usually the ones explaining why the
    // app is exiting.
    g_logFile = logFile;
    g_logPumpThread = new std::thread{[pipeRead, logFile] {
        bool debugging = IsDebuggerPresent();
        OutputDebugStringA("[Ymir boot] log pump thread started\n");

        std::string line{};
        line.reserve(512);

        auto flushLine = [&](std::string_view text) {
            const std::string stamped = FormatLogTimestamp() + std::string{text};
            PushLogRingLine(stamped);
            std::fwrite(stamped.data(), 1, stamped.size(), logFile);
            std::fflush(logFile);
            if (debugging) {
                OutputDebugStringA(stamped.c_str());
            }
        };

        char buffer[1024];
        int count = 0;
        while ((count = _read(pipeRead, buffer, sizeof(buffer))) > 0) {
            for (int i = 0; i < count; ++i) {
                const char ch = buffer[i];
                line.push_back(ch);

                // Mirror the message once a full line is available so that the debugger sees it promptly.
                // Very long lines are flushed in chunks to keep memory bounded.
                if (ch == '\n' || line.size() >= 4096) {
                    flushLine(line);
                    line.clear();
                }
            }
        }

        if (!line.empty()) {
            flushLine(line);
        }
        _close(pipeRead);
    }};

    return logPath;
}

void Trace(std::string_view message) {
    // OutputDebugStringA needs a null-terminated string; the copy also lets the newline be appended
    std::string line = FormatLogTimestamp();
    line.append(message);
    if (line.back() != '\n') {
        line.push_back('\n');
    }
    PushLogRingLine(line);
    OutputDebugStringA(line.c_str());

    // g_logFile is only written by RedirectStdioToLogFile(), before any other thread exists, and by
    // ShutdownLogRedirect(), right before main() returns, so reading it here does not race in practice. The CRT locks
    // the stream for each fwrite, so these lines never interleave with the ones written by the log pump thread.
    if (FILE *logFile = g_logFile; logFile != nullptr) {
        std::fwrite(line.data(), 1, line.size(), logFile);
        std::fflush(logFile);
    }
}

void ShutdownLogRedirect() {
    if (g_logPumpThread == nullptr || !g_logPumpThread->joinable()) {
        return;
    }

    // Closing the descriptors behind stdout and stderr closes the last write ends of the pipe, so the pump thread
    // reads end-of-file after draining whatever is still buffered in the pipe and then exits
    std::fflush(stdout);
    std::fflush(stderr);
    _close(_fileno(stdout));
    _close(_fileno(stderr));
    g_logPumpThread->join();

    if (g_logFile != nullptr) {
        std::fclose(g_logFile);
        g_logFile = nullptr;
    }
}

// -----------------------------------------------------------------------------
// Window

void UseFullCoreWindowBounds() {
    try {
        using namespace winrt::Windows::UI::ViewManagement;
        ApplicationView::GetForCurrentView().SetDesiredBoundsMode(ApplicationViewBoundsMode::UseCoreWindow);
    } catch (...) {
        // Not fatal: the app still works within the TV-safe area
    }
}

// -----------------------------------------------------------------------------
// File dialogs

namespace {

/// @brief Splits an SDL filter pattern ("iso;cue;bin" or "*") into WinRT file type filters (".iso", ".cue", ".bin").
/// SDL patterns use ';' as the separator and don't include the leading dot.
void AppendExtensions(std::string_view pattern, std::vector<hstring> &out) {
    while (!pattern.empty()) {
        const size_t sep = pattern.find(';');
        std::string_view ext = pattern.substr(0, sep);
        pattern = sep == std::string_view::npos ? std::string_view{} : pattern.substr(sep + 1);

        while (!ext.empty() && (ext.front() == '*' || ext.front() == '.')) {
            ext.remove_prefix(1);
        }
        if (!ext.empty()) {
            out.push_back(to_hstring(std::string{"."} + std::string{ext}));
        }
    }
}

/// @brief Owns the UTF-8 strings handed to an SDL dialog callback.
struct DialogResult {
    std::vector<std::string> paths;
    std::vector<const char *> pointers;

    void Add(const hstring &path) {
        paths.push_back(to_string(path));
    }

    const char *const *Finish() {
        pointers.clear();
        for (const auto &path : paths) {
            pointers.push_back(path.c_str());
        }
        pointers.push_back(nullptr);
        return pointers.data();
    }
};

/// @brief Sets the picker's start location, ignoring failures.
///
/// The start location is only a hint: some location ids are not available on every platform (the
/// Xbox console in particular), and setting them throws. Failing to set the hint must not prevent
/// the picker from being shown, so the error is swallowed and the picker opens wherever it wants.
template <typename TPicker>
void TrySetStartLocation(TPicker &picker) {
    try {
        picker.SuggestedStartLocation(PickerLocationId::ComputerFolder);
    } catch (...) {
    }
}

fire_and_forget ShowFileDialogAsync(SDL_FileDialogType type, SDL_DialogFileCallback callback, void *userdata,
                                    std::vector<SDL_DialogFileFilter> filters, bool allowMany) {
    // Pickers must be created and shown on the UI thread; the callback can run on any thread
    DialogResult result{};
    try {
        switch (type) {
        case SDL_FILEDIALOG_OPENFILE: {
            FileOpenPicker picker{};
            picker.ViewMode(PickerViewMode::List);
            TrySetStartLocation(picker);
            std::vector<hstring> extensions{};
            for (const auto &filter : filters) {
                if (filter.pattern != nullptr && std::string_view{filter.pattern} == "*") {
                    continue;
                }
                if (filter.pattern != nullptr) {
                    AppendExtensions(filter.pattern, extensions);
                }
            }
            if (extensions.empty()) {
                picker.FileTypeFilter().Append(L"*");
            } else {
                for (const auto &ext : extensions) {
                    picker.FileTypeFilter().Append(ext);
                }
            }

            if (allowMany) {
                auto files = co_await picker.PickMultipleFilesAsync();
                for (const auto &file : files) {
                    result.Add(file.Path());
                }
            } else if (auto file = co_await picker.PickSingleFileAsync()) {
                result.Add(file.Path());
            }
            break;
        }
        case SDL_FILEDIALOG_SAVEFILE: {
            FileSavePicker picker{};
            TrySetStartLocation(picker);
            for (const auto &filter : filters) {
                std::vector<hstring> extensions{};
                if (filter.pattern != nullptr) {
                    AppendExtensions(filter.pattern, extensions);
                }
                if (extensions.empty()) {
                    continue;
                }
                auto choice = single_threaded_vector<hstring>(std::move(extensions));
                picker.FileTypeChoices().Insert(to_hstring(filter.name != nullptr ? filter.name : "Files"), choice);
            }
            if (picker.FileTypeChoices().Size() == 0) {
                // FileSavePicker requires at least one concrete file type
                picker.FileTypeChoices().Insert(L"Binary file", single_threaded_vector<hstring>({L".bin"}));
            }

            if (auto file = co_await picker.PickSaveFileAsync()) {
                result.Add(file.Path());
            }
            break;
        }
        case SDL_FILEDIALOG_OPENFOLDER: {
            FolderPicker picker{};
            TrySetStartLocation(picker);
            picker.FileTypeFilter().Append(L"*");

            if (auto folder = co_await picker.PickSingleFolderAsync()) {
                result.Add(folder.Path());
            }
            break;
        }
        default: callback(userdata, nullptr, -1); co_return;
        }
    } catch (...) {
        callback(userdata, nullptr, -1);
        co_return;
    }

    callback(userdata, result.Finish(), -1);
}

} // namespace

void ShowFileDialog(SDL_FileDialogType type, SDL_DialogFileCallback callback, void *userdata,
                    const SDL_DialogFileFilter *filters, int numFilters, bool allowMany) {
    // Copy the filters since the coroutine outlives the caller's arguments.
    // The strings themselves are owned by the caller's static filter tables.
    std::vector<SDL_DialogFileFilter> filterList{};
    if (filters != nullptr && numFilters > 0) {
        filterList.assign(filters, filters + numFilters);
    }
    ShowFileDialogAsync(type, callback, userdata, std::move(filterList), allowMany);
}

std::vector<std::string> GetRecentLogLines(std::size_t maxLines) {
    std::scoped_lock lk{g_logRingMutex};
    if (maxLines == 0 || g_logRing.empty()) {
        return {};
    }
    const std::size_t count = std::min(maxLines, g_logRing.size());
    const auto begin = g_logRing.end() - static_cast<std::ptrdiff_t>(count);
    return {begin, g_logRing.end()};
}

std::vector<std::string> GetLocalIPv4Addresses() {
    std::vector<std::string> result;
    try {
        using namespace winrt::Windows::Networking;
        using namespace winrt::Windows::Networking::Connectivity;
        const auto hosts = NetworkInformation::GetHostNames();
        for (const auto &host : hosts) {
            if (host.Type() != HostNameType::Ipv4) {
                continue;
            }
            const std::string ip = to_string(host.CanonicalName());
            if (ip.empty() || ip.starts_with("127.") || ip.starts_with("169.254.")) {
                continue;
            }
            if (std::find(result.begin(), result.end(), ip) == result.end()) {
                result.push_back(ip);
            }
        }
    } catch (...) {
    }
    return result;
}

// -----------------------------------------------------------------------------
// URI Protocol Activation (LaunchPass, RetroPass, ES-DE)

namespace {

std::mutex g_protocolMutex;
std::string g_launchOnExit;
std::filesystem::path g_pendingWarmDisc;
std::atomic<bool> g_launchedWithProtocolDisc{false};
std::atomic<bool> g_windowVisible{true};

bool IsValidLaunchUri(std::string_view uri) {
    if (uri.empty()) {
        return false;
    }
    const std::size_t colon = uri.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return false;
    }
    if (!std::isalpha(static_cast<unsigned char>(uri[0]))) {
        return false;
    }
    for (std::size_t i = 1; i < colon; ++i) {
        const unsigned char c = static_cast<unsigned char>(uri[i]);
        if (!std::isalnum(c) && c != '+' && c != '-' && c != '.') {
            return false;
        }
    }
    for (unsigned char c : uri) {
        if (c <= 0x20 || c == 0x7F) {
            return false;
        }
    }
    return true;
}

std::filesystem::path PathFromUtf8(std::string_view utf8) {
    return std::filesystem::path{std::u8string{utf8.begin(), utf8.end()}};
}

void ApplyProtocolArgs(const winrt::Windows::ApplicationModel::Activation::IActivatedEventArgs &args,
                       ProtocolActivation &out, bool isWarm) {
    using namespace winrt::Windows::ApplicationModel::Activation;
    using namespace winrt::Windows::ApplicationModel::Core;
    if (!args || args.Kind() != ActivationKind::Protocol) {
        return;
    }
    try {
        const auto protocolArgs = args.as<ProtocolActivatedEventArgs>();
        const auto query = protocolArgs.Uri().QueryParsed();
        bool sawCmd = false;
        bool sawExit = false;
        std::string discStr;
        std::string exitStr;
        for (uint32_t i = 0; i < query.Size(); ++i) {
            const auto entry = query.GetAt(i);
            const auto name = entry.Name();
            if (name == L"forceExit") {
                out.forceExit = true;
                CoreApplication::Exit();
                return;
            } else if (name == L"cmd") {
                sawCmd = true;
                discStr = ParseProtocolCommandLine(to_string(entry.Value()));
            } else if (name == L"launchOnExit") {
                sawExit = true;
                const std::string val = to_string(entry.Value());
                if (IsValidLaunchUri(val)) {
                    exitStr = val;
                }
            }
        }
        {
            std::scoped_lock lk{g_protocolMutex};
            if (sawExit) {
                g_launchOnExit = exitStr;
            } else if (sawCmd) {
                g_launchOnExit.clear();
            }
            if (isWarm && !discStr.empty()) {
                g_pendingWarmDisc = PathFromUtf8(discStr);
            }
        }
        if (!discStr.empty()) {
            out.discPath = PathFromUtf8(discStr);
            Trace(fmt::format("[Ymir protocol] cmd disc: {}", discStr));
        }
        if (!exitStr.empty()) {
            out.launchOnExit = exitStr;
            Trace(fmt::format("[Ymir protocol] launchOnExit: {}", exitStr));
        }
    } catch (...) {
    }
}

} // namespace

std::string ParseProtocolCommandLine(std::string_view cmd) {
    if (cmd.empty() || cmd.find('\0') != std::string_view::npos) {
        return {};
    }
    static constexpr std::array<std::string_view, 2> kValueOptions{"-p", "--profile"};
    std::istringstream stream{std::string{cmd}};
    std::vector<std::string> args;
    for (std::string token; stream >> std::quoted(token, '"', '\0');) {
        if (!token.empty()) {
            args.push_back(std::move(token));
        }
    }
    if (args.empty()) {
        return {};
    }
    std::string firstLower = args.front();
    std::transform(firstLower.begin(), firstLower.end(), firstLower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (firstLower.ends_with(".exe") || firstLower == "ymir" || firstLower == "ymir-sdl3") {
        args.erase(args.begin());
    }
    std::string path;
    bool afterDoubleDash = false;
    for (std::size_t i = 0; i < args.size(); ++i) {
        const std::string &arg = args[i];
        if (!afterDoubleDash) {
            if (arg == "--") {
                afterDoubleDash = true;
                continue;
            }
            if (arg.starts_with("--disc=")) {
                return arg.substr(7);
            }
            if (arg.starts_with("--exec=")) {
                return arg.substr(7);
            }
            if (arg == "-d" || arg == "--disc" || arg == "-e" || arg == "--exec") {
                if (i + 1 < args.size()) {
                    return args[i + 1];
                }
                continue;
            }
            if (arg.starts_with("-")) {
                if (std::find(kValueOptions.begin(), kValueOptions.end(), arg) != kValueOptions.end()) {
                    ++i;
                }
                continue;
            }
        }
        if (!path.empty()) {
            path += ' ';
        }
        path += arg;
    }
    return path;
}

ProtocolActivation InitializeProtocolActivation() {
    using namespace winrt::Windows::ApplicationModel;
    using namespace winrt::Windows::ApplicationModel::Core;
    using namespace winrt::Windows::UI::Core;

    ProtocolActivation result{};
    try {
        if (const auto args = AppInstance::GetActivatedEventArgs()) {
            ApplyProtocolArgs(args, result, false);
        }
    } catch (...) {
    }
    g_launchedWithProtocolDisc.store(!result.discPath.empty(), std::memory_order_release);

    // Track window visibility so OnSuspending only returns to frontend when closing (Guide -> Quit),
    // not when merely switching to Xbox Home (which hides the window first).
    try {
        if (const auto window = CoreWindow::GetForCurrentThread()) {
            g_windowVisible.store(window.Visible(), std::memory_order_release);
            window.VisibilityChanged([](auto &&, const VisibilityChangedEventArgs &args) {
                g_windowVisible.store(args.Visible(), std::memory_order_release);
            });
        }
    } catch (...) {
    }

    try {
        if (const auto view = CoreApplication::GetCurrentView()) {
            view.Activated([](const CoreApplicationView &, const Activation::IActivatedEventArgs &args) {
                ProtocolActivation warm{};
                ApplyProtocolArgs(args, warm, true);
            });
        }
    } catch (...) {
    }

    try {
        CoreApplication::Suspending([](const IInspectable &, const SuspendingEventArgs &args) {
            if (!g_windowVisible.load(std::memory_order_acquire)) {
                return;
            }
            std::string target;
            {
                std::scoped_lock lk{g_protocolMutex};
                target = std::exchange(g_launchOnExit, {});
            }
            if (target.empty()) {
                return;
            }
            const auto deferral = args.SuspendingOperation().GetDeferral();
            try {
                auto launch = winrt::Windows::System::Launcher::LaunchUriAsync(Uri{to_hstring(target)});
                launch.Completed([deferral](auto &&, auto &&) { deferral.Complete(); });
            } catch (...) {
                deferral.Complete();
            }
        });
    } catch (...) {
    }

    return result;
}

bool WasLaunchedWithProtocolDisc() {
    return g_launchedWithProtocolDisc.load(std::memory_order_acquire);
}

bool HasLaunchOnExit() {
    std::scoped_lock lk{g_protocolMutex};
    return !g_launchOnExit.empty();
}

std::filesystem::path TakePendingProtocolDisc() {
    std::scoped_lock lk{g_protocolMutex};
    return std::exchange(g_pendingWarmDisc, {});
}

void ReturnToFrontendOnExit() {
    std::string target;
    {
        std::scoped_lock lk{g_protocolMutex};
        target = std::exchange(g_launchOnExit, {});
    }
    if (target.empty()) {
        return;
    }
    Trace(fmt::format("[Ymir protocol] returning to frontend: {}", target));
    try {
        auto done = std::make_shared<std::atomic<bool>>(false);
        auto launch = winrt::Windows::System::Launcher::LaunchUriAsync(Uri{to_hstring(target)});
        launch.Completed([done](auto &&, auto &&) {
            done->store(true, std::memory_order_release);
            winrt::Windows::ApplicationModel::Core::CoreApplication::Exit();
        });
        const Uint64 deadline = SDL_GetTicks() + 3000;
        const auto window = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread();
        while (!done->load(std::memory_order_acquire) && SDL_GetTicks() < deadline) {
            if (window) {
                window.Dispatcher().ProcessEvents(winrt::Windows::UI::Core::CoreProcessEventsOption::ProcessAllIfPresent);
            }
            SDL_Delay(10);
        }
    } catch (...) {
    }
    winrt::Windows::ApplicationModel::Core::CoreApplication::Exit();
}

} // namespace platform::uwp
