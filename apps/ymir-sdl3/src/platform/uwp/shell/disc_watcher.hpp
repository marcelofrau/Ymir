#pragma once

/**
@file
@brief Notices discs inserted into the console's optical drive while the shell is on screen.

The drive is only used while the watcher is enabled, so it never competes with a running game.
*/

#include <ymir/media/media_defs.hpp>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace platform::uwp::shell {

/// @brief What is in the optical drive.
struct DetectedDisc {
    enum class Kind {
        None,      ///< No disc, or not checked yet
        Saturn,    ///< A Sega Saturn disc
        NotSaturn, ///< A disc without a Saturn header, or that cannot be read
    };
    Kind kind = Kind::None;
    std::string title;
    ymir::media::AreaCode areas = ymir::media::AreaCode::None; ///< Regions the disc is compatible with
};

/// @brief Converts the regions of a disc to a short text, such as `Japan / USA`.
[[nodiscard]] std::string DiscAreasToString(ymir::media::AreaCode areas);

/// @brief Polls the optical drive on its own thread.
class DiscWatcher {
public:
    DiscWatcher() = default;
    ~DiscWatcher();

    DiscWatcher(const DiscWatcher &) = delete;
    DiscWatcher &operator=(const DiscWatcher &) = delete;

    /// @brief Enables or disables polling. The thread starts the first time it is enabled. The disc is checked again
    /// every time polling is enabled, since it can be swapped in the meantime.
    void SetEnabled(bool enabled);

    /// @brief Retrieves the disc if it changed since the last call. Never waits for the drive.
    /// @param[out] out receives the disc
    /// @return `true` if there was a change
    bool TakeChange(DetectedDisc &out);

private:
    void Run();
    void Publish(DetectedDisc disc);

    std::thread m_thread;
    std::mutex m_mutex;
    std::condition_variable m_cv;
    bool m_enabled = false;
    bool m_recheck = false;
    bool m_stop = false;
    bool m_changed = false;
    DetectedDisc m_disc;
};

} // namespace platform::uwp::shell
