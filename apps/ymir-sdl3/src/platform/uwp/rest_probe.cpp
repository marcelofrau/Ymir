#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "rest_probe.hpp"

#include "uwp_platform.hpp"

#include <ymir/media/host_cd.hpp>
#include <ymir/version.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <thread>

namespace platform::uwp {

namespace {

    constexpr std::size_t kFrameTimeWindow = 240; // ~4 seconds at 60 fps

    std::string DriveStateToString(ymir::media::DriveState state) {
        switch (state) {
        case ymir::media::DriveState::Unknown: return "unknown";
        case ymir::media::DriveState::NoDisc: return "no_disc";
        case ymir::media::DriveState::TrayOpen: return "tray_open";
        case ymir::media::DriveState::MediaPresent: return "media_present";
        }
        return "unknown";
    }

    std::string StatusText(int code) {
        switch (code) {
        case 200: return "OK";
        case 204: return "No Content";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        default: return "Internal Server Error";
        }
    }

    bool QueryHasFlag(std::string_view query, std::string_view key) {
        std::size_t pos = 0;
        while (pos < query.size()) {
            const std::size_t amp = query.find('&', pos);
            const std::string_view pair =
                amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
            const std::size_t eq = pair.find('=');
            const std::string_view k = eq == std::string_view::npos ? pair : pair.substr(0, eq);
            const std::string_view v = eq == std::string_view::npos ? std::string_view{"1"} : pair.substr(eq + 1);
            if (k == key && (v == "1" || v == "true" || v == "yes")) {
                return true;
            }
            if (amp == std::string_view::npos) {
                break;
            }
            pos = amp + 1;
        }
        return false;
    }

    std::string QueryParam(std::string_view query, std::string_view key) {
        std::size_t pos = 0;
        while (pos < query.size()) {
            const std::size_t amp = query.find('&', pos);
            const std::string_view pair =
                amp == std::string_view::npos ? query.substr(pos) : query.substr(pos, amp - pos);
            const std::size_t eq = pair.find('=');
            if (eq != std::string_view::npos && pair.substr(0, eq) == key) {
                return std::string{pair.substr(eq + 1)};
            }
            if (amp == std::string_view::npos) {
                break;
            }
            pos = amp + 1;
        }
        return {};
    }

    nlohmann::json SummarizeWindow(std::vector<double> samples, double maxSinceReset) {
        if (samples.empty()) {
            return {
                {"sampleCount", 0},
                {"avg", 0.0},
                {"min", 0.0},
                {"p50", 0.0},
                {"p95", 0.0},
                {"p99", 0.0},
                {"windowMax", 0.0},
                {"maxSinceReset", maxSinceReset},
            };
        }
        double sum = 0.0;
        for (double v : samples) {
            sum += v;
        }
        std::sort(samples.begin(), samples.end());
        const auto pct = [&](double p) {
            const std::size_t idx =
                std::min(samples.size() - 1, static_cast<std::size_t>(std::floor(p * (samples.size() - 1))));
            return samples[idx];
        };
        return {
            {"sampleCount", samples.size()},
            {"avg", sum / static_cast<double>(samples.size())},
            {"min", samples.front()},
            {"p50", pct(0.50)},
            {"p95", pct(0.95)},
            {"p99", pct(0.99)},
            {"windowMax", samples.back()},
            {"maxSinceReset", maxSinceReset},
        };
    }

