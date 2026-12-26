#include "boot_monitor.hpp"

#include "uwp_platform.hpp"

#include <ymir/sys/saturn.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <span>
#include <thread>

namespace platform::uwp {

namespace {

    constexpr uint64_t kPublishInterval = 15; // four times per emulated second
    constexpr uint64_t kSecond = 60;          // close enough for 50 Hz systems
    constexpr uint64_t kIdleFrames = 10 * kSecond;
    constexpr uint64_t kSeekStuckFrames = 5 * kSecond;
    constexpr uint64_t kSectorActiveFrames = 2 * kSecond;
    constexpr uint64_t kLongLoadFrames = 60 * kSecond;
    constexpr double kFrozenMs = 3000.0;
    constexpr std::size_t kMaxTimeline = 48;

    // IP.BIN takes up to 16 sectors, so anything well past that belongs to the game
    constexpr uint64_t kIPSectors = 16;
    constexpr uint64_t kProgramSectors = 32;
    constexpr uint32_t kGameCodeFrames = 30;

    constexpr uint8_t kStatusSeek = 4;
    constexpr uint8_t kStatusError = 9;

    double ToSeconds(uint64_t frames) {
        return static_cast<double>(frames) / kSecond;
    }

    double MsSince(int64_t tick) {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration<double, std::milli>(now - std::chrono::steady_clock::duration{tick}).count();
    }

    uint64_t HashBytes(std::span<const uint8_t> data, uint64_t hash) {
        for (std::size_t i = 0; i + 8 <= data.size(); i += 8) {
            uint64_t value;
            std::memcpy(&value, &data[i], 8);
            hash = (hash ^ value) * 0x9E3779B97F4A7C15ull;
            hash ^= hash >> 32;
        }
        return hash;
    }

    std::string_view CDStatusName(uint8_t status) {
        constexpr std::string_view kNames[] = {"busy", "pause",   "standby", "play",  "seek",       "scan",
                                               "open", "no_disc", "retry",   "error", "fatal_error"};
        return status < std::size(kNames) ? kNames[status] : "unknown";
    }

    std::string_view CDCommandName(uint8_t cmd) {
        switch (cmd) {
        case 0x00: return "Get Status";
        case 0x01: return "Get Hardware Info";
        case 0x02: return "Get TOC";
        case 0x03: return "Get Session Info";
        case 0x04: return "Initialize CD System";
        case 0x06: return "End Data Transfer";
        case 0x10: return "Play Disc";
        case 0x11: return "Seek Disc";
        case 0x30: return "Set CD Device Connection";
        case 0x48: return "Reset Selector";
        case 0x50: return "Get Buffer Size";
        case 0x51: return "Get Sector Number";
        case 0x52: return "Calculate Actual Size";
        case 0x53: return "Get Actual Size";
        case 0x54: return "Get Sector Info";
        case 0x60: return "Set Sector Length";
        case 0x61: return "Get Sector Data";
        case 0x62: return "Delete Sector Data";
        case 0x63: return "Get Then Delete Sector Data";
        case 0x70: return "Change Directory";
        case 0x71: return "Read Directory";
        case 0x72: return "Get File System Scope";
        case 0x73: return "Get File Info";
        case 0x74: return "Read File";
        case 0x75: return "Abort File";
        case 0xE0: return "Authenticate Device";
        case 0xE1: return "Is Device Authenticated";
        default: return cmd >= 0x40 && cmd <= 0x47 ? "Filter setup" : "Other";
        }
    }

    std::string_view RegionName(uint32_t pc) {
        const uint32_t address = pc & 0x7FFFFFF;
        if (address < 0x100000) {
            return "bios_rom";
        }
        if (address >= 0x200000 && address < 0x300000) {
            return "low_wram";
        }
        if (address >= 0x6000000) {
            return address < 0x6002000 ? "high_wram_system" : address < 0x6004000 ? "high_wram_ip" : "high_wram";
        }
        if (address >= 0x2000000 && address < 0x5000000) {
            return "cartridge";
        }
        return "other";
    }

