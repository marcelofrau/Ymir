#include <ymir/media/cd_device/cd_device_host.hpp>

#include <ymir/media/scsi.hpp>

#include <ymir/util/arith_ops.hpp>
#include <ymir/util/dev_log.hpp>
#include <ymir/util/thread_name.hpp>

// Async design notes:
// - TOC and SaturnHeader (collectively "disc info") are protected by a mutex
// - Worker thread keeps its own copy of the drive state as well as the TOC and SaturnHeader
// - An atomic flag is set whenever media is changed, either by detecting a drive state change during the polling loop
//   or through a notification
// - Another atomic flag is set once the TOC and SaturnHeader finish updating
// - PollDriveState() updates the drive state and copies over the TOC and SaturnHeader if changed.
//   - If the media presence changed or the dedicated flag is set, the OnMediaChanged callback is invoked.
// - PollDriveState() is invoked as part of the emulation loop. If the emulator is paused, any state changes will be
//   held pending until emulation resumes
// - The frontend may register a callback to receive immediate notifications on device state changes

namespace ymir::media {

namespace grp {

    // -----------------------------------------------------------------------------
    // Dev log groups

    // Hierarchy:
    //
    // host
    //   cache

    struct host {
        static constexpr bool enabled = true;
        static constexpr devlog::Level level = devlog::level::debug;
        static constexpr std::string_view name = "CDDev-Host";
    };

