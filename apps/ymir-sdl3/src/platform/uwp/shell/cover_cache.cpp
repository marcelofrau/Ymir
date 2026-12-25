#include "cover_cache.hpp"

#include "file_system.hpp"
#include "shell_log.hpp"

#include <app/services/graphics_service.hpp>

#ifdef GetCurrentTime
    #undef GetCurrentTime
#endif
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.h>

#include <fmt/format.h>
#include <nlohmann/json.hpp>
#include <stb_image.h>
#include <toml++/toml.hpp>
#include <ymir/version.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace platform::uwp::shell {

namespace {

    constexpr std::uint64_t kMaxCoverBytes = 16ull * 1024 * 1024;
    constexpr int kWorkerCount = 2;
    constexpr double kMinLibretroScore = 52.0;

    enum RegionBit : std::uint8_t {
        kRegUSA = 1u << 0,
        kRegEurope = 1u << 1,
        kRegJapan = 1u << 2,
        kRegAsia = 1u << 3,
        kRegWorld = 1u << 4,
    };

    std::string ToUtf8(const std::filesystem::path &path) {
        const std::u8string text = path.u8string();
        return {text.begin(), text.end()};
    }

    std::string ToLowerAscii(std::string_view input) {
        std::string out;
        out.reserve(input.size());
        for (const unsigned char ch : input) {
            out.push_back(static_cast<char>(std::tolower(ch)));
        }
        return out;
    }

    std::string MetadataKey(const GameEntry &game) {
        if (!game.productCode.empty()) {
            return game.productCode;
        }
        if (!game.title.empty()) {
            return game.title;
        }
        return ToUtf8(game.path.stem());
    }