    std::string_view VerdictSummary(BootVerdict verdict) {
        switch (verdict) {
        case BootVerdict::NotStarted: return "No frame was emulated yet";
        case BootVerdict::Paused: return "Emulation is paused; the values below are from before the pause";
        case BootVerdict::InterfaceFrozen: return "The app's own main loop stopped";
        case BootVerdict::EmulatorFrozen:
            return "One emulated frame has been running for seconds; the emulator is stuck";
        case BootVerdict::EmulatorBusy:
            return "The emulator thread is busy outside of emulation, e.g. opening the drive";
        case BootVerdict::NoDisc: return "No disc in the emulated drive";
        case BootVerdict::DiscReadError: return "The CD block stopped on a disc read error";
        case BootVerdict::SeekStuck: return "The drive has not finished seeking for seconds";
        case BootVerdict::Hung: return "Likely hung: static screen, no disc reads and no controller reads";
        case BootVerdict::StaticScreen:
            return "Static screen, but the controller is still being read: waiting for input, or a partial hang. Press "
                   "Start and check again";
        case BootVerdict::LoadingTooLong: return "Has been reading the disc for over a minute with a static screen";
        case BootVerdict::Booting: return "Still in the BIOS";
        case BootVerdict::Loading: return "Loading from the disc";
        case BootVerdict::Running: return "The game booted and is running";
        }
        return "";
    }

    struct CPUSamples {
        std::map<uint32_t, uint32_t> counts;
        uint32_t total = 0;

        void Add(uint32_t pc) {
            ++counts[pc];
            ++total;
        }
    };

    nlohmann::json DescribeCPU(ymir::sh2::SH2 &sh2, const CPUSamples &samples) {
        if (samples.counts.empty()) {
            return {{"sampled", false}};
        }
        std::vector<std::pair<uint32_t, uint32_t>> top{samples.counts.begin(), samples.counts.end()};
        std::sort(top.begin(), top.end(), [](const auto &a, const auto &b) { return a.second > b.second; });

        const uint32_t minPC = samples.counts.begin()->first;
        const uint32_t maxPC = samples.counts.rbegin()->first;
        const uint32_t hotPC = top.front().first;
        const auto &probe = sh2.GetProbe();

        nlohmann::json hottest = nlohmann::json::array();
        for (std::size_t i = 0; i < std::min<std::size_t>(top.size(), 6); ++i) {
            hottest.push_back({{"pc", fmt::format("{:08X}", top[i].first)},
                               {"percent", 100.0 * top[i].second / samples.total},
                               {"region", RegionName(top[i].first)}});
        }
        std::string code;
        const uint32_t codeStart = (hotPC & ~1u) - 16;
        for (uint32_t i = 0; i < 24; ++i) {
            code += fmt::format("{}{:04X}", i == 0 ? "" : " ", probe.MemPeekWord(codeStart + i * 2, false));
        }
        return {
            {"sampled", true},
            {"samples", samples.total},
            {"distinctPCs", samples.counts.size()},
            {"minPC", fmt::format("{:08X}", minPC)},
            {"maxPC", fmt::format("{:08X}", maxPC)},
            {"tightLoop", maxPC - minPC <= 0x40},
            {"sleeping", probe.GetSleepState()},
            {"PR", fmt::format("{:08X}", probe.PR())},
            {"hottest", std::move(hottest)},
            {"codeAddress", fmt::format("{:08X}", codeStart)},
            {"code", std::move(code)},
        };
    }