    struct cache : public host {
        static constexpr devlog::Level level = devlog::level::debug;
        static constexpr std::string_view name = "CDDev-Host-Cache";
    };

} // namespace grp

HostCDDevice::HostCDDevice(std::string path, std::chrono::milliseconds timeout,
                           const CBOnMediaChanged &cbOnMediaChanged)
    : m_cbOnMediaChanged(cbOnMediaChanged)
    , m_path(path) {
    m_devHandle = host::OpenCDDrive(path);
    if (m_devHandle == host::kInvalidDeviceHandle) {
        return;
    }

    // TODO: subscribe to notifications for device and media state changes
    // - if media changed, mark disc info as dirty
    // - notify drive removal somehow

    m_workerThread = std::thread{[this] { WorkerThread(); }};

    // Wait for the specified amount of time for device to be ready
    using namespace std::chrono_literals;
    using clk = std::chrono::steady_clock;
    const auto t0 = clk::now();
#if YMIR_PLATFORM_UWP
    // Xbox optical drives can take several seconds to spin up a physical CD, read the TOC, and walk the ISO9660
    // filesystem; the desktop 1000ms default times out and disconnects before InitializeWorkerDiscInfo() finishes.
    // This must also cover the ready wait and the disc info retries done by the worker.
    const auto effectiveTimeout = std::max(timeout, std::chrono::milliseconds{45000});
    const auto deadline = t0 + effectiveTimeout;
    // Upstream compares `t0 < deadline` (constant), which hangs forever when the drive never leaves Unknown.
    while (clk::now() < deadline) {
#else
    const auto deadline = t0 + timeout;
    while (t0 < deadline) {
#endif
        if (PollDriveState() != DriveState::Unknown) {
            break;
        }
        // Wait between attempts to avoid hammering the CPU
        std::this_thread::sleep_for(10ms);
    }

    if (m_driveState == DriveState::Unknown) {
        // Timed out
        Disconnect();
    }
}

HostCDDevice::~HostCDDevice() {
    Disconnect();
}

bool HostCDDevice::IsConnected() const {
    return m_devHandle != host::kInvalidDeviceHandle;
}

bool HostCDDevice::ReadPosition(uint32 frameAddress, DiscPosition &outPosition) {
#if YMIR_PLATFORM_UWP
    // Positions come from the TOC, so there is no need to read the sector. Reading it would fail in the lead-out, which
    // would prevent the CD block from noticing the end of the last track.
    if (m_toc.GetTable().empty() || frameAddress < 150u) {
        return false;
    }
    outPosition = MakeDiscPositionFromTOC(m_toc, frameAddress);
    return true;
#else
    auto entry = GetCachedSector(frameAddress);
    if (entry == nullptr) {
        return false;
    }

    outPosition = entry->pos;
    return true;
#endif
}

bool HostCDDevice::IsSeekDone() const {
#if YMIR_PLATFORM_UWP
    // Read the worker's counter directly. m_seekState is only refreshed by PollDriveState(), which the HLE CD block
    // skips while a command response is pending; a program that never reads that response would wait forever.
    return m_threadState.seekCounter.load(std::memory_order_acquire) == m_seekState.requestedCount;
#else
    return m_seekState.committedCount == m_seekState.requestedCount;
#endif
}

uint32 HostCDDevice::GetSeekFrameAddress() const {
#if YMIR_PLATFORM_UWP
    return m_threadState.seekFAD.load(std::memory_order_acquire);
#else
    return m_seekState.frameAddress;
#endif
}

void HostCDDevice::HintStop() {
    EnqueueCommand(Command::StopPrefetcher());
}

DriveState HostCDDevice::PollDriveStateImpl() {
    auto &ts = m_threadState;

#if YMIR_PLATFORM_UWP
    // The worker publishes the state last, so read it first. Otherwise the disc could be reported as present before its
    // file system is copied, and the system would keep an empty file system until the disc is changed.
    const DriveState newDriveState = ts.targetDriveState.load(std::memory_order_acquire);
#endif
    if (ts.discInfoChanged.load(std::memory_order_acquire)) {
        std::unique_lock lock{ts.mtxDiscInfo};

        m_toc = ts.toc;
        m_header = ts.header;
        m_fs = ts.fs;
        ts.discInfoChanged.store(false, std::memory_order_release);
    }

    bool notifyMediaStateChange = false;
#if !YMIR_PLATFORM_UWP
    const DriveState newDriveState = ts.targetDriveState;
#endif
    if (m_driveState != newDriveState) {
        if (m_driveState == DriveState::MediaPresent || newDriveState == DriveState::MediaPresent) {
            notifyMediaStateChange = true;
        }
        m_driveState = newDriveState;
    }

    bool expected = true;
    notifyMediaStateChange |= ts.mediaStateChanged.compare_exchange_strong(expected, false);
    if (notifyMediaStateChange) {
        m_sectorCache.Flush();
        m_cbOnMediaChanged();
    }

    m_seekState.frameAddress = ts.seekFAD.load(std::memory_order_acquire);
    m_seekState.committedCount = ts.seekCounter.load(std::memory_order_acquire);

    return m_driveState;
}

uint32 HostCDDevice::ReadSectorImpl(uint32 frameAddress, std::span<uint8, 2352> outSector, DiscPosition *outPosition) {
    auto entry = GetCachedSector(frameAddress);
    if (entry == nullptr) {
        return 0u;
    }

    std::copy_n(entry->sector.begin(), outSector.size(), outSector.begin());
    if (outPosition != nullptr) {
        *outPosition = entry->pos;
    }
    return outSector.size();
}

uint32 HostCDDevice::ReadSectorUserDataImpl(uint32 frameAddress, std::span<uint8, 2048> outSector) {
    auto entry = GetCachedSector(frameAddress);
    if (entry == nullptr) {
        return 0u;
    }

    std::copy_n(entry->sector.begin() + 0x10, outSector.size(), outSector.begin());
    return outSector.size();
}

void HostCDDevice::BeginSeekToFrameAddressImpl(uint32 frameAddress) {
    const uint32 target = bit::extract<0, 23>(frameAddress);
    ++m_seekState.requestedCount;
    EnqueueCommand(Command::SeekFrameAddress(m_seekState.requestedCount, frameAddress));
}

void HostCDDevice::BeginSeekToTrackIndexImpl(uint8 track, uint8 index) {
    const uint32 target = (1u << 31u) | (track << 8u) | index;
    ++m_seekState.requestedCount;
    EnqueueCommand(Command::SeekTrackIndex(m_seekState.requestedCount, track, index));
}

void HostCDDevice::Disconnect() {
    if (m_workerThread.joinable()) {
        EnqueueCommand(Command::Quit());
        m_workerThread.join();
    }
    // TODO: cleanup other resources (notification handles, etc.)
    if (m_devHandle != host::kInvalidDeviceHandle) {
        host::CloseDeviceHandle(m_devHandle);
        m_devHandle = host::kInvalidDeviceHandle;
    }
    ClearMainDiscInfo();
}

auto HostCDDevice::GetCachedSector(uint32 frameAddress) -> std::shared_ptr<SectorEntry> {
    // Look in LRU cache
    std::shared_ptr<SectorEntry> entry = m_sectorCache.Get(frameAddress);
    if (entry != nullptr) {
#if YMIR_PLATFORM_UWP
        // Free the prefetched copy, if any. Leftovers would fill the prefetch cache and stall the prefetcher.
        if (m_sectorPrefetchCache.Evict(frameAddress) && !m_wakeupPending.exchange(true, std::memory_order_acq_rel)) {
            EnqueueCommand(Command::WakeUp());
        }
        host::RecordHostCDLruHit(frameAddress, m_sectorCache.Size(), m_sectorCache.GetCapacity());
#endif
        devlog::trace<grp::cache>("{:06X} found in LRU cache", frameAddress);
        return entry;
    }

    // Look in prefetch cache
    entry = m_sectorPrefetchCache.Get(frameAddress);
    if (entry != nullptr) {
        // Found it; move to main LRU cache
        m_sectorCache.Put(frameAddress, entry);
        m_sectorPrefetchCache.Evict(frameAddress);
#if YMIR_PLATFORM_UWP
        static constexpr uint32 kUwpPrefetchCapacity = 256;
        static constexpr uint32 kUwpMaxSectorFetchSize = 24;
        const size_t remainingPrefetch = m_sectorPrefetchCache.Size();
        // Coalesce WakeUp commands so we never pile up dozens of WakeUps ahead of a synchronous miss/seek command.
        if (remainingPrefetch <= kUwpPrefetchCapacity - kUwpMaxSectorFetchSize &&
            !m_wakeupPending.exchange(true, std::memory_order_acq_rel)) {
            EnqueueCommand(Command::WakeUp());
        }
        host::RecordHostCDPrefetchHit(frameAddress, m_sectorCache.Size(), m_sectorCache.GetCapacity(),
                                      remainingPrefetch, kUwpPrefetchCapacity);
#else
        EnqueueCommand(Command::WakeUp()); // unblocks the worker thread immediately
#endif
        devlog::trace<grp::cache>("{:06X} found in prefetch cache; LRU cache usage: {} of {}", frameAddress,
                                  m_sectorCache.Size(), m_sectorCache.GetCapacity());
        return entry;
    }

    // Not found in either cache
#if YMIR_PLATFORM_UWP
    const auto missStart = std::chrono::steady_clock::now();
    uint32 batchRead = 0;
    bool hitAfterWait = false;
    entry = ExecuteInWorkerSync([&]() -> std::shared_ptr<SectorEntry> {
        // The worker thread may have just finished prefetching this exact sector while we waited on the queue.
        // Promote it immediately instead of seeking backwards and flushing the prefetch buffer.
        if (auto pref = m_sectorPrefetchCache.Get(frameAddress); pref != nullptr) {
            m_sectorCache.Put(frameAddress, pref);
            m_sectorPrefetchCache.Evict(frameAddress);
            hitAfterWait = true;
            return pref;
        }
        // Read a full 24-sector batch (56,448 bytes < 64 KB Xbox SCSI limit) in a single transfer so sequential
        // reads hit memory immediately while the background prefetcher runs ahead of Saturn's 2x rate.
        static constexpr uint32 kUwpMissBatchSize = 24;
        auto first = HostReadMissBatch(frameAddress, kUwpMissBatchSize, batchRead);
        if (first != nullptr) {
            m_threadState.nextSector = frameAddress + batchRead;
            m_threadState.readSectors = true;
            m_sectorCache.Put(frameAddress, first);
        } else {
            devlog::trace<grp::cache>("{:06X} could not be read", frameAddress);
        }
        return first;
    });
    if (hitAfterWait) {
        host::RecordHostCDPrefetchHit(frameAddress, m_sectorCache.Size(), m_sectorCache.GetCapacity(),
                                      m_sectorPrefetchCache.Size(), 256);
    } else {
        const uint64 waitUs = static_cast<uint64>(
            std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - missStart)
                .count());
        host::RecordHostCDCacheMiss(frameAddress, waitUs, batchRead, m_sectorCache.Size(), m_sectorCache.GetCapacity(),
                                    m_sectorPrefetchCache.Size(), 256);
    }
    return entry;
#else
    return ExecuteInWorkerSync([&]() -> std::shared_ptr<SectorEntry> {
        // Reconfigure prefetcher
        StartPrefetcher(frameAddress + 1);
        devlog::trace<grp::cache>("{:06X} cache miss", frameAddress);

        // Read sector
        entry = std::make_shared<SectorEntry>(frameAddress);
        if (!HostReadSectorForCache(frameAddress, *entry)) {
            devlog::trace<grp::cache>("{:06X} could not be read", frameAddress);
            return nullptr;
        }
        m_sectorCache.Put(frameAddress, entry);
        devlog::trace<grp::cache>("{:06X} cached in LRU cache; usage: {} of {}", frameAddress, m_sectorCache.Size(),
                                  m_sectorCache.GetCapacity());
        return entry;
    });
#endif
}

void HostCDDevice::EnqueueCommand(Command &&cmd) {
    m_workQueue.enqueue(m_ptokWorkQueue, cmd);
}

template <typename TFn>
    requires std::is_void_v<std::invoke_result_t<TFn>>
void HostCDDevice::ExecuteInWorker(TFn &&fn) {
    EnqueueCommand(Command::InvokeFunction([&] { fn(); }));
}

template <typename TFn>
    requires(!std::is_void_v<std::invoke_result_t<TFn>>)
typename std::invoke_result_t<TFn> HostCDDevice::ExecuteInWorkerSync(TFn &&fn) {
    using TReturn = std::invoke_result_t<TFn>;
    std::promise<TReturn> promise{};
    std::future<TReturn> result = promise.get_future();
    EnqueueCommand(Command::InvokeFunction([&] { promise.set_value(fn()); }));
    return result.get();
}

template <typename TFn>
    requires(!std::is_void_v<std::invoke_result_t<TFn>>)
std::future<typename std::invoke_result_t<TFn>> HostCDDevice::ExecuteInWorkerAsync(TFn &&fn) {
    using TReturn = std::invoke_result_t<TFn>;
    auto promise = std::make_shared<std::promise<TReturn>>();
    std::future<TReturn> result = promise->get_future();
    EnqueueCommand(Command::InvokeFunction([=] { promise->set_value(fn()); }));
    return result;
}

void HostCDDevice::WorkerThread() {
    util::SetCurrentThreadName(fmt::format("{} worker", m_path).c_str());

    using namespace std::chrono_literals;

    auto &ts = m_threadState;

#if YMIR_PLATFORM_UWP
    // A disc that is still being pulled into the slot or spinning up may be reported as absent
    HostWaitUntilReady(std::chrono::seconds{3});
#endif
    ts.driveState = host::PollDriveState(m_devHandle);
    InitializeWorkerDiscInfo();

#if YMIR_PLATFORM_UWP
    auto lastDrivePoll = std::chrono::steady_clock::now();
    bool forceDrivePoll = false;
#endif

    Command cmd{};
    bool running = true;
    while (running) {
        // TODO: make this configurable
#if YMIR_PLATFORM_UWP
        // 24 * 2352 = 56,448 bytes, safely below Xbox's 64 KB IOCTL_SCSI_PASS_THROUGH limit.
        static constexpr uint32 kMaxSectorFetchSize = 24;
        static constexpr uint32 kSectorPrefetchCapacity = 256;
        auto calcPrefetch = [&]() -> std::pair<bool, uint32> {
            const size_t currentPrefetchSize = m_sectorPrefetchCache.Size();
            const uint32 freeSlots = currentPrefetchSize < kSectorPrefetchCapacity
                                         ? static_cast<uint32>(kSectorPrefetchCapacity - currentPrefetchSize)
                                         : 0u;
            const uint32 fetchSize = std::min(kMaxSectorFetchSize, freeSlots);
            const bool shouldRead =
                ts.readSectors &&
                (freeSlots >= kMaxSectorFetchSize || (freeSlots > 0 && currentPrefetchSize < kMaxSectorFetchSize));
            return {shouldRead, fetchSize};
        };

        auto [shouldReadBeforeCmds, unusedFetchSize] = calcPrefetch();
        (void)unusedFetchSize;

        // Drain ALL pending commands before starting another SCSI prefetch batch so a synchronous cache miss or seek
        // never stalls behind queued WakeUp commands or multiple prefetch batches.
        bool dequeued = shouldReadBeforeCmds ? m_workQueue.try_dequeue(m_ctokWorkQueue, cmd)
                                             : m_workQueue.wait_dequeue_timed(m_ctokWorkQueue, cmd, 1s);

        while (dequeued) {
            using CmdType = Command::Type;
            switch (cmd.type) {
            case CmdType::WakeUp: m_wakeupPending.store(false, std::memory_order_release); break;
            case CmdType::SeekFrameAddress: //
            {
                const auto seekData = std::get<Command::SeekData>(cmd.data);
                const uint32 frameAddress = std::max(seekData.target.frameAddress, 150u);
                SetSeekResult(seekData.counter, frameAddress);
                break;
            }
            case CmdType::SeekTrackIndex: //
            {
                const auto seekData = std::get<Command::SeekData>(cmd.data);
                const TrackInfo *trackInfo = ts.toc.GetTrackInfoForNumber(seekData.target.track);
                if (trackInfo != nullptr) {
                    if (seekData.target.index == 1) {
                        SetSeekResult(seekData.counter, trackInfo->startFrameAddress);
                    } else {
                        const uint8 track = seekData.target.track;
                        const uint8 index = seekData.target.index;

                        if (auto it = ts.indexFADs.find({track, index}); it != ts.indexFADs.end()) {
                            SetSeekResult(seekData.counter, it->second);
                        } else {
                            uint32 lbFAD = trackInfo->startFrameAddress;
                            uint32 ubFAD = trackInfo->endFrameAddress + 1u;
                            uint32 frameAddress = (lbFAD + ubFAD) >> 1u;

                            std::array<uint8, 2352> sectorBuffer{};
                            DiscPosition pos{};
                            while (lbFAD != ubFAD) {
                                if (!HostReadSectorAndPosition(frameAddress, sectorBuffer, pos)) {
                                    frameAddress = 0xFFFFFF;
                                    break;
                                }

                                const uint8 posTrack = util::from_bcd(pos.track);
                                const uint8 posIndex = util::from_bcd(pos.index);
                                if (posTrack > track || (posTrack == track && posIndex >= index)) {
                                    ubFAD = frameAddress;
                                } else if (posTrack < track || (posTrack == track && posIndex < index)) {
                                    lbFAD = frameAddress + 1u;
                                }
                                frameAddress = (lbFAD + ubFAD) >> 1u;
                            }

                            SetSeekResult(seekData.counter, frameAddress);
                            if (frameAddress != 0xFFFFFF) {
                                ts.indexFADs.insert({{track, index}, frameAddress});
                            }
                        }
                    }
                } else {
                    SetSeekResult(seekData.counter, ts.toc.GetLeadOutFrameAddress());
                }
                break;
            }
            case CmdType::StopPrefetcher: StopPrefetcher(); break;
            case CmdType::InvokeFunction: std::get<Command::FunctionData>(cmd.data).function(); break;
            case CmdType::InvokeFunctionWithResult: std::get<Command::FunctionData>(cmd.data).function(); break;
            case CmdType::Quit: running = false; break;
            }

            if (!running) {
                break;
            }
            dequeued = m_workQueue.try_dequeue(m_ctokWorkQueue, cmd);
        }

        if (!running) {
            break;
        }

        const auto [shouldReadSectors, sectorFetchSize] = calcPrefetch();
#else
        static constexpr uint32 kMaxSectorFetchSize = 16;
        static constexpr uint32 kSectorPrefetchCapacity = 32;
        const uint32 sectorFetchSize = kSectorPrefetchCapacity - m_sectorPrefetchCache.Size();

        const bool shouldReadSectors =
            // actively reading sectors
            ts.readSectors &&
            // there's enough room in cache
            sectorFetchSize > 0;

        const bool dequeued = shouldReadSectors ? m_workQueue.try_dequeue(m_ctokWorkQueue, cmd)
                                                : m_workQueue.wait_dequeue_timed(m_ctokWorkQueue, cmd, 1s);

        if (dequeued) {
            using CmdType = Command::Type;
            switch (cmd.type) {
            case CmdType::WakeUp: /* no-op on purpose */ break;
            case CmdType::SeekFrameAddress: //
            {
                const auto seekData = std::get<Command::SeekData>(cmd.data);
                // No need to issue SEEK command to host device for this; the frame address is (obviously) known

                const uint32 frameAddress = std::max(seekData.target.frameAddress, 150u);
                SetSeekResult(seekData.counter, frameAddress);
                break;
            }
            case CmdType::SeekTrackIndex: //
            {
                const auto seekData = std::get<Command::SeekData>(cmd.data);
                const TrackInfo *trackInfo = ts.toc.GetTrackInfoForNumber(seekData.target.track);
                if (trackInfo != nullptr) {
                    if (seekData.target.index == 1) {
                        // Trivial case: seek to start of track; target frame address is known from TOC
                        SetSeekResult(seekData.counter, trackInfo->startFrameAddress);
                    } else {
                        const uint8 track = seekData.target.track;
                        const uint8 index = seekData.target.index;

                        if (auto it = ts.indexFADs.find({track, index}); it != ts.indexFADs.end()) {
                            // Retrieve cached result
                            SetSeekResult(seekData.counter, it->second);
                        } else {
                            // Binary search for index between the track's start and end FADs.
                            // Include start of next track in upper bound in case the index is out of range.
                            uint32 lbFAD = trackInfo->startFrameAddress;
                            uint32 ubFAD = trackInfo->endFrameAddress + 1u;
                            uint32 frameAddress = (lbFAD + ubFAD) >> 1u;

                            std::array<uint8, 2352> sectorBuffer{};
                            DiscPosition pos{};
                            while (lbFAD != ubFAD) {
                                if (!HostReadSectorAndPosition(frameAddress, sectorBuffer, pos)) {
                                    // Read failed
                                    frameAddress = 0xFFFFFF;
                                    break;
                                }

                                // Adjust bounds
                                const uint8 posTrack = util::from_bcd(pos.track);
                                const uint8 posIndex = util::from_bcd(pos.index);
                                if (posTrack > track || (posTrack == track && posIndex >= index)) {
                                    ubFAD = frameAddress;
                                } else if (posTrack < track || (posTrack == track && posIndex < index)) {
                                    lbFAD = frameAddress + 1u;
                                }
                                frameAddress = (lbFAD + ubFAD) >> 1u;
                            }

                            SetSeekResult(seekData.counter, frameAddress);

                            // Cache result
                            if (frameAddress != 0xFFFFFF) {
                                ts.indexFADs.insert({{track, index}, frameAddress});
                            }
                        }
                    }
                } else {
                    // Assume seek to lead-out area
                    SetSeekResult(seekData.counter, ts.toc.GetLeadOutFrameAddress());
                }
                break;
            }
            case CmdType::StopPrefetcher: StopPrefetcher(); break;
            case CmdType::InvokeFunction: std::get<Command::FunctionData>(cmd.data).function(); break;
            case CmdType::InvokeFunctionWithResult: std::get<Command::FunctionData>(cmd.data).function(); break;
            case CmdType::Quit: running = false; break;
            }
        }
#endif

        // Read and cache sectors + positions if requested
        bool prefetchedOk = false;
        if (shouldReadSectors) {
            uint32 numSectors = 0;
            if (HostPrefetchSectors(ts.nextSector, sectorFetchSize, numSectors)) {
                ts.nextSector += numSectors;
                prefetchedOk = true;
#if YMIR_PLATFORM_UWP
                host::RecordHostCDPrefetchBatch(ts.nextSector, numSectors, true, m_sectorPrefetchCache.Size(),
                                                kSectorPrefetchCapacity, ts.readSectors);
#endif
            } else {
                // Could not read any sectors or reached a terminal condition; stop reading
                ts.readSectors = false;
#if YMIR_PLATFORM_UWP
                forceDrivePoll = true;
                host::RecordHostCDPrefetchBatch(ts.nextSector, 0, false, m_sectorPrefetchCache.Size(),
                                                kSectorPrefetchCapacity, ts.readSectors);
#endif
            }
        }

#if YMIR_PLATFORM_UWP
        // Do not hammer the Xbox optical drive with PollDriveState on every sector read/wakeup; poll at most once per
        // second when idle, or immediately after a read error.
        const auto now = std::chrono::steady_clock::now();
        if (!prefetchedOk && (forceDrivePoll || (now - lastDrivePoll) >= 1s)) {
            forceDrivePoll = false;
            lastDrivePoll = now;
            const DriveState prevDriveState = ts.driveState;
            ts.driveState = HostPollStableDriveState(prevDriveState);

            if (prevDriveState != ts.driveState &&
                (prevDriveState == DriveState::MediaPresent || ts.driveState == DriveState::MediaPresent)) {
                InitializeWorkerDiscInfo();
            }
        }
#else
        (void)prefetchedOk;
        const DriveState prevDriveState = ts.driveState;
        ts.driveState = host::PollDriveState(m_devHandle);

        if (prevDriveState != ts.driveState &&
            (prevDriveState == DriveState::MediaPresent || ts.driveState == DriveState::MediaPresent)) {
            InitializeWorkerDiscInfo();
        }
#endif
    }

    ClearWorkerDiscInfo();
}

void HostCDDevice::InitializeWorkerDiscInfo() {
    auto &ts = m_threadState;

#if YMIR_PLATFORM_UWP
    if (ts.driveState == DriveState::MediaPresent) {
        HostWaitUntilReady();
    }
#endif

    std::unique_lock lock{ts.mtxDiscInfo};

    m_sectorPrefetchCache.Flush();
#if YMIR_PLATFORM_UWP
    ts.fsUserDataCache.clear();
#endif
    if (ts.driveState == DriveState::MediaPresent) {
#if YMIR_PLATFORM_UWP
        // Load TOC first so MakeDiscPositionFromTOC is ready for sector 150 and raw 2352-byte reads work even on
        // Xbox drives that refuse or throttle P-W subchannel requests.
        host::SetHostCDReadMode("raw2352");
        //
        // Disc info is only read once per disc. Without a file system the BIOS still shows the SEGA logo (it reads the
        // boot sectors by frame address) but the game file never loads, so retry instead of running with partial data.
        static constexpr uint32 kMaxAttempts = 3;
        for (uint32 attempt = 1; attempt <= kMaxAttempts; ++attempt) {
            ts.toc.Clear();
            ts.toc.LoadFrom(HostReadTOC());
            std::array<uint8, 2352> headerSector{};
            DiscPosition pos{};
            const bool headerOk = HostReadSectorAndPosition(150u, headerSector, pos);
            if (headerOk) {
                ts.header.ReadFrom(std::span{headerSector}.subspan(0x10));
            } else {
                ts.header.Invalidate();
            }

            const TrackInfo *firstTrack = ts.toc.GetTrackInfoForFAD(166u);
            const bool isAudioDisc = firstTrack != nullptr && firstTrack->controlADR == 0x01;
            const bool fsOk = ts.fs.Read(m_fsReader);
            if (isAudioDisc || (headerOk && fsOk)) {
                break;
            }
            devlog::warn<grp::host>("Disc info attempt {} of {} failed: {} TOC entries, header {}, filesystem {}",
                                    attempt, kMaxAttempts, ts.toc.GetTable().size(), headerOk ? "ok" : "failed",
                                    fsOk ? "ok" : "failed");
            if (attempt < kMaxAttempts) {
                std::this_thread::sleep_for(std::chrono::milliseconds{500});
            }
        }
        if (ts.fs.IsValid()) {
#else
        std::array<uint8, 2352> headerSector{};
        DiscPosition pos{};
        if (HostReadSectorAndPosition(150u, headerSector, pos)) {
            ts.header.ReadFrom(std::span{headerSector}.subspan(0x10));
        } else {
            ts.header.Invalidate();
        }
        ts.toc.LoadFrom(HostReadTOC());
        if (ts.fs.Read(m_fsReader)) {
#endif
            devlog::info<grp::host>("Filesystem built successfully");
        } else {
            devlog::warn<grp::host>("Failed to build filesystem");
        }
    } else {
        ts.header.Invalidate();
        ts.toc.Clear();
        ts.fs.Clear();
        devlog::info<grp::host>("Disc absent - filesystem cleared");
    }
    ts.indexFADs.clear();
#if YMIR_PLATFORM_UWP
    ts.fsUserDataCache.clear();
#endif
    ts.discInfoChanged.store(true, std::memory_order_release);
    ts.mediaStateChanged.store(true, std::memory_order_release);
    ts.targetDriveState = ts.driveState;
}

void HostCDDevice::ClearMainDiscInfo() {
    m_driveState = DriveState::Unknown;
    m_header.Invalidate();
    m_toc.Clear();
    m_fs.Clear();
    m_sectorCache.Flush();
}

void HostCDDevice::ClearWorkerDiscInfo() {
    auto &ts = m_threadState;

    std::unique_lock lock{ts.mtxDiscInfo};
    m_sectorPrefetchCache.Flush();
    ts.header.Invalidate();
    ts.toc.Clear();
    ts.fs.Clear();
    ts.indexFADs.clear();
#if YMIR_PLATFORM_UWP
    ts.fsUserDataCache.clear();
#endif
    ts.discInfoChanged.store(true, std::memory_order_release);
    ts.mediaStateChanged.store(true, std::memory_order_release);
    ts.targetDriveState = ts.driveState;
}

void HostCDDevice::SetSeekResult(uint32 counter, uint32 frameAddress) {
    auto &ts = m_threadState;
    ts.seekFAD.store(std::max(frameAddress, 150u), std::memory_order_release);
    ts.seekCounter.store(counter, std::memory_order_release);
    if (frameAddress != 0xFFFFFF) {
        StartPrefetcher(frameAddress);
    }
}

void HostCDDevice::StartPrefetcher(uint32 frameAddress) {
    auto &ts = m_threadState;
    ts.nextSector = frameAddress;
    ts.readSectors = true;
    m_sectorPrefetchCache.Flush();
    devlog::trace<grp::cache>("Prefetcher started at {:06X}", frameAddress);
}

void HostCDDevice::StopPrefetcher() {
    auto &ts = m_threadState;
    ts.readSectors = false;
    m_sectorPrefetchCache.Flush();
    devlog::trace<grp::cache>("Prefetcher stopped");
}

std::vector<TOCEntry> HostCDDevice::HostReadTOC() const {
    std::vector<uint8> buffer{};
    buffer.resize(8);

    // Build Read TOC command
    auto cdb = scsi::op::MakeReadTOC(buffer.size());
    uint32 readSize{};

    // Execute once to get required buffer size
#if YMIR_PLATFORM_UWP
    if (!HostSendWithRetry(cdb, buffer, readSize, 4u)) {
        return {};
    }
#else
    if (!host::SendSCSIInCommand(m_devHandle, cdb, buffer, readSize)) {
        return {};
    }
#endif

    // Redo the request with a buffer large enough to fit the data
    const auto bufferLength = util::ReadBE<uint16>(&buffer[0]);
    buffer.resize(bufferLength + 2);
    util::WriteBE<uint16>(&cdb[7], buffer.size());
#if YMIR_PLATFORM_UWP
    // The smallest valid response has the 4-byte header, one track and the lead-out
    if (buffer.size() < 20u || !HostSendWithRetry(cdb, buffer, readSize, 20u)) {
        return {};
    }
#else
    if (!host::SendSCSIInCommand(m_devHandle, cdb, buffer, readSize)) {
        return {};
    }
#endif

    const uint8 firstTrackNum = buffer[2];
    const uint8 lastTrackNum = buffer[3];

    // Convert to TOCEntry list
    std::vector<TOCEntry> toc{};

    // Point A0 - first data track
    {
        auto &tocEntry = toc.emplace_back();
        tocEntry.controlADR = 0x41;
        tocEntry.trackNum = 0x00;
        tocEntry.pointOrIndex = 0xA0;
        tocEntry.min = 0x00;
        tocEntry.sec = 0x00;
        tocEntry.frame = 0x00;
        tocEntry.zero = 0x00;
        tocEntry.amin = util::to_bcd(firstTrackNum);
        tocEntry.asec = 0x00;
        tocEntry.aframe = 0x00;
    }

    // Point A1 - last data track
    {
        auto &tocEntry = toc.emplace_back();
        tocEntry.controlADR = 0x41;
        tocEntry.trackNum = 0x00;
        tocEntry.pointOrIndex = 0xA1;
        tocEntry.min = 0x00;
        tocEntry.sec = 0x00;
        tocEntry.frame = 0x00;
        tocEntry.zero = 0x00;
        tocEntry.amin = util::to_bcd(lastTrackNum);
        tocEntry.asec = 0x00;
        tocEntry.aframe = 0x00;
    }

    // Point A2 - start of leadout track
    // Filled in the loop below
    toc.emplace_back();

    // Tracks
    size_t pos = 4;
    const size_t totalSize = bufferLength + 2;
    while (pos + 8 <= totalSize) {
        const uint8 *trackData = &buffer[pos];

        const uint8 control = bit::extract<0, 3>(trackData[1]);
        const uint8 adr = bit::extract<4, 7>(trackData[1]);
        const uint8 trackNum = trackData[2];
        const uint32 fad = util::ReadBE<uint32>(&trackData[4]) + 150u;

        if (trackNum == 0xAA) {
            auto &leadoutEntry = toc[2];
            leadoutEntry.controlADR = 0x41;
            leadoutEntry.trackNum = 0x00;
            leadoutEntry.pointOrIndex = 0xA2;
            leadoutEntry.min = 0x00;
            leadoutEntry.sec = 0x00;
            leadoutEntry.frame = 0x00;
            leadoutEntry.zero = 0x00;
            leadoutEntry.amin = util::to_bcd(fad / 75 / 60);
            leadoutEntry.asec = util::to_bcd(fad / 75 % 60);
            leadoutEntry.aframe = util::to_bcd(fad % 75);
        } else {
            const uint32 relFAD = 0; // TODO: find in image
            auto &tocEntry = toc.emplace_back();
#if YMIR_PLATFORM_UWP
            // The CD block and the file system only recognize 0x41 (data) and 0x01 (audio), which is what disc images
            // always use. Drop the copy-permitted and pre-emphasis bits, present on some pressings and burned discs.
            (void)adr;
            tocEntry.controlADR = bit::test<2>(control) ? 0x41 : 0x01;
#else
            tocEntry.controlADR = (control << 4u) | adr;
#endif
            tocEntry.trackNum = 0x00;
            tocEntry.pointOrIndex = util::to_bcd(trackNum);
            tocEntry.min = util::to_bcd(relFAD / 75 / 60);
            tocEntry.sec = util::to_bcd(relFAD / 75 % 60);
            tocEntry.frame = util::to_bcd(relFAD % 75);
            tocEntry.zero = 0x00;
            tocEntry.amin = util::to_bcd(fad / 75 / 60);
            tocEntry.asec = util::to_bcd(fad / 75 % 60);
            tocEntry.aframe = util::to_bcd(fad % 75);
        }
        pos += 8;
    }

    return toc;
}

bool HostCDDevice::HostReadSectorAndPosition(uint32 frameAddress, std::span<uint8, 2352> outSector,
                                             DiscPosition &outPos) {
#if YMIR_PLATFORM_UWP
    // On Xbox UWP, read raw 2352-byte sectors without P-W subchannel (matching Game Vault / XBSX2) and synthesize
    // Q-subchannel DiscPosition from the TOC to avoid slow or rejected subchannel IOCTLs.
    const auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1, 0xF8, 0);
    uint32 readSize = 0;
    if (!HostSendWithRetry(cdb, outSector, readSize, outSector.size())) {
        return false;
    }
    outPos = MakeDiscPositionFromTOC(m_threadState.toc, frameAddress);
    return true;
#else
    std::array<uint8, 2352 + 96> data{};
    const auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1, 0xF8, 1);
    uint32 readSize;
    if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize)) {
        return false;
    }
    if (readSize < data.size()) {
        // We expect to be able to read the full raw sector and the P-W raw subcode data
        return false;
    }

    // Copy sector data to output
    std::copy_n(data.cbegin(), 2352, outSector.begin());

    // Raw subcode data comes at the end of the buffer
    std::span<const uint8> subcode{data.begin() + 2352, data.end()};

    // Extract position data from Q subchannel
    std::array<uint8, 12> subQ{};
    for (uint32 i = 0; i < 96; ++i) {
        subQ[i >> 3u] |= bit::extract<6>(subcode[i]) << (~i & 7u);
    }
    outPos.controlADR = subQ[0];
    outPos.track = subQ[1];
    outPos.index = subQ[2];
    outPos.min = subQ[3];
    outPos.sec = subQ[4];
    outPos.frame = subQ[5];
    outPos.zero = subQ[6];
    outPos.amin = subQ[7];
    outPos.asec = subQ[8];
    outPos.aframe = subQ[9];

    return true;
