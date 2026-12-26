#include "disc_watcher.hpp"

#include <ymir/media/host_cd.hpp>
#include <ymir/media/saturn_header.hpp>
#include <ymir/media/scsi.hpp>
#include <ymir/util/bit_ops.hpp>
#include <ymir/util/string.hpp>

#include <array>
#include <chrono>
#include <span>
#include <utility>

namespace platform::uwp::shell {

namespace {

    namespace host = ymir::media::host;
    namespace scsi = ymir::scsi;

    constexpr std::chrono::seconds kPollInterval{2};
    constexpr std::chrono::seconds kNoDriveInterval{30}; // consoles without a drive
    constexpr int kMaxReadAttempts = 5;

    enum class Presence { Empty, Loading, Ready, Changed };

    Presence CheckPresence(host::DeviceHandle handle) {
        // An empty drive answers this command without an error, unlike TEST UNIT READY, which would add a failure to
        // the log on every poll
        std::array<uint8, 8> event{};
        const auto cdb = scsi::op::MakeGetEventStatusNotification(true, scsi::notif_class::kMediaStatus,
                                                                  static_cast<uint16>(event.size()));
        uint32 size = 0;
        if (host::SendSCSIInCommand(handle, cdb, event, size) && size >= 6) {
            const bool hasEvent = !bit::test<7>(event[2]) && bit::extract<0, 2>(event[2]) == 0x4;
            if (hasEvent && !bit::test<1>(event[5])) {
                return Presence::Empty;
            }
        }

        host::SCSIResult result{};
        if (host::TestUnitReady(handle, result)) {
            return Presence::Ready;
        }
        if (result.senseKey == 0x2 && result.asc == 0x04) {
            return Presence::Loading;
        }
        if (result.senseKey == 0x6 && result.asc == 0x28) {
            return Presence::Changed;
        }
        return Presence::Empty;
    }

    bool ReadHeader(host::DeviceHandle handle, DetectedDisc &out) {
        std::array<uint8, 2352> sector{};
        const auto cdb = scsi::op::MakeReadCD(0, 1, 0xF8, 0);
        uint32 size = 0;
        if (!host::SendSCSIInCommand(handle, cdb, sector, size) || size < sector.size()) {
            return false;
        }
        ymir::media::SaturnHeader header{};
        if (header.ReadFrom(std::span{sector}.subspan(0x10))) {
            out.kind = DetectedDisc::Kind::Saturn;
            out.title = header.gameTitle.empty() ? std::string{"Unnamed game"}
                                                 : ::util::TranslateSaturnString(header.gameTitle);
            out.areas = header.compatAreaCode;
        } else {
            out.kind = DetectedDisc::Kind::NotSaturn;
        }
        return true;
    }

} // namespace

std::string DiscAreasToString(ymir::media::AreaCode areas) {
    using ymir::media::AreaCode;
    static constexpr std::pair<AreaCode, const char *> kNames[] = {
        {AreaCode::Japan, "Japan"},
        {AreaCode::NorthAmerica, "USA"},
        {AreaCode::EuropePAL, "Europe"},
        {AreaCode::AsiaNTSC, "Asia"},
        {AreaCode::Korea, "Korea"},
        {AreaCode::AsiaPAL, "Asia PAL"},
        {AreaCode::CentralSouthAmericaNTSC, "Latin America"},
        {AreaCode::CentralSouthAmericaPAL, "Latin America PAL"},
    };
    std::string text;
    for (const auto &[area, name] : kNames) {
        if (BitmaskEnum(areas).AnyOf(area)) {
            text += text.empty() ? "" : " / ";
            text += name;
        }
    }
    return text;
}

DiscWatcher::~DiscWatcher() {
    {
        std::scoped_lock lock{m_mutex};
        m_stop = true;
    }
    m_cv.notify_all();
    if (m_thread.joinable()) {
        m_thread.join();
    }
}

void DiscWatcher::SetEnabled(bool enabled) {
    {
        std::scoped_lock lock{m_mutex};
        if (m_enabled == enabled) {
            return;
        }
        m_enabled = enabled;
        m_recheck = enabled;
    }
    if (enabled && !m_thread.joinable()) {
        m_thread = std::thread{[this] { Run(); }};
    }
    m_cv.notify_all();
}

bool DiscWatcher::TakeChange(DetectedDisc &out) {
    std::scoped_lock lock{m_mutex};
    if (!std::exchange(m_changed, false)) {
        return false;
    }
    out = m_disc;
    return true;
}

void DiscWatcher::Publish(DetectedDisc disc) {
    std::scoped_lock lock{m_mutex};
    if (disc.kind == m_disc.kind && disc.title == m_disc.title && disc.areas == m_disc.areas) {
        return;
    }
    m_disc = std::move(disc);
    m_changed = true;
}

void DiscWatcher::Run() {
    host::DeviceHandle handle = host::kInvalidDeviceHandle;
    bool identified = false;
    int attempts = 0;
    std::chrono::milliseconds wait{0};

    std::unique_lock lock{m_mutex};
    while (true) {
        m_cv.wait_for(lock, wait, [this] { return m_stop || !m_enabled || m_recheck; });
        m_cv.wait(lock, [this] { return m_stop || m_enabled; });
        if (m_stop) {
            break;
        }
        if (std::exchange(m_recheck, false)) {
            identified = false;
            attempts = 0;
        }
        lock.unlock();

        wait = kPollInterval;
        if (handle == host::kInvalidDeviceHandle) {
            const auto drives = host::EnumerateHostCDDrives();
            if (!drives.empty()) {
                handle = host::OpenCDDrive(drives.front().path);
            } else {
                wait = kNoDriveInterval;
            }
        }
        if (handle != host::kInvalidDeviceHandle) {
            switch (CheckPresence(handle)) {
            case Presence::Empty:
                identified = false;
                attempts = 0;
                Publish({});
                break;
            case Presence::Changed:
                identified = false;
                attempts = 0;
                break;
            case Presence::Loading: break;
            case Presence::Ready:
                if (!identified) {
                    DetectedDisc disc{};
                    identified = ReadHeader(handle, disc);
                    if (!identified && ++attempts >= kMaxReadAttempts) {
                        // Audio and DVD discs reject the read
                        disc.kind = DetectedDisc::Kind::NotSaturn;
                        identified = true;
                    }
                    if (identified) {
                        Publish(std::move(disc));
                    }
                }
                break;
            }
        }
        lock.lock();
    }
    lock.unlock();
    if (handle != host::kInvalidDeviceHandle) {
        host::CloseDeviceHandle(handle);
    }
}

} // namespace platform::uwp::shell
