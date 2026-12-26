#pragma once

/**
@file
@brief Defines operations on host CD devices.
*/

#include <ymir/media/cd_defs.hpp>

#include <string>
#include <vector>

namespace ymir::media::host {

/// @typedef DeviceHandle
/// @brief An opaque OS handle to a file or device.
///
/// On Windows this is a `HANDLE`.
/// On POSIX systems this is a file descriptor (`int`).

/// @var kInvalidDeviceHandle
/// @brief Sentinel value representing an invalid OS device handle.
///
/// On Windows this is `INVALID_HANDLE_VALUE`.
/// On POSIX systems this is `-1`.

#ifdef _WIN32
using DeviceHandle = void *; // same as HANDLE
inline const auto kInvalidDeviceHandle = reinterpret_cast<DeviceHandle>(static_cast<uintptr_t>(-1));
#else // POSIX systems
using DeviceHandle = int;
inline constexpr DeviceHandle kInvalidDeviceHandle = -1;
#endif

#ifdef _WIN32
    #define YMIR_HOST_CD_PATHS_PREFER_ALT_PATH 1
#else
    #define YMIR_HOST_CD_PATHS_PREFER_ALT_PATH 0
#endif

/// @brief Determines whether the alternate device path is preferred for users instead of the primary path on the
/// current operating system. This is `true` on Windows and `false` on other systems because `HostDriveInfo::altPath`
/// optionally contains the drive letter if one is assigned to the drive which is more readily visible on the system.
inline constexpr bool kAltPathPreferredForDisplay = YMIR_HOST_CD_PATHS_PREFER_ALT_PATH;

/// @brief Basic information about a host CD device.
/// This information is a snapshot retrieved during enumeration.
struct HostDriveInfo {
    /// @brief Preferred device path, used to connect to a device. Always present.
    std::string path;

    /// @brief Optional alternate device path, such as the drive letter on Windows.
    /// Also used to connect to a device.
    std::string altPath;

    /// @brief Drive state as of the latest device enumeration.
    DriveState driveState;

    /// @brief Returns the preferred path to be presented to the user.
    /// @return the preferred path for users
    std::string GetDisplayPath() const {
        if constexpr (kAltPathPreferredForDisplay) {
            if (!altPath.empty()) {
                return altPath;
            }
        }
        return path;
    }
};

/// @brief Enumerates all CD drives present on the host system.
/// @return a list with the system's CD drives
std::vector<HostDriveInfo> EnumerateHostCDDrives();

/// @brief Gets previously enumerated CD drives present on the host system.
/// @return a list with the system's CD drives
std::vector<HostDriveInfo> GetEnumeratedHostCDDrives();

/// @brief Attempts to open a host CD drive at the specified path.
/// @param[in] path the path to the CD drive
/// @return a handle or file descriptor to the device, or the invalid sentinel value if failed.
DeviceHandle OpenCDDrive(std::string path);

/// @brief Closes the specified device handle.
/// @param[in] handle the device handle to close
void CloseDeviceHandle(DeviceHandle handle);

/// @brief Sends a SCSI input command.
/// @param[in] handle the native device handle
/// @param[in] cdb the SCSI Command Descriptor Block to send
/// @param[out] outBuffer where to write the input data
/// @param[out] outSize number of bytes written to `outBuffer`
/// @return `true` if the command executed successfully, `false` if there was an error
bool SendSCSIInCommand(DeviceHandle handle, std::span<const uint8> cdb, std::span<uint8> outBuffer, uint32 &outSize);

/// @brief Retrieves the current state of the specified device.
/// @param[in] handle the device to check
/// @return the current drive state
DriveState PollDriveState(DeviceHandle handle);

#if YMIR_PLATFORM_UWP
/// @brief Outcome of a SCSI command, used to tell transient failures (drive spinning up, unit attention) apart from
/// permanent ones (no medium, illegal request).
struct SCSIResult {
    uint8 status = 0;   ///< SCSI status byte (0 = good)
    uint8 senseKey = 0; ///< Sense key; only meaningful if `status` is not zero
    uint8 asc = 0;      ///< Additional sense code
    uint8 ascq = 0;     ///< Additional sense code qualifier
    uint32 hresult = 0; ///< WinRT error if the request never reached the drive
};

/// @brief Sends a SCSI input command and reports the detailed outcome.
/// @param[in] handle the native device handle
/// @param[in] cdb the SCSI Command Descriptor Block to send
/// @param[out] outBuffer where to write the input data
/// @param[out] outSize number of bytes written to `outBuffer`
/// @param[out] outResult the command status and sense data
/// @return `true` if the command executed successfully, `false` if there was an error
bool SendSCSIInCommand(DeviceHandle handle, std::span<const uint8> cdb, std::span<uint8> outBuffer, uint32 &outSize,
                       SCSIResult &outResult);

/// @brief Sends a TEST UNIT READY command.
/// @param[in] handle the native device handle
/// @param[out] outResult the command status and sense data
/// @return `true` if the drive is ready to accept media access commands
bool TestUnitReady(DeviceHandle handle, SCSIResult &outResult);

/// @brief Live diagnostic and performance telemetry for the UWP/Xbox optical drive path.
struct HostCDTelemetry {
    struct OpSample {
        uint64 timestampMs = 0;
        uint8 opcode = 0;
        uint32 fad = 0;
        uint32 sectorCount = 0;
        uint32 bytes = 0;
        uint32 durationUs = 0;
        bool ok = false;
    };