    bool SendAll(SOCKET s, const char *data, std::size_t len) {
        std::size_t sent = 0;
        while (sent < len) {
            const int chunk = static_cast<int>(std::min<std::size_t>(len - sent, 65536));
            const int n = send(s, data + sent, chunk, 0);
            if (n <= 0) {
                return false;
            }
            sent += static_cast<std::size_t>(n);
        }
        return true;
    }

} // namespace

struct RestProbeServer::Impl {
    SOCKET listenSock = INVALID_SOCKET;
    bool wsaStarted = false;
    std::atomic<bool> stopping{false};
    std::thread serverThread;
};

RestProbeServer::RestProbeServer()
    : m_impl(std::make_unique<Impl>()) {}

RestProbeServer::~RestProbeServer() {
    Stop();
}

void RestProbeServer::SetCallbacks(HealthCallback healthCb, CatalogSnapshotCallback catalogSnapCb,
                                   CatalogRefreshCallback catalogRefreshCb, CatalogProbeCallback catalogProbeCb,
                                   ControlCallback controlCb) {
    std::scoped_lock lk{m_cbMutex};
    m_healthCb = std::move(healthCb);
    m_catalogSnapCb = std::move(catalogSnapCb);
    m_catalogRefreshCb = std::move(catalogRefreshCb);
    m_catalogProbeCb = std::move(catalogProbeCb);
    m_controlCb = std::move(controlCb);
}

void RestProbeServer::SetBootCallback(BootCallback bootCb) {
    std::scoped_lock lk{m_cbMutex};
    m_bootCb = std::move(bootCb);
}

bool RestProbeServer::Start(uint16_t port) {
    if (m_port.load(std::memory_order_relaxed) != 0) {
        return true;
    }

    m_impl->stopping.store(false, std::memory_order_release);
    m_startTime = std::chrono::steady_clock::now();
    m_localIps = GetLocalIPv4Addresses();
    m_bindError.clear();

    WSADATA wsa{};
    const int wsaErr = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (wsaErr != 0) {
        m_bindError = fmt::format("WSAStartup failed ({})", wsaErr);
        m_transportName = "failed";
        Trace(fmt::format("[Ymir probe] {}", m_bindError));
        return false;
    }

    SOCKET listenSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSock == INVALID_SOCKET) {
        const int err = WSAGetLastError();
        WSACleanup();
        m_bindError = fmt::format("socket() failed ({})", err);
        m_transportName = "failed";
        Trace(fmt::format("[Ymir probe] {}", m_bindError));
        return false;
    }

    int opt = 1;
    setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char *>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(listenSock, reinterpret_cast<sockaddr *>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(listenSock, 8) == SOCKET_ERROR) {
        const int err = WSAGetLastError();
        closesocket(listenSock);
        WSACleanup();
        m_bindError = fmt::format("bind/listen on port {} failed (WSA {})", port, err);
        m_transportName = "failed";
        Trace(fmt::format("[Ymir probe] {}", m_bindError));
        return false;
    }

    m_impl->listenSock = listenSock;
    m_impl->wsaStarted = true;
    m_transportName = "winsock2";
    m_port.store(port, std::memory_order_relaxed);
    Trace(fmt::format("[Ymir probe] Winsock2 HTTP REST server listening on 0.0.0.0:{} ({})", port, DisplayEndpoint()));

    m_impl->serverThread = std::thread([this] {
        const SOCKET listenSock = m_impl->listenSock;
        while (!m_impl->stopping.load(std::memory_order_acquire)) {
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET(listenSock, &rfds);

            timeval tv{};
            tv.tv_sec = 0;
            tv.tv_usec = 200000; // 200 ms poll for clean shutdown

            const int ready = select(0, &rfds, nullptr, nullptr, &tv);
            if (ready <= 0 || !FD_ISSET(listenSock, &rfds)) {
                continue;
            }

            SOCKET client = accept(listenSock, nullptr, nullptr);
            if (client == INVALID_SOCKET) {
                continue;
            }

            DWORD rcvTimeoutMs = 3000;
            DWORD sndTimeoutMs = 30000;
            setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&rcvTimeoutMs),
                       sizeof(rcvTimeoutMs));
            setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char *>(&sndTimeoutMs),
                       sizeof(sndTimeoutMs));

            std::string request;
            request.reserve(1024);
            char buf[2048];
            while (request.size() < 8192) {
                const int n = recv(client, buf, sizeof(buf), 0);
                if (n <= 0) {
                    break;
                }
                request.append(buf, static_cast<std::size_t>(n));
                if (request.find("\r\n\r\n") != std::string::npos || request.find("\n\n") != std::string::npos) {
                    break;
                }
            }

