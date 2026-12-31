#pragma once
// Pure, WinRT-free title normalization, filename tag parsing, fuzzy matching, and URL helpers for cover_cache.cpp.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace platform::uwp::shell::cover_helpers {

enum RegionBit : std::uint8_t {
    kRegUSA = 1u << 0,
    kRegEurope = 1u << 1,
    kRegJapan = 1u << 2,
    kRegAsia = 1u << 3,
    kRegWorld = 1u << 4,
};

inline std::string ToLowerAscii(std::string_view input) {
    std::string out;
    out.reserve(input.size());
    for (const unsigned char ch : input) {
        out.push_back(static_cast<char>(std::tolower(ch)));
    }
    return out;
}

inline std::string SanitizeFilename(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const char ch : name) {
        if (ch == '<' || ch == '>' || ch == ':' || ch == '"' || ch == '/' || ch == '\\' || ch == '|' ||
            ch == '?' || ch == '*') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '.')) {
        out.pop_back();
    }
    return out.empty() ? std::string{"cover"} : out;
}

inline bool IsUppercasePreservedWord(std::string_view lowerWord) {
    static constexpr std::array<std::string_view, 26> kWords{
        "ii",  "iii", "iv",  "vi",  "vii", "viii", "ix",  "xi",  "xii", "usa", "dx",  "ex",  "vs",
        "3d",  "2d",  "rpg", "hd",  "gt",  "gp",   "gp2", "f1",  "nba", "nfl", "nhl", "wwf", "snk",
    };
    return std::find(kWords.begin(), kWords.end(), lowerWord) != kWords.end();
}

inline std::string CleanGameTitle(std::string_view raw) {
    std::string stripped;
    stripped.reserve(raw.size());
    int parenDepth = 0;
    int bracketDepth = 0;
    for (const char ch : raw) {
        if (ch == '(') {
            ++parenDepth;
        } else if (ch == ')' && parenDepth > 0) {
            --parenDepth;
        } else if (ch == '[') {
            ++bracketDepth;
        } else if (ch == ']' && bracketDepth > 0) {
            --bracketDepth;
        } else if (parenDepth == 0 && bracketDepth == 0) {
            stripped.push_back(ch == '_' ? ' ' : ch);
        }
    }

    std::string collapsed;
    bool prevSpace = true;
    for (const char ch : stripped) {
        if (std::isspace(static_cast<unsigned char>(ch))) {
            if (!prevSpace) {
                collapsed.push_back(' ');
                prevSpace = true;
            }
        } else {
            collapsed.push_back(ch);
            prevSpace = false;
        }
    }
    while (!collapsed.empty() && (collapsed.back() == ' ' || collapsed.back() == '-')) {
        collapsed.pop_back();
    }

    bool hasLower = false;
    bool hasUpper = false;
    for (const char ch : collapsed) {
        if (std::islower(static_cast<unsigned char>(ch))) {
            hasLower = true;
        } else if (std::isupper(static_cast<unsigned char>(ch))) {
            hasUpper = true;
        }
    }
    if (hasUpper && !hasLower) {
        std::size_t i = 0;
        while (i < collapsed.size()) {
            if (!std::isalnum(static_cast<unsigned char>(collapsed[i]))) {
                ++i;
                continue;
            }
            std::size_t j = i;
            while (j < collapsed.size() && std::isalnum(static_cast<unsigned char>(collapsed[j]))) {
                ++j;
            }
            const std::string lower = ToLowerAscii(std::string_view{collapsed}.substr(i, j - i));
            if (IsUppercasePreservedWord(lower)) {
                for (std::size_t k = i; k < j; ++k) {
                    collapsed[k] = static_cast<char>(std::toupper(static_cast<unsigned char>(collapsed[k])));
                }
            } else {
                collapsed[i] = static_cast<char>(std::toupper(static_cast<unsigned char>(collapsed[i])));
                for (std::size_t k = i + 1; k < j; ++k) {
                    collapsed[k] = static_cast<char>(std::tolower(static_cast<unsigned char>(collapsed[k])));
                }
            }
            i = j;
        }
    }
    return collapsed;
}

