# Ymir UWP 0.4.4.1434 — Physical Saturn CD Boot, CRT Shader, Smooth XAudio2 & Upstream 0.4.4

Ymir UWP brings the high-accuracy Sega Saturn emulator [Ymir](https://github.com/ymir-emu/Ymir) to **Xbox Series X|S (Developer Mode)** and **Windows 10/11**. This release rebases the port on upstream **Ymir 0.4.4-dev (`e12c8689`, including all of v0.4.2, v0.4.3, and the latest v0.4.4 fixes)** and ships major Xbox-focused upgrades across optical media, video shaders, audio pacing, cover art, and Shell UX.

---

## What's New in Ymir UWP 0.4.4.1434

### 💿 Boot Real Sega Saturn Physical CDs from the Xbox Optical Drive
- **Play original Sega Saturn CDs directly from the Xbox Series X optical drive** — no ripping required.
- **New `LOAD DISC` menu** in the Shell (accessible from both the Main Menu and the Pause Menu) lets you choose between browsing disc images (`.cue`, `.chd`, `.iso`, `.ccd`, `.mds`) or booting a physical CD straight from the optical drive.
- **Live drive-state detection** displays `DISC READY`, `NO DISC`, `TRAY OPEN`, or `NO DRIVE` (on Xbox Series S) with one-press `Refresh Optical Drive`.
- **Full Redbook CD-DA audio & high-speed streaming**: tuned UWP SCSI/IOCTL optical reader with 64 KB-safe 24-sector raw reads, 16-sector cache-miss batching, 256-sector background prefetch, 8,192-sector LRU cache, and 15 s disc spin-up tolerance — validated on real Xbox Series X hardware at **60 fps, ~4.78× read throughput (~824 KB/s), 99.98% cache hit rate, 0 SCSI errors**, and full Redbook CD-DA soundtrack playback.

### 📺 Video Scaling Filters & Zero-Overhead Single-Pass CRT Shader
- **Scaling filter selector** at the top of `Settings > VIDEO`: choose between **`Sharp`** (crisp pixel edges at any size), **`Nearest`** (raw pixels), and **`Bilinear`** (smooth filtering).
- **Dedicated `CRT filter...` submenu** (`Settings > VIDEO > CRT filter...`) keeps all CRT controls neatly organized in their own modal screen:
  - **5 presets**: `Off`, `Scanlines`, `CRT Subtle`, `CRT Classic`, `CRT Arcade`.
  - **Live tunable sliders**: `Scanline intensity`, `CRT curvature` (barrel geometry + anti-aliased rounded bezel), `Phosphor mask` (`Off`, `Aperture grille`, `Slot mask`), `Phosphor intensity`, and `CRT vignette`.
- **Designed for full-speed 60 fps on Xbox**: precompiled signed HLSL SM 6.0 DXIL pixel shader executed in a single pass directly on the final D3D12 backbuffer blit (zero extra render targets, zero CPU cost on the emulation thread, and native 1× intermediate display output when using Nearest/Bilinear/CRT).

### 🔊 Stutter-Free XAudio2 Audio with Hardware Dynamic Rate Control
- **Eliminated audio warbling, crackles, and stutters** during heavy loads, BIOS playback, and USB/CD gameplay.
- Fixed an audio ring-buffer underrun loop where playback reads could overtake emulator writes, expanded the UWP ring buffer to **4,096 frames (~93 ms)** with clean pause/unpause priming, tightened XAudio2 chunks to **256 frames (~5.8 ms)**, and added hardware-resampled **Dynamic Rate Control (DRC)** via `IXAudio2SourceVoice::SetFrequencyRatio()` (±1.5% max, ~0.1% steady-state) to cleanly absorb Xbox 60 Hz VSync vs. Saturn 59.83 Hz clock skew — verified live at **0 underruns and 0 overruns** at 60 fps.

### 🎮 Shell, Cover Art & Quality-of-Life Upgrades
- **Automatic Boxart & Game Synopses Overhaul**: matches your library against the official **2,540-title Libretro Sega Saturn boxart index** (cached locally for 7 days) with automatic Wikipedia synopsis fetching, background prefetch workers, and full UWP `*FromApp` storage support.
- **Instant 1-Press Game Launching & `LOADING DISC` Banner**: fixed ImGui gamepad navigation focus so pressing `A` launches immediately on the first press, added auto-scrolling for multi-row grids, added an animated `LOADING DISC` banner with duplicate-press protection and error reporting, and ensured clean tray close + Saturn hard reset when switching games or regions (e.g., US ↔ Japan IPL ROMs).
- **Bidirectional Wrap-Around Navigation**: pressing Up on the first item wraps smoothly to the last item (and Down on the last item wraps back to the first) across all menus (`Settings`, `Pause`, `Load Disc`, `File Picker`, `CRT Filter`), as well as horizontal/vertical wrap-around on the 3×2 Saturn BIOS spheres and Games Library grid.
- **Native 200% Xbox Splash Screen**: crisp transparent 1240×600 Sega Saturn emblem (`SplashScreen.scale-200.png`) over pure black.
- **Clean HUD by Default**: the on-screen FPS counter is now **off by default** and can be toggled on at any time in `Settings > VIDEO > Show frame rate`.

---

## Upstream Ymir Changes Included (v0.4.2 → v0.4.4-dev `e12c8689`)

> Save state format: **version 18** (introduced in Ymir v0.4.2).

### Ymir v0.4.4 (in development, up to `e12c8689`)
- **GameDB**: Slow down VDP1 to normal speed and stall VDP1 drawing on VRAM writes in *Z* to fix pause menu corruption (#811).
- **GameDB**: Stall VDP1 drawing on VRAM writes in *Tokimeki Memorial - Forever with You* to fix glitched sprites during the intro animation.
- **SMPC**: Delay initial `INTBACK` response — fixes *Primal Rage* boot-up, hangs, and input recognition issues (#225, #487, #616).
- **SMPC**: Disable the MC68EC000 when switching clocks.

### Ymir v0.4.3 (2026-12-14)
- **App**: Load Vulkan dynamically to avoid a hard dependency on the dynamic library (#983).
- **VDP1**: Fixed inverted degenerate quad checks.
- **VDP1**: Fixed bit width of user and system clipping coordinates.

### Ymir v0.4.2 (2026-12-13)
- **CD Block (HLE)**: Adjusted Busy state triggers (`Initialize CD System` and `Play Disc`, removed on `End Data Transfer`) — fixes black screens after transitions in *Die Hard Arcade* (#975).
- **GameDB**: Force-enable SH-2 cache emulation for *Die Hard Trilogy* (all regions) to fix no-boot regression.
- **GameDB**: Slow down VDP1 execution speed in *Dungeons & Dragons Collection* (#820) and *NBA Jam Tournament Edition* (#843) to fix sprite and menu text glitches.
- **GameDB**: Introduced MSH2-stall-on-SSH2-signal flag, fixing boot-up across **25+ titles**, including *Another Memories*, *Device Reign*, *Eternal Melody*, *Game de Seishun*, *Ginga Eiyuu Densetsu Plus*, *Highschool Terra Story*, *Ishin no Arashi*, *Kamen Rider - Sakusen File 1*, *Machi (Demo)*, *Magical Drop III (Demo)*, *Photo Genic*, *Roommate*, *SD Gundam - GCentury S*, *Shutsudou! Miniskirt Police*, *Super Tempo*, *Tennis Arena*, *Tilk*, the *Yuukyuu Gensoukyoku* series, and *Zero4 Champ DooZy-J Type-R*.
- **SCSP**: Catch up samples before memory/register writes in threaded mode; synchronize SCSP thread when receiving CD-DA samples and toggling the M68K CPU; fixed skipped samples when toggling debug mode or step granularity.
- **SMPC**: Delay `INTBACK` peripheral reports with acquisition timing optimization flag — *NHL 98* now recognizes input (#936) and *Zoku Hatsukoi Monogatari - Shuugaku Ryokou* now boots (#369).
- **VDP1 / VDP1-SW**: Removed erroneous drawing cycle penalty on interrupted draws (fixes most *Dark Seed II* sprite glitches, #316); limited distorted/simple quad timing calculations to system clipping area (fixes *Shining the Holy Ark* Aborigine Forest slowdowns, #922, and missing graphics in the final *Astal* boss fight, #976); fixed potential infinite loop in system clipping optimization (*NBA Jam Tournament Edition* warning screen hang); fixed off-by-one VDP1 D3D12 erase Y coordinate and transparent mesh rendering with rotated display.
- **VDP2 / VDP2-D3D12**: Fixed inconsistent `TVSTAT`/`HCNT` handling in save states; force-assert `TVSTAT.VBLANK` when `TVMD.DISP` is off (fixes *Clockwork Knight 2* FMV freezes, #729, #762); sync NBG2-3 vertical scroll base offset on D3D12 (fixes missing graphics on *Mr. Bones*' title screen); fixed D3D12 out-of-bounds writes when switching resolutions.
- **Debugger**: Fixed assertion errors in the SCU DSP view.
- **SH-2**: Fixed incorrect bus cycle counts for `or.b` and `xor.b`; increased MSH2 stall cycles when SH-2 cache is emulated.

---

## Download Contents

- **`ymir-uwp_0.4.4.1434_x64.zip`** — signed MSIX (`0.4.4.1434`), matching signing certificate (`.cer`), required `Microsoft.VCLibs.x64.14.00.appx` under `Dependencies/x64/`, Visual Studio PC installer files, and `INSTALL.md`.
- **`ymir-uwp_0.4.4.1434_x64_symbols.zip`** — optional `.appxsym` debug symbols for crash dump analysis.

The MSIX is signed with `CN=CMake Test Cert`; the matching `.cer` is included in the main ZIP. **BIOS ROMs and game images are not included** — provide your own legally obtained files (or insert your own original Sega Saturn CDs on Xbox Series X).

## Install / Update on Xbox (Dev Mode)

1. Enable Xbox Developer Mode and open Device Portal (`https://<xbox-ip>:11443`).
2. Go to *Home* → *My games & apps* → **Add** → select `ymir-sdl3_0.4.4.1434_x64_RelWithDebInfo.msix` → **Next**.
3. Add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` → **Start**. (Upgrading over `0.4.2.1` preserves your existing profile, saves, and library.)
4. In Dev Home, select the Ymir tile → **View** → *View details* → confirm **App type: Game** (required for full RAM and GPU access).
5. Launch Ymir! Use the Shell with your controller (`A` select, `B` back, `View` pause menu in-game). To boot a physical Saturn CD, insert the disc into your Xbox Series X, open **Load Disc**, and select **Boot Physical CD (Optical Drive)**.

## Compatibility and Limitations

- **Xbox Series X|S (Dev Mode)** is the primary target; Windows 10/11 UWP packaging is also supported.
- **Physical CD boot** requires a console with an optical disc drive (Xbox Series X). Xbox Series S has no optical drive and shows `NO DRIVE`.
- **Xbox One (Dev Mode)** is not supported by this AVX2 build (Jaguar CPU lacks AVX2).
- This is not an Xbox Retail app.

## Credits

- **Ymir emulator and Saturn emulation core:** StrikerX3 and contributors.
- **Xbox / UWP port:** Marcelo Frau (`marcelofrau`).
- **Special thanks:** MewLew, alouisious, and DanP142.
- **Community:** Emulation Revival and the wider Sega Saturn and Xbox emulation communities.
