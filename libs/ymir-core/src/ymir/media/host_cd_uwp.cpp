#include <ymir/media/host_cd.hpp>
#include <ymir/media/scsi.hpp>

#include <ymir/util/bit_ops.hpp>
#include <ymir/util/data_ops.hpp>
#include <ymir/util/dev_log.hpp>

#include <winrt/Windows.Devices.Custom.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Core.h>

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
    #define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

// Host CD support for UWP / Xbox Dev Mode.
//
// An app on the console is refused every file and volume route to the disc drive (CreateFile on \\.\X: and the
// device requests that go with it). What does open is the drive's device interface through Windows.Devices.Custom,
// once the package declares the CD-ROM interface class ({53f56308-b6bf-11d0-94f2-00a0c91efb8b}) as a DeviceCapability;
// opened for reading and writing it takes IOCTL_SCSI_PASS_THROUGH. This is the same route Game Vault uses
// (xbox-game-vault/patches/retroarch-xbox-disc-drive.patch, uwp/uwp_cdrom.cpp).
//
// The frontend runs on the CoreWindow thread, where waiting for an asynchronous WinRT call is not allowed, so a
// worker thread of its own talks to the drive and the caller waits for it, pumping the window's events while it waits.

namespace ymir::media::host {

namespace grp {

    struct uwp {
        static constexpr bool enabled = true;
        static constexpr devlog::Level level = devlog::level::debug;
        static constexpr std::string_view name = "CD-Host-UWP";
    };

} // namespace grp

namespace {

    using winrt::Windows::Devices::Custom::CustomDevice;
    using winrt::Windows::Devices::Custom::DeviceAccessMode;
    using winrt::Windows::Devices::Custom::DeviceSharingMode;
    using winrt::Windows::Devices::Custom::IOControlAccessMode;
    using winrt::Windows::Devices::Custom::IOControlBufferingMethod;
    using winrt::Windows::Devices::Custom::IOControlCode;
    using winrt::Windows::Devices::Enumeration::DeviceInformation;
    using winrt::Windows::Storage::Streams::Buffer;

    // From ntddscsi.h, which keeps these away from apps.
    struct SCSI_PASS_THROUGH {
        USHORT Length;
        UCHAR ScsiStatus;
        UCHAR PathId;
        UCHAR TargetId;
        UCHAR Lun;
        UCHAR CdbLength;
        UCHAR SenseInfoLength;
        UCHAR DataIn;
        ULONG DataTransferLength;
        ULONG TimeOutValue;
        ULONG_PTR DataBufferOffset;
        ULONG SenseInfoOffset;
        UCHAR Cdb[16];
    };
    enum { SCSI_IOCTL_DATA_OUT = 0, SCSI_IOCTL_DATA_IN = 1, SCSI_IOCTL_DATA_UNSPECIFIED = 2 };

    // The structure, then room for the sense data. Data starts after both.
    constexpr uint32 kSptHeader = sizeof(SCSI_PASS_THROUGH) + 32;
    // One command moves at most this much. HostCDDevice prefetches up to 32 raw sectors of 2352 + 96 bytes each.
    constexpr uint32 kMaxData = 128 * 1024;
    // CD-ROM device interface class (GUID_DEVINTERFACE_CDROM)
    constexpr wchar_t kCdRomInterfaceQuery[] =
        L"System.Devices.InterfaceClassGuid:=\"{53f56308-b6bf-11d0-94f2-00a0c91efb8b}\"";

    // Handle payload. Only the device id is kept here; the WinRT objects live on the worker thread.
    struct DriveHandle {
        std::string id;
    };

    struct UwpCdrom {
        // Caller side: one caller at a time.
        std::mutex callMutex;
        std::mutex jobMutex;
        std::condition_variable jobCv;
        std::function<void()> job;
        bool jobDone = true;
        bool workerStarted = false;

        // Snapshot of the last enumeration.
        std::mutex devicesMutex;
        std::vector<HostDriveInfo> devices;

        // Worker side only.
        void *openHandle = nullptr;
        std::string openId;
        CustomDevice device{nullptr};
        Buffer inBuffer{nullptr};
        Buffer outBuffer{nullptr};

        static UwpCdrom &Instance() {
            static UwpCdrom instance{};
            return instance;
        }

        void WorkerMain() {
            winrt::init_apartment();
            for (;;) {
                std::unique_lock lk{jobMutex};
                jobCv.wait(lk, [this] { return !jobDone; });
                lk.unlock();
                try {
                    job();
                } catch (...) {
                    // A WinRT exception must never leave the worker stuck with a pending job.
                }
                lk.lock();
                jobDone = true;
                lk.unlock();
                jobCv.notify_all();
            }
        }