#endif
}

bool HostCDDevice::HostReadSectorUserData(uint32 frameAddress, std::span<uint8, 2048> outSector) const {
#if YMIR_PLATFORM_UWP
    if (auto it = m_threadState.fsUserDataCache.find(frameAddress); it != m_threadState.fsUserDataCache.end()) {
        std::copy_n(it->second.begin(), outSector.size(), outSector.begin());
        return true;
    }
#endif
    const auto cdb = scsi::op::MakeRead10(frameAddress - 150u, 1);
    uint32 readSize;
#if YMIR_PLATFORM_UWP
    bool readOk = false;
    if (!m_threadState.read10Unsupported) {
        host::SCSIResult result{};
        readOk = host::SendSCSIInCommand(m_devHandle, cdb, outSector, readSize, result);
        // The Xbox One drive (PLDS DG-6M5S) rejects READ(10) for CDs with "invalid command operation code". Remember it
        // instead of failing once for every sector of the file system.
        m_threadState.read10Unsupported = !readOk && result.senseKey == 0x5 && result.asc == 0x20;
    }
    if (readOk && readSize == outSector.size()) {
#else
    if (host::SendSCSIInCommand(m_devHandle, cdb, outSector, readSize) && readSize == outSector.size()) {
#endif
#if YMIR_PLATFORM_UWP
        auto &cached = m_threadState.fsUserDataCache[frameAddress];
        std::copy_n(outSector.begin(), outSector.size(), cached.begin());
#endif
        return true;
    }
#if YMIR_PLATFORM_UWP
    // Mode 2 sectors can be rejected by READ(10) on Xbox; fall back to raw READ CD and slice the 2048-byte payload.
    std::array<uint8, 2352> raw{};
    const auto rawCdb = scsi::op::MakeReadCD(frameAddress - 150u, 1, 0xF8, 0);
    if (HostSendWithRetry(rawCdb, raw, readSize, raw.size())) {
        const size_t dataOffset = (raw[15] == 2) ? 24u : 16u;
        std::copy_n(raw.begin() + dataOffset, outSector.size(), outSector.begin());
        auto &cached = m_threadState.fsUserDataCache[frameAddress];
        std::copy_n(outSector.begin(), outSector.size(), cached.begin());
        return true;
    }
#endif
    return false;
}

bool HostCDDevice::HostReadSectorForCache(uint32 frameAddress, SectorEntry &outEntry) const {
#if YMIR_PLATFORM_UWP
    const auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1, 0xF8, 0);
    uint32 readSize = 0;
    if (!host::SendSCSIInCommand(m_devHandle, cdb, outEntry.sector, readSize) || readSize < outEntry.sector.size()) {
        return false;
    }
    outEntry.subchannel.fill(0);
    outEntry.pos = MakeDiscPositionFromTOC(m_threadState.toc, frameAddress);
    return true;
#else
    std::array<uint8, 2352 + 96> data{};
    const auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1, 0xF8, 1);
    uint32 readSize;
    if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize)) {
        return false;
    }
    if (readSize < data.size()) {
        // We expect to be able to read the full raw sector and the P-W raw subcode data
        return false;
    }

    // Copy sector data to output
    std::copy_n(data.cbegin(), 2352, outEntry.sector.begin());
    std::copy_n(data.cbegin() + 2352, 96, outEntry.subchannel.begin());

    // Extract position data from Q subchannel
    std::array<uint8, 12> subQ{};
    for (uint32 i = 0; i < 96; ++i) {
        subQ[i >> 3u] |= bit::extract<6>(outEntry.subchannel[i]) << (~i & 7u);
    }
    outEntry.pos.controlADR = subQ[0];
    outEntry.pos.track = subQ[1];
    outEntry.pos.index = subQ[2];
    outEntry.pos.min = subQ[3];
    outEntry.pos.sec = subQ[4];
    outEntry.pos.frame = subQ[5];
    outEntry.pos.zero = subQ[6];
    outEntry.pos.amin = subQ[7];
    outEntry.pos.asec = subQ[8];
    outEntry.pos.aframe = subQ[9];

    return true;