            if (!request.empty()) {
                std::string method;
                std::string target;
                const std::size_t lineEnd = request.find_first_of("\r\n");
                const std::string firstLine = request.substr(0, lineEnd);
                std::istringstream iss(firstLine);
                iss >> method >> target;

                int status = 200;
                std::string contentType = "application/json; charset=utf-8";
                std::string body;

                if (method == "OPTIONS") {
                    status = 204;
                    body.clear();
                } else if (method.empty() || target.empty()) {
                    status = 400;
                    body = R"({"error":"malformed_request"})";
                } else {
                    DispatchRequest(method, target, status, contentType, body);
                }

                const std::string response = fmt::format(
                    "HTTP/1.1 {} {}\r\n"
                    "Content-Type: {}\r\n"
                    "Content-Length: {}\r\n"
                    "Access-Control-Allow-Origin: *\r\n"
                    "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                    "Access-Control-Allow-Headers: Content-Type\r\n"
                    "Cache-Control: no-store\r\n"
                    "Connection: close\r\n"
                    "\r\n{}",
                    status, StatusText(status), contentType, body.size(), body);

                SendAll(client, response.data(), response.size());
            }

            closesocket(client);
        }
        Trace("[Ymir probe] Winsock2 HTTP REST server stopped");
    });

    return true;
}

void RestProbeServer::Stop() {
    if (!m_impl) {
        return;
    }
    m_impl->stopping.store(true, std::memory_order_release);
    if (m_impl->serverThread.joinable()) {
        m_impl->serverThread.join();
    }
    if (m_impl->listenSock != INVALID_SOCKET) {
        closesocket(m_impl->listenSock);
        m_impl->listenSock = INVALID_SOCKET;
    }
    if (m_impl->wsaStarted) {
        WSACleanup();
        m_impl->wsaStarted = false;
    }
    m_port.store(0, std::memory_order_relaxed);
}

std::string RestProbeServer::DisplayEndpoint() const {
    const uint16_t port = m_port.load(std::memory_order_relaxed);
    if (port == 0) {
        return m_bindError.empty() ? std::string{"Disabled"} : ("Error: " + m_bindError);
    }
    if (!m_localIps.empty()) {
        return fmt::format("http://{}:{}", m_localIps.front(), port);
    }
    return fmt::format("http://<xbox-ip>:{}", port);
}

void RestProbeServer::RecordFrameTimeMs(double frameMs) {
    std::scoped_lock lk{m_perfMutex};
    if (m_frameTimesMs.size() >= kFrameTimeWindow) {
        m_frameTimesMs.pop_front();
    }
    m_frameTimesMs.push_back(frameMs);
    if (frameMs > m_maxFrameMsSinceReset) {
        m_maxFrameMsSinceReset = frameMs;
    }
    if (frameMs > 20.0) {
        ++m_stuttersOver20ms;
    }
    if (frameMs > 33.3) {
        ++m_stuttersOver33ms;
    }
    if (frameMs > 50.0) {
        ++m_stuttersOver50ms;
    }
    if (frameMs > 100.0) {
        ++m_stuttersOver100ms;
    }
}

void RestProbeServer::RecordPresentTimeMs(double presentMs) {
    std::scoped_lock lk{m_perfMutex};
    if (m_presentTimesMs.size() >= kFrameTimeWindow) {
        m_presentTimesMs.pop_front();
    }
    m_presentTimesMs.push_back(presentMs);
    if (presentMs > m_maxPresentMsSinceReset) {
        m_maxPresentMsSinceReset = presentMs;
    }
}

void RestProbeServer::RecordEmuFrameTimeMs(double emuMs) {
    std::scoped_lock lk{m_perfMutex};
    if (m_emuFrameTimesMs.size() >= kFrameTimeWindow) {
        m_emuFrameTimesMs.pop_front();
    }
    m_emuFrameTimesMs.push_back(emuMs);
    m_lastEmuFrameMs = emuMs;
    if (emuMs > m_maxEmuFrameMsSinceReset) {
        m_maxEmuFrameMsSinceReset = emuMs;
    }
}

