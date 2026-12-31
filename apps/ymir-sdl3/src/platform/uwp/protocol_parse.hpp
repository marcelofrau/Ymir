#pragma once
// Pure, WinRT-free URI protocol activation helpers for Ymir UWP.

#include <algorithm>
#include <array>
#include <cctype>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace platform::uwp::protocol {

inline bool IsValidLaunchUri(std::string_view uri) {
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

inline std::string ParseProtocolCommandLine(std::string_view cmd) {
    if (cmd.empty() || cmd.find('\0') != std::string_view::npos) {
        return {};
    }
    static constexpr std::array<std::string_view, 2> kValueOptions{"-p", "--profile"};
    std::vector<std::string> args;
    std::string token;
    bool inQuotes = false;
    for (const char ch : cmd) {
        if (ch == '"') {
            inQuotes = !inQuotes;
        } else if (!inQuotes && std::isspace(static_cast<unsigned char>(ch))) {
            if (!token.empty()) {
                args.push_back(std::move(token));
                token.clear();
            }
        } else {
            token.push_back(ch);
        }
    }
    if (!token.empty()) {
        args.push_back(std::move(token));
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

} // namespace platform::uwp::protocol