    std::string SanitizeFilename(std::string_view name) {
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

    bool IsUppercasePreservedWord(std::string_view lowerWord) {
        static constexpr std::array<std::string_view, 26> kWords{
            "ii",  "iii", "iv",  "vi",  "vii", "viii", "ix",  "xi",  "xii", "usa", "dx",  "ex",  "vs",
            "3d",  "2d",  "rpg", "hd",  "gt",  "gp",   "gp2", "f1",  "nba", "nfl", "nhl", "wwf", "snk",
        };
        return std::find(kWords.begin(), kWords.end(), lowerWord) != kWords.end();
    }

    /// @brief Strips parenthesized/bracketed tags like `(USA)`, `(Disc 1)`, `[!]` and normalizes whitespace & casing
    /// while preserving Roman numerals (II, III, IV...) and common Saturn acronyms (USA, DX, 3D, VS, etc.).
    std::string CleanGameTitle(std::string_view raw) {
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

        // Collapse whitespace and trim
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

        // Convert ALL-CAPS Saturn header titles to smart Title Case while preserving Roman numerals and acronyms.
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

    /// @brief Normalizes a title into lowercase alphanumeric words for fuzzy comparison.
    std::string NormalizeForMatch(std::string_view raw, std::vector<std::string> &outTokens) {
        outTokens.clear();
        std::string current;
        auto flushToken = [&]() {
            if (current.empty()) {
                return;
            }
            // Unify common Roman/Arabic numerals so "Virtua Fighter II" matches "Virtua Fighter 2" and vice versa.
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

        // Handle trailing ", The" -> move "the" to the front or strip leading "the" consistently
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

    /// @brief Extracts region mask, disc number, and demo/beta flag from parenthesized tags in a filename.
    void ParseFilenameTags(std::string_view name, std::uint8_t &outRegionMask, int &outDiscNum, bool &outSpecial) {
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

    std::uint8_t RegionMaskFromHeader(std::string_view headerRegion) {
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

    /// @brief Computes similarity in [0, 100] between two normalized titles and their token lists.
    double ComputeTitleSimilarity(std::string_view aNorm, const std::vector<std::string> &aTokens,
                                  std::string_view bNorm, const std::vector<std::string> &bTokens) {
        if (aNorm.empty() || bNorm.empty() || aTokens.empty() || bTokens.empty()) {
            return 0.0;
        }
        if (aNorm == bNorm) {
            return 100.0;
        }

        // Token Dice coefficient + ordered-prefix bonus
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
        const double dice = (2.0 * static_cast<double>(matchedA)) / static_cast<double>(aTokens.size() + bTokens.size());

        // Check whether all query tokens appear in target (common when target has a subtitle)
        double containment = 0.0;
        if (matchedA == aTokens.size() && aTokens.size() >= 2) {
            containment = 0.85 * (static_cast<double>(aTokens.size()) / static_cast<double>(bTokens.size()));
            containment = std::max(containment, 0.72);
        } else if (matchedA == bTokens.size() && bTokens.size() >= 2) {
            containment = 0.80 * (static_cast<double>(bTokens.size()) / static_cast<double>(aTokens.size()));
        }

        // Compact alphanumeric match (handles "VirtuaFighter2" vs "Virtua Fighter 2" or "BioHazard" vs "Bio Hazard")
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

        // First-token alignment bonus
        const double firstBonus = (!aTokens.empty() && !bTokens.empty() && aTokens.front() == bTokens.front()) ? 0.04 : 0.0;
        const double best = std::min(1.0, std::max({dice, containment, compactScore}) + firstBonus);
        return best * 100.0;
    }

    /// @brief Sanitizes characters according to Libretro Thumbnail naming rules (`&*/:`"`<>?\|` -> `_`).
    std::string ToLibretroName(std::string_view name) {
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

    std::string UrlEncode(std::string_view text) {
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

    struct HttpResult {
        std::optional<std::string> bytes;
        int statusCode = 0;
        std::string error;
    };

    HttpResult HttpGetBytesDetailed(winrt::Windows::Web::Http::HttpClient &client, std::string_view url,
                                    std::atomic<std::uint64_t> &reqCount, std::atomic<std::uint64_t> &okCount,
                                    std::atomic<std::uint64_t> &failCount) {
        HttpResult res{};
        reqCount.fetch_add(1, std::memory_order_relaxed);
        try {
            const winrt::Windows::Foundation::Uri uri{winrt::to_hstring(url)};
            auto response = client.GetAsync(uri).get();
            res.statusCode = static_cast<int>(response.StatusCode());
            if (!response.IsSuccessStatusCode()) {
                failCount.fetch_add(1, std::memory_order_relaxed);
                res.error = fmt::format("HTTP {}", res.statusCode);
                return res;
            }
            auto buffer = response.Content().ReadAsBufferAsync().get();
            const std::uint32_t len = buffer.Length();
            if (len == 0 || len > kMaxCoverBytes) {
                failCount.fetch_add(1, std::memory_order_relaxed);
                res.error = fmt::format("Invalid body length {}", len);
                return res;
            }
            const auto reader = winrt::Windows::Storage::Streams::DataReader::FromBuffer(buffer);
            std::string bytes(len, '\0');
            reader.ReadBytes(
                winrt::array_view<std::uint8_t>(reinterpret_cast<std::uint8_t *>(bytes.data()),
                                                reinterpret_cast<std::uint8_t *>(bytes.data() + len)));
            okCount.fetch_add(1, std::memory_order_relaxed);
            res.bytes = std::move(bytes);
            return res;
        } catch (const winrt::hresult_error &e) {
            failCount.fetch_add(1, std::memory_order_relaxed);
            res.error = fmt::format("WinRT 0x{:08X}: {}", static_cast<std::uint32_t>(e.code().value),
                                    winrt::to_string(e.message()));
            return res;
        } catch (const std::exception &e) {
            failCount.fetch_add(1, std::memory_order_relaxed);
            res.error = e.what();
            return res;
        } catch (...) {
            failCount.fetch_add(1, std::memory_order_relaxed);
            res.error = "Unknown HTTP exception";
            return res;
        }
    }

    std::optional<std::string> HttpGetBytes(winrt::Windows::Web::Http::HttpClient &client, std::string_view url,
                                            std::atomic<std::uint64_t> &reqCount,
                                            std::atomic<std::uint64_t> &okCount,
                                            std::atomic<std::uint64_t> &failCount) {
        return HttpGetBytesDetailed(client, url, reqCount, okCount, failCount).bytes;
    }

    bool IsGenericWikipediaArticle(std::string_view rawTitle) {
        const std::string lower = ToLowerAscii(rawTitle);
        if (lower == "sega saturn" || lower == "sega" || lower == "video game" ||
            lower.starts_with("list of ") || lower.starts_with("category:") ||
            lower.find("(disambiguation)") != std::string::npos ||
            lower.find("sega saturn games") != std::string::npos) {
            return true;
        }
        return false;
    }

    struct WikiInfo {
        std::string articleTitle;
        std::string extract;
        std::string thumbnailUrl;
        double confidence = 0.0;
    };

    /// @brief Queries Wikipedia with up to 5 search candidates and validates title + Saturn/game relevance so
    /// unrelated articles ("Sega Saturn", "List of...", movies) are never accepted as game metadata.
    WikiInfo QueryWikipediaValidated(winrt::Windows::Web::Http::HttpClient &client, std::string_view gameTitle,
                                     std::atomic<std::uint64_t> &reqCount, std::atomic<std::uint64_t> &okCount,
                                     std::atomic<std::uint64_t> &failCount) {
        WikiInfo best{};
        if (gameTitle.empty()) {
            return best;
        }

        std::vector<std::string> queryTokens;
        const std::string queryNorm = NormalizeForMatch(gameTitle, queryTokens);
        if (queryTokens.empty()) {
            return best;
        }

        const std::string query = std::string{gameTitle} + " Sega Saturn";
        const std::string url =
            "https://en.wikipedia.org/w/api.php?action=query&format=json&generator=search&gsrsearch=" +
            UrlEncode(query) +
            "&gsrlimit=5&prop=extracts|pageimages&exintro=1&explaintext=1&exchars=560&piprop=thumbnail&pithumbsize=512";

        const std::optional<std::string> body = HttpGetBytes(client, url, reqCount, okCount, failCount);
        if (!body) {
            return best;
        }

        try {
            const auto doc = nlohmann::json::parse(*body, nullptr, false);
            if (doc.is_discarded() || !doc.contains("query") || !doc["query"].contains("pages")) {
                return best;
            }

            double bestScore = 0.0;
            for (const auto &[pageId, page] : doc["query"]["pages"].items()) {
                (void)pageId;
                if (!page.contains("title") || !page["title"].is_string()) {
                    continue;
                }
                const std::string rawTitle = page["title"].get<std::string>();
                if (IsGenericWikipediaArticle(rawTitle)) {
                    continue;
                }

                std::string strippedTitle = rawTitle;
                if (const std::size_t paren = strippedTitle.find(" ("); paren != std::string::npos) {
                    strippedTitle.erase(paren);
                }

                std::vector<std::string> candTokens;
                const std::string candNorm = NormalizeForMatch(strippedTitle, candTokens);
                const double titleSim = ComputeTitleSimilarity(queryNorm, queryTokens, candNorm, candTokens);
                if (titleSim < 50.0) {
                    continue;
                }

                std::string extract;
                if (page.contains("extract") && page["extract"].is_string()) {
                    extract = page["extract"].get<std::string>();
                    for (char &ch : extract) {
                        if (ch == '\n' || ch == '\r') {
                            ch = ' ';
                        }
                    }
                }
                const std::string lowerExtract = ToLowerAscii(extract);
                const bool mentionsSaturn = lowerExtract.find("saturn") != std::string::npos;
                const bool mentionsGame = lowerExtract.find("video game") != std::string::npos ||
                                          lowerExtract.find("arcade game") != std::string::npos ||
                                          lowerExtract.find("developed by") != std::string::npos ||
                                          lowerExtract.find("published by") != std::string::npos ||
                                          lowerExtract.find("sega") != std::string::npos;
                if (!mentionsSaturn && !mentionsGame) {
                    continue;
                }

                double score = titleSim + (mentionsSaturn ? 18.0 : 4.0);
                if (score > bestScore) {
                    bestScore = score;
                    best.articleTitle = strippedTitle;
                    best.extract = std::move(extract);
                    best.confidence = titleSim;
                    best.thumbnailUrl.clear();
                    if (page.contains("thumbnail") && page["thumbnail"].contains("source") &&
                        page["thumbnail"]["source"].is_string()) {
                        const std::string thumb = page["thumbnail"]["source"].get<std::string>();
                        const std::string lowerThumb = ToLowerAscii(thumb);
                        // Skip generic SVG icons or Sega Saturn console hardware photos
                        if (lowerThumb.find(".svg") == std::string::npos &&
                            lowerThumb.find("sega-saturn-console") == std::string::npos) {
                            best.thumbnailUrl = thumb;
                        }
                    }
                }
            }
        } catch (...) {
        }
        return best;
    }

    /// @brief Scales an RGBA image down by averaging boxes of source pixels.
    std::vector<std::uint8_t> BoxDownscale(const std::uint8_t *src, int srcW, int srcH, int dstW, int dstH) {
        std::vector<std::uint8_t> dst(static_cast<std::size_t>(dstW) * dstH * 4);
        for (int y = 0; y < dstH; ++y) {
            const int y0 = y * srcH / dstH;
            const int y1 = std::max(y0 + 1, (y + 1) * srcH / dstH);
            for (int x = 0; x < dstW; ++x) {
                const int x0 = x * srcW / dstW;
                const int x1 = std::max(x0 + 1, (x + 1) * srcW / dstW);
                std::array<std::uint32_t, 4> sum{};
                for (int sy = y0; sy < y1; ++sy) {
                    for (int sx = x0; sx < x1; ++sx) {
                        const std::uint8_t *p = src + (static_cast<std::size_t>(sy) * srcW + sx) * 4;
                        for (int c = 0; c < 4; ++c) {
                            sum[c] += p[c];
                        }
                    }
                }
                const auto count = static_cast<std::uint32_t>((y1 - y0) * (x1 - x0));
                for (int c = 0; c < 4; ++c) {
                    dst[(static_cast<std::size_t>(y) * dstW + x) * 4 + c] = static_cast<std::uint8_t>(sum[c] / count);
                }
            }
        }
        return dst;
    }

    const char *DetectImageExtension(std::string_view bytes) {
        if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
            static_cast<unsigned char>(bytes[1]) == 0xD8 && static_cast<unsigned char>(bytes[2]) == 0xFF) {
            return ".jpg";
        }
        return ".png";
    }

} // namespace

CoverCache::CoverCache(std::filesystem::path folder, std::filesystem::path metadataPath)
    : m_folder(std::move(folder))
    , m_metadataPath(std::move(metadataPath)) {
    if (!m_metadataPath.empty()) {
        m_indexPath = m_metadataPath.parent_path() / "libretro_saturn_boxarts.txt";
    }
    LoadMetadataCache();
    for (int i = 0; i < kWorkerCount; ++i) {
        m_workers.emplace_back([this, i](std::stop_token stopToken) { WorkerLoop(stopToken, i); });
    }
}

CoverCache::~CoverCache() {
    for (auto &worker : m_workers) {
        if (worker.joinable()) {
            worker.request_stop();
        }
    }
    m_cv.notify_all();
    m_workers.clear();
    MaybeFlushMetadata(true);
}

void CoverCache::Clear() {
    {
        std::scoped_lock lock{m_mutex};
        m_queue.clear();
        m_queuedCoverKeys.clear();
        m_queuedDescKeys.clear();
        m_attemptedCovers.clear();
        m_attemptedDescriptions.clear();
        m_decodedReady.clear();
        m_metadata.clear();
        m_diags.clear();
        m_metadataDirty = false;
    }
    m_covers.clear();
}

void CoverCache::PrefetchGames(const std::vector<GameEntry> &games) {
    // Queue in reverse order so the first items in the grid sit at the top of the low-priority stack and load first.
    for (auto it = games.rbegin(); it != games.rend(); ++it) {
        EnqueueTask(*it, true, false, false);
    }
}

void CoverCache::Refresh(bool force) {
    {
        std::scoped_lock lock{m_mutex};
        m_attemptedCovers.clear();
        m_attemptedDescriptions.clear();
        m_queuedCoverKeys.clear();
        m_queuedDescKeys.clear();
        m_queue.clear();
        if (force) {
            m_metadata.clear();
            m_decodedReady.clear();
            m_diags.clear();
            m_metadataDirty = true;
        }
    }
    if (force) {
        m_pendingClearTextures.store(true, std::memory_order_release);
        {
            std::scoped_lock idxLock{m_indexMutex};
            m_indexFetchAttempted = false;
        }
        MaybeFlushMetadata(true);
    }
    m_cv.notify_all();
}

const ThemeAsset *CoverCache::Find(app::services::GraphicsService &graphics, const GameEntry &game) {
    if (m_pendingClearTextures.exchange(false, std::memory_order_acq_rel)) {
        m_covers.clear();
    }
    const std::string key = ToUtf8(game.path);

    // Check if a background worker finished decoding a cover for this game and upload it within our frame budget.
    if (m_uploadBudget > 0) {
        std::optional<DecodedCover> ready;
        {
            std::scoped_lock lock{m_mutex};
            if (auto it = m_decodedReady.find(key); it != m_decodedReady.end()) {
                ready = std::move(it->second);
                m_decodedReady.erase(it);
            }
        }
        if (ready && !ready->rgba.empty() && ready->width > 0 && ready->height > 0) {
            --m_uploadBudget;
            auto cover = std::make_unique<Cover>();
            cover->rgba = std::move(ready->rgba);
            cover->width = ready->width;
            cover->height = ready->height;
            const Cover *source = cover.get();
            auto texture = graphics.CreateTexture(
                {
                    .width = cover->width,
                    .height = cover->height,
                    .format = app::gfx::PixelFormat::R8G8B8A8_UNORM,
                    .access = app::gfx::TextureAccess::Static,
                    .name = "[Ymir] Shell cover",
                },
                [source](app::gfx::GUITextureHandle, bool, void *pixels, size_t pitch) {
                    auto *bytes = static_cast<std::uint8_t *>(pixels);
                    const std::size_t row = static_cast<std::size_t>(source->width) * 4u;
                    for (std::uint32_t y = 0; y < source->height; ++y) {
                        std::memcpy(bytes + y * pitch, source->rgba.data() + y * row, row);
                    }
                });
            if (texture) {
                cover->asset.texture = texture.Value();
                cover->asset.textureWidth = static_cast<float>(cover->width);
                cover->asset.textureHeight = static_cast<float>(cover->height);
                cover->valid = true;
                const ThemeAsset *asset = &cover->asset;
                m_covers[key] = std::move(cover);
                return asset;
            }
        }
    }

    if (auto it = m_covers.find(key); it != m_covers.end()) {
        return it->second != nullptr && it->second->valid ? &it->second->asset : nullptr;
    }

    // Queue asynchronous local-disk load + remote fetch if missing. Never block the UI thread with file I/O or decode.
    EnqueueTask(game, true, false, false);
    return nullptr;
}

std::string CoverCache::FindDescription(const GameEntry &game) {
    const std::string metaKey = MetadataKey(game);
    {
        std::scoped_lock lock{m_mutex};
        if (auto it = m_metadata.find(metaKey); it != m_metadata.end()) {
            if (!it->second.description.empty()) {
                return it->second.description;
            }
            if (it->second.descriptionChecked) {
                return {};
            }
        }
    }
    // Focused game in the details pane gets high priority for both description and cover (if still missing).
    EnqueueTask(game, false, true, true);
    return {};
}

std::string CoverCache::FindDisplayTitle(const GameEntry &game) const {
    const std::string metaKey = MetadataKey(game);
    std::scoped_lock lock{m_mutex};
    if (auto it = m_metadata.find(metaKey); it != m_metadata.end() && !it->second.displayTitle.empty()) {
        return it->second.displayTitle;
    }
    return {};
}

void CoverCache::EnqueueTask(const GameEntry &game, bool needCover, bool needDescription, bool highPriority) {
    const std::string coverKey = ToUtf8(game.path);
    const std::string metaKey = MetadataKey(game);

    std::scoped_lock lock{m_mutex};
    if (needCover && m_attemptedCovers.contains(coverKey)) {
        needCover = false;
    }
    if (needDescription && m_attemptedDescriptions.contains(metaKey)) {
        needDescription = false;
    }
    if (!needCover && !needDescription) {
        return;
    }

    // Merge into an existing queued task for the same game instead of running duplicate work.
    for (auto it = m_queue.begin(); it != m_queue.end(); ++it) {
        if (ToUtf8(it->game.path) == coverKey) {
            it->needCover = it->needCover || needCover;
            it->needDescription = it->needDescription || needDescription;
            if (highPriority && !it->highPriority) {
                it->highPriority = true;
                FetchTask promoted = std::move(*it);
                m_queue.erase(it);
                m_queue.push_back(std::move(promoted));
            }
            if (needCover) {
                m_attemptedCovers.insert(coverKey);
            }
            if (needDescription) {
                m_attemptedDescriptions.insert(metaKey);
            }
            m_cv.notify_one();
            return;
        }
    }

    if (needCover) {
        m_attemptedCovers.insert(coverKey);
        m_queuedCoverKeys.insert(coverKey);
    }
    if (needDescription) {
        m_attemptedDescriptions.insert(metaKey);
        m_queuedDescKeys.insert(metaKey);
    }

    FetchTask task{.game = game, .needCover = needCover, .needDescription = needDescription, .highPriority = highPriority};
    if (highPriority) {
        m_queue.push_back(std::move(task));
    } else {
        // Put normal background grid covers near the front (popped from back -> FIFO among low-priority, LIFO for focused)
        auto insertPos = m_queue.begin();
        while (insertPos != m_queue.end() && !insertPos->highPriority) {
            ++insertPos;
        }
        m_queue.insert(insertPos, std::move(task));
    }
    m_cv.notify_one();
}

bool CoverCache::DecodeAndDownscale(std::string_view rawBytes, DecodedCover &outDecoded) const {
    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc *decoded = stbi_load_from_memory(reinterpret_cast<const stbi_uc *>(rawBytes.data()),
                                             static_cast<int>(rawBytes.size()), &width, &height, &channels, 4);
    if (decoded == nullptr || width <= 0 || height <= 0) {
        if (decoded != nullptr) {
            stbi_image_free(decoded);
        }
        return false;
    }

    const float scale = std::min(1.0f, static_cast<float>(kMaxEdge) / static_cast<float>(std::max(width, height)));
    const int dstW = std::max(1, static_cast<int>(width * scale));
    const int dstH = std::max(1, static_cast<int>(height * scale));
    if (dstW != width || dstH != height) {
        outDecoded.rgba = BoxDownscale(decoded, width, height, dstW, dstH);
    } else {
        outDecoded.rgba.assign(decoded, decoded + static_cast<std::size_t>(width) * height * 4);
    }
    stbi_image_free(decoded);
    outDecoded.width = static_cast<std::uint32_t>(dstW);
    outDecoded.height = static_cast<std::uint32_t>(dstH);
    return true;
}

bool CoverCache::TryDecodeLocalCover(const GameEntry &game, DecodedCover &outDecoded) const {
    std::vector<std::filesystem::path> candidates;
    for (const char *ext : {".png", ".jpg", ".jpeg"}) {
        if (!game.productCode.empty()) {
            const std::string safeCode = SanitizeFilename(game.productCode);
            candidates.push_back(
                m_folder / std::filesystem::path{std::u8string{safeCode.begin(), safeCode.end()}}.concat(ext));
            if (safeCode != game.productCode) {
                candidates.push_back(
                    m_folder /
                    std::filesystem::path{std::u8string{game.productCode.begin(), game.productCode.end()}}.concat(ext));
            }
        }
        candidates.push_back(m_folder / std::filesystem::path{game.path.stem()}.concat(ext));
    }

    for (const std::filesystem::path &candidate : candidates) {
        const std::optional<std::string> data = fs::ReadWholeFile(candidate, kMaxCoverBytes);
        if (!data) {
            continue;
        }
        if (DecodeAndDownscale(*data, outDecoded)) {
            outDecoded.source = "local";
            return true;
        }
        devlog::warn<grp::shell>("Could not decode local cover {}", candidate);
    }
    return false;
}

bool CoverCache::LoadIndexFromDisk(const std::filesystem::path &indexPath, bool &outIsFresh) {
    outIsFresh = false;
    if (indexPath.empty()) {
        return false;
    }
    const std::optional<std::string> raw = fs::ReadWholeFile(indexPath, 8ull * 1024 * 1024);
    if (!raw) {
        return false;
    }
    std::error_code ec{};
    const auto writeTime = std::filesystem::last_write_time(indexPath, ec);
    if (!ec) {
        const auto age = std::filesystem::file_time_type::clock::now() - writeTime;
        outIsFresh = (age < std::chrono::hours{24 * 7});
    } else {
        outIsFresh = true;
    }

    std::istringstream in{*raw};
    std::vector<std::string> names;
    std::string line;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
            line.pop_back();
        }
        if (!line.empty()) {
            names.push_back(std::move(line));
        }
    }
    if (names.size() < 100) {
        return false;
    }
    BuildIndexEntries(names);
    return true;
}

void CoverCache::SaveIndexToDisk(const std::filesystem::path &indexPath,
                                 const std::vector<std::string> &rawNames) const {
    if (indexPath.empty() || rawNames.empty()) {
        return;
    }
    std::string data;
    data.reserve(rawNames.size() * 48);
    for (const auto &name : rawNames) {
        data.append(name);
        data.push_back('\n');
    }
    fs::WriteWholeFile(indexPath, data);
}

void CoverCache::BuildIndexEntries(const std::vector<std::string> &rawNames) {
    std::vector<IndexEntry> built;
    built.reserve(rawNames.size());
    for (const std::string &raw : rawNames) {
        IndexEntry entry{};
        entry.rawName = raw;
        entry.displayTitle = CleanGameTitle(raw);
        entry.normalizedTitle = NormalizeForMatch(entry.displayTitle, entry.tokens);
        ParseFilenameTags(raw, entry.regionMask, entry.discNumber, entry.isSpecial);
        built.push_back(std::move(entry));
    }
    m_indexEntries = std::move(built);
    m_indexLoaded = !m_indexEntries.empty();
}

void CoverCache::EnsureLibretroIndexLoaded(void *httpClientRaw) {
    // Serialize index initialization so Worker 1 waits cleanly while Worker 0 loads/downloads the 2,540-entry index.
    std::scoped_lock initLock{m_indexInitMutex};
    {
        std::scoped_lock lk{m_indexMutex};
        if (m_indexFetchAttempted) {
            return;
        }
        m_indexFetchAttempted = true;
    }

    bool diskFresh = false;
    bool loadedFromDisk = false;
    {
        std::scoped_lock lk{m_indexMutex};
        loadedFromDisk = LoadIndexFromDisk(m_indexPath, diskFresh);
        if (loadedFromDisk) {
            m_indexSource = "disk_cache";
            devlog::info<grp::shell>("Loaded {} Libretro Saturn boxart entries from local index cache (fresh={})",
                                     m_indexEntries.size(), diskFresh);
        }
    }
    if (loadedFromDisk && diskFresh) {
        return;
    }

    auto *client = static_cast<winrt::Windows::Web::Http::HttpClient *>(httpClientRaw);
    if (client == nullptr) {
        return;
    }

    static constexpr std::string_view kTreeUrl =
        "https://api.github.com/repos/libretro-thumbnails/Sega_-_Saturn/git/trees/master?recursive=1";
    const HttpResult res =
        HttpGetBytesDetailed(*client, kTreeUrl, m_httpRequests, m_httpSuccesses, m_httpFailures);
    if (!res.bytes) {
        std::scoped_lock lk{m_indexMutex};
        if (!m_indexLoaded) {
            m_indexSource = "fallback_direct";
            m_indexError =
                res.error.empty() ? "Could not download Libretro Saturn index from GitHub API" : res.error;
        }
        devlog::warn<grp::shell>("Libretro Saturn index fetch failed: {}", m_indexError);
        return;
    }

    try {
        const auto doc = nlohmann::json::parse(*res.bytes, nullptr, false);
        if (doc.is_discarded() || !doc.contains("tree") || !doc["tree"].is_array()) {
            std::scoped_lock lk{m_indexMutex};
            m_indexError = "Invalid JSON returned by GitHub tree API";
            return;
        }

        std::vector<std::string> names;
        names.reserve(3000);
        constexpr std::string_view kPrefix = "Named_Boxarts/";
        constexpr std::string_view kSuffix = ".png";
        for (const auto &node : doc["tree"]) {
            if (!node.contains("path") || !node["path"].is_string()) {
                continue;
            }
            const std::string path = node["path"].get<std::string>();
            if (path.size() > kPrefix.size() + kSuffix.size() && path.starts_with(kPrefix) && path.ends_with(kSuffix)) {
                names.emplace_back(path.substr(kPrefix.size(), path.size() - kPrefix.size() - kSuffix.size()));
            }
        }

        if (!names.empty()) {
            SaveIndexToDisk(m_indexPath, names);
            std::scoped_lock lk{m_indexMutex};
            BuildIndexEntries(names);
            m_indexSource = "github_api";
            m_indexError.clear();
            devlog::info<grp::shell>("Downloaded and cached {} Libretro Saturn boxart entries", m_indexEntries.size());
        }
    } catch (const std::exception &ex) {
        std::scoped_lock lk{m_indexMutex};
        m_indexError = ex.what();
    }
}

const CoverCache::IndexEntry *CoverCache::MatchLibretroIndex(const GameEntry &game, double &outScore) const {
    outScore = 0.0;
    std::scoped_lock lk{m_indexMutex};
    if (m_indexEntries.empty()) {
        return nullptr;
    }

    const std::string stem = ToUtf8(game.path.stem());
    const std::string cleanStem = CleanGameTitle(stem);
    const std::string cleanTitle = CleanGameTitle(game.title);

    std::vector<std::string> stemTokens;
    const std::string stemNorm = NormalizeForMatch(cleanStem, stemTokens);
    std::vector<std::string> titleTokens;
    const std::string titleNorm = NormalizeForMatch(cleanTitle, titleTokens);

    std::uint8_t fileRegionMask = 0;
    int fileDiscNum = 0;
    bool fileSpecial = false;
    ParseFilenameTags(stem, fileRegionMask, fileDiscNum, fileSpecial);
    const std::uint8_t wantRegion = fileRegionMask != 0 ? fileRegionMask : RegionMaskFromHeader(game.region);

    const IndexEntry *best = nullptr;
    double bestTotal = 0.0;
    double bestTitleSim = 0.0;

    for (const IndexEntry &entry : m_indexEntries) {
        const double simStem = ComputeTitleSimilarity(stemNorm, stemTokens, entry.normalizedTitle, entry.tokens);
        const double simTitle = ComputeTitleSimilarity(titleNorm, titleTokens, entry.normalizedTitle, entry.tokens);
        const double titleSim = std::max(simStem, simTitle);
        if (titleSim < kMinLibretroScore) {
            continue;
        }

        double score = titleSim;

        // Region alignment
        if (wantRegion != 0) {
            if ((entry.regionMask & wantRegion) != 0) {
                score += 12.0;
            } else if ((entry.regionMask & kRegWorld) != 0) {
                score += 6.0;
            } else {
                score -= 5.0;
            }
        } else if ((entry.regionMask & kRegUSA) != 0) {
            score += 4.0;
        }

        // Multi-disc alignment
        if (fileDiscNum > 0) {
            if (entry.discNumber == fileDiscNum) {
                score += 6.0;
            } else if (entry.discNumber == 0) {
                score += 2.0; // Generic multi-disc cover
            } else {
                score -= 5.0;
            }
        } else if (entry.discNumber > 1) {
            score -= 4.0; // Prefer single-disc or Disc 1 cover when unspecified
        }

        // Avoid matching demos/betas/samples for retail releases
        if (entry.isSpecial && !fileSpecial) {
            score -= 25.0;
        } else if (!entry.isSpecial && fileSpecial) {
            score -= 5.0;
        }

        if (score > bestTotal) {
            bestTotal = score;
            bestTitleSim = titleSim;
            best = &entry;
        }
    }

    if (best != nullptr && bestTitleSim >= kMinLibretroScore) {
        outScore = bestTitleSim;
        return best;
    }
    return nullptr;
}

void CoverCache::WorkerLoop(std::stop_token stopToken, int workerIndex) {
    (void)workerIndex;
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }

    winrt::Windows::Web::Http::HttpClient client{nullptr};
    try {
        client = winrt::Windows::Web::Http::HttpClient{};
    } catch (const winrt::hresult_error &e) {
        std::scoped_lock lk{m_mutex};
        m_workerInitError = fmt::format("HttpClient init HR=0x{:08X}: {}", static_cast<std::uint32_t>(e.code().value),
                                        winrt::to_string(e.message()));
        devlog::warn<grp::shell>("Cover worker failed to create HttpClient: {}", m_workerInitError);
        return;
    } catch (...) {
        std::scoped_lock lk{m_mutex};
        m_workerInitError = "HttpClient init threw unknown exception";
        return;
    }

    // Set a simple RFC-valid User-Agent in its own try/catch so a header quirk never kills the cover worker thread.
    try {
        client.DefaultRequestHeaders().UserAgent().Append(
            winrt::Windows::Web::Http::Headers::HttpProductInfoHeaderValue{L"YmirSaturnEmulator",
                                                                           winrt::to_hstring(Ymir_VERSION)});
    } catch (...) {
    }
    m_workersStarted.fetch_add(1, std::memory_order_relaxed);

    while (!stopToken.stop_requested()) {
        FetchTask task{};
        {
            std::unique_lock lock{m_mutex};
            m_cv.wait(lock, stopToken, [this] { return !m_queue.empty(); });
            if (stopToken.stop_requested() || m_queue.empty()) {
                break;
            }
            task = std::move(m_queue.back());
            m_queue.pop_back();
            m_queuedCoverKeys.erase(ToUtf8(task.game.path));
            m_queuedDescKeys.erase(MetadataKey(task.game));
        }

        m_inFlight.fetch_add(1, std::memory_order_relaxed);
        const auto t0 = std::chrono::steady_clock::now();
        const std::string coverKey = ToUtf8(task.game.path);
        const std::string metaKey = MetadataKey(task.game);
        const std::string stem = ToUtf8(task.game.path.stem());
        const std::string cleanStem = CleanGameTitle(stem);
        const std::string cleanTitle = CleanGameTitle(task.game.title);

        GameDiag diag{};
        {
            std::scoped_lock lk{m_mutex};
            if (auto it = m_diags.find(coverKey); it != m_diags.end()) {
                diag = it->second;
            }
            diag.coverStatus = task.needCover ? "loading" : diag.coverStatus;
            m_diags[coverKey] = diag;
        }

        // Step 1: Fast local disk cover load (off UI thread!).
        bool haveCover = false;
        if (task.needCover) {
            DecodedCover localDecoded{};
            if (TryDecodeLocalCover(task.game, localDecoded)) {
                haveCover = true;
                m_localHits.fetch_add(1, std::memory_order_relaxed);
                diag.coverStatus = "ready";
                diag.coverSource = "local";
                std::scoped_lock lk{m_mutex};
                m_decodedReady[coverKey] = std::move(localDecoded);
            }
        }

        // Step 2: Load the Libretro Saturn boxart index (cached locally 7 days) and find exact canonical match.
        std::string canonicalTitle = !cleanStem.empty() ? cleanStem : cleanTitle;
        std::string matchedLibretroRaw;
        double matchScore = 0.0;
        if (task.needCover || task.needDescription) {
            EnsureLibretroIndexLoaded(&client);
            if (const IndexEntry *match = MatchLibretroIndex(task.game, matchScore)) {
                matchedLibretroRaw = match->rawName;
                if (!match->displayTitle.empty()) {
                    canonicalTitle = match->displayTitle;
                }
                diag.matchedName = matchedLibretroRaw;
                diag.matchScore = matchScore;

                // Persist canonical display title right away so the catalog grid & details card look crisp.
                std::scoped_lock lk{m_mutex};
                auto &meta = m_metadata[metaKey];
                if (meta.displayTitle != canonicalTitle) {
                    meta.displayTitle = canonicalTitle;
                    meta.matchedName = matchedLibretroRaw;
                    meta.matchScore = matchScore;
                    m_metadataDirty = true;
                }
            }
        }

        // Step 3: Download boxart if still missing locally (single guaranteed CDN GET when matched in index!).
        std::optional<std::string> downloadedImageBytes;
        std::string downloadedSource;
        if (task.needCover && !haveCover && !stopToken.stop_requested()) {
            if (!matchedLibretroRaw.empty()) {
                const std::string encoded = UrlEncode(matchedLibretroRaw);
                // Prefer raw.githubusercontent.com (same repo as the boxart tree index; thumbnails.libretro.com often
                // returns 404 on valid filenames and adds an unnecessary round-trip).
                const std::string rawUrl =
                    "https://raw.githubusercontent.com/libretro-thumbnails/Sega_-_Saturn/master/Named_Boxarts/" +
                    encoded + ".png";
                HttpResult dl = HttpGetBytesDetailed(client, rawUrl, m_httpRequests, m_httpSuccesses, m_httpFailures);
                diag.lastHttpStatus = dl.statusCode;
                if (!dl.bytes && !stopToken.stop_requested()) {
                    const std::string cdnUrl =
                        "https://thumbnails.libretro.com/Sega%20-%20Saturn/Named_Boxarts/" + encoded + ".png";
                    dl = HttpGetBytesDetailed(client, cdnUrl, m_httpRequests, m_httpSuccesses, m_httpFailures);
                    diag.lastHttpStatus = dl.statusCode;
                }
                if (dl.bytes) {
                    downloadedImageBytes = std::move(dl.bytes);
                    downloadedSource = "libretro";
                    m_libretroHits.fetch_add(1, std::memory_order_relaxed);
                    devlog::info<grp::shell>("Downloaded cover via Libretro index (score={:.1f}): {}", matchScore,
                                             matchedLibretroRaw);
                } else {
                    diag.lastError = fmt::format("Libretro download failed for '{}': {}", matchedLibretroRaw, dl.error);
                    devlog::warn<grp::shell>("{}", diag.lastError);
                }
            } else {
                // Index unavailable or no confident match -> try a compact, deduplicated direct Libretro fallback.
                std::vector<std::string> regions;
                if (task.game.region.find('U') != std::string::npos) {
                    regions.emplace_back("USA");
                }
                if (task.game.region.find('E') != std::string::npos) {
                    regions.emplace_back("Europe");
                }
                if (task.game.region.find('J') != std::string::npos) {
                    regions.emplace_back("Japan");
                }
                for (const char *fb : {"USA", "Japan", "Europe"}) {
                    if (std::find(regions.begin(), regions.end(), fb) == regions.end()) {
                        regions.emplace_back(fb);
                    }
                }

                std::vector<std::string> candidates;
                std::unordered_set<std::string> seen;
                auto addCandidate = [&](std::string c) {
                    if (!c.empty() && seen.insert(c).second) {
                        candidates.push_back(std::move(c));
                    }
                };
                if (!stem.empty()) {
                    addCandidate(ToLibretroName(stem));
                }
                for (const std::string &base : {cleanStem, cleanTitle}) {
                    if (base.empty()) {
                        continue;
                    }
                    const std::string safeBase = ToLibretroName(base);
                    for (const std::string &reg : regions) {
                        addCandidate(safeBase + " (" + reg + ")");
                    }
                }

                for (const std::string &cand : candidates) {
                    if (stopToken.stop_requested()) {
                        break;
                    }
                    const std::string url =
                        "https://thumbnails.libretro.com/Sega%20-%20Saturn/Named_Boxarts/" + UrlEncode(cand) + ".png";
                    downloadedImageBytes = HttpGetBytes(client, url, m_httpRequests, m_httpSuccesses, m_httpFailures);
                    if (downloadedImageBytes) {
                        downloadedSource = "libretro";
                        diag.matchedName = cand;
                        diag.matchScore = 100.0;
                        m_libretroHits.fetch_add(1, std::memory_order_relaxed);
                        devlog::info<grp::shell>("Downloaded cover from Libretro CDN (direct): {}", cand);
                        break;
                    }
                }
            }
        }

        // Step 4: Fetch validated Wikipedia synopsis ONLY when description is needed (or as last-resort cover fallback).
        const bool needWiki =
            !stopToken.stop_requested() && (task.needDescription || (task.needCover && !haveCover && !downloadedImageBytes));
        if (needWiki) {
            bool alreadyHaveDesc = false;
            {
                std::scoped_lock lk{m_mutex};
                if (auto it = m_metadata.find(metaKey); it != m_metadata.end()) {
                    alreadyHaveDesc = !it->second.description.empty() || it->second.descriptionChecked;
                }
            }
            if (!alreadyHaveDesc || (task.needCover && !haveCover && !downloadedImageBytes)) {
                const WikiInfo wiki =
                    QueryWikipediaValidated(client, canonicalTitle, m_httpRequests, m_httpSuccesses, m_httpFailures);
                {
                    std::scoped_lock lk{m_mutex};
                    auto &meta = m_metadata[metaKey];
                    meta.descriptionChecked = true;
                    if (!wiki.extract.empty()) {
                        meta.description = wiki.extract;
                        if (meta.displayTitle.empty() && !wiki.articleTitle.empty()) {
                            meta.displayTitle = wiki.articleTitle;
                        }
                        diag.descStatus = "ready";
                    } else if (meta.description.empty()) {
                        diag.descStatus = "not_found";
                    }
                    m_metadataDirty = true;
                }

                // Last-resort cover fallback: only accept high-confidence Wikipedia game thumbnail.
                if (task.needCover && !haveCover && !downloadedImageBytes && !wiki.thumbnailUrl.empty() &&
                    wiki.confidence >= 70.0 && !stopToken.stop_requested()) {
                    downloadedImageBytes =
                        HttpGetBytes(client, wiki.thumbnailUrl, m_httpRequests, m_httpSuccesses, m_httpFailures);
                    if (downloadedImageBytes) {
                        downloadedSource = "wikipedia";
                        diag.matchedName = wiki.articleTitle;
                        diag.matchScore = wiki.confidence;
                        m_wikiCoverHits.fetch_add(1, std::memory_order_relaxed);
                        devlog::info<grp::shell>("Downloaded cover from Wikipedia (score={:.1f}): {}", wiki.confidence,
                                                 wiki.articleTitle);
                    }
                }
            }
        }

        // Step 5: Decode, downscale, and persist downloaded cover to disk + queue ready RGBA for UI thread upload.
        if (task.needCover && !haveCover) {
            if (downloadedImageBytes) {
                DecodedCover decoded{};
                if (DecodeAndDownscale(*downloadedImageBytes, decoded)) {
                    decoded.source = downloadedSource;
                    const std::string fileBase =
                        SanitizeFilename(!task.game.productCode.empty() ? task.game.productCode : stem);
                    const char *ext = DetectImageExtension(*downloadedImageBytes);
                    const std::filesystem::path savePath =
                        m_folder / std::filesystem::path{std::u8string{fileBase.begin(), fileBase.end()}}.concat(ext);
                    if (!fs::WriteWholeFile(savePath, *downloadedImageBytes)) {
                        diag.lastError = "Downloaded cover decoded OK, but failed writing cache file: " + ToUtf8(savePath);
                        devlog::warn<grp::shell>("{}", diag.lastError);
                    }

                    diag.coverStatus = "ready";
                    diag.coverSource = downloadedSource;
                    {
                        std::scoped_lock lk{m_mutex};
                        m_decodedReady[coverKey] = std::move(decoded);
                        auto &meta = m_metadata[metaKey];
                        meta.coverSource = downloadedSource;
                        if (!diag.matchedName.empty()) {
                            meta.matchedName = diag.matchedName;
                            meta.matchScore = diag.matchScore;
                        }
                        m_metadataDirty = true;
                    }
                } else {
                    diag.coverStatus = "error";
                    diag.lastError = "stb_image failed to decode downloaded cover bytes";
                }
            } else {
                diag.coverStatus = "not_found";
                diag.coverSource = "none";
            }
        }

        diag.lastFetchMs = static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
        bool queueEmpty = false;
        {
            std::scoped_lock lk{m_mutex};
            if (auto it = m_metadata.find(metaKey); it != m_metadata.end() && !it->second.description.empty()) {
                diag.descStatus = "ready";
            }
            m_diags[coverKey] = std::move(diag);
            queueEmpty = m_queue.empty();
        }

        m_inFlight.fetch_sub(1, std::memory_order_relaxed);
        MaybeFlushMetadata(queueEmpty);
    }
}

void CoverCache::LoadMetadataCache() {
    if (m_metadataPath.empty()) {
        return;
    }
    const std::optional<std::string> raw = fs::ReadWholeFile(m_metadataPath, 8ull * 1024 * 1024);
    if (!raw) {
        return;
    }
    auto parseResult = toml::parse(*raw);
    if (parseResult.failed()) {
        return;
    }
    std::scoped_lock lock{m_mutex};
    if (const toml::array *list = parseResult.table()["entry"].as_array()) {
        for (const toml::node &node : *list) {
            if (const toml::table *tbl = node.as_table()) {
                const std::string key = (*tbl)["key"].value_or(std::string{});
                if (key.empty()) {
                    continue;
                }
                GameMetadata meta{};
                meta.displayTitle = (*tbl)["display_title"].value_or(std::string{});
                meta.description = (*tbl)["description"].value_or(std::string{});
                meta.coverSource = (*tbl)["cover_source"].value_or(std::string{});
                meta.matchedName = (*tbl)["matched_name"].value_or(std::string{});
                meta.matchScore = (*tbl)["match_score"].value_or(0.0);
                meta.descriptionChecked = (*tbl)["desc_checked"].value_or(!meta.description.empty());
                m_metadata[key] = std::move(meta);
            }
        }
    }
}

void CoverCache::SaveMetadataCacheLocked() const {
    if (m_metadataPath.empty()) {
        return;
    }
    toml::array list;
    for (const auto &[key, meta] : m_metadata) {
        if (meta.description.empty() && meta.displayTitle.empty() && !meta.descriptionChecked) {
            continue;
        }
        list.push_back(toml::table{
            {"key", key},
            {"display_title", meta.displayTitle},
            {"description", meta.description},
            {"cover_source", meta.coverSource},
            {"matched_name", meta.matchedName},
            {"match_score", meta.matchScore},
            {"desc_checked", meta.descriptionChecked},
        });
    }
    toml::table tbl{{"entry", std::move(list)}};
    std::ostringstream oss;
    oss << tbl;
    fs::WriteWholeFile(m_metadataPath, oss.str());
}

void CoverCache::MaybeFlushMetadata(bool force) {
    std::scoped_lock lock{m_mutex};
    if (!m_metadataDirty) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (!force && (now - m_lastMetadataSave) < std::chrono::seconds{2}) {
        return;
    }
    SaveMetadataCacheLocked();
    m_metadataDirty = false;
    m_lastMetadataSave = now;
}

nlohmann::json CoverCache::GetDiagnosticsJson(const std::vector<GameEntry> &games) const {
    nlohmann::json indexJson;
    {
        std::scoped_lock idxLock{m_indexMutex};
        indexJson = {
            {"loaded", m_indexLoaded},
            {"entryCount", m_indexEntries.size()},
            {"source", m_indexSource},
            {"error", m_indexError},
        };
    }

    std::size_t queueLen = 0;
    std::size_t readyUploads = 0;
    std::size_t cachedMetadataCount = 0;
    nlohmann::json gameRows = nlohmann::json::array();

    {
        std::scoped_lock lk{m_mutex};
        queueLen = m_queue.size();
        readyUploads = m_decodedReady.size();
        cachedMetadataCount = m_metadata.size();

        for (const GameEntry &g : games) {
            const std::string coverKey = ToUtf8(g.path);
            const std::string metaKey = MetadataKey(g);
            nlohmann::json row{
                {"title", g.title},
                {"productCode", g.productCode},
                {"region", g.region},
                {"file", ToUtf8(g.path.filename())},
            };
            if (auto mit = m_metadata.find(metaKey); mit != m_metadata.end()) {
                row["displayTitle"] = mit->second.displayTitle;
                row["hasDescription"] = !mit->second.description.empty();
                row["matchedName"] = mit->second.matchedName;
                row["matchScore"] = mit->second.matchScore;
                if (!mit->second.coverSource.empty()) {
                    row["coverSource"] = mit->second.coverSource;
                }
            }
            if (auto dit = m_diags.find(coverKey); dit != m_diags.end()) {
                row["coverStatus"] = dit->second.coverStatus;
                if (!dit->second.coverSource.empty()) {
                    row["coverSource"] = dit->second.coverSource;
                }
                if (!dit->second.matchedName.empty()) {
                    row["matchedName"] = dit->second.matchedName;
                    row["matchScore"] = dit->second.matchScore;
                }
                row["descStatus"] = dit->second.descStatus;
                row["lastFetchMs"] = dit->second.lastFetchMs;
                if (dit->second.lastHttpStatus != 0) {
                    row["lastHttpStatus"] = dit->second.lastHttpStatus;
                }
                if (!dit->second.lastError.empty()) {
                    row["lastError"] = dit->second.lastError;
                }
            }
            gameRows.push_back(std::move(row));
        }
    }

    return {
        {"libretroIndex", std::move(indexJson)},
        {"workers",
         {
             {"count", kWorkerCount},
             {"started", m_workersStarted.load(std::memory_order_relaxed)},
             {"initError", m_workerInitError},
             {"inFlight", m_inFlight.load(std::memory_order_relaxed)},
             {"queued", queueLen},
             {"decodedAwaitingUpload", readyUploads},
         }},
        {"stats",
         {
             {"metadataEntries", cachedMetadataCount},
             {"localCoverHits", m_localHits.load(std::memory_order_relaxed)},
             {"libretroCoverHits", m_libretroHits.load(std::memory_order_relaxed)},
             {"wikipediaCoverHits", m_wikiCoverHits.load(std::memory_order_relaxed)},
             {"httpRequests", m_httpRequests.load(std::memory_order_relaxed)},
             {"httpSuccesses", m_httpSuccesses.load(std::memory_order_relaxed)},
             {"httpFailures", m_httpFailures.load(std::memory_order_relaxed)},
         }},
        {"games", std::move(gameRows)},
    };
}

nlohmann::json CoverCache::RunNetworkProbe(const std::vector<GameEntry> &games) {
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
    }

    nlohmann::json result{};
    result["coversFolder"] = ToUtf8(m_folder);
    result["metadataPath"] = ToUtf8(m_metadataPath);
    result["indexPath"] = ToUtf8(m_indexPath);

    // 1. Storage write/read probe in covers/
    {
        const std::filesystem::path probeFile = m_folder / ".cover_probe.tmp";
        const bool wrote = fs::WriteWholeFile(probeFile, "ymir-cover-probe");
        const auto readBack = wrote ? fs::ReadWholeFile(probeFile, 1024) : std::nullopt;
        std::error_code ec{};
        std::filesystem::remove(probeFile, ec);
        result["storageProbe"] = {
            {"coversWritable", wrote},
            {"coversReadable", readBack.has_value() && *readBack == "ymir-cover-probe"},
        };
    }

    // 2. Live HTTPS checks
    nlohmann::json httpChecks = nlohmann::json::array();
    winrt::Windows::Web::Http::HttpClient client{nullptr};
    try {
        client = winrt::Windows::Web::Http::HttpClient{};
        try {
            client.DefaultRequestHeaders().UserAgent().Append(
                winrt::Windows::Web::Http::Headers::HttpProductInfoHeaderValue{L"YmirSaturnEmulator",
                                                                               winrt::to_hstring(Ymir_VERSION)});
        } catch (...) {
        }
    } catch (const winrt::hresult_error &e) {
        result["httpClientError"] =
            fmt::format("HR=0x{:08X}: {}", static_cast<std::uint32_t>(e.code().value), winrt::to_string(e.message()));
        return result;
    }

    std::atomic<std::uint64_t> dummyReq{0}, dummyOk{0}, dummyFail{0};
    const std::array<std::pair<const char *, const char *>, 4> urls{{
        {"github_libretro_tree", "https://api.github.com/repos/libretro-thumbnails/Sega_-_Saturn/git/trees/master?recursive=1"},
        {"libretro_cdn_sample", "https://thumbnails.libretro.com/Sega%20-%20Saturn/Named_Boxarts/Sonic%20Jam%20(USA).png"},
        {"github_raw_sample", "https://raw.githubusercontent.com/libretro-thumbnails/Sega_-_Saturn/master/Named_Boxarts/Sonic%20Jam%20(USA).png"},
        {"wikipedia_sample", "https://en.wikipedia.org/w/api.php?action=query&format=json&titles=Sonic_Jam&prop=extracts&exintro=1&explaintext=1&exchars=120"},
    }};
    for (const auto &[label, url] : urls) {
        const auto t0 = std::chrono::steady_clock::now();
        const HttpResult r = HttpGetBytesDetailed(client, url, dummyReq, dummyOk, dummyFail);
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        httpChecks.push_back({
            {"name", label},
            {"url", url},
            {"ok", r.bytes.has_value()},
            {"httpStatus", r.statusCode},
            {"bytes", r.bytes ? r.bytes->size() : 0},
            {"durationMs", ms},
            {"error", r.error},
        });
    }
    result["httpChecks"] = std::move(httpChecks);

    // 3. Ensure index loaded and report sample matching on first 10 library games
    EnsureLibretroIndexLoaded(&client);
    nlohmann::json sampleMatches = nlohmann::json::array();
    const std::size_t sampleCount = std::min<std::size_t>(games.size(), 10);
    for (std::size_t i = 0; i < sampleCount; ++i) {
        double score = 0.0;
        const IndexEntry *match = MatchLibretroIndex(games[i], score);
        sampleMatches.push_back({
            {"title", games[i].title},
            {"file", ToUtf8(games[i].path.filename())},
            {"region", games[i].region},
            {"matchedName", match != nullptr ? match->rawName : std::string{}},
            {"score", score},
        });
    }
    result["sampleMatches"] = std::move(sampleMatches);
    return result;
}

} // namespace platform::uwp::shell