#endif
}

bool HostCDDevice::HostPrefetchSectors(uint32 frameAddress, uint32 sectorCount, uint32 &outReadSectors) {
    outReadSectors = 0;
    if (sectorCount == 0u) {
        // Bail out immediately if no sectors were requested
        return false;
    }

#if YMIR_PLATFORM_UWP
    static constexpr size_t kSectorSize = 2352;
    static constexpr uint32 kMaxSectorsPerCmd = 24; // 24 * 2352 = 56,448 bytes (< 64 KB Xbox SCSI cap)
    sectorCount = std::min(sectorCount, kMaxSectorsPerCmd);

    auto &ts = m_threadState;

    // Don't read past the end of the current track (guard against unsigned underflow).
    const TrackInfo *trackInfo = ts.toc.GetTrackInfoForFAD(frameAddress);
    const uint32 trackEndFrameAddress = trackInfo != nullptr ? trackInfo->endFrameAddress : ts.toc.GetEndFrameAddress();
    if (trackEndFrameAddress < frameAddress) {
        return false;
    }
    const uint32 maxInTrack = trackEndFrameAddress - frameAddress + 1u;
    sectorCount = std::min(sectorCount, maxInTrack);
    if (sectorCount == 0u) {
        return false;
    }

    // Issue raw 2352-byte READ CD command without P-W subchannel.
    std::vector<uint8> data(kSectorSize * sectorCount);
    uint32 readSize = 0;
    auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, sectorCount, 0xF8, 0);
    if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize) || readSize < kSectorSize ||
        (readSize % kSectorSize) != 0) {
        // Multi-sector read failed (e.g. crossing a mode boundary or pregap): fall back to a single sector.
        if (sectorCount > 1u) {
            sectorCount = 1u;
            data.resize(kSectorSize);
            cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1u, 0xF8, 0);
            if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize) || readSize != kSectorSize) {
                return false;
            }
        } else {
            return false;
        }
    }

    const uint32 readCount = readSize / kSectorSize;
    for (uint32 sectorIndex = 0u; sectorIndex < readCount; ++sectorIndex) {
        const uint32 fad = frameAddress + sectorIndex;
        // Populate the SectorEntry completely before publishing it into m_sectorPrefetchCache so the emulator thread
        // can never observe a zeroed or half-copied sector.
        auto entry = std::make_shared<SectorEntry>(fad);
        const size_t offset = static_cast<size_t>(sectorIndex) * kSectorSize;
        std::copy_n(data.cbegin() + offset, 2352, entry->sector.begin());
        entry->subchannel.fill(0);
        entry->pos = MakeDiscPositionFromTOC(ts.toc, fad);
        m_sectorPrefetchCache.Put(fad, std::move(entry));
    }

    outReadSectors = readCount;
    return readCount > 0u;