inline std::string NormalizeForMatch(std::string_view raw, std::vector<std::string> &outTokens) {
    outTokens.clear();
    std::string current;
    auto flushToken = [&]() {
        if (current.empty()) {
            return;
        }
        if (current == "ii") {
            current = "2";
        } else if (current == "iii") {
            current = "3";
        } else if (current == "iv") {
            current = "4";
        } else if (current == "vi") {
            current = "6";
        } else if (current == "vii") {
            current = "7";
        } else if (current == "viii") {
            current = "8";
        } else if (current == "and") {
            current.clear();
            return;
        }
        outTokens.push_back(current);
        current.clear();
    };

    for (const unsigned char ch : raw) {
        if (std::isalnum(ch)) {
            current.push_back(static_cast<char>(std::tolower(ch)));
        } else if (ch == '\'') {
            // Keep contractions together ("NiGHTS'", "Saturn's" -> "saturns")
        } else {
            flushToken();
        }
    }
    flushToken();

    if (!outTokens.empty() && outTokens.back() == "the" && outTokens.size() > 1) {
        outTokens.pop_back();
    }
    if (!outTokens.empty() && outTokens.front() == "the" && outTokens.size() > 1) {
        outTokens.erase(outTokens.begin());
    }

    std::string joined;
    for (std::size_t i = 0; i < outTokens.size(); ++i) {
        if (i > 0) {
            joined.push_back(' ');
        }
        joined += outTokens[i];
    }
    return joined;
}

inline void ParseFilenameTags(std::string_view name, std::uint8_t &outRegionMask, int &outDiscNum, bool &outSpecial) {
    outRegionMask = 0;
    outDiscNum = 0;
    outSpecial = false;

    std::size_t pos = 0;
    while ((pos = name.find('(', pos)) != std::string_view::npos) {
        const std::size_t end = name.find(')', pos + 1);
        if (end == std::string_view::npos) {
            break;
        }
        const std::string tag = ToLowerAscii(name.substr(pos + 1, end - pos - 1));
        pos = end + 1;

        if (tag.find("usa") != std::string::npos || tag.find("brazil") != std::string::npos) {
            outRegionMask |= kRegUSA;
        }
        if (tag.find("europe") != std::string::npos || tag.find("france") != std::string::npos ||
            tag.find("germany") != std::string::npos || tag.find("spain") != std::string::npos ||
            tag.find("uk") != std::string::npos) {
            outRegionMask |= kRegEurope;
        }
        if (tag.find("japan") != std::string::npos) {
            outRegionMask |= kRegJapan;
        }
        if (tag.find("asia") != std::string::npos || tag.find("taiwan") != std::string::npos ||
            tag.find("korea") != std::string::npos) {
            outRegionMask |= kRegAsia;
        }
        if (tag.find("world") != std::string::npos) {
            outRegionMask |= kRegWorld;
        }
        if (const std::size_t discPos = tag.find("disc "); discPos != std::string::npos) {
            const std::size_t numPos = discPos + 5;
            if (numPos < tag.size() && std::isdigit(static_cast<unsigned char>(tag[numPos]))) {
                outDiscNum = tag[numPos] - '0';
            }
        }
        if (tag.find("demo") != std::string::npos || tag.find("beta") != std::string::npos ||
            tag.find("proto") != std::string::npos || tag.find("sample") != std::string::npos ||
            tag.find("taikenban") != std::string::npos || tag.find("kiosk") != std::string::npos ||
            tag.find("promo") != std::string::npos || tag.find("preview") != std::string::npos) {
            outSpecial = true;
        }
    }
}

inline std::uint8_t RegionMaskFromHeader(std::string_view headerRegion) {
    std::uint8_t mask = 0;
    if (headerRegion.find('U') != std::string_view::npos || headerRegion.find('B') != std::string_view::npos) {
        mask |= kRegUSA;
    }
    if (headerRegion.find('E') != std::string_view::npos) {
        mask |= kRegEurope;
    }
    if (headerRegion.find('J') != std::string_view::npos) {
        mask |= kRegJapan;
    }
    if (headerRegion.find('T') != std::string_view::npos || headerRegion.find('A') != std::string_view::npos ||
        headerRegion.find('K') != std::string_view::npos) {
        mask |= kRegAsia;
    }
    return mask;
}

