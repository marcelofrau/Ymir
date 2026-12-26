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
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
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
// (xbox-game-vault/patches/retroarch-xbox-disc-drive.patch and xbsx2-xbox-disc-drive.patch).
//
// Calls from non-UI threads (such as HostCDDevice::WorkerThread and background scans) initialize MTA once and issue
// SendIOControlAsync directly under a single lock, avoiding an extra thread hop per SCSI command. Calls from the
// CoreWindow (ASTA) UI thread hop to a dedicated worker thread while pumping CoreWindow events so WinRT async calls
// can complete without deadlocking.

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
    // Maximum payload per IOCTL_SCSI_PASS_THROUGH command on Xbox (64 KB, matching Game Vault / XBSX2).
    // Transfers larger than 64 KB are rejected by the Xbox optical storage stack.
    constexpr uint32 kMaxData = 64 * 1024;
    // CD-ROM device interface class (GUID_DEVINTERFACE_CDROM)
    constexpr wchar_t kCdRomInterfaceQuery[] =
        L"System.Devices.InterfaceClassGuid:=\"{53f56308-b6bf-11d0-94f2-00a0c91efb8b}\"";

    constexpr std::size_t kMaxOpSamples = 64;

    bool IsCoreWindowThread() {
        static thread_local int cached = -1;
        if (cached == -1) {
            try {
                cached = winrt::Windows::UI::Core::CoreWindow::GetForCurrentThread() != nullptr ? 1 : 0;
            } catch (winrt::hresult_error const &) {
                cached = 0;
            }
        }
        return cached == 1;
    }

    void EnsureMtaApartment() {
        static thread_local bool initialized = false;
        if (!initialized) {
            initialized = true;
            try {
                winrt::init_apartment(winrt::apartment_type::multi_threaded);
            } catch (...) {
            }
        }
    }

    uint64 SteadyMs() {
        static const auto start = std::chrono::steady_clock::now();
        return static_cast<uint64>(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count());
    }

    void AtomicMax(std::atomic<uint64> &target, uint64 value) {
        uint64 prev = target.load(std::memory_order_relaxed);
        while (value > prev && !target.compare_exchange_weak(prev, value, std::memory_order_relaxed)) {
        }
    }

    struct TelemetryStore {
        std::atomic<uint64> totalScsiCommands{0};
        std::atomic<uint64> readCdCommands{0};
        std::atomic<uint64> read10Commands{0};
        std::atomic<uint64> pollStateCommands{0};
        std::atomic<uint64> failedScsiCommands{0};
        std::atomic<uint64> totalBytesRead{0};
        std::atomic<uint64> totalScsiTimeUs{0};
        std::atomic<uint64> readCdTimeUs{0};
        std::atomic<uint64> pollStateTimeUs{0};
        std::atomic<uint64> maxScsiTimeUs{0};
        std::atomic<uint64> lastScsiTimeUs{0};
        std::atomic<uint64> directCalls{0};
        std::atomic<uint64> workerHopCalls{0};
        std::atomic<uint32> lastScsiStatus{0};
        std::atomic<uint32> lastSenseKey{0};
        std::atomic<uint32> lastSenseAsc{0};
        std::atomic<uint32> lastSenseAscq{0};
        std::atomic<uint32> lastHresult{0};

        std::atomic<uint64> lruHits{0};
        std::atomic<uint64> prefetchHits{0};
        std::atomic<uint64> cacheMisses{0};
        std::atomic<uint64> syncMissWaitTimeUs{0};
        std::atomic<uint64> maxSyncMissWaitTimeUs{0};
        std::atomic<uint64> prefetchBatches{0};
        std::atomic<uint64> prefetchSectorsRead{0};
        std::atomic<uint64> prefetchFailures{0};
        std::atomic<uint64> missBatchSectorsRead{0};
        std::atomic<uint64> lruSize{0};
        std::atomic<uint64> lruCapacity{0};
        std::atomic<uint64> prefetchSize{0};
        std::atomic<uint64> prefetchCapacity{0};
        std::atomic<uint32> lastRequestedFAD{0};
        std::atomic<uint32> nextPrefetchFAD{0};
        std::atomic<bool> prefetcherActive{false};
        std::atomic<int> driveState{static_cast<int>(DriveState::Unknown)};

        std::mutex detailMutex;
        std::string readMode = "raw2352";
        std::deque<HostCDTelemetry::OpSample> recentOps;

        static TelemetryStore &Instance() {
            static TelemetryStore store{};
            return store;
        }

        void PushOp(const HostCDTelemetry::OpSample &sample) {
            std::scoped_lock lk{detailMutex};
            if (recentOps.size() >= kMaxOpSamples) {
                recentOps.pop_front();
            }
            recentOps.push_back(sample);
        }
    };

    // Handle payload. Only the device id is kept here; the WinRT objects are guarded by callMutex.
    struct DriveHandle {
        std::string id;
    };

    struct UwpCdrom {
        // Serializes all drive operations across threads.
        std::mutex callMutex;
        std::mutex jobMutex;
        std::condition_variable jobCv;
        std::function<void()> job;
        bool jobDone = true;
        bool workerStarted = false;

        // Snapshot of the last enumeration.
        std::mutex devicesMutex;
        std::vector<HostDriveInfo> devices;

        // Protected by callMutex.
        void *openHandle = nullptr;
        std::string openId;
        CustomDevice device{nullptr};
        IOControlCode scsiIoctlCode{nullptr};
        Buffer inBuffer{nullptr};
        Buffer outBuffer{nullptr};
        SCSIResult lastResult{};

        static UwpCdrom &Instance() {
            static UwpCdrom instance{};
            return instance;
        }

        void WorkerMain() {
            EnsureMtaApartment();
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

        void RunSerialized(std::function<void()> work) {
            std::lock_guard one{callMutex};

            // Fast path: non-UI threads (HostCDDevice::WorkerThread, background scans) execute directly in MTA without
            // paying an extra thread context switch on every SCSI command.
            if (!IsCoreWindowThread()) {
                TelemetryStore::Instance().directCalls.fetch_add(1, std::memory_order_relaxed);
                EnsureMtaApartment();
                try {
                    work();
                } catch (...) {
                }
                return;
            }

            TelemetryStore::Instance().workerHopCalls.fetch_add(1, std::memory_order_relaxed);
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

        // Caller holds callMutex. Opens the drive, matching `hint` against a device id or name; falls back to the first
        // drive.
        bool EnsureOpen(const std::string &hint) {
            if (device) {
                if (hint.empty() || openId == hint) {
                    return true;
                }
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
                const std::string targetStr = winrt::to_string(target);
                if (device && openId == targetStr) {
                    return true;
                }
                device =
                    CustomDevice::FromIdAsync(target, DeviceAccessMode::ReadWrite, DeviceSharingMode::Shared).get();
                if (!scsiIoctlCode) {
                    scsiIoctlCode = IOControlCode(0x04 /* IOCTL_SCSI_BASE */, 0x401 /* IOCTL_SCSI_PASS_THROUGH */,
                                                  IOControlAccessMode::ReadWrite, IOControlBufferingMethod::Buffered);
                }
                if (!inBuffer) {
                    inBuffer = Buffer(kSptHeader + kMaxData);
                }
                if (!outBuffer) {
                    outBuffer = Buffer(kSptHeader + kMaxData);
                }
                openId = targetStr;
                devlog::info<grp::uwp>("Opened optical drive {}", openId);
            } catch (winrt::hresult_error const &e) {
                const auto hr = static_cast<uint32>(e.code().value);
                TelemetryStore::Instance().lastHresult.store(hr, std::memory_order_relaxed);
                devlog::warn<grp::uwp>("Could not open optical drive: error {:08x}", hr);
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

        // Caller holds callMutex. Sends one SCSI command. Returns true when the command went through (SCSI status 0).
        bool SendScsi(int dir, std::span<const uint8> cdb, std::span<uint8> buffer, uint32 &outSize) {
            outSize = 0;
            lastResult = {};
            if (!device || cdb.empty() || cdb.size() > 16) {
                return false;
            }
            const uint32 len = (dir == 0) ? 0u : static_cast<uint32>(buffer.size());
            if (len > kMaxData) {
                TelemetryStore::Instance().failedScsiCommands.fetch_add(1, std::memory_order_relaxed);
                devlog::warn<grp::uwp>("SCSI command {:02x} too large: {} bytes (max {})", cdb[0], len, kMaxData);
                return false;
            }

            const auto t0 = std::chrono::steady_clock::now();
            const uint8 opcode = cdb[0];

            // Extract FAD + sector count for READ CD (0xBE) and READ(10) (0x28) telemetry.
            uint32 opFad = 0;
            uint32 opSectors = 0;
            if (opcode == 0xBE && cdb.size() >= 12) {
                opFad = util::ReadBE<uint32>(&cdb[2]) + 150u;
                opSectors = (static_cast<uint32>(cdb[6]) << 16u) | (static_cast<uint32>(cdb[7]) << 8u) | cdb[8];
            } else if (opcode == 0x28 && cdb.size() >= 10) {
                opFad = util::ReadBE<uint32>(&cdb[2]) + 150u;
                opSectors = util::ReadBE<uint16>(&cdb[7]);
            }

            SCSI_PASS_THROUGH spt{};
            spt.Length = sizeof(SCSI_PASS_THROUGH);
            spt.CdbLength = static_cast<UCHAR>(cdb.size());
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

            bool ok = false;
            try {
                const uint32 n = device.SendIOControlAsync(scsiIoctlCode, inBuffer, outBuffer).get();
                if (n >= sizeof(SCSI_PASS_THROUGH)) {
                    const uint8 *q = outBuffer.data();
                    std::memcpy(&spt, q, sizeof(spt));
                    auto &tel = TelemetryStore::Instance();
                    tel.lastScsiStatus.store(spt.ScsiStatus, std::memory_order_relaxed);
                    if (spt.ScsiStatus != 0) {
                        const uint8 *sense = q + sizeof(SCSI_PASS_THROUGH);
                        lastResult = {.status = spt.ScsiStatus,
                                      .senseKey = static_cast<uint8>(sense[2] & 15u),
                                      .asc = sense[12],
                                      .ascq = sense[13]};
                        tel.lastSenseKey.store(sense[2] & 15u, std::memory_order_relaxed);
                        tel.lastSenseAsc.store(sense[12], std::memory_order_relaxed);
                        tel.lastSenseAscq.store(sense[13], std::memory_order_relaxed);
                        devlog::debug<grp::uwp>("SCSI command {:02x} failed: status {:02x}, sense {:x}/{:02x}/{:02x}",
                                                opcode, spt.ScsiStatus, sense[2] & 15, sense[12], sense[13]);
                    } else {
                        if (dir == 1) {
                            const uint32 moved = std::min<uint32>({static_cast<uint32>(spt.DataTransferLength), len,
                                                                   n > kSptHeader ? n - kSptHeader : 0u});
                            std::memcpy(buffer.data(), q + kSptHeader, moved);
                            outSize = moved;
                        }
                        ok = true;
                    }
                }
            } catch (winrt::hresult_error const &e) {
                // The drive went away (console resumed, disc tray); open it again next time.
                const auto hr = static_cast<uint32>(e.code().value);
                lastResult.hresult = hr;
                TelemetryStore::Instance().lastHresult.store(hr, std::memory_order_relaxed);
                devlog::warn<grp::uwp>("SCSI command {:02x} threw: error {:08x}", opcode, hr);
                Close();
            }

            const uint64 durUs = static_cast<uint64>(
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
            auto &tel = TelemetryStore::Instance();
            tel.totalScsiCommands.fetch_add(1, std::memory_order_relaxed);
            tel.totalScsiTimeUs.fetch_add(durUs, std::memory_order_relaxed);
            tel.lastScsiTimeUs.store(durUs, std::memory_order_relaxed);
            AtomicMax(tel.maxScsiTimeUs, durUs);
            if (opcode == 0xBE) {
                tel.readCdCommands.fetch_add(1, std::memory_order_relaxed);
                tel.readCdTimeUs.fetch_add(durUs, std::memory_order_relaxed);
            } else if (opcode == 0x28) {
                tel.read10Commands.fetch_add(1, std::memory_order_relaxed);
            } else if (opcode == 0x4A || opcode == 0x00) {
                tel.pollStateCommands.fetch_add(1, std::memory_order_relaxed);
                tel.pollStateTimeUs.fetch_add(durUs, std::memory_order_relaxed);
            }
            if (ok) {
                tel.totalBytesRead.fetch_add(outSize, std::memory_order_relaxed);
            } else {
                tel.failedScsiCommands.fetch_add(1, std::memory_order_relaxed);
            }

            // Record READ CD / READ(10) and any failed or slow (>10ms) commands in the recent-ops ring buffer.
            if (opcode == 0xBE || opcode == 0x28 || !ok || durUs >= 10'000) {
                tel.PushOp(HostCDTelemetry::OpSample{
                    .timestampMs = SteadyMs(),
                    .opcode = opcode,
                    .fad = opFad,
                    .sectorCount = opSectors,
                    .bytes = outSize,
                    .durationUs = static_cast<uint32>(std::min<uint64>(durUs, 0xFFFFFFFFull)),
                    .ok = ok,
                });
            }

            return ok;
        }
    };

} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// host_cd.hpp implementation

std::vector<HostDriveInfo> EnumerateHostCDDrives() {
    std::vector<HostDriveInfo> devices;
    UwpCdrom::Instance().RunSerialized([&] {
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
            devlog::warn<grp::uwp>("Could not enumerate optical drives: error {:08x}",
                                   static_cast<uint32>(e.code().value));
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
    UwpCdrom::Instance().RunSerialized([&] {
        auto &state = UwpCdrom::Instance();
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
    UwpCdrom::Instance().RunSerialized([&] {
        auto &state = UwpCdrom::Instance();
        if (state.openHandle == handle) {
            state.Close();
        }
    });
    delete driveHandle;
}

bool SendSCSIInCommand(DeviceHandle handle, std::span<const uint8> cdb, std::span<uint8> outBuffer, uint32 &outSize) {
    SCSIResult result{};
    return SendSCSIInCommand(handle, cdb, outBuffer, outSize, result);
}

bool SendSCSIInCommand(DeviceHandle handle, std::span<const uint8> cdb, std::span<uint8> outBuffer, uint32 &outSize,
                       SCSIResult &outResult) {
    outResult = {};
    outSize = 0;
    if (handle == kInvalidDeviceHandle || handle == nullptr) {
        return false;
    }
    auto *driveHandle = static_cast<DriveHandle *>(handle);
    bool ok = false;
    UwpCdrom::Instance().RunSerialized([&] {
        auto &state = UwpCdrom::Instance();
        if (!state.device || (!driveHandle->id.empty() && state.openId != driveHandle->id)) {
            if (!state.EnsureOpen(driveHandle->id)) {
                return;
            }
        }
        state.openHandle = handle;
        ok = state.SendScsi(1, cdb, outBuffer, outSize);
        outResult = state.lastResult;
    });
    return ok;
}

bool TestUnitReady(DeviceHandle handle, SCSIResult &outResult) {
    outResult = {};
    if (handle == kInvalidDeviceHandle || handle == nullptr) {
        return false;
    }
    auto *driveHandle = static_cast<DriveHandle *>(handle);
    static constexpr std::array<uint8, 6> kTestUnitReady{};
    bool ok = false;
    UwpCdrom::Instance().RunSerialized([&] {
        auto &state = UwpCdrom::Instance();
        if (state.EnsureOpen(driveHandle->id)) {
            state.openHandle = handle;
            uint32 dummy = 0;
            ok = state.SendScsi(0, kTestUnitReady, {}, dummy);
            outResult = state.lastResult;
        }
    });
    return ok;
}

DriveState PollDriveState(DeviceHandle handle) {
    std::array<uint8, 128> buffer{};
    auto cdb = scsi::op::MakeGetEventStatusNotification(true, scsi::notif_class::kMediaStatus,
                                                        static_cast<uint16>(buffer.size()));
    uint32 outSize = 0;
    const bool gesnOk = SendSCSIInCommand(handle, cdb, buffer, outSize);
    if (gesnOk) {
        // Parse header
        const auto respLength = util::ReadBE<uint16>(&buffer[0]);

        // Check that the Media Event class is supported
        const bool noEventAvailable = bit::test<7>(buffer[1]);
        // Check that we actually got a Media Event
        const uint8 notificationClass = bit::extract<0, 2>(buffer[2]);
        if (!noEventAvailable && notificationClass == 0x4 && respLength >= 6) {
            // The second byte of the media event payload has the Media Status field
            // Ignore the "door or tray open" bit (bit 0). The Xbox drive is slot-loading: it has no tray, and it sets the
            // bit while the slot is empty or the disc is being pulled in. Without the media bit, the commands below
            // tell an empty drive from one that is still loading the disc.
            const bool mediaPresent = bit::test<1>(buffer[5]);
            if (mediaPresent) {
                RecordHostCDDriveState(DriveState::MediaPresent);
                return DriveState::MediaPresent;
            }
        }
    }

    // Fast fallback: TEST UNIT READY (0-byte command, same check used by XBSX2 on Xbox) before falling back to READ
    // TOC.
    SCSIResult turResult{};
    if (TestUnitReady(handle, turResult)) {
        RecordHostCDDriveState(DriveState::MediaPresent);
        return DriveState::MediaPresent;
    }
    if (turResult.senseKey == 0x2 && turResult.asc == 0x04 && turResult.ascq == 0x01) {
        // Becoming ready: there is a disc and it is spinning up
        RecordHostCDDriveState(DriveState::MediaPresent);
        return DriveState::MediaPresent;
    }

    // Final probe with READ TOC in case TEST UNIT READY reported unit attention after disc insertion.
    std::array<uint8, 8> toc{};
    const auto tocCdb = scsi::op::MakeReadTOC(static_cast<uint32>(toc.size()));
    const DriveState result =
        SendSCSIInCommand(handle, tocCdb, toc, outSize) ? DriveState::MediaPresent : DriveState::NoDisc;
    RecordHostCDDriveState(result);
    return result;
}

// ---------------------------------------------------------------------------------------------------------------------
// UWP telemetry implementation

HostCDTelemetry GetHostCDTelemetry() {
    HostCDTelemetry snap{};
    auto &tel = TelemetryStore::Instance();

    {
        auto &cd = UwpCdrom::Instance();
        // Best-effort read of open state without blocking active SCSI I/O.
        if (cd.callMutex.try_lock()) {
            snap.driveOpen = (cd.device != nullptr);
            snap.openDeviceId = cd.openId;
            cd.callMutex.unlock();
        } else {
            // A SCSI command is currently in flight, which implies the drive is open/busy.
            snap.driveOpen = true;
            snap.openDeviceId = "(busy)";
        }
    }

    snap.driveState = static_cast<DriveState>(tel.driveState.load(std::memory_order_relaxed));
    snap.totalScsiCommands = tel.totalScsiCommands.load(std::memory_order_relaxed);
    snap.readCdCommands = tel.readCdCommands.load(std::memory_order_relaxed);
    snap.read10Commands = tel.read10Commands.load(std::memory_order_relaxed);
    snap.pollStateCommands = tel.pollStateCommands.load(std::memory_order_relaxed);
    snap.failedScsiCommands = tel.failedScsiCommands.load(std::memory_order_relaxed);
    snap.totalBytesRead = tel.totalBytesRead.load(std::memory_order_relaxed);
    snap.totalScsiTimeUs = tel.totalScsiTimeUs.load(std::memory_order_relaxed);
    snap.readCdTimeUs = tel.readCdTimeUs.load(std::memory_order_relaxed);
    snap.pollStateTimeUs = tel.pollStateTimeUs.load(std::memory_order_relaxed);
    snap.maxScsiTimeUs = tel.maxScsiTimeUs.load(std::memory_order_relaxed);
    snap.lastScsiTimeUs = tel.lastScsiTimeUs.load(std::memory_order_relaxed);
    snap.directCalls = tel.directCalls.load(std::memory_order_relaxed);
    snap.workerHopCalls = tel.workerHopCalls.load(std::memory_order_relaxed);
    snap.lastScsiStatus = tel.lastScsiStatus.load(std::memory_order_relaxed);
    snap.lastSenseKey = tel.lastSenseKey.load(std::memory_order_relaxed);
    snap.lastSenseAsc = tel.lastSenseAsc.load(std::memory_order_relaxed);
    snap.lastSenseAscq = tel.lastSenseAscq.load(std::memory_order_relaxed);
    snap.lastHresult = tel.lastHresult.load(std::memory_order_relaxed);

    snap.lruHits = tel.lruHits.load(std::memory_order_relaxed);
    snap.prefetchHits = tel.prefetchHits.load(std::memory_order_relaxed);
    snap.cacheMisses = tel.cacheMisses.load(std::memory_order_relaxed);
    snap.syncMissWaitTimeUs = tel.syncMissWaitTimeUs.load(std::memory_order_relaxed);
    snap.maxSyncMissWaitTimeUs = tel.maxSyncMissWaitTimeUs.load(std::memory_order_relaxed);
    snap.prefetchBatches = tel.prefetchBatches.load(std::memory_order_relaxed);
    snap.prefetchSectorsRead = tel.prefetchSectorsRead.load(std::memory_order_relaxed);
    snap.prefetchFailures = tel.prefetchFailures.load(std::memory_order_relaxed);
    snap.missBatchSectorsRead = tel.missBatchSectorsRead.load(std::memory_order_relaxed);
    snap.lruSize = tel.lruSize.load(std::memory_order_relaxed);
    snap.lruCapacity = tel.lruCapacity.load(std::memory_order_relaxed);
    snap.prefetchSize = tel.prefetchSize.load(std::memory_order_relaxed);
    snap.prefetchCapacity = tel.prefetchCapacity.load(std::memory_order_relaxed);
    snap.lastRequestedFAD = tel.lastRequestedFAD.load(std::memory_order_relaxed);
    snap.nextPrefetchFAD = tel.nextPrefetchFAD.load(std::memory_order_relaxed);
    snap.prefetcherActive = tel.prefetcherActive.load(std::memory_order_relaxed);

    {
        std::scoped_lock lk{tel.detailMutex};
        snap.readMode = tel.readMode;
        snap.recentOps.assign(tel.recentOps.begin(), tel.recentOps.end());
    }
    return snap;
}

void ResetHostCDTelemetry() {
    auto &tel = TelemetryStore::Instance();
    tel.totalScsiCommands.store(0, std::memory_order_relaxed);
    tel.readCdCommands.store(0, std::memory_order_relaxed);
    tel.read10Commands.store(0, std::memory_order_relaxed);
    tel.pollStateCommands.store(0, std::memory_order_relaxed);
    tel.failedScsiCommands.store(0, std::memory_order_relaxed);
    tel.totalBytesRead.store(0, std::memory_order_relaxed);
    tel.totalScsiTimeUs.store(0, std::memory_order_relaxed);
    tel.readCdTimeUs.store(0, std::memory_order_relaxed);
    tel.pollStateTimeUs.store(0, std::memory_order_relaxed);
    tel.maxScsiTimeUs.store(0, std::memory_order_relaxed);
    tel.lastScsiTimeUs.store(0, std::memory_order_relaxed);
    tel.directCalls.store(0, std::memory_order_relaxed);
    tel.workerHopCalls.store(0, std::memory_order_relaxed);
    tel.lastScsiStatus.store(0, std::memory_order_relaxed);
    tel.lastSenseKey.store(0, std::memory_order_relaxed);
    tel.lastSenseAsc.store(0, std::memory_order_relaxed);
    tel.lastSenseAscq.store(0, std::memory_order_relaxed);
    tel.lastHresult.store(0, std::memory_order_relaxed);
    tel.lruHits.store(0, std::memory_order_relaxed);
    tel.prefetchHits.store(0, std::memory_order_relaxed);
    tel.cacheMisses.store(0, std::memory_order_relaxed);
    tel.syncMissWaitTimeUs.store(0, std::memory_order_relaxed);
    tel.maxSyncMissWaitTimeUs.store(0, std::memory_order_relaxed);
    tel.prefetchBatches.store(0, std::memory_order_relaxed);
    tel.prefetchSectorsRead.store(0, std::memory_order_relaxed);
    tel.prefetchFailures.store(0, std::memory_order_relaxed);
    tel.missBatchSectorsRead.store(0, std::memory_order_relaxed);
    std::scoped_lock lk{tel.detailMutex};
    tel.recentOps.clear();
}

void RecordHostCDLruHit(uint32 fad, uint64 lruSize, uint64 lruCap) {
    auto &tel = TelemetryStore::Instance();
    tel.lruHits.fetch_add(1, std::memory_order_relaxed);
    tel.lastRequestedFAD.store(fad, std::memory_order_relaxed);
    tel.lruSize.store(lruSize, std::memory_order_relaxed);
    tel.lruCapacity.store(lruCap, std::memory_order_relaxed);
}

void RecordHostCDPrefetchHit(uint32 fad, uint64 lruSize, uint64 lruCap, uint64 prefetchSize, uint64 prefetchCap) {
    auto &tel = TelemetryStore::Instance();
    tel.prefetchHits.fetch_add(1, std::memory_order_relaxed);
    tel.lastRequestedFAD.store(fad, std::memory_order_relaxed);
    tel.lruSize.store(lruSize, std::memory_order_relaxed);
    tel.lruCapacity.store(lruCap, std::memory_order_relaxed);
    tel.prefetchSize.store(prefetchSize, std::memory_order_relaxed);
    tel.prefetchCapacity.store(prefetchCap, std::memory_order_relaxed);
}

void RecordHostCDCacheMiss(uint32 fad, uint64 waitUs, uint32 batchSectors, uint64 lruSize, uint64 lruCap,
                           uint64 prefetchSize, uint64 prefetchCap) {
    auto &tel = TelemetryStore::Instance();
    tel.cacheMisses.fetch_add(1, std::memory_order_relaxed);
    tel.syncMissWaitTimeUs.fetch_add(waitUs, std::memory_order_relaxed);
    AtomicMax(tel.maxSyncMissWaitTimeUs, waitUs);
    tel.missBatchSectorsRead.fetch_add(batchSectors, std::memory_order_relaxed);
    tel.lastRequestedFAD.store(fad, std::memory_order_relaxed);
    tel.lruSize.store(lruSize, std::memory_order_relaxed);
    tel.lruCapacity.store(lruCap, std::memory_order_relaxed);
    tel.prefetchSize.store(prefetchSize, std::memory_order_relaxed);
    tel.prefetchCapacity.store(prefetchCap, std::memory_order_relaxed);
}

void RecordHostCDPrefetchBatch(uint32 nextFad, uint32 sectorsRead, bool ok, uint64 prefetchSize, uint64 prefetchCap,
                               bool active) {
    auto &tel = TelemetryStore::Instance();
    if (ok) {
        tel.prefetchBatches.fetch_add(1, std::memory_order_relaxed);
        tel.prefetchSectorsRead.fetch_add(sectorsRead, std::memory_order_relaxed);
    } else {
        tel.prefetchFailures.fetch_add(1, std::memory_order_relaxed);
    }
    tel.nextPrefetchFAD.store(nextFad, std::memory_order_relaxed);
    tel.prefetchSize.store(prefetchSize, std::memory_order_relaxed);
    tel.prefetchCapacity.store(prefetchCap, std::memory_order_relaxed);
    tel.prefetcherActive.store(active, std::memory_order_relaxed);
}

void RecordHostCDDriveState(DriveState state) {
    TelemetryStore::Instance().driveState.store(static_cast<int>(state), std::memory_order_relaxed);
}

void SetHostCDReadMode(std::string_view mode) {
    auto &tel = TelemetryStore::Instance();
    std::scoped_lock lk{tel.detailMutex};
    tel.readMode.assign(mode.begin(), mode.end());
}

std::vector<HostCDProbeStep> RunHostCDDiagnosticProbe() {
    std::vector<HostCDProbeStep> steps;

    auto recordStep = [&](std::string name, auto &&fn) {
        auto &tel = TelemetryStore::Instance();
        tel.lastScsiStatus.store(0, std::memory_order_relaxed);
        tel.lastSenseKey.store(0, std::memory_order_relaxed);
        tel.lastSenseAsc.store(0, std::memory_order_relaxed);
        tel.lastSenseAscq.store(0, std::memory_order_relaxed);
        tel.lastHresult.store(0, std::memory_order_relaxed);

        HostCDProbeStep step{};
        step.name = std::move(name);
        const auto t0 = std::chrono::steady_clock::now();
        fn(step);
        step.durationUs = static_cast<uint32>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
        step.scsiStatus = tel.lastScsiStatus.load(std::memory_order_relaxed);
        step.senseKey = tel.lastSenseKey.load(std::memory_order_relaxed);
        step.senseAsc = tel.lastSenseAsc.load(std::memory_order_relaxed);
        step.senseAscq = tel.lastSenseAscq.load(std::memory_order_relaxed);
        step.hresult = tel.lastHresult.load(std::memory_order_relaxed);
        steps.push_back(std::move(step));
    };

    std::string driveId;
    recordStep("enumerate_drives", [&](HostCDProbeStep &s) {
        const auto drives = EnumerateHostCDDrives();
        s.ok = !drives.empty();
        s.bytes = static_cast<uint32>(drives.size());
        if (!drives.empty()) {
            driveId = drives.front().path;
            s.detail = drives.front().GetDisplayPath() + " (" + driveId + ")";
        } else {
            s.detail = "No optical drive interfaces returned by DeviceInformation::FindAllAsync";
        }
    });

    if (driveId.empty()) {
        return steps;
    }

    UwpCdrom::Instance().RunSerialized([&] {
        auto &cd = UwpCdrom::Instance();
        recordStep("open_custom_device", [&](HostCDProbeStep &s) {
            s.ok = cd.EnsureOpen(driveId);
            s.detail = s.ok ? cd.openId : "CustomDevice::FromIdAsync failed";
        });
        if (!cd.device) {
            return;
        }

        recordStep("scsi_test_unit_ready_0x00", [&](HostCDProbeStep &s) {
            static constexpr std::array<uint8, 6> cdb{0x00, 0, 0, 0, 0, 0};
            uint32 outSz = 0;
            s.ok = cd.SendScsi(0, cdb, {}, outSz);
            s.bytes = outSz;
        });

        recordStep("scsi_get_event_status_0x4A", [&](HostCDProbeStep &s) {
            std::array<uint8, 128> buf{};
            const auto cdb = scsi::op::MakeGetEventStatusNotification(true, scsi::notif_class::kMediaStatus, 128);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
            if (s.ok && outSz >= 6) {
                s.detail =
                    fmt::format("respLen={} noEvt={} class={} statusByte=0x{:02X} trayOpen={} mediaPresent={}",
                                util::ReadBE<uint16>(&buf[0]), bit::test<7>(buf[1]) ? 1 : 0, bit::extract<0, 2>(buf[2]),
                                buf[5], bit::test<0>(buf[5]) ? 1 : 0, bit::test<1>(buf[5]) ? 1 : 0);
            }
        });

        uint32 firstAudioLba = 0;
        bool hasAudioTrack = false;
        recordStep("scsi_read_toc_0x43", [&](HostCDProbeStep &s) {
            std::array<uint8, 512> buf{};
            const auto cdb = scsi::op::MakeReadTOC(static_cast<uint32>(buf.size()));
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
            if (s.ok && outSz >= 4) {
                const uint16 tocLen = util::ReadBE<uint16>(&buf[0]);
                const size_t total = std::min<size_t>(outSz, static_cast<size_t>(tocLen) + 2u);
                std::string tracks;
                for (size_t pos = 4; pos + 8 <= total; pos += 8) {
                    const uint8 control = bit::extract<0, 3>(buf[pos + 1]);
                    const uint8 adr = bit::extract<4, 7>(buf[pos + 1]);
                    const uint8 trackNum = buf[pos + 2];
                    const uint32 lba = util::ReadBE<uint32>(&buf[pos + 4]);
                    if (!tracks.empty()) {
                        tracks += ' ';
                    }
                    tracks += fmt::format("{:02X}:{:X}{:X}@{}", trackNum, control, adr, lba);
                    if (trackNum >= 1 && trackNum <= 99 && (control & 0x04) == 0 && !hasAudioTrack) {
                        hasAudioTrack = true;
                        firstAudioLba = lba;
                    }
                }
                s.detail = fmt::format("len={} first={} last={} firstAudioLba={} tracks=[{}]", tocLen, buf[2], buf[3],
                                       hasAudioTrack ? std::to_string(firstAudioLba) : std::string{"none"}, tracks);
            }
        });

        recordStep("scsi_read10_lba0_1sector", [&](HostCDProbeStep &s) {
            std::array<uint8, 2048> buf{};
            const auto cdb = scsi::op::MakeRead10(0, 1);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
            if (s.ok && outSz >= 32) {
                std::string sig(reinterpret_cast<const char *>(buf.data()), 16);
                for (char &ch : sig) {
                    if (ch < 32 || ch > 126) {
                        ch = '.';
                    }
                }
                s.detail = "header[0..15]='" + sig + "'";
            }
        });

        recordStep("scsi_readcd_raw2352_1sector", [&](HostCDProbeStep &s) {
            std::array<uint8, 2352> buf{};
            const auto cdb = scsi::op::MakeReadCD(0, 1, 0xF8, 0);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
        });

        recordStep("scsi_readcd_raw2352_16sectors", [&](HostCDProbeStep &s) {
            std::vector<uint8> buf(2352u * 16u);
            const auto cdb = scsi::op::MakeReadCD(0, 16, 0xF8, 0);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
        });

        recordStep("scsi_readcd_raw2352_24sectors", [&](HostCDProbeStep &s) {
            std::vector<uint8> buf(2352u * 24u);
            const auto cdb = scsi::op::MakeReadCD(0, 24, 0xF8, 0);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
        });

        recordStep("scsi_readcd_subch2448_1sector", [&](HostCDProbeStep &s) {
            std::array<uint8, 2352 + 96> buf{};
            const auto cdb = scsi::op::MakeReadCD(0, 1, 0xF8, 1);
            uint32 outSz = 0;
            s.ok = cd.SendScsi(1, cdb, buf, outSz);
            s.bytes = outSz;
        });

        // Verify whether a 24-sector raw READ CD on Track 1 data (LBA 28 = FAD 178, start of 0.BIN) matches
        // 24 individual 1-sector reads byte-for-byte, and whether every sector has a valid CD-ROM sync pattern.
        recordStep("verify_data_1vs24_lba28", [&](HostCDProbeStep &s) {
            static constexpr uint32 kStartLba = 28u;
            static constexpr uint32 kCount = 24u;
            static constexpr std::array<uint8, 12> kSync{0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                                         0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00};
            std::vector<uint8> multi(2352u * kCount, 0);
            uint32 outSz = 0;
            const auto multiCdb = scsi::op::MakeReadCD(kStartLba, kCount, 0xF8, 0);
            if (!cd.SendScsi(1, multiCdb, multi, outSz) || outSz != multi.size()) {
                s.ok = false;
                s.bytes = outSz;
                s.detail = fmt::format("multi read failed outSz={}", outSz);
                return;
            }
            uint32 syncOk = 0;
            uint32 mismatches = 0;
            std::string firstDiff;
            std::array<uint8, 2352> single{};
            for (uint32 i = 0; i < kCount; ++i) {
                const uint8 *mPtr = multi.data() + static_cast<size_t>(i) * 2352u;
                if (std::memcmp(mPtr, kSync.data(), kSync.size()) == 0) {
                    ++syncOk;
                }
                uint32 oneSz = 0;
                const auto oneCdb = scsi::op::MakeReadCD(kStartLba + i, 1, 0xF8, 0);
                if (!cd.SendScsi(1, oneCdb, single, oneSz) || oneSz != 2352u) {
                    ++mismatches;
                    if (firstDiff.empty()) {
                        firstDiff = fmt::format("sec {} single read failed ({})", i, oneSz);
                    }
                    continue;
                }
                if (std::memcmp(mPtr, single.data(), 2352u) != 0) {
                    ++mismatches;
                    if (firstDiff.empty()) {
                        for (size_t b = 0; b < 2352u; ++b) {
                            if (mPtr[b] != single[b]) {
                                firstDiff =
                                    fmt::format("sec {} off {} multi={:02X} single={:02X}", i, b, mPtr[b], single[b]);
                                break;
                            }
                        }
                    }
                }
            }
            s.ok = (mismatches == 0 && syncOk == kCount);
            s.bytes = outSz;
            s.detail = fmt::format("syncOk={}/{} mismatches={}{}", syncOk, kCount, mismatches,
                                   firstDiff.empty() ? std::string{} : (" firstDiff=[" + firstDiff + "]"));
        });

        if (hasAudioTrack) {
            // Probe 4 seconds into the first audio track (past any 2-second pregap / intro silence) using every
            // standard MMC-3 READ CD CDB variant plus IOCTL_CDROM_RAW_READ to verify whether raw PCM is non-zero.
            const uint32 sampleLba = firstAudioLba + 300u;
            auto summarizePcm = [&](std::span<const uint8> buf) -> std::string {
                size_t nonZero = 0;
                int peak = 0;
                for (size_t i = 0; i + 1 < buf.size(); i += 2) {
                    if (buf[i] != 0 || buf[i + 1] != 0) {
                        nonZero += 2;
                    }
                    const int16_t sample = static_cast<int16_t>(buf[i] | (buf[i + 1] << 8));
                    const int mag = sample < 0 ? -static_cast<int>(sample) : static_cast<int>(sample);
                    if (mag > peak) {
                        peak = mag;
                    }
                }
                std::string hex;
                for (size_t i = 0; i < std::min<size_t>(8, buf.size()); ++i) {
                    if (i > 0) {
                        hex.push_back(' ');
                    }
                    hex += fmt::format("{:02X}", buf[i]);
                }
                return fmt::format("lba={} nonZero={}/{} peak16={} head=[{}]", sampleLba, nonZero, buf.size(), peak,
                                   hex);
            };

            auto probeCddaScsi = [&](const char *name, uint8 cdb1, uint8 cdb9, uint8 cdb10) {
                recordStep(name, [&](HostCDProbeStep &s) {
                    const size_t sz = cdb10 == 0 ? 2352u : (2352u + 96u);
                    std::vector<uint8> buf(sz, 0);
                    auto cdb = scsi::op::MakeReadCD(sampleLba, 1, cdb9, cdb10);
                    cdb[1] = cdb1;
                    uint32 outSz = 0;
                    s.ok = cd.SendScsi(1, cdb, buf, outSz);
                    s.bytes = outSz;
                    if (s.ok && outSz >= 2352) {
                        s.detail = summarizePcm(std::span<const uint8>{buf.data(), 2352});
                    }
                });
            };

            probeCddaScsi("cdda_0xBE_any_0xF8", 0x00, 0xF8, 0x00);
            probeCddaScsi("cdda_0xBE_cdda_0x10", 0x04, 0x10, 0x00);
            probeCddaScsi("cdda_0xBE_any_0x10", 0x00, 0x10, 0x00);
            probeCddaScsi("cdda_0xBE_cdda_0xF8", 0x04, 0xF8, 0x00);
            probeCddaScsi("cdda_0xBE_cdda_0x10_subch", 0x04, 0x10, 0x01);

            // Verify 24-sector CD-DA read (the exact batch command HostPrefetchSectors uses during audio playback)
            // against single-sector reads at offsets 0, 1, 12, and 23.
            recordStep("verify_cdda_1vs24", [&](HostCDProbeStep &s) {
                static constexpr uint32 kCount = 24u;
                std::vector<uint8> multi(2352u * kCount, 0);
                uint32 outSz = 0;
                const auto multiCdb = scsi::op::MakeReadCD(sampleLba, kCount, 0xF8, 0);
                if (!cd.SendScsi(1, multiCdb, multi, outSz) || outSz != multi.size()) {
                    s.ok = false;
                    s.bytes = outSz;
                    s.detail = fmt::format("24-sector CDDA failed outSz={}", outSz);
                    return;
                }
                static constexpr std::array<uint32, 4> kCheckIdx{0u, 1u, 12u, 23u};
                uint32 mismatches = 0;
                std::string info;
                std::array<uint8, 2352> single{};
                for (uint32 idx : kCheckIdx) {
                    const uint8 *mPtr = multi.data() + static_cast<size_t>(idx) * 2352u;
                    int peak = 0;
                    size_t nz = 0;
                    for (size_t b = 0; b + 1 < 2352u; b += 2) {
                        if (mPtr[b] != 0 || mPtr[b + 1] != 0) {
                            nz += 2;
                        }
                        const int16_t smp = static_cast<int16_t>(mPtr[b] | (mPtr[b + 1] << 8));
                        const int mag = smp < 0 ? -static_cast<int>(smp) : static_cast<int>(smp);
                        if (mag > peak) {
                            peak = mag;
                        }
                    }
                    uint32 oneSz = 0;
                    const auto oneCdb = scsi::op::MakeReadCD(sampleLba + idx, 1, 0xF8, 0);
                    const bool oneOk = cd.SendScsi(1, oneCdb, single, oneSz) && oneSz == 2352u;
                    const bool eq = oneOk && std::memcmp(mPtr, single.data(), 2352u) == 0;
                    if (!eq) {
                        ++mismatches;
                    }
                    if (!info.empty()) {
                        info += "; ";
                    }
                    info += fmt::format("s{}:nz={},pk={},eq={}", idx, nz, peak, eq ? 1 : 0);
                }
                s.ok = (mismatches == 0);
                s.bytes = outSz;
                s.detail = info;
            });

            recordStep("cdda_ioctl_cdrom_raw_read", [&](HostCDProbeStep &s) {
                // IOCTL_CDROM_RAW_READ = CTL_CODE(FILE_DEVICE_CD_ROM=0x02, 0x000F, METHOD_OUT_DIRECT, FILE_READ_ACCESS)
                struct RawReadInfo {
                    int64_t diskOffset;
                    uint32_t sectorCount;
                    uint32_t trackMode; // 2 = CDDA
                } req{};
                req.diskOffset = static_cast<int64_t>(sampleLba) * 2048LL;
                req.sectorCount = 1;
                req.trackMode = 2; // CDDA
                try {
                    const IOControlCode rawReadCode(0x02, 0x000F, IOControlAccessMode::Read,
                                                    IOControlBufferingMethod::DirectOutput);
                    Buffer inBuf(sizeof(req));
                    std::memcpy(inBuf.data(), &req, sizeof(req));
                    inBuf.Length(sizeof(req));
                    Buffer outBuf(2352);
                    const uint32 n = cd.device.SendIOControlAsync(rawReadCode, inBuf, outBuf).get();
                    s.bytes = n;
                    s.ok = (n >= 2352);
                    if (s.ok) {
                        s.detail = summarizePcm(std::span<const uint8>{outBuf.data(), 2352});
                    }
                } catch (winrt::hresult_error const &e) {
                    const auto hr = static_cast<uint32>(e.code().value);
                    TelemetryStore::Instance().lastHresult.store(hr, std::memory_order_relaxed);
                    s.detail = fmt::format("HR=0x{:08X}", hr);
                }
            });
        }
    });

    return steps;
}

} // namespace ymir::media::host