        void RunOnWorker(std::function<void()> work) {
            std::lock_guard one{callMutex};
            if (!workerStarted) {
                workerStarted = true;
                std::thread{[this] { WorkerMain(); }}.detach();
            }
            {
                std::lock_guard lk{jobMutex};
                job = std::move(work);
                jobDone = false;
            }
            jobCv.notify_all();

            // Called on the window's thread, the wait keeps the window's events moving: opening the drive does not
            // finish while that thread stands still.
            winrt::Windows::UI::Core::CoreWindow window{nullptr};
            try {
                window = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread();
            } catch (winrt::hresult_error const &) {
            }

            std::unique_lock lk{jobMutex};
            while (!jobCv.wait_for(lk, std::chrono::milliseconds{window ? 5 : 1000}, [this] { return jobDone; })) {
                if (!window) {
                    continue;
                }
                lk.unlock();
                try {
                    window.Dispatcher().ProcessEvents(
                        winrt::Windows::UI::Core::CoreProcessEventsOption::ProcessAllIfPresent);
                } catch (winrt::hresult_error const &) {
                }
                lk.lock();
            }
        }

        // Worker thread. Opens the drive, matching `hint` against a device id or name; falls back to the first drive.
        bool EnsureOpen(const std::string &hint) {
            if (device) {
                return true;
            }
            try {
                const auto found = DeviceInformation::FindAllAsync(kCdRomInterfaceQuery).get();
                if (found.Size() == 0) {
                    devlog::info<grp::uwp>("No optical drive interface found");
                    return false;
                }
                winrt::hstring target{};
                bool matched = false;
                for (uint32_t i = 0; i < found.Size(); ++i) {
                    const auto info = found.GetAt(i);
                    if (hint.empty() || winrt::to_string(info.Id()) == hint || winrt::to_string(info.Name()) == hint) {
                        target = info.Id();
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    target = found.GetAt(0).Id();
                }
                device =
                    CustomDevice::FromIdAsync(target, DeviceAccessMode::ReadWrite, DeviceSharingMode::Shared).get();
                if (!inBuffer) {
                    inBuffer = Buffer(kSptHeader + kMaxData);
                }
                if (!outBuffer) {
                    outBuffer = Buffer(kSptHeader + kMaxData);
                }
                openId = winrt::to_string(target);
                devlog::info<grp::uwp>("Opened optical drive {}", openId);
            } catch (winrt::hresult_error const &e) {
                devlog::warn<grp::uwp>("Could not open optical drive: error {:08x}", (uint32)e.code().value);
                device = nullptr;
                openId.clear();
            }
            return device != nullptr;
        }

        void Close() {
            device = nullptr;
            openId.clear();
            openHandle = nullptr;
        }

        // Worker thread. Sends one SCSI command. Returns true when the command went through (SCSI status 0).
        bool SendScsi(int dir, std::span<const uint8> cdb, std::span<uint8> buffer, uint32 &outSize) {
            outSize = 0;
            if (!device || cdb.size() > 16) {
                return false;
            }
            const uint32 len = (dir == 0) ? 0u : (uint32)buffer.size();
            if (len > kMaxData) {
                devlog::warn<grp::uwp>("SCSI command too large: {} bytes", len);
                return false;
            }

            SCSI_PASS_THROUGH spt{};
            spt.Length = sizeof(SCSI_PASS_THROUGH);
            spt.CdbLength = (UCHAR)cdb.size();
            spt.SenseInfoLength = 32;
            spt.DataIn = dir == 1 ? SCSI_IOCTL_DATA_IN : dir == 2 ? SCSI_IOCTL_DATA_OUT : SCSI_IOCTL_DATA_UNSPECIFIED;
            spt.DataTransferLength = len;
            spt.TimeOutValue = 20;
            spt.DataBufferOffset = kSptHeader;
            spt.SenseInfoOffset = sizeof(SCSI_PASS_THROUGH);
            std::copy(cdb.begin(), cdb.end(), std::begin(spt.Cdb));

            uint8 *p = inBuffer.data();
            std::memset(p, 0, kSptHeader);
            std::memcpy(p, &spt, sizeof(spt));
            if (dir == 2) {
                std::memcpy(p + kSptHeader, buffer.data(), len);
            }
            inBuffer.Length(kSptHeader + len);

            try {
                const uint32 n =
                    device
                        .SendIOControlAsync(
                            IOControlCode(0x04 /* IOCTL_SCSI_BASE */, 0x401 /* IOCTL_SCSI_PASS_THROUGH */,
                                          IOControlAccessMode::ReadWrite, IOControlBufferingMethod::Buffered),
                            inBuffer, outBuffer)
                        .get();
                if (n < sizeof(SCSI_PASS_THROUGH)) {
                    return false;
                }
                const uint8 *q = outBuffer.data();
                std::memcpy(&spt, q, sizeof(spt));
                if (spt.ScsiStatus != 0) {
                    const uint8 *sense = q + sizeof(SCSI_PASS_THROUGH);
                    devlog::debug<grp::uwp>("SCSI command {:02x} failed: status {:02x}, sense {:x}/{:02x}/{:02x}",
                                            cdb[0], spt.ScsiStatus, sense[2] & 15, sense[12], sense[13]);
                    return false;
                }
                if (dir == 1) {
                    const uint32 moved =
                        std::min<uint32>({(uint32)spt.DataTransferLength, len, n > kSptHeader ? n - kSptHeader : 0u});
                    std::memcpy(buffer.data(), q + kSptHeader, moved);
                    outSize = moved;
                }
                return true;
            } catch (winrt::hresult_error const &e) {
                // The drive went away (console resumed, disc tray); open it again next time.
                devlog::warn<grp::uwp>("SCSI command {:02x} threw: error {:08x}", cdb[0], (uint32)e.code().value);
                Close();
                return false;
            }
        }
    };

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// host_cd.hpp implementation

std::vector<HostDriveInfo> EnumerateHostCDDrives() {
    std::vector<HostDriveInfo> devices;
    UwpCdrom::Instance().RunOnWorker([&] {
        try {
            const auto found = DeviceInformation::FindAllAsync(kCdRomInterfaceQuery).get();
            for (uint32_t i = 0; i < found.Size(); ++i) {
                const auto info = found.GetAt(i);
                HostDriveInfo device{};
                device.path = winrt::to_string(info.Id());
                device.altPath = winrt::to_string(info.Name());
                device.driveState = DriveState::Unknown;
                devices.push_back(std::move(device));
            }
        } catch (winrt::hresult_error const &e) {
            devlog::warn<grp::uwp>("Could not enumerate optical drives: error {:08x}", (uint32)e.code().value);
        }
    });
    auto &state = UwpCdrom::Instance();
    std::lock_guard lk{state.devicesMutex};
    state.devices = devices;
    return devices;
}

std::vector<HostDriveInfo> GetEnumeratedHostCDDrives() {
    auto &state = UwpCdrom::Instance();
    std::lock_guard lk{state.devicesMutex};
    return state.devices;
}

DeviceHandle OpenCDDrive(std::string path) {
    auto *handle = new DriveHandle{std::move(path)};
    bool opened = false;
    UwpCdrom::Instance().RunOnWorker([&] {
        auto &state = UwpCdrom::Instance();
        if (state.openHandle != handle) {
            state.Close();
        }
        opened = state.EnsureOpen(handle->id);
        if (opened) {
            state.openHandle = handle;
        }
    });
    if (!opened) {
        delete handle;
        return kInvalidDeviceHandle;
    }
    return handle;
}

void CloseDeviceHandle(DeviceHandle handle) {
    if (handle == kInvalidDeviceHandle || handle == nullptr) {
        return;
    }
    auto *driveHandle = static_cast<DriveHandle *>(handle);
    UwpCdrom::Instance().RunOnWorker([&] {
        auto &state = UwpCdrom::Instance();
        if (state.openHandle == handle) {
            state.Close();
        }
    });
    delete driveHandle;
}

bool SendSCSIInCommand(DeviceHandle handle, std::span<const uint8> cdb, std::span<uint8> outBuffer, uint32 &outSize) {
    outSize = 0;
    if (handle == kInvalidDeviceHandle || handle == nullptr) {
        return false;
    }
    auto *driveHandle = static_cast<DriveHandle *>(handle);
    bool ok = false;
    UwpCdrom::Instance().RunOnWorker([&] {
        auto &state = UwpCdrom::Instance();
        if (state.openHandle != handle || !state.device) {
            state.Close();
            if (!state.EnsureOpen(driveHandle->id)) {
                return;
            }
            state.openHandle = handle;
        }
        ok = state.SendScsi(1, cdb, outBuffer, outSize);
    });
    return ok;
}

DriveState PollDriveState(DeviceHandle handle) {
    std::array<uint8, 128> buffer{};
    auto cdb = scsi::op::MakeGetEventStatusNotification(true, scsi::notif_class::kMediaStatus, (uint16)buffer.size());
    uint32 outSize = 0;
    bool gesnOk = SendSCSIInCommand(handle, cdb, buffer, outSize);
    if (gesnOk) {
        // Parse header
        const auto respLength = util::ReadBE<uint16>(&buffer[0]);

        // Check that the Media Event class is supported
        const bool noEventAvailable = bit::test<7>(buffer[1]);
        // Check that we actually got a Media Event
        const uint8 notificationClass = bit::extract<0, 2>(buffer[2]);
        if (!noEventAvailable && notificationClass == 0x4 && respLength >= 6) {
            // The second byte of the media event payload has the Media Status field
            const bool trayOpen = bit::test<0>(buffer[5]);
            const bool mediaPresent = bit::test<1>(buffer[5]);
            if (trayOpen) {
                return DriveState::TrayOpen;
            }
            if (mediaPresent) {
                return DriveState::MediaPresent;
            }
            return DriveState::NoDisc;
        }
    }

    // The drive does not answer GET EVENT/STATUS NOTIFICATION (or answered without a media event); probe with a
    // READ TOC request instead. It succeeds only when a disc is present.
    std::array<uint8, 8> toc{};
    const auto tocCdb = scsi::op::MakeReadTOC((uint32)toc.size());
    if (SendSCSIInCommand(handle, tocCdb, toc, outSize)) {
        return DriveState::MediaPresent;
    }
    return DriveState::NoDisc;
}

} // namespace ymir::media::host