void RestProbeServer::UpdatePerf(const PerfSnapshot &perf) {
    std::scoped_lock lk{m_perfMutex};
    m_perf = perf;
    if (perf.audioBufferCapacity > 0) {
        const double fillPct = 100.0 * static_cast<double>(perf.audioBufferCount) / perf.audioBufferCapacity;
        if (!m_audioFillSampled) {
            m_audioFillSampled = true;
            m_audioMinFillPct = fillPct;
            m_audioMaxFillPct = fillPct;
        } else {
            m_audioMinFillPct = std::min(m_audioMinFillPct, fillPct);
            m_audioMaxFillPct = std::max(m_audioMaxFillPct, fillPct);
        }
    }
}

void RestProbeServer::DispatchRequest(const std::string &method, const std::string &rawTarget, int &outStatus,
                                      std::string &outContentType, std::string &outBody) {
    const std::size_t qpos = rawTarget.find('?');
    const std::string path = qpos == std::string::npos ? rawTarget : rawTarget.substr(0, qpos);
    const std::string query = qpos == std::string::npos ? std::string{} : rawTarget.substr(qpos + 1);

    outStatus = 200;
    outContentType = "application/json; charset=utf-8";

    try {
        if (method == "GET" && (path == "/" || path == "/api")) {
            outBody = BuildIndexJson().dump(2);
            return;
        }
        if (method == "GET" && path == "/api/health") {
            outBody = BuildHealthJson().dump(2);
            return;
        }
        if (method == "GET" && path == "/api/boot") {
            BootCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_bootCb;
            }
            nlohmann::json report = cb ? cb() : nlohmann::json{{"error", "boot_callback_unavailable"}};
            report["build"] = YMIR_UWP_BUILD_NUMBER;
            // File names come from the disc and may not be valid UTF-8
            outBody = report.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
            return;
        }
        if (method == "GET" && path == "/api/perf") {
            outBody = BuildPerfJson().dump(2);
            return;
        }
        if (method == "GET" && path == "/api/pacing") {
            outBody = BuildPacingJson().dump(2);
            return;
        }
        if (method == "GET" && path == "/api/audio") {
            outBody = BuildAudioJson().dump(2);
            return;
        }
        if (method == "GET" && path == "/api/cd") {
            outBody = BuildCdJson().dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/cd/probe") {
            outBody = BuildCdProbeJson().dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/cd/boot") {
            ControlCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_controlCb;
            }
            outBody = (cb ? cb("boot_cd", 0) : nlohmann::json{{"error", "control_callback_unavailable"}}).dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/cd/reset-stats") {
#if Ymir_FF_HOST_CD_DRIVES
            ymir::media::host::ResetHostCDTelemetry();
#endif
            {
                std::scoped_lock lk{m_perfMutex};
                m_frameTimesMs.clear();
                m_presentTimesMs.clear();
                m_emuFrameTimesMs.clear();
                m_maxFrameMsSinceReset = 0.0;
                m_maxPresentMsSinceReset = 0.0;
                m_maxEmuFrameMsSinceReset = 0.0;
                m_lastEmuFrameMs = 0.0;
                m_stuttersOver20ms = 0;
                m_stuttersOver33ms = 0;
                m_stuttersOver50ms = 0;
                m_stuttersOver100ms = 0;
                m_audioMinFillPct = 100.0;
                m_audioMaxFillPct = 0.0;
                m_audioFillSampled = false;
            }
            outBody = nlohmann::json{{"ok", true}, {"message", "CD, pacing, and audio diagnostic counters reset"}}.dump(2);
            return;
        }
        if (method == "GET" && path == "/api/catalog") {
            CatalogSnapshotCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_catalogSnapCb;
            }
            outBody = (cb ? cb() : nlohmann::json{{"error", "catalog_callback_unavailable"}}).dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/catalog/probe") {
            CatalogProbeCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_catalogProbeCb;
            }
            outBody = (cb ? cb() : nlohmann::json{{"error", "catalog_probe_unavailable"}}).dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/catalog/refresh") {
            CatalogRefreshCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_catalogRefreshCb;
            }
            const bool force = QueryHasFlag(query, "force");
            const bool rescan = QueryHasFlag(query, "rescan");
            outBody = (cb ? cb(force, rescan) : nlohmann::json{{"error", "catalog_refresh_unavailable"}}).dump(2);
            return;
        }
        if ((method == "POST" || method == "GET") && path == "/api/control") {
            ControlCallback cb;
            {
                std::scoped_lock lk{m_cbMutex};
                cb = m_controlCb;
            }
            const std::string action = QueryParam(query, "action");
            int index = 0;
            const std::string indexStr = QueryParam(query, "index");
            if (!indexStr.empty()) {
                try {
                    index = std::stoi(indexStr);
                } catch (...) {
                }
            }
            if (action.empty()) {
                outStatus = 400;
                outBody = nlohmann::json{{"error", "missing_action"},
                                         {"supported", {"home", "library", "load_disc", "desktop", "pause", "resume",
                                                        "reset", "hard_reset", "boot_cd", "launch"}}}
                              .dump(2);
                return;
            }
            outBody = (cb ? cb(action, index) : nlohmann::json{{"error", "control_callback_unavailable"}}).dump(2);
            return;
        }
        if (method == "GET" && path == "/api/logs") {
            std::size_t lines = 200;
            const std::string linesParam = QueryParam(query, "lines");
            if (!linesParam.empty()) {
                try {
                    lines = std::clamp<std::size_t>(std::stoull(linesParam), 1, 512);
                } catch (...) {
                }
            }
            const auto recent = GetRecentLogLines(lines);
            if (QueryParam(query, "format") == "text") {
                outContentType = "text/plain; charset=utf-8";
                std::string text;
                for (const auto &line : recent) {
                    text.append(line);
                    text.push_back('\n');
                }
                outBody = std::move(text);
            } else {
                outBody = nlohmann::json{{"count", recent.size()}, {"lines", recent}}.dump(2);
            }
            return;
        }

        outStatus = 404;
        outBody = nlohmann::json{{"error", "not_found"}, {"path", path}}.dump(2);
    } catch (const std::exception &ex) {
        outStatus = 500;
        outBody = nlohmann::json{{"error", "internal_error"}, {"detail", ex.what()}}.dump(2);
    } catch (...) {
        outStatus = 500;
        outBody = nlohmann::json{{"error", "internal_error"}}.dump(2);
    }
}