#else
    static constexpr size_t kSectorSize = 2352 + 96;

    auto &ts = m_threadState;

    // Don't read past the end of the current track
    const uint32 endFrameAddress = frameAddress + sectorCount - 1u;
    const TrackInfo *trackInfo = ts.toc.GetTrackInfoForFAD(frameAddress);
    const uint32 trackEndFrameAddress = trackInfo != nullptr ? trackInfo->endFrameAddress : ts.toc.GetEndFrameAddress();
    if (endFrameAddress > trackEndFrameAddress) {
        const uint32 extraSectors = trackEndFrameAddress - endFrameAddress;
        if (extraSectors >= sectorCount) {
            return false;
        }
        sectorCount -= extraSectors;
    }

    // Issue READ CD command
    std::vector<uint8> data{};
    data.resize(kSectorSize * sectorCount);
    const auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, sectorCount, 0xF8, 1);
    uint32 readSize;
    if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize)) {
        return false;
    }
    if (readSize % kSectorSize != 0) {
        // Bail out if we find unexpected sector sizes
        return false;
    }

    // Read sectors and parse subchannel data
    uint32 sectorIndex = 0u;
    while (sectorIndex * kSectorSize < readSize) {
        devlog::trace<grp::cache>("{:06X} prefetched, usage: {}", frameAddress + sectorIndex,
                                  m_sectorPrefetchCache.Size());
        auto entry = m_sectorPrefetchCache.Emplace(frameAddress + sectorIndex);

        // Copy sector data to cache
        const uint32 offset = sectorIndex * kSectorSize;
        std::copy_n(data.cbegin() + offset, 2352, entry->sector.begin());
        std::copy_n(data.cbegin() + offset + 2352, 96, entry->subchannel.begin());

        // Extract position data from Q subchannel
        std::array<uint8, 12> subQ{};
        for (uint32 i = 0; i < 96; ++i) {
            subQ[i >> 3u] |= bit::extract<6>(entry->subchannel[i]) << (~i & 7u);
        }
        DiscPosition &pos = entry->pos;
        pos.controlADR = subQ[0];
        pos.track = subQ[1];
        pos.index = subQ[2];
        pos.min = subQ[3];
        pos.sec = subQ[4];
        pos.frame = subQ[5];
        pos.zero = subQ[6];
        pos.amin = subQ[7];
        pos.asec = subQ[8];
        pos.aframe = subQ[9];

        ++sectorIndex;
    }

    outReadSectors = sectorIndex;
    return true;
