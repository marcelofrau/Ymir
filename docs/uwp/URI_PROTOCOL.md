# Ymir UWP URI Protocol

Ymir UWP registers the `ymir:` URI scheme for launcher integration on Windows and Xbox UWP. The scheme can start or warm-activate a disc/homebrew path and optionally return to the frontend when emulation closes.

## Canonical URI

```text
ymir:?cmd=<command line>&launchOnExit=<frontend URI>
```

Both query values must be percent-encoded by the launcher. Do not encode only the final path: encode each complete parameter value, including spaces, quotes, colon and backslashes.

Example suitable for `Launcher.LaunchUriAsync`:

```text
ymir:?cmd=ymir.exe%20%22E%3A%5CGames%5CSaturn%5CPanzer%20Dragoon%20Saga.chd%22&launchOnExit=LaunchPass%3A
```

## Parameters

- `cmd` — required for a disc/homebrew launch. It accepts a quoted or unquoted path, optionally prefixed by `ymir.exe`, `Ymir-SDL3.EXE`, `ymir-sdl3`, or `ymir`.
- `launchOnExit` — optional frontend URI opened when Ymir exits. Examples include `LaunchPass:`, `retropass:`, or another valid URI scheme.
- `forceExit` — exits Ymir UWP immediately. This parameter does not require a value.

The parser accepts these command-line forms:

```text
ymir.exe "E:\Games\Saturn\NiGHTS into Dreams.cue"
ymir.exe -d "E:\Games\Saturn\Radiant Silvergun.chd"
ymir.exe --disc="E:\Games\Saturn\Guardian Heroes.chd"
ymir.exe -e "E:\Games\Saturn\Homebrew.elf"
ymir.exe -p "D:\Profiles\Xbox" -f "E:\Games\Saturn\Dragon Force.chd"
"E:\Games\Saturn\Virtua Fighter 2.chd"
```

Desktop-only flags are ignored while extracting the media path. `-p`/`--profile` consume their following value, and `--` ends option parsing. Supported media ultimately depends on the normal Ymir loader and configured IPL/CD block BIOS files.

## Lifecycle

### Cold launch

The package activation arguments are consumed during platform initialization. The parsed path enters the normal Ymir disc-loading flow.

### Warm activation

A later protocol activation can queue a media path while Ymir is already running. The UWP Shell consumes that pending path through its normal launch path. The `forceExit` parameter closes the app without waiting for a disc load.

### Return to frontend

When `launchOnExit` is present, Ymir launches that URI before the app exits. A later `cmd` activation without `launchOnExit` clears the prior return target. Invalid return URIs are ignored.

## Validation and limitations

- The `cmd` parser rejects embedded NUL/control input and returns no media path for an empty or flags-only command.
- `launchOnExit` must contain a valid RFC 3986 scheme and no whitespace/control characters.
- Parser behavior is covered by `tests/ymir-sdl3-tests/src/platform/uwp/protocol_parse_tests.cpp`.
- The package registers the scheme in `apps/ymir-sdl3/uwp/Package.appxmanifest.in` and handles activation in `apps/ymir-sdl3/src/platform/uwp/uwp_platform.cpp`.
- The maintainer validated the release on Xbox, but parser tests do not by themselves prove every external frontend's URL construction. Frontend authors should test their exact encoded URI on the target console.