nlohmann::json RestProbeServer::BuildIndexJson() const {
    return {
        {"app", "Ymir UWP"},
        {"version", Ymir_VERSION},
        {"build", YMIR_UWP_BUILD_NUMBER},
        {"transport", m_transportName},
        {"port", Port()},
        {"ips", m_localIps},
        {"endpoints",
         {
             {"GET /api/health", "App status, version, active disc/BIOS, screen mode"},
             {"GET /api/boot", "Whether the game booted, is loading or hung, where, and the evidence"},
             {"GET /api/perf", "Unified live performance snapshot (speed, VDP, pacing, audio)"},
             {"GET /api/pacing", "Detailed GUI, Present(), and emulator RunFrame() frame-time percentiles and stutters"},
             {"GET /api/audio", "XAudio2 ring buffer fill %, underruns, overruns, sample rate and mute/silent state"},
             {"GET /api/cd", "Optical CD drive SCSI latency, throughput, cache/prefetch hit rate and recent ops"},
             {"POST /api/cd/probe", "Run live non-destructive SCSI & batch-read diagnostic probe on the optical drive"},
             {"POST /api/cd/boot", "Trigger physical optical CD boot remotely"},
             {"POST /api/cd/reset-stats", "Reset optical CD, pacing, and audio diagnostic counters"},
             {"GET /api/catalog", "Game library scan, skipped files, Libretro index, cover art & metadata diagnostics"},
             {"POST /api/catalog/probe", "Run live HTTPS + covers/ writeability diagnostic probe from the Xbox"},
             {"POST /api/catalog/refresh", "Trigger cover/metadata refresh (?force=1&rescan=1)"},
             {"POST /api/control", "Remote control (?action=home|library|load_disc|desktop|pause|resume|reset|hard_reset|boot_cd|launch&index=N)"},
             {"GET /api/logs", "Recent console log lines (?lines=200&format=json|text)"},
         }},
    };
}

