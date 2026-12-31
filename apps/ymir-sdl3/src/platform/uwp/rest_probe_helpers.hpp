#pragma once
// Pure, WinSock-free HTTP query and frame-window statistics helpers for rest_probe.cpp.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace platform::uwp::probe {

struct WindowSummary {
    std::size_t sampleCount = 0;
    double avg = 0.0;
    double min = 0.0;
    double p50 = 0.0;
    double p95 = 0.0;
    double p99 = 0.0;
    double windowMax = 0.0;
    double maxSinceReset = 0.0;
};

inline std::string StatusText(int code) {
    switch (code) {
    case 200: return "OK";
    case 204: return "No Content";
    case 400: return "Bad Request";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    default: return "Internal Server Error";
    }
}

inline bool QueryHasFlag(std::string_view query, std::string_view key) {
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

inline std::string QueryParam(std::string_view query, std::string_view key) {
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

inline WindowSummary ComputeWindowSummary(std::vector<double> samples, double maxSinceReset) {
    WindowSummary out{};
    out.maxSinceReset = maxSinceReset;
    if (samples.empty()) {
        return out;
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
    out.sampleCount = samples.size();
    out.avg = sum / static_cast<double>(samples.size());
    out.min = samples.front();
    out.p50 = pct(0.50);
    out.p95 = pct(0.95);
    out.p99 = pct(0.99);
    out.windowMax = samples.back();
    return out;
}

} // namespace platform::uwp::probe
