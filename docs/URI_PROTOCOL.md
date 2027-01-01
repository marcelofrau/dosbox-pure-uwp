# DOSBox Pure UWP URI Protocol

DOSBox Pure UWP registers the `dosboxpure:` URI scheme for launcher integration on Windows and Xbox UWP. The scheme can start a game and optionally return to the frontend after the game is unloaded.

## Canonical URI

```text
dosboxpure:?cmd=<command line>&launchOnExit=<frontend URI>
```

Both query values must be percent-encoded by the launcher. Do not encode only the final path: encode each complete parameter value, including spaces, quotes, colon and backslashes.

Example before encoding:

```text
dosboxpure:?cmd=dosboxpure.exe "E:\Games\DOS\DOOM.zip"&launchOnExit=LaunchPass:
```

Example suitable for `Launcher.LaunchUriAsync`:

```text
dosboxpure:?cmd=dosboxpure.exe%20%22E%3A%5CGames%5CDOS%5CDOOM.zip%22&launchOnExit=LaunchPass%3A
```

## Parameters

- `cmd` — required for a game launch. It accepts a quoted or unquoted path, optionally prefixed by `dosboxpure.exe`, `DOSBOX-PURE.EXE`, `dosboxpure`, `dosbox-pure`, or `dosbox`.
- `launchOnExit` — optional frontend URI opened after the current game is unloaded. Examples include `LaunchPass:`, `retropass:`, or another valid URI scheme.
- `forceExit` — exits DOSBox Pure UWP immediately. This parameter does not require a value.

The parser accepts these command-line forms:

```text
dosboxpure.exe "E:\Games\DOS\Quake.iso"
dosboxpure.exe -e "E:\Games\DOS\Prince of Persia.zip"
dosboxpure.exe --exec=E:\Games\DOS\BLOOD.cue
"E:\Games\DOS\SimCity 2000.zip"
E:\Games\DOS\doom.zip
```

Desktop-only flags are ignored while extracting the game path. `--` ends option parsing.

## Lifecycle

### Cold launch

The package is activated with the `cmd` path. DOSBox Pure UWP waits for the initial boot animation and then loads the requested file.

### Warm activation

A `cmd` path is queued only when no game is currently loaded. If a DOSBox game is already running, the warm request does not replace it. Frontends that need to switch games should send `forceExit` first, then launch the new protocol URI.

### Return to frontend

When `launchOnExit` was provided and the game is unloaded, DOSBox Pure UWP launches that URI and exits. A later `cmd` activation without `launchOnExit` clears the previous return target. Invalid or empty return URIs are ignored.

## Validation and limitations

- The `cmd` value rejects embedded NUL/control input and returns no game path when no valid positional or explicit `-e`/`--exec` path is present.
- `launchOnExit` must contain a valid URI scheme and no whitespace/control characters.
- Parser behavior is covered by `dosbox-uwp/tests/protocol_test.cpp`.
- The implementation registers the scheme in `dosbox-uwp/Package.appxmanifest` and handles activation in `dosbox-uwp/App.cpp`.
- Parser and host tests do not by themselves prove end-to-end Xbox activation. Xbox frontend integrations should be validated from the console tile/device portal.