nlohmann::json RestProbeServer::BuildHealthJson() const {
    HealthSnapshot snap{};
    {
        HealthCallback cb;
        {
            std::scoped_lock lk{m_cbMutex};
            cb = m_healthCb;
        }
        if (cb) {
            snap = cb();
        }
    }
    const auto uptimeMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m_startTime).count();

    return {
        {"ok", true},
        {"version", Ymir_VERSION},
        {"build", YMIR_UWP_BUILD_NUMBER},
        {"transport", m_transportName},
        {"uptimeMs", uptimeMs},
        {"port", Port()},
        {"localIps", m_localIps},
        {"uiMode", snap.uiMode},
        {"screen", snap.screen},
        {"paused", snap.paused},
        {"activeBios", snap.activeBios},
        {"disc",
         {
             {"source", snap.discSource},
             {"path", snap.discPath},
             {"title", snap.discTitle},
         }},
        {"profilePath", snap.profilePath},
    };
}

nlohmann::json RestProbeServer::BuildPacingJson() const {
    PerfSnapshot perf{};
    std::vector<double> guiSamples;
    std::vector<double> presentSamples;
    std::vector<double> emuSamples;
    double maxGui = 0.0;
    double maxPresent = 0.0;
    double maxEmu = 0.0;
    double lastEmu = 0.0;
    uint64_t s20 = 0;
    uint64_t s33 = 0;
    uint64_t s50 = 0;
    uint64_t s100 = 0;
    {
        std::scoped_lock lk{m_perfMutex};
        perf = m_perf;
        guiSamples.assign(m_frameTimesMs.begin(), m_frameTimesMs.end());
        presentSamples.assign(m_presentTimesMs.begin(), m_presentTimesMs.end());
        emuSamples.assign(m_emuFrameTimesMs.begin(), m_emuFrameTimesMs.end());
        maxGui = m_maxFrameMsSinceReset;
        maxPresent = m_maxPresentMsSinceReset;
        maxEmu = m_maxEmuFrameMsSinceReset;
        lastEmu = m_lastEmuFrameMs;
        s20 = m_stuttersOver20ms;
        s33 = m_stuttersOver33ms;
        s50 = m_stuttersOver50ms;
        s100 = m_stuttersOver100ms;
    }

    return {
        {"paused", perf.paused},
        {"targetFrameMs", perf.targetFrameMs},
        {"speedPercent", perf.speedPercent},
        {"targetSpeedPercent", perf.targetSpeedPercent},
        {"vdp2Fps", perf.vdp2Fps},
        {"vdp1Fps", perf.vdp1Fps},
        {"vdp1DrawCalls", perf.vdp1DrawCalls},
        {"guiFps", perf.guiFps},
        {"vsync", perf.vsync},
        {"videoSync", perf.videoSync},
        {"dupGuiFrames", perf.dupGuiFrames},
        {"guiFrameTimeMs", SummarizeWindow(std::move(guiSamples), maxGui)},
        {"presentTimeMs", SummarizeWindow(std::move(presentSamples), maxPresent)},
        {"emuRunFrameTimeMs",
         [&] {
             auto j = SummarizeWindow(std::move(emuSamples), maxEmu);
             j["last"] = lastEmu;
             return j;
         }()},
        {"stutterHistogram",
         {
             {"over20ms", s20},
             {"over33ms", s33},
             {"over50ms", s50},
             {"over100ms", s100},
             {"totalOver22ms", perf.totalStutters},
         }},
    };
}