#endif
}

#if YMIR_PLATFORM_UWP
bool HostCDDevice::HostSendWithRetry(std::span<const uint8> cdb, std::span<uint8> out, uint32 &outSize,
                                     uint32 minSize) const {
    using namespace std::chrono_literals;
    using clk = std::chrono::steady_clock;

    static constexpr uint32 kMaxErrors = 4;
    const auto deadline = clk::now() + 10s;

    uint32 errors = 0;
    host::SCSIResult result{};
    for (;;) {
        if (host::SendSCSIInCommand(m_devHandle, cdb, out, outSize, result) && outSize >= minSize) {
            return true;
        }

        const bool notReady = result.senseKey == 0x2;
        const bool noMedium = notReady && result.asc == 0x3A;
        const bool illegalRequest = result.senseKey == 0x5;
        // Spin-up takes as long as it takes, so it is only bound by the deadline
        if (!notReady) {
            ++errors;
        }
        if (noMedium || illegalRequest || errors >= kMaxErrors || clk::now() >= deadline) {
            break;
        }
        std::this_thread::sleep_for(notReady ? 200ms : 20ms);
    }

    devlog::warn<grp::host>("SCSI command {:02X} gave up: status {:02X}, sense {:X}/{:02X}/{:02X}, HRESULT {:08X}",
                            cdb[0], result.status, result.senseKey, result.asc, result.ascq, result.hresult);
    return false;
}

