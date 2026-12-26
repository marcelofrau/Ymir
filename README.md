<p align="center">
  <img src="docs/images/ymir-uwp-social-preview.jpg" alt="Ymir UWP — Sega Saturn emulator for Xbox Dev Mode and Windows" width="840"/>
</p>

<p align="center">
  <strong>Sega Saturn emulator for Xbox Series X|S Dev Mode and Windows (UWP), powered by <a href="https://github.com/ymir-emu/Ymir">Ymir</a>.</strong>
</p>

<p align="center">
  <a href="https://github.com/marcelofrau/Ymir/actions/workflows/uwp.yml"><img alt="UWP build" src="https://github.com/marcelofrau/Ymir/actions/workflows/uwp.yml/badge.svg?branch=main"></a>
  <img alt="Platform" src="https://img.shields.io/badge/platform-Xbox%20Dev%20Mode%20%7C%20Windows%20UWP-blue?style=flat">
  <img alt="Architecture" src="https://img.shields.io/badge/architecture-x64%20(AVX2)-lightgrey?style=flat">
  <img alt="License" src="https://img.shields.io/badge/license-GPL--3.0-red?style=flat">
</p>

---

## About Ymir

[**Ymir**](https://github.com/ymir-emu/Ymir) is a modern, high-accuracy, open-source **Sega Saturn** emulator created
and maintained by [**StrikerX3**](https://github.com/StrikerX3) and contributors. Written in C++20, Ymir focuses on
faithful emulation of the Saturn's notoriously complex multi-chip hardware (dual SH-2 CPUs, VDP1/VDP2 graphics
processors, SCSP sound chip, SMPC, and CD-Block) while delivering a responsive, low-latency experience.

Core emulation features inherited from upstream Ymir:

- **Disc & media formats:** MAME `.chd`, `.bin+.cue`, `.img+.ccd`, `.mdf+.mds`, and `.iso`
- **BIOS & regions:** Automatic Saturn IPL (BIOS) ROM detection and automatic console region switching
- **Graphics & enhancements:** Direct3D 12 hardware VDP renderer (experimental) with multi-threaded software VDP fallback,
  optional progressive deinterlacing for high-resolution modes, and transparent mesh polygon rendering
- **Peripherals & multiplayer:** Up to two players with support for standard Control Pads, 3D Control Pads, Arcade
  Racer, Mission Stick, Shuttle Mouse, and Virtua Gun
- **Cartridges & memory:** Internal backup RAM plus Backup RAM, DRAM, and ROM expansion cartridges, with an integrated
  backup memory manager for importing, exporting, and transferring saves
- **Quality of life:** Forwards-compatible save states, rewind (up to one minute at 60 fps), fast-forward/turbo, frame
  stepping, low-level CD block emulation, and a full hardware debugger

> To follow upstream emulation progress, check the [official compatibility list](https://docs.google.com/spreadsheets/d/1SLZzL9LelSlpEmTKy8cjaQnE7mew2uW1rfCgcekO58Q/edit?usp=sharing),
> join the [Ymir Discord community](https://discord.gg/NN3A7n5dzn), or support StrikerX3 on
> [Patreon](https://patreon.com/StrikerX3).

---

## What this Xbox / UWP fork adds

**Ymir UWP** tracks upstream Ymir and packages it as a native **Universal Windows Platform (`.msix`)** app built
specifically for couch play on **Xbox Series X|S in Developer Mode** (and Windows 10/11):

- **Saturn BIOS-inspired Shell:** A custom, gamepad-first 3D cockpit interface inspired by the original 1994 Sega Saturn
  BIOS — complete with floating 3D action spheres, dot-matrix LCD status bar, audio-reactive pods, starfield, and
  controller button legend. No mouse or keyboard required.
- **Holographic game library:** Scan one or more folders (on USB or internal storage) to browse your collection and
  recent discs with automatic cover art and game synopsis caching.
- **Native Xbox platform integration:**
  - **Direct3D 12** swap chain bound to the UWP `CoreWindow` with full-screen output and VDP hardware acceleration
  - **XAudio2** native audio backend (replacing SDL's WASAPI path, which deadlocks on Xbox)
  - **Xbox optical drive support** (experimental): read Saturn discs directly from the console drive via
    `Windows.Devices.Custom` + SCSI pass-through (available from the Original GUI via *Disc → Load from drive*)
  - **Flexible storage:** Automatically uses a writable `<drive>:\Ymir` folder on USB storage when present, or falls
    back to the app's `LocalState` folder
  - **Built-in file & folder browser** plus WinRT pickers — no mouse needed to pick BIOS ROMs, disc images, or library
    folders
- **Original Desktop GUI included:** Switch to Ymir's full upstream ImGui desktop interface anytime as an advanced mode
  (for debugging, backup RAM management, or advanced settings), with full Xbox gamepad navigation.

---

## Screenshots

<table>
  <tr>
    <td align="center">
      <img src="docs/images/shell-home.png" alt="Ymir UWP Saturn BIOS-inspired main menu" width="420"/><br/>
      <sub><strong>Main menu</strong> — Saturn BIOS cockpit, 3D spheres &amp; audio cubes</sub>
    </td>
    <td align="center">
      <img src="docs/images/shell-library.png" alt="Ymir UWP holographic game library grid" width="420"/><br/>
      <sub><strong>Game library</strong> — Hologram grid, recent discs &amp; game details</sub>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/shell-wizard.png" alt="Ymir UWP initial setup wizard" width="420"/><br/>
      <sub><strong>Initial setup wizard</strong> — Guided BIOS &amp; library folder setup</sub>
    </td>
    <td align="center">
      <img src="docs/images/shell-settings.png" alt="Ymir UWP settings overlay" width="420"/><br/>
      <sub><strong>Settings overlay</strong> — Direct3D 12 video, audio, system &amp; shell options</sub>
    </td>
  </tr>
  <tr>
    <td align="center">
      <img src="docs/images/shell-pause.png" alt="Ymir UWP in-game pause menu" width="420"/><br/>
      <sub><strong>In-game pause menu</strong> — Save states, disc switching &amp; quick settings</sub>
    </td>
    <td align="center">
      <img src="docs/images/shell-about.png" alt="Ymir UWP about and credits screen" width="420"/><br/>
      <sub><strong>About &amp; status</strong> — Version, build number, credits &amp; profile info</sub>
    </td>
  </tr>
</table>

---

## Platform support

| Platform | Status | Notes |
|---|---|---|
| **Xbox Series X\|S (Dev Mode)** | ✅ Supported | Primary validated target. Must be set to **App type: Game** in Dev Home for full RAM/GPU access. Validated at full 60 fps. |
| **Windows 10 / 11 (x64 UWP)** | ✅ Supported | Runs via the same `.msix` package (requires Windows Developer Mode and trusting the included `.cer` certificate). |
| **Xbox One (Dev Mode)** | ⚠️ Not validated | The current x64 package targets **AVX2**, which is unsupported on Xbox One's Jaguar CPU. An SSE2 build would be required, and performance is untested. |
| **Xbox Retail Mode** | ❌ Unsupported | Designed for Xbox Developer Mode only. |

---

## Xbox controller quick reference

| Context | Input | Action |
|---|---|---|
| **Shell menus** | D-Pad / Left Stick | Navigate spheres, games, and settings rows |
| **Shell menus** | **A** / **B** | Select / Back (close overlay or return to main menu) |
| **Shell menus** | **LB** / **RB** | Switch tabs (All Games / Recent, Settings pages) |
| **Game library** | **X** / **Y** | Add library folder / Rescan library |
| **In-game** | Standard Saturn layout | Drives Saturn Port 1 Control Pad |
| **In-game** | **View** | Open the Pause menu (save states, reset, change disc, settings) |
| **Original GUI** | **L3** / **R3** / **View** | Toggle focus between Saturn and ImGui (`A` activate, `B` back, Right Stick cursor) |
| **Original GUI** | Hold **View** (1 s) | Return to the Xbox Shell |

See [docs/uwp/TESTING.md](docs/uwp/TESTING.md) for the full controller mapping and testing guide.

---

## Download and install

Download the latest **Ymir UWP** distributable ZIP from [this fork's Releases](https://github.com/marcelofrau/Ymir/releases).
Each release ZIP contains:

- The signed `.msix` package and its `.cer` certificate
- `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx`
- `Install.ps1` / `Add-AppDevPackage.ps1` for Windows PC installation
- `INSTALL.md` with complete step-by-step instructions

### Xbox Series X|S (Dev Mode)

1. Open the **Xbox Device Portal** in a browser on your PC.
2. Under **My games & apps → Add**, select the `.msix` package and attach
   `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` as a dependency, then click **Start**.
3. On the console in **Dev Home**, highlight **Ymir**, press **View → View details**, and change **App type** from
   *App* to **Game** (required so Xbox allocates full memory and GPU resources instead of the 1 GB App cap).
4. Launch **Ymir**. On first boot, the Setup Wizard guides you to pick your Sega Saturn BIOS (IPL ROM) and your games
   folder (USB NTFS drives with Xbox app permissions work out of the box; alternatively upload files via Device Portal).

> [!NOTE]
> Sega Saturn BIOS ROMs and game disc images are **not** included. You must supply your own legally obtained dumps.

---

## Build from source

Requirements, Visual Studio 2026 / 2022 setup, and full port architecture are documented in
[docs/uwp/README.md](docs/uwp/README.md).

```powershell
# 1. Build SDL3-uwp once (or whenever vendor/SDL3-uwp updates)
pwsh scripts/uwp/build-deps.ps1

# 2. Build the signed UWP Release (.msix) package (maps to RelWithDebInfo)
pwsh scripts/uwp/build.ps1 -Configuration Release

# 3. Create the distributable ZIP + symbols ZIP in out/dist/
pwsh scripts/uwp/package.ps1 -Configuration Release

# Optional: generate and open the Visual Studio solution (Ymir.slnx)
pwsh scripts/uwp/open-vs.ps1

# build.ps1 increments the build number (apps/ymir-sdl3/uwp/build_number.txt) on every build and keeps the last two
# packages. Optional: build without incrementing it, or set a specific number
pwsh scripts/uwp/build.ps1 -Configuration Release -NoBump
pwsh scripts/uwp/bump-build.ps1 -Set 1500
```

For release tagging (`uwp-v<Ymir-version>.<build-number>`), signing, and draft publication, see
[docs/uwp/RELEASE.md](docs/uwp/RELEASE.md).

---

## Credits

- **Ymir emulator and Sega Saturn core:** [StrikerX3](https://github.com/StrikerX3) and all
  [upstream Ymir contributors](https://github.com/ymir-emu/Ymir/graphs/contributors)
- **Xbox / UWP port, Saturn BIOS Shell, D3D12 & XAudio2 integration:** Marcelo Frau
  ([marcelofrau](https://github.com/marcelofrau))
- **SDL3 WinRT / UWP port:** [SternXD / SDL3-uwp](https://github.com/SternXD/SDL)
- **Special thanks:** MewLew, alouisious, and DanP142
- **Community:** [Emulation Revival](https://emulationrevival.github.io/xbox-dev-mode/emulators.html) and the wider Sega
  Saturn and Xbox Dev Mode emulation communities for testing, feedback, ideas, and inspiration

## License

Ymir is distributed under the **GNU General Public License v3.0**. See [LICENSE](LICENSE). This fork retains Ymir's
license.
