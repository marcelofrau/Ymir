# Ymir UWP 0.4.4.1440 — Physical CD Boot Fixes

Bugfix release for **Xbox Series X|S (Developer Mode)** and **Windows 10/11**, focused on booting original Sega Saturn CDs from the console's optical drive. Recommended for everyone who plays from physical discs, especially if a game got stuck on the SEGA logo in 0.4.4.1434.

About 10 games were tested on an Xbox with this round of fixes, all without boot failures or stutters.

---

## Physical CD fixes

- **Fixed games receiving data from the wrong part of the disc.** When the drive was still busy, a file could start loading from the previous position. It depended on timing and on the speed of the drive and disc, and is the most likely cause of the intermittent hangs on the SEGA logo. Disc images were never affected.
- **Read errors are now retried** instead of stopping the game on the first failure.
- **Discs that are still loading or spinning up** are given time to become ready, so booting right after inserting a disc is more reliable.
- **More discs are recognized**, including pressings and burned discs with the "copy permitted" flag on the data track.
- **A brief drive hiccup is no longer mistaken for a removed disc.**
- **Switching games without ejecting** no longer keeps information from the previous disc.
- **Faster disc identification:** a read command that the Xbox drive rejects is no longer repeated for every sector.

## Interface

- **Disc detection:** insert a CD on the home screen and Ymir shows the game's title and region. `LOAD DISC` updates by itself and tells you when the disc is not a Saturn disc. Booting is still up to you: press `A`.
- **Console region shown when booting.** The region and NTSC/PAL mode are set automatically from the disc.
- **No more "tray open" messages.** The Xbox drive has no tray.
- **The interface no longer freezes** while the drive is being opened.

## Diagnostics

- Boot progress and problems are written to `ymir-uwp.log` with the `[Ymir boot]` prefix: how far the game got, the last file read and any disc error.
- New `GET /api/boot` endpoint on the built-in probe server (port 8765) tells whether a game booted, is loading or hung.

**Still having trouble with a disc?** Please open an issue with the game, its region, your console model and the `ymir-uwp.log` file, found in `LocalState\StrikerX3\Ymir\` through the Device Portal file explorer.

---

## Downloads

- **`ymir-uwp_0.4.4.1440_x64.zip`** — signed MSIX, certificate, required dependency and `INSTALL.md`.
- **`ymir-uwp_0.4.4.1440_x64_symbols.zip`** — optional debug symbols for crash analysis.

**BIOS ROMs and games are not included.**

## Install / update on Xbox (Dev Mode)

1. Open the Device Portal (`https://<xbox-ip>:11443`) and go to *Home* → *My games & apps* → **Add**.
2. Select `ymir-sdl3_0.4.4.1440_x64_RelWithDebInfo.msix`, then add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` and press **Start**. Installing over an earlier version keeps your settings, saves and library.
3. In Dev Home, open the Ymir tile's details and confirm **App type: Game**.

## Known limitations

- Physical CDs require a console with a disc drive. Xbox Series S has none.
- Xbox One is not supported: this build requires AVX2.
- The disc fixes were tested with the default CD block emulation, not with the low-level (LLE) option.

Based on the same upstream [Ymir](https://github.com/ymir-emu/Ymir) version as 0.4.4.1434 (`e12c8689`).

## Credits

- **Ymir emulator:** StrikerX3 and contributors.
- **Xbox / UWP port:** Marcelo Frau (`marcelofrau`).
- Thanks to everyone who reported problems with physical discs.