    bool driveOpen = false;
    std::string openDeviceId;
    DriveState driveState = DriveState::Unknown;
    std::string readMode;

    // SCSI / WinRT IOCTL counters
    uint64 totalScsiCommands = 0;
    uint64 readCdCommands = 0;
    uint64 read10Commands = 0;
    uint64 pollStateCommands = 0;
    uint64 failedScsiCommands = 0;
    uint64 totalBytesRead = 0;
    uint64 totalScsiTimeUs = 0;
    uint64 readCdTimeUs = 0;
    uint64 pollStateTimeUs = 0;
    uint64 maxScsiTimeUs = 0;
    uint64 lastScsiTimeUs = 0;
    uint64 directCalls = 0;
    uint64 workerHopCalls = 0;
    uint32 lastScsiStatus = 0;
    uint32 lastSenseKey = 0;
    uint32 lastSenseAsc = 0;
    uint32 lastSenseAscq = 0;
    uint32 lastHresult = 0;

    // HostCDDevice cache & prefetcher counters
    uint64 lruHits = 0;
    uint64 prefetchHits = 0;
    uint64 cacheMisses = 0;
    uint64 syncMissWaitTimeUs = 0;
    uint64 maxSyncMissWaitTimeUs = 0;
    uint64 prefetchBatches = 0;
    uint64 prefetchSectorsRead = 0;
    uint64 prefetchFailures = 0;
    uint64 missBatchSectorsRead = 0;
    uint64 lruSize = 0;
    uint64 lruCapacity = 0;
    uint64 prefetchSize = 0;
    uint64 prefetchCapacity = 0;
    uint32 lastRequestedFAD = 0;
    uint32 nextPrefetchFAD = 0;
    bool prefetcherActive = false;

    std::vector<OpSample> recentOps;
};

/// @brief Returns a snapshot of live optical drive and sector cache telemetry.
HostCDTelemetry GetHostCDTelemetry();

/// @brief Resets cumulative counters in optical drive telemetry (preserves current open/cache sizes).
void ResetHostCDTelemetry();

/// @brief Lightweight telemetry hooks called by `HostCDDevice` on UWP.
void RecordHostCDLruHit(uint32 fad, uint64 lruSize, uint64 lruCap);
void RecordHostCDPrefetchHit(uint32 fad, uint64 lruSize, uint64 lruCap, uint64 prefetchSize, uint64 prefetchCap);
void RecordHostCDCacheMiss(uint32 fad, uint64 waitUs, uint32 batchSectors, uint64 lruSize, uint64 lruCap,
                           uint64 prefetchSize, uint64 prefetchCap);
void RecordHostCDPrefetchBatch(uint32 nextFad, uint32 sectorsRead, bool ok, uint64 prefetchSize, uint64 prefetchCap,
                               bool active);
void RecordHostCDDriveState(DriveState state);
void SetHostCDReadMode(std::string_view mode);

/// @brief Result of one step in the live optical drive diagnostic probe (`POST /api/cd/probe`).
struct HostCDProbeStep {
    std::string name;
    bool ok = false;
    uint32 bytes = 0;
    uint32 durationUs = 0;
    uint32 scsiStatus = 0;
    uint32 senseKey = 0;
    uint32 senseAsc = 0;
    uint32 senseAscq = 0;
    uint32 hresult = 0;
    std::string detail;
};

/// @brief Runs a live non-destructive SCSI probe against the Xbox optical drive and reports every step's timing/result.
std::vector<HostCDProbeStep> RunHostCDDiagnosticProbe();
#endif

} // namespace ymir::media::host
