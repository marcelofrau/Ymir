#pragma once

/**
@file
@brief Cover art and on-demand game metadata for the game grid of the Xbox shell.

Covers are read from `<profile>/covers/`, named after the product number on the disc (for example `MK-81009.png`) or
after the disc image file (`Sonic Jam.jpg`). When a cover or game synopsis is missing locally, background workers
match the game against a locally cached index of the official Libretro Sega Saturn boxart repository (single CDN
download per game, ~100% accurate Redump naming) and query Wikipedia with strict title/context validation.

Both local cover decoding/downscaling and remote fetches run off the UI thread so scrolling stays at 60 fps.
Live diagnostics are exposed for the Xbox REST probe (`/api/catalog`).

Only compiled when YMIR_PLATFORM_UWP is set.
*/

#include <platform/uwp/shell/game_library.hpp>
#include <platform/uwp/shell/theme.hpp>

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace app::services {

class GraphicsService;

} // namespace app::services

namespace platform::uwp::shell {

/// @brief Rich metadata stored per game in `shell_metadata.toml` and shown in the catalog UI.
struct GameMetadata {
    std::string displayTitle;
    std::string description;
    std::string coverSource; // "local", "libretro", "wikipedia", "none"
    std::string matchedName; // Matched Libretro filename or Wikipedia article title
    double matchScore = 0.0;
    bool descriptionChecked = false;
};

/// @brief Loads and keeps the cover textures and on-demand metadata of the game grid.
class CoverCache {
public:
    /// @brief Largest cover edge kept in memory, in pixels; bigger images are scaled down.
    static constexpr std::uint32_t kMaxEdge = 256;

    /// @brief Creates the cache.
    /// @param[in] folder the folder with the cover images (`<profile>/covers`)
    /// @param[in] metadataPath where fetched metadata is cached (`<profile>/state/shell_metadata.toml`)
    explicit CoverCache(std::filesystem::path folder, std::filesystem::path metadataPath = {});
    ~CoverCache();

    CoverCache(const CoverCache &) = delete;
    CoverCache &operator=(const CoverCache &) = delete;

    /// @brief Allows a few more decoded covers to be uploaded to D3D12 this frame. Call once per frame.
    void BeginFrame() {
        m_uploadBudget = 4;
    }

    /// @brief Retrieves the cover of a game, uploading any background-decoded cover or queueing an async load/fetch.
    const ThemeAsset *Find(app::services::GraphicsService &graphics, const GameEntry &game);

    /// @brief Retrieves the cached or downloaded synopsis/description of a game, prioritizing its fetch if needed.
    std::string FindDescription(const GameEntry &game);

    /// @brief Retrieves a cleaner canonical display title (from matched Libretro/Wikipedia metadata), if available.
    std::string FindDisplayTitle(const GameEntry &game) const;

    /// @brief Queues background cover loading/fetching for all games in the library automatically.
    void PrefetchGames(const std::vector<GameEntry> &games);

    /// @brief Re-queues missing/failed items (or all items if `force` is true, deleting cached metadata/covers state).
    void Refresh(bool force = false);

    /// @brief Clears all in-memory and queued state (used when resetting saved data).
    void Clear();

    /// @brief Returns structured JSON diagnostics for the REST probe (`/api/catalog`).
    nlohmann::json GetDiagnosticsJson(const std::vector<GameEntry> &games) const;

    /// @brief Runs a live HTTPS + storage + Libretro matching diagnostic probe (`POST /api/catalog/probe`).
    nlohmann::json RunNetworkProbe(const std::vector<GameEntry> &games);

private:
    struct Cover {
        ThemeAsset asset;
        std::vector<std::uint8_t> rgba; // kept for texture re-creation when the graphics backend changes
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        bool valid = false;
    };

    struct DecodedCover {
        std::vector<std::uint8_t> rgba;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        std::string source;
    };