void HostCDDevice::HostWaitUntilReady(std::chrono::milliseconds noMediumGrace) const {
    using namespace std::chrono_literals;
    using clk = std::chrono::steady_clock;

    const auto start = clk::now();
    const auto deadline = start + 15s;
    host::SCSIResult result{};
    while (!host::TestUnitReady(m_devHandle, result)) {
        const bool noMedium = result.senseKey == 0x2 && result.asc == 0x3A;
        if (noMedium && clk::now() - start >= noMediumGrace) {
            return;
        }
        if (clk::now() >= deadline) {
            devlog::warn<grp::host>("Drive not ready: status {:02X}, sense {:X}/{:02X}/{:02X}, HRESULT {:08X}",
                                    result.status, result.senseKey, result.asc, result.ascq, result.hresult);
            return;
        }
        std::this_thread::sleep_for(100ms);
    }
}

DriveState HostCDDevice::HostPollStableDriveState(DriveState prevState) const {
    using namespace std::chrono_literals;

    // Dropping the disc wipes the TOC and file system and makes the CD block stop playback, so a single failed poll
    // (busy drive, unit attention) must not be mistaken for a removed disc.
    DriveState state = host::PollDriveState(m_devHandle);
    for (uint32 i = 0; i < 4u && prevState == DriveState::MediaPresent && state == DriveState::NoDisc; ++i) {
        std::this_thread::sleep_for(250ms);
        state = host::PollDriveState(m_devHandle);
    }
    return state;
}

DiscPosition HostCDDevice::MakeDiscPositionFromTOC(const TOC &toc, uint32 frameAddress) {
    DiscPosition pos{};
    const TrackInfo *track = toc.GetTrackInfoForFAD(frameAddress);
    if (track == nullptr && frameAddress > 150u) {
        // GetTrackInfoForFAD() does not match the last sector of a track
        const TrackInfo *prevTrack = toc.GetTrackInfoForFAD(frameAddress - 1u);
        if (prevTrack != nullptr && prevTrack->endFrameAddress == frameAddress) {
            track = prevTrack;
        }
    }
    const bool leadOut = track == nullptr && !toc.GetTable().empty() && frameAddress > toc.GetEndFrameAddress();
    const uint8 trackNum = track != nullptr ? track->number : 1u;
    const uint8 controlADR = track != nullptr ? track->controlADR : leadOut ? 0x01u : 0x41u;
    const uint32 trackStart = track != nullptr ? track->startFrameAddress
                              : leadOut        ? toc.GetLeadOutFrameAddress()
                                               : 150u;
    const uint32 relFAD = frameAddress >= trackStart ? (frameAddress - trackStart) : (trackStart - frameAddress);

    const uint32 relM = relFAD / (75u * 60u);
    const uint32 relS = (relFAD / 75u) % 60u;
    const uint32 relF = relFAD % 75u;

    const uint32 absM = frameAddress / (75u * 60u);
    const uint32 absS = (frameAddress / 75u) % 60u;
    const uint32 absF = frameAddress % 75u;

    pos.controlADR = controlADR;
    pos.track = leadOut ? 0xAA : util::to_bcd(trackNum);
    pos.index = 0x01;
    pos.min = util::to_bcd(relM);
    pos.sec = util::to_bcd(relS);
    pos.frame = util::to_bcd(relF);
    pos.zero = 0x00;
    pos.amin = util::to_bcd(absM);
    pos.asec = util::to_bcd(absS);
    pos.aframe = util::to_bcd(absF);
    return pos;
}