nlohmann::json RestProbeServer::BuildAudioJson() const {
    PerfSnapshot perf{};
    double minFill = 0.0;
    double maxFill = 0.0;
    bool sampled = false;
    {
        std::scoped_lock lk{m_perfMutex};
        perf = m_perf;
        minFill = m_audioMinFillPct;
        maxFill = m_audioMaxFillPct;
        sampled = m_audioFillSampled;
    }

    const double fillPct = perf.audioBufferCapacity > 0
                               ? (100.0 * static_cast<double>(perf.audioBufferCount) / perf.audioBufferCapacity)
                               : 0.0;

    return {
        {"backend", "XAudio2"},
        {"sampleRate", perf.audioSampleRate},
        {"bufferCount", perf.audioBufferCount},
        {"bufferCapacity", perf.audioBufferCapacity},
        {"fillPercent", fillPct},
        {"minFillPercent", sampled ? minFill : fillPct},
        {"maxFillPercent", sampled ? maxFill : fillPct},
        {"muted", perf.audioMuted},
        {"silent", perf.audioSilent},
        {"windowUnderruns", perf.audioWindowUnderruns},
        {"windowOverruns", perf.audioWindowOverruns},
        {"totalUnderruns", perf.totalAudioUnderruns},
        {"totalOverruns", perf.totalAudioOverruns},
        {"playbackRate", perf.audioPlaybackRate},
        {"cdda",
         {
             {"sectorsReceived", perf.cddaSectorsReceived},
             {"nonZeroSectors", perf.cddaNonZeroSectors},
             {"peakInput16", perf.cddaPeakInput16},
             {"samplesConsumed", perf.cddaSamplesConsumed},
             {"underruns", perf.cddaUnderruns},
             {"peakExts16", perf.cddaPeakExts16},
             {"slot16Level", perf.cddaSlot16Level},
             {"slot16Pan", perf.cddaSlot16Pan},
             {"slot17Level", perf.cddaSlot17Level},
             {"slot17Pan", perf.cddaSlot17Pan},
             {"masterVolume", perf.scspMasterVolume},
             {"ready", perf.cddaReady},
             {"scspThreaded", perf.scspThreaded},
         }},
    };
}

nlohmann::json RestProbeServer::BuildPerfJson() const {
    PerfSnapshot perf{};
    {
        std::scoped_lock lk{m_perfMutex};
        perf = m_perf;
    }
    return {
        {"paused", perf.paused},
        {"speedPercent", perf.speedPercent},
        {"targetSpeedPercent", perf.targetSpeedPercent},
        {"video",
         {
             {"width", perf.width},
             {"height", perf.height},
             {"vsync", perf.vsync},
             {"videoSync", perf.videoSync},
             {"hwVdp", perf.hwVdp},
             {"vdp2Fps", perf.vdp2Fps},
             {"vdp1Fps", perf.vdp1Fps},
             {"vdp1DrawCalls", perf.vdp1DrawCalls},
             {"guiFps", perf.guiFps},
         }},
        {"pacing", BuildPacingJson()},
        {"audio", BuildAudioJson()},
    };
}