inline double ComputeTitleSimilarity(std::string_view aNorm, const std::vector<std::string> &aTokens,
                                     std::string_view bNorm, const std::vector<std::string> &bTokens) {
    if (aNorm.empty() || bNorm.empty() || aTokens.empty() || bTokens.empty()) {
        return 0.0;
    }
    if (aNorm == bNorm) {
        return 100.0;
    }

    std::size_t matchedA = 0;
    std::vector<bool> usedB(bTokens.size(), false);
    for (const auto &tokA : aTokens) {
        for (std::size_t j = 0; j < bTokens.size(); ++j) {
            if (!usedB[j] && tokA == bTokens[j]) {
                usedB[j] = true;
                ++matchedA;
                break;
            }
        }
    }
    const double dice =
        (2.0 * static_cast<double>(matchedA)) / static_cast<double>(aTokens.size() + bTokens.size());

    double containment = 0.0;
    if (matchedA == aTokens.size() && aTokens.size() >= 2) {
        containment = 0.85 * (static_cast<double>(aTokens.size()) / static_cast<double>(bTokens.size()));
        containment = std::max(containment, 0.72);
    } else if (matchedA == bTokens.size() && bTokens.size() >= 2) {
        containment = 0.80 * (static_cast<double>(bTokens.size()) / static_cast<double>(aTokens.size()));
    }

    std::string aCompact;
    std::string bCompact;
    for (const auto &t : aTokens) {
        aCompact += t;
    }
    for (const auto &t : bTokens) {
        bCompact += t;
    }
    double compactScore = 0.0;
    if (aCompact == bCompact) {
        compactScore = 0.98;
    } else if (aCompact.size() >= 5 && bCompact.size() >= 5 &&
               (bCompact.find(aCompact) != std::string::npos || aCompact.find(bCompact) != std::string::npos)) {
        const double minLen = static_cast<double>(std::min(aCompact.size(), bCompact.size()));
        const double maxLen = static_cast<double>(std::max(aCompact.size(), bCompact.size()));
        compactScore = 0.65 + 0.30 * (minLen / maxLen);
    }

    const double firstBonus =
        (!aTokens.empty() && !bTokens.empty() && aTokens.front() == bTokens.front()) ? 0.04 : 0.0;
    const double best = std::min(1.0, std::max({dice, containment, compactScore}) + firstBonus);
    return best * 100.0;
}

inline std::string ToLibretroName(std::string_view name) {
    std::string out;
    out.reserve(name.size());
    for (const char ch : name) {
        if (ch == '&' || ch == '*' || ch == '/' || ch == ':' || ch == '`' || ch == '<' || ch == '>' ||
            ch == '?' || ch == '\\' || ch == '|' || ch == '"') {
            out.push_back('_');
        } else {
            out.push_back(ch);
        }
    }
    return out;
}

inline std::string UrlEncode(std::string_view text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(text.size() * 2);
    for (const unsigned char ch : text) {
        if (std::isalnum(ch) || ch == '-' || ch == '_' || ch == '.' || ch == '~') {
            out.push_back(static_cast<char>(ch));
        } else {
            out.push_back('%');
            out.push_back(kHex[(ch >> 4) & 0x0F]);
            out.push_back(kHex[ch & 0x0F]);
        }
    }
    return out;
}

inline bool IsGenericWikipediaArticle(std::string_view rawTitle) {
    const std::string lower = ToLowerAscii(rawTitle);
    if (lower == "sega saturn" || lower == "sega" || lower == "video game" || lower.starts_with("list of ") ||
        lower.starts_with("category:") || lower.find("(disambiguation)") != std::string::npos ||
        lower.find("sega saturn games") != std::string::npos) {
        return true;
    }
    return false;
}

} // namespace platform::uwp::shell::cover_helpers
