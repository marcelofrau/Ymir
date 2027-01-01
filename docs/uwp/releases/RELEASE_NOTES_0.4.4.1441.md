# Ymir UWP 0.4.4.1441 — URI Launch & Development Workflow Improvements

Maintenance release for **Xbox Series X|S (Developer Mode)** and **Windows 10/11**. This update adds `ymir:` URI activation, expands automated coverage for UWP-specific helpers, and modernizes the local Xbox/PC development scripts.

The candidate was tested by the maintainer on Xbox and the existing emulation, Shell and physical-CD flows behaved normally.

---

## What's new

- **`ymir:` protocol activation** is registered with the package. External tools can start Ymir with `ymir:?cmd=<command line>&launchOnExit=<frontend URI>`; warm activation queues a new disc through the normal UWP Shell launch flow, and `forceExit` requests immediate termination. See [the URI protocol contract](../URI_PROTOCOL.md) for percent-encoding, accepted flags, lifecycle behavior and limitations.
- **Expanded UWP port tests.** New tests cover URI parsing, REST probe helpers, cover-cache helpers, audio decoders and Shell configuration. The Windows CI now runs this dedicated test set.
- **Improved Xbox development scripts.** `xbox.ps1` consolidates common console operations, while `deploy-xbox.ps1` and the new `run.ps1` provide clearer local deployment and launch flows. The agent still never deploys or launches the app automatically.
- **Environment setup is clearer and safer.** `.env.example` and `.env.template` were updated for the refreshed scripts without exposing machine-specific credentials or Xbox settings.

## Validation

- UWP CI completed successfully on the commits included in this release.
- The maintainer validated the candidate manually on Xbox with no regressions in the existing emulation, Shell and physical-CD flows. End-to-end activation with a specific external frontend still needs that frontend's exact encoded URI tested on Xbox.
- Local Release build and distributable generation completed successfully. The main ZIP SHA-256 is `1B056AB630DD0105E930C22F5F79FC6097040988DC7B7B0E5186315DA99FE126`.
- The release workflow builds the final package again from the exact tag and attaches it to the GitHub Release.

---

## Downloads

- **`ymir-uwp_0.4.4.1441_x64.zip`** — signed MSIX, certificate, required dependency and `INSTALL.md`.
- **`ymir-uwp_0.4.4.1441_x64_symbols.zip`** — optional debug symbols for crash analysis.

**BIOS ROMs and games are not included.**

## Install / update on Xbox (Dev Mode)

1. Open the Device Portal (`https://<xbox-ip>:11443`) and go to *Home* → *My games & apps* → **Add**.
2. Select `ymir-sdl3_0.4.4.1441_x64_RelWithDebInfo.msix`, then add `Dependencies\x64\Microsoft.VCLibs.x64.14.00.appx` and press **Start**. Installing over an earlier version keeps your settings, saves and library.
3. In Dev Home, open the Ymir tile's details and confirm **App type: Game**.

## Known limitations

- Physical CDs require a console with a disc drive. Xbox Series S has none.
- Xbox One is not supported: this build requires AVX2.
- The UWP port remains intended for Dev Mode installations.

Based on upstream Ymir 0.4.4 (`e12c8689`).

## Credits

- **Ymir emulator:** StrikerX3 and contributors.
- **Xbox / UWP port:** Marcelo Frau (`marcelofrau`).