    struct IndexEntry {
        std::string rawName;         // Exact Libretro filename without ".png"
        std::string displayTitle;    // Title with region/disc tags stripped
        std::string normalizedTitle; // Lowercase alphanumeric normalized title
        std::vector<std::string> tokens;
        std::uint8_t regionMask = 0; // bit0=U, bit1=E, bit2=J, bit3=T/A, bit4=W
        int discNumber = 0;          // 0 = unspecified/single disc, 1..N = Disc N
        bool isSpecial = false;      // Demo, Beta, Proto, Sample, Taikenban, Kiosk
    };

    struct FetchTask {
        GameEntry game;
        bool needCover = false;
        bool needDescription = false;
        bool highPriority = false;
    };

    struct GameDiag {
        std::string coverStatus = "pending"; // "pending", "loading", "ready", "not_found", "error"
        std::string coverSource;
        std::string matchedName;
        double matchScore = 0.0;
        std::string descStatus = "pending"; // "pending", "ready", "not_found"
        std::uint64_t lastFetchMs = 0;
        int lastHttpStatus = 0;
        std::string lastError;
    };

    bool TryDecodeLocalCover(const GameEntry &game, DecodedCover &outDecoded) const;
    bool DecodeAndDownscale(std::string_view rawBytes, DecodedCover &outDecoded) const;
    void EnqueueTask(const GameEntry &game, bool needCover, bool needDescription, bool highPriority);
    void WorkerLoop(std::stop_token stopToken, int workerIndex);
    void EnsureLibretroIndexLoaded(void *httpClientRaw);
    bool LoadIndexFromDisk(const std::filesystem::path &indexPath, bool &outIsFresh);
    void SaveIndexToDisk(const std::filesystem::path &indexPath, const std::vector<std::string> &rawNames) const;
    void BuildIndexEntries(const std::vector<std::string> &rawNames);
    const IndexEntry *MatchLibretroIndex(const GameEntry &game, double &outScore) const;

    void LoadMetadataCache();
    void SaveMetadataCacheLocked() const;
    void MaybeFlushMetadata(bool force);

    std::filesystem::path m_folder;
    std::filesystem::path m_metadataPath;
    std::filesystem::path m_indexPath;

    // UI-thread only map of uploaded GPU textures (keyed by game path UTF-8).
    std::unordered_map<std::string, std::unique_ptr<Cover>> m_covers;
    int m_uploadBudget = 0;

    // Shared state protected by m_mutex.
    mutable std::mutex m_mutex;
    std::condition_variable_any m_cv;
    std::vector<FetchTask> m_queue;
    std::unordered_set<std::string> m_queuedCoverKeys;
    std::unordered_set<std::string> m_queuedDescKeys;
    std::unordered_set<std::string> m_attemptedCovers;
    std::unordered_set<std::string> m_attemptedDescriptions;
    std::unordered_map<std::string, DecodedCover> m_decodedReady; // ready for UI-thread D3D12 upload
    std::unordered_map<std::string, GameMetadata> m_metadata;     // keyed by MetadataKey(game)
    std::unordered_map<std::string, GameDiag> m_diags;            // keyed by game path UTF-8
    bool m_metadataDirty = false;
    std::chrono::steady_clock::time_point m_lastMetadataSave = std::chrono::steady_clock::now();

    // Libretro Saturn boxart index (loaded once per session / cached 7 days on disk).
    std::mutex m_indexInitMutex;
    mutable std::mutex m_indexMutex;
    std::vector<IndexEntry> m_indexEntries;
    bool m_indexFetchAttempted = false;
    bool m_indexLoaded = false;
    std::string m_indexSource = "unloaded"; // "disk_cache", "github_api", "fallback_direct"
    std::string m_indexError;

    std::atomic<bool> m_pendingClearTextures{false};
    std::atomic<int> m_workersStarted{0};
    std::string m_workerInitError;

    // Telemetry counters.
    std::atomic<int> m_inFlight{0};
    std::atomic<std::uint64_t> m_httpRequests{0};
    std::atomic<std::uint64_t> m_httpSuccesses{0};
    std::atomic<std::uint64_t> m_httpFailures{0};
    std::atomic<std::uint64_t> m_localHits{0};
    std::atomic<std::uint64_t> m_libretroHits{0};
    std::atomic<std::uint64_t> m_wikiCoverHits{0};

    std::vector<std::jthread> m_workers;
};

} // namespace platform::uwp::shell