auto HostCDDevice::HostReadMissBatch(uint32 frameAddress, uint32 maxSectors, uint32 &outBatchCount)
    -> std::shared_ptr<SectorEntry> {
    outBatchCount = 0;
    if (frameAddress < 150u) {
        // Lead-in area; there is no valid LBA for it. The LLE CD block starts reading 4 sectors ahead of the target.
        return nullptr;
    }
    static constexpr size_t kSectorSize = 2352;
    uint32 sectorCount = std::clamp(maxSectors, 1u, 24u);

    const TrackInfo *trackInfo = m_threadState.toc.GetTrackInfoForFAD(frameAddress);
    const uint32 trackEndFrameAddress =
        trackInfo != nullptr ? trackInfo->endFrameAddress : m_threadState.toc.GetEndFrameAddress();
    if (trackEndFrameAddress >= frameAddress) {
        sectorCount = std::min(sectorCount, trackEndFrameAddress - frameAddress + 1u);
    } else {
        sectorCount = 1u;
    }

    std::vector<uint8> data(kSectorSize * sectorCount);
    uint32 readSize = 0;
    auto cdb = scsi::op::MakeReadCD(frameAddress - 150u, sectorCount, 0xF8, 0);
    if (!host::SendSCSIInCommand(m_devHandle, cdb, data, readSize) || readSize < kSectorSize ||
        (readSize % kSectorSize) != 0) {
        if (sectorCount > 1u) {
            sectorCount = 1u;
            data.resize(kSectorSize);
            cdb = scsi::op::MakeReadCD(frameAddress - 150u, 1u, 0xF8, 0);
        }
        // The emulator is waiting for this sector and a failure is fatal: the HLE CD block never leaves the Error state
        if (!HostSendWithRetry(cdb, data, readSize, kSectorSize)) {
            devlog::warn<grp::host>("Could not read sector {:06X}", frameAddress);
            return nullptr;
        }
    }

    const uint32 readCount = readSize / kSectorSize;
    m_sectorPrefetchCache.Flush();

    auto firstEntry = std::make_shared<SectorEntry>(frameAddress);
    std::copy_n(data.cbegin(), 2352, firstEntry->sector.begin());
    firstEntry->subchannel.fill(0);
    firstEntry->pos = MakeDiscPositionFromTOC(m_threadState.toc, frameAddress);

    for (uint32 i = 1u; i < readCount; ++i) {
        const uint32 fad = frameAddress + i;
        auto prefEntry = std::make_shared<SectorEntry>(fad);
        std::copy_n(data.cbegin() + static_cast<size_t>(i) * kSectorSize, 2352, prefEntry->sector.begin());
        prefEntry->subchannel.fill(0);
        prefEntry->pos = MakeDiscPositionFromTOC(m_threadState.toc, fad);
        m_sectorPrefetchCache.Put(fad, std::move(prefEntry));
    }

    outBatchCount = readCount;
    return firstEntry;
}
#endif

// ---------------------------------------------------------------------------------------------------------------------

void HostCDDevice::SectorCache::SetCapacity(size_t capacity) {
    m_capacity = std::max<size_t>(1, capacity);

    // Erase excess items
    while (m_entryList.size() > capacity) {
        std::shared_ptr<SectorEntry> value = m_entryList.front();
        m_entryMap.erase(value->frameAddress);
        m_entryList.pop_front();
    }
}

size_t HostCDDevice::SectorCache::Size() const {
    return m_entryMap.size();
}

void HostCDDevice::SectorCache::Flush() {
    m_entryList.clear();
    m_entryMap.clear();
}

auto HostCDDevice::SectorCache::Get(uint32 frameAddress) -> std::shared_ptr<SectorEntry> {
    // Find cached item
    auto it = m_entryMap.find(frameAddress);
    if (it == m_entryMap.end()) {
        // No such item
        return nullptr;
    }

    // Update LRU order
    m_entryList.splice(m_entryList.begin(), m_entryList, it->second);

    return *it->second;
}

void HostCDDevice::SectorCache::Put(uint32 frameAddress, std::shared_ptr<SectorEntry> entry) {
    // Check for existing entry
    auto it = m_entryMap.find(frameAddress);
    if (it != m_entryMap.end()) {
        // Replace it
        *it->second = entry;
        m_entryList.splice(m_entryList.begin(), m_entryList, it->second);
        return;
    }

    // Check capacity
    if (m_entryMap.size() >= m_capacity) {
        // Make room for new entry
        const uint32 oldestKey = m_entryList.back()->frameAddress;
        m_entryList.pop_back();
        m_entryMap.erase(oldestKey);
    }

    // Add entry to the top of the LRU sequence
    m_entryList.emplace_front(entry);
    m_entryMap[frameAddress] = m_entryList.begin();
}

bool HostCDDevice::SectorCache::Evict(uint32 frameAddress) {
    auto it = m_entryMap.find(frameAddress);
    if (it == m_entryMap.end()) {
        return false;
    }

    m_entryList.erase(it->second);
    m_entryMap.erase(frameAddress);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------

size_t HostCDDevice::SectorPrefetchCache::Size() const {
    std::unique_lock lock{m_mtx};
    return m_entries.size();
}

void HostCDDevice::SectorPrefetchCache::Flush() {
    std::unique_lock lock{m_mtx};
    m_entries.clear();
}

auto HostCDDevice::SectorPrefetchCache::Get(uint32 frameAddress) -> std::shared_ptr<SectorEntry> {
    std::unique_lock lock{m_mtx};

    // Find cached item
    auto it = m_entries.find(frameAddress);
    if (it == m_entries.end()) {
        // No such item
        return nullptr;
    }

    return it->second;
}

auto HostCDDevice::SectorPrefetchCache::Emplace(uint32 frameAddress) -> std::shared_ptr<SectorEntry> {
    std::unique_lock lock{m_mtx};

    auto entry = std::make_shared<SectorEntry>(frameAddress);

    // Check for existing entry
    auto it = m_entries.find(frameAddress);
    if (it != m_entries.end()) {
        // Replace it
        it->second.swap(entry);
        return entry;
    }

    // Add to cache
    m_entries[frameAddress] = entry;
    return entry;
}

#if YMIR_PLATFORM_UWP
void HostCDDevice::SectorPrefetchCache::Put(uint32 frameAddress, std::shared_ptr<SectorEntry> entry) {
    std::unique_lock lock{m_mtx};
    m_entries[frameAddress] = std::move(entry);
}
#endif

bool HostCDDevice::SectorPrefetchCache::Evict(uint32 frameAddress) {
    std::unique_lock lock{m_mtx};
    return m_entries.erase(frameAddress) > 0;
}

// ---------------------------------------------------------------------------------------------------------------------

bool HostCDDevice::FilesystemReader::HasDisc() const {
    return m_dev.m_threadState.driveState == DriveState::MediaPresent;
}

const TOC &HostCDDevice::FilesystemReader::GetTOC() const {
    return m_dev.m_threadState.toc;
}

bool HostCDDevice::FilesystemReader::ReadSectorUserData(uint32 frameAddress, std::span<uint8, 2048> outSector) {
    return m_dev.HostReadSectorUserData(frameAddress, outSector);
}

} // namespace ymir::media