nlohmann::json RestProbeServer::BuildCdJson() const {
#if Ymir_FF_HOST_CD_DRIVES
    const auto t = ymir::media::host::GetHostCDTelemetry();

    const uint64_t totalLookups = t.lruHits + t.prefetchHits + t.cacheMisses;
    const double hitRatePct =
        totalLookups > 0 ? (100.0 * static_cast<double>(t.lruHits + t.prefetchHits) / totalLookups) : 0.0;
    const double avgScsiMs =
        t.totalScsiCommands > 0 ? (static_cast<double>(t.totalScsiTimeUs) / 1000.0 / t.totalScsiCommands) : 0.0;
    const double avgReadCdMs =
        t.readCdCommands > 0 ? (static_cast<double>(t.readCdTimeUs) / 1000.0 / t.readCdCommands) : 0.0;
    const double avgPollMs =
        t.pollStateCommands > 0 ? (static_cast<double>(t.pollStateTimeUs) / 1000.0 / t.pollStateCommands) : 0.0;
    const double avgMissWaitMs =
        t.cacheMisses > 0 ? (static_cast<double>(t.syncMissWaitTimeUs) / 1000.0 / t.cacheMisses) : 0.0;
    const double readThroughputKBps =
        t.readCdTimeUs > 0 ? ((static_cast<double>(t.totalBytesRead) / 1024.0) / (t.readCdTimeUs / 1'000'000.0)) : 0.0;
    const double effectiveCdSpeedX = readThroughputKBps / 172.265625;

    nlohmann::json ops = nlohmann::json::array();
    for (const auto &op : t.recentOps) {
        ops.push_back({
            {"tMs", op.timestampMs},
            {"opcode", fmt::format("0x{:02X}", op.opcode)},
            {"fad", op.fad},
            {"sectors", op.sectorCount},
            {"bytes", op.bytes},
            {"durationMs", op.durationUs / 1000.0},
            {"ok", op.ok},
        });
    }

    return {
        {"enabled", true},
        {"driveOpen", t.driveOpen},
        {"openDeviceId", t.openDeviceId},
        {"driveState", DriveStateToString(t.driveState)},
        {"readMode", t.readMode},
        {"scsi",
         {
             {"totalCommands", t.totalScsiCommands},
             {"readCdCommands", t.readCdCommands},
             {"read10Commands", t.read10Commands},
             {"pollStateCommands", t.pollStateCommands},
             {"failedCommands", t.failedScsiCommands},
             {"totalBytesRead", t.totalBytesRead},
             {"avgScsiMs", avgScsiMs},
             {"avgReadCdMs", avgReadCdMs},
             {"avgPollStateMs", avgPollMs},
             {"maxScsiMs", t.maxScsiTimeUs / 1000.0},
             {"lastScsiMs", t.lastScsiTimeUs / 1000.0},
             {"readThroughputKBps", readThroughputKBps},
             {"effectiveCdSpeedX", effectiveCdSpeedX},
             {"directCalls", t.directCalls},
             {"workerHopCalls", t.workerHopCalls},
             {"lastScsiStatus", t.lastScsiStatus},
             {"lastSense", fmt::format("{:X}/{:02X}/{:02X}", t.lastSenseKey, t.lastSenseAsc, t.lastSenseAscq)},
             {"lastHresult", fmt::format("0x{:08X}", t.lastHresult)},
         }},
        {"cache",
         {
             {"lruHits", t.lruHits},
             {"prefetchHits", t.prefetchHits},
             {"misses", t.cacheMisses},
             {"hitRatePercent", hitRatePct},
             {"avgSyncMissWaitMs", avgMissWaitMs},
             {"maxSyncMissWaitMs", t.maxSyncMissWaitTimeUs / 1000.0},
             {"missBatchSectorsRead", t.missBatchSectorsRead},
             {"prefetchBatches", t.prefetchBatches},
             {"prefetchSectorsRead", t.prefetchSectorsRead},
             {"prefetchFailures", t.prefetchFailures},
             {"lruSize", t.lruSize},
             {"lruCapacity", t.lruCapacity},
             {"prefetchSize", t.prefetchSize},
             {"prefetchCapacity", t.prefetchCapacity},
             {"prefetcherActive", t.prefetcherActive},
             {"lastRequestedFAD", t.lastRequestedFAD},
             {"nextPrefetchFAD", t.nextPrefetchFAD},
         }},
        {"recentOps", std::move(ops)},
    };
#else
    return {{"enabled", false}};
#endif
}

nlohmann::json RestProbeServer::BuildCdProbeJson() const {
#if Ymir_FF_HOST_CD_DRIVES
    const auto steps = ymir::media::host::RunHostCDDiagnosticProbe();
    nlohmann::json arr = nlohmann::json::array();
    for (const auto &s : steps) {
        arr.push_back({
            {"step", s.name},
            {"ok", s.ok},
            {"bytes", s.bytes},
            {"durationMs", s.durationUs / 1000.0},
            {"scsiStatus", s.scsiStatus},
            {"sense", fmt::format("{:X}/{:02X}/{:02X}", s.senseKey, s.senseAsc, s.senseAscq)},
            {"hresult", fmt::format("0x{:08X}", s.hresult)},
            {"detail", s.detail},
        });
    }
    return {{"ok", true}, {"steps", std::move(arr)}};
#else
    return {{"ok", false}, {"error", "host_cd_drives_disabled"}};
#endif
}

} // namespace platform::uwp