    std::vector<std::string> BuildHints(const BootSnapshot &snap, BootVerdict verdict, const CPUSamples &master) {
        std::vector<std::string> hints;
        if (snap.cd.readErrors > 0) {
            hints.push_back(
                fmt::format("{} disc read error(s), last at FAD {}: dirty/damaged disc or drive problem. See "
                            "/api/cd for the drive's sense data",
                            snap.cd.readErrors, snap.cd.lastReadErrorFAD));
        }
        if (snap.cd.rejects > 0) {
            hints.push_back(fmt::format("The CD block rejected {} command(s); check recentCommands", snap.cd.rejects));
        }
        if (snap.hasDisc && !snap.filesystemValid) {
            hints.push_back("The disc's file system was not read, so files cannot be loaded");
        }
        const bool stuck = verdict == BootVerdict::Hung || verdict == BootVerdict::StaticScreen;
        if (stuck && !snap.cdblockLLE && snap.cd.commands > 0 && snap.cdCommandIdle < kSecond) {
            hints.push_back(
                "The program keeps sending CD commands but no sector arrives: probably waiting for the disc");
        }
        if (stuck && snap.phase == BootPhase::Game && !master.counts.empty() &&
            RegionName(master.counts.begin()->first) == "bios_rom" &&
            RegionName(master.counts.rbegin()->first) == "bios_rom") {
            hints.push_back("The master CPU went back to the BIOS after the game started: crash or return to the menu");
        }
        if (snap.phase == BootPhase::Bios && stuck) {
            hints.push_back("Never got past the BIOS: disc not recognized, region mismatch, or the BIOS menu is open");
        }
        if (snap.cdblockLLE) {
            hints.push_back("Low-level CD block emulation is on: the CD block values are not available");
        }
        return hints;
    }

} // namespace

std::string_view BootPhaseName(BootPhase phase) {
    switch (phase) {
    case BootPhase::NoDisc: return "no_disc";
    case BootPhase::Bios: return "bios";
    case BootPhase::LoadingProgram: return "loading_program";
    case BootPhase::Game: return "game";
    }
    return "unknown";
}

std::string_view BootVerdictName(BootVerdict verdict) {
    switch (verdict) {
    case BootVerdict::NotStarted: return "not_started";
    case BootVerdict::Paused: return "paused";
    case BootVerdict::InterfaceFrozen: return "interface_frozen";
    case BootVerdict::EmulatorFrozen: return "emulator_frozen";
    case BootVerdict::EmulatorBusy: return "emulator_busy";
    case BootVerdict::NoDisc: return "no_disc";
    case BootVerdict::DiscReadError: return "disc_read_error";
    case BootVerdict::SeekStuck: return "seek_stuck";
    case BootVerdict::Hung: return "hung";
    case BootVerdict::StaticScreen: return "static_screen";
    case BootVerdict::LoadingTooLong: return "loading_too_long";
    case BootVerdict::Booting: return "booting";
    case BootVerdict::Loading: return "loading";
    case BootVerdict::Running: return "running";
    }
    return "unknown";
}

BootVerdict ClassifyBoot(const BootSnapshot &snap, const BootHostState &host) {
    // The emulator can wait on the main loop, so a frozen main loop explains a frozen emulator
    if (host.guiAgeMs > kFrozenMs) {
        return BootVerdict::InterfaceFrozen;
    }
    if (host.paused) {
        return BootVerdict::Paused;
    }
    if (host.emulatorAgeMs > kFrozenMs) {
        return host.insideFrame ? BootVerdict::EmulatorFrozen : BootVerdict::EmulatorBusy;
    }
    if (!snap.valid) {
        return BootVerdict::NotStarted;
    }
    if (!snap.hasDisc) {
        return BootVerdict::NoDisc;
    }
    if (!snap.cdblockLLE) {
        if (snap.cdStatus == kStatusError) {
            return BootVerdict::DiscReadError;
        }
        if (snap.cdStatus == kStatusSeek && snap.cdStatusIdle > kSeekStuckFrames &&
            snap.sectorIdle > kSeekStuckFrames) {
            return BootVerdict::SeekStuck;
        }
    }

    const bool screenStatic = snap.screenIdle > kIdleFrames;
    const bool reading = !snap.cdblockLLE && snap.cd.sectorsRead > 0 && snap.sectorIdle < kSectorActiveFrames;
    if (screenStatic && !reading && (snap.cdblockLLE || snap.sectorIdle > kIdleFrames)) {
        return snap.padIdle > kIdleFrames ? BootVerdict::Hung : BootVerdict::StaticScreen;
    }
    // CD audio also counts as reading, but it says nothing about loading
    if (screenStatic && reading && snap.cd.lastSectorWasData) {
        return snap.screenIdle > kLongLoadFrames ? BootVerdict::LoadingTooLong : BootVerdict::Loading;
    }
    switch (snap.phase) {
    case BootPhase::NoDisc: return BootVerdict::NoDisc;
    case BootPhase::Bios: return BootVerdict::Booting;
    case BootPhase::LoadingProgram: return BootVerdict::Loading;
    case BootPhase::Game: return BootVerdict::Running;
    }
    return BootVerdict::Running;
}

void BootMonitor::BeginFrame() {
    m_lastEmuTick.store(clk::now().time_since_epoch().count(), std::memory_order_relaxed);
    m_insideFrame.store(true, std::memory_order_release);
}

void BootMonitor::OnGuiFrame() {
    m_lastGuiTick.store(clk::now().time_since_epoch().count(), std::memory_order_relaxed);
}

void BootMonitor::AddEvent(std::string text) {
    Trace(fmt::format("[Ymir boot] {:.1f}s: {}", ToSeconds(m_work.frames), text));
    if (m_work.timeline.size() >= kMaxTimeline) {
        m_work.timeline.erase(m_work.timeline.begin());
    }
    m_work.timeline.emplace_back(m_work.frames, std::move(text));
}

void BootMonitor::EndFrame(ymir::Saturn &saturn) {
    m_insideFrame.store(false, std::memory_order_release);
    m_lastEmuTick.store(clk::now().time_since_epoch().count(), std::memory_order_relaxed);

    const auto &cd = saturn.CDBlock.GetProbe().GetDiagnostics();
    if (!m_work.valid || cd.resetCount != m_work.cd.resetCount) {
        m_work = {};
        m_work.valid = true;
        m_work.cd.resetCount = cd.resetCount;
        m_lastVerdict = BootVerdict::NotStarted;
        m_gameCodeFrames = 0;
        m_lastScreenFrame = m_lastPadFrame = m_lastSectorFrame = m_lastCommandFrame = m_lastStatusFrame = 0;
        m_lastPadReads = saturn.SMPC.GetProbe().GetPeripheralReportCount();
        AddEvent("Saturn reset");
    }
    ++m_work.frames;

    m_work.masterPC = saturn.masterSH2.GetProbe().PC();
    const uint32_t address = m_work.masterPC & 0x7FFFFFF;
    const uint32_t firstRead = m_work.firstReadAddress & 0x7FFFFFF;
    const uint32_t gameStart = firstRead >= 0x6002000 ? firstRead : 0x6004000;
    if (address >= gameStart || (address >= 0x200000 && address < 0x300000)) {
        // The BIOS CD player also runs from work RAM, so the program must have been read from the disc first
        if (m_work.cdblockLLE || cd.stateLoaded || cd.dataSectorsRead > kProgramSectors) {
            ++m_gameCodeFrames;
        }
    }

    if (m_work.frames % kPublishInterval == 0) {
        Publish(saturn);
    }
}

void BootMonitor::Publish(ymir::Saturn &saturn) {
    const auto &probe = saturn.CDBlock.GetProbe();
    const auto &cd = probe.GetDiagnostics();
    const auto &cdif = saturn.GetCDInterface();
    const uint64_t frame = m_work.frames;

    m_work.hasDisc = cdif.HasDisc();
    m_work.cdblockLLE = saturn.configuration.cdblock.useLLE;
    m_work.filesystemValid = cdif.GetFilesystem().IsValid();
    m_work.firstReadAddress = m_work.hasDisc ? cdif.GetDiscHeader().firstReadAddress : 0;

    // The memory is hashed instead of the output image because the hardware renderer keeps the image on the GPU
    const auto &vdp = saturn.VDP.GetProbe();
    uint64_t hash = HashBytes(vdp.GetVDP1VRAM(), 0);
    hash = HashBytes(vdp.GetVDP2VRAM(), hash);
    hash = HashBytes(vdp.GetVDP2CRAM(), hash);
    m_work.displayEnabled = vdp.GetVDP2Regs().displayEnabledLatch;
    hash ^= m_work.displayEnabled ? 1 : 0;
    if (hash != m_screenHash) {
        m_screenHash = hash;
        m_lastScreenFrame = frame;
    }

    if (const uint64_t reads = saturn.SMPC.GetProbe().GetPeripheralReportCount(); reads != m_lastPadReads) {
        m_lastPadReads = reads;
        m_lastPadFrame = frame;
    }
    if (cd.sectorsRead != m_work.cd.sectorsRead) {
        m_lastSectorFrame = frame;
    }
    if (cd.commands != m_work.cd.commands) {
        m_lastCommandFrame = frame;
    }
    const uint8_t status = probe.GetCurrentStatusCode();
    if (status != m_work.cdStatus) {
        m_lastStatusFrame = frame;
    }
    const bool newReadError = cd.readErrors != m_work.cd.readErrors;

    m_work.screenIdle = frame - m_lastScreenFrame;
    m_work.padIdle = frame - m_lastPadFrame;
    m_work.sectorIdle = frame - m_lastSectorFrame;
    m_work.cdCommandIdle = frame - m_lastCommandFrame;
    m_work.cdStatusIdle = frame - m_lastStatusFrame;
    m_work.cdStatus = status;
    m_work.cdFAD = probe.GetCurrentFrameAddress();
    m_work.cdTrack = probe.GetCurrentTrack();
    m_work.cd = cd;
    m_work.currentFile = m_work.filesystemValid ? probe.GetPathAtFrameAddress(m_work.cdFAD) : std::string{};
    if (!m_work.currentFile.empty() && cd.sectorsRead > 0) {
        m_work.lastFile = m_work.currentFile;
    }
    if (newReadError) {
        AddEvent(fmt::format("Disc read error at FAD {}", cd.lastReadErrorFAD));
    }

    BootPhase phase = BootPhase::NoDisc;
    if (m_work.hasDisc) {
        phase = m_gameCodeFrames >= kGameCodeFrames ? BootPhase::Game
                : cd.dataSectorsRead > kIPSectors   ? BootPhase::LoadingProgram
                                                    : BootPhase::Bios;
    }
    if (phase != m_work.phase) {
        m_work.phase = phase;
        AddEvent(fmt::format("Phase: {}", BootPhaseName(phase)));
    }

    // Record only the changes worth reading later; normal states alternate all the time
    const BootVerdict verdict = ClassifyBoot(m_work, {});
    if (verdict != m_lastVerdict) {
        const auto isProblem = [](BootVerdict v) {
            return v == BootVerdict::DiscReadError || v == BootVerdict::SeekStuck || v == BootVerdict::Hung ||
                   v == BootVerdict::LoadingTooLong;
        };
        if (isProblem(verdict)) {
            AddEvent(fmt::format("Problem: {} (master PC {:08X}, CD {} at FAD {}, last file '{}')",
                                 BootVerdictName(verdict), m_work.masterPC, CDStatusName(status), m_work.cdFAD,
                                 m_work.lastFile));
        } else if (isProblem(m_lastVerdict)) {
            AddEvent(fmt::format("Recovered: {}", BootVerdictName(verdict)));
        }
        m_lastVerdict = verdict;
    }

    std::scoped_lock lock{m_mutex};
    m_published = m_work;
}

nlohmann::json BootMonitor::BuildJson(ymir::Saturn &saturn, bool paused) {
    // Sample from outside of the emulator thread. At the end of a frame the PC is nearly always in the same place, and
    // a frame that never ends would not be sampled at all.
    CPUSamples master;
    CPUSamples slave;
    const bool slaveEnabled = saturn.slaveSH2Enabled;
    // Short sleeps can last up to 16 ms, hence the deadline and the bursts of samples
    const auto deadline = clk::now() + std::chrono::milliseconds{250};
    while (clk::now() < deadline) {
        for (int i = 0; i < 16; ++i) {
            master.Add(std::atomic_ref{saturn.masterSH2.GetProbe().PC()}.load(std::memory_order_relaxed));
            if (slaveEnabled) {
                slave.Add(std::atomic_ref{saturn.slaveSH2.GetProbe().PC()}.load(std::memory_order_relaxed));
            }
            const auto next = clk::now() + std::chrono::microseconds{20};
            while (clk::now() < next) {
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }

    BootSnapshot snap;
    {
        std::scoped_lock lock{m_mutex};
        snap = m_published;
    }
    const int64_t emuTick = m_lastEmuTick.load(std::memory_order_relaxed);
    const int64_t guiTick = m_lastGuiTick.load(std::memory_order_relaxed);
    const BootHostState host{
        .paused = paused,
        .insideFrame = m_insideFrame.load(std::memory_order_acquire),
        .emulatorAgeMs = emuTick != 0 ? MsSince(emuTick) : 0.0,
        .guiAgeMs = guiTick != 0 ? MsSince(guiTick) : 0.0,
    };
    const BootVerdict verdict = ClassifyBoot(snap, host);

    nlohmann::json commands = nlohmann::json::array();
    const auto &ring = snap.cd.recentCommands;
    const uint64_t count = std::min<uint64_t>(snap.cd.recentCommandCount, ring.size());
    for (uint64_t i = snap.cd.recentCommandCount - count; i < snap.cd.recentCommandCount; ++i) {
        const auto &entry = ring[i % ring.size()];
        commands.push_back({
            {"name", CDCommandName(entry.cr[0] >> 8)},
            {"cr", fmt::format("{:04X} {:04X} {:04X} {:04X}", entry.cr[0], entry.cr[1], entry.cr[2], entry.cr[3])},
            {"response", fmt::format("{:04X}", entry.response)},
            {"rejected", (entry.response >> 8) == 0xFF},
            {"times", entry.times},
        });
    }
    nlohmann::json timeline = nlohmann::json::array();
    for (const auto &[frame, text] : snap.timeline) {
        timeline.push_back({{"seconds", ToSeconds(frame)}, {"event", text}});
    }

    return {
        {"verdict", BootVerdictName(verdict)},
        {"summary", VerdictSummary(verdict)},
        {"phase", BootPhaseName(snap.phase)},
        {"booted", snap.phase == BootPhase::Game},
        {"hints", BuildHints(snap, verdict, master)},
        {"secondsSinceReset", ToSeconds(snap.frames)},
        {"host",
         {
             {"paused", host.paused},
             {"insideFrame", host.insideFrame},
             {"msSinceEmulatorActivity", host.emulatorAgeMs},
             {"msSinceInterfaceActivity", host.guiAgeMs},
         }},
        {"secondsSince",
         {
             {"screenChange", ToSeconds(snap.screenIdle)},
             {"controllerRead", ToSeconds(snap.padIdle)},
             {"sectorRead", ToSeconds(snap.sectorIdle)},
             {"cdCommand", ToSeconds(snap.cdCommandIdle)},
             {"cdStatusChange", ToSeconds(snap.cdStatusIdle)},
         }},
        {"displayEnabled", snap.displayEnabled},
        {"cdblock",
         {
             {"lle", snap.cdblockLLE},
             {"hasDisc", snap.hasDisc},
             {"filesystemValid", snap.filesystemValid},
             {"status", CDStatusName(snap.cdStatus)},
             {"fad", snap.cdFAD},
             {"track", snap.cdTrack},
             {"currentFile", snap.currentFile},
             {"lastFile", snap.lastFile},
             {"sectorsRead", snap.cd.sectorsRead},
             {"dataSectorsRead", snap.cd.dataSectorsRead},
             {"readErrors", snap.cd.readErrors},
             {"lastReadErrorFAD", snap.cd.lastReadErrorFAD},
             {"commands", snap.cd.commands},
             {"rejects", snap.cd.rejects},
             {"recentCommands", std::move(commands)},
         }},
        {"firstReadAddress", fmt::format("{:08X}", snap.firstReadAddress)},
        {"masterSH2", DescribeCPU(saturn.masterSH2, master)},
        {"slaveSH2", DescribeCPU(saturn.slaveSH2, slave)},
        {"timeline", std::move(timeline)},
    };
}

} // namespace platform::uwp
