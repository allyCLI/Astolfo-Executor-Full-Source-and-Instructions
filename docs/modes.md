# Host modes

## Hyperion Emulator (default)

The host looks for the installed `0.751.0.7511602` (`version-c1f9d027352b4852`) client in `%LOCALAPPDATA%\Bloxstrap\Versions`, `%LOCALAPPDATA%\Fishstrap\Versions` and `%LOCALAPPDATA%\Roblox\Versions`. It matches `RobloxPlayerBeta.exe` by size and SHA-256, so alias folders with the same binary are accepted.

A shadow folder is assembled for launch: client files are hardlinked (or copied when hardlinks are unavailable), `puhh.dll` is placed as `RobloxPlayerBeta.dll`, with `Astolfo Module.dll` and `emu.ini` next to it. Then `RobloxPlayerBeta.exe` starts from the shadow folder. The installed Roblox is not modified.

Requirements: `puhh.dll` next to `Astolfo.Core.exe`, the installed client build and `Astolfo Module.dll`.

## Solara

For a running `RobloxPlayerBeta.exe`. The host checks the SHA-256 of `RobloxPlayerBeta.dll` and starts `ManualMapper.exe` to manually map `Astolfo Module.dll` without Hyperion patches. Only `0.751.0.7511605` (`version-52ce6b53b208434f`) is supported.

Auto-attach is off by default. When enabled, the host attaches to a matching running client by itself; Hyperion Emulator mode never auto-injects.

## Hyperion Patcher

Disabled in this build.

## Which mode to use

| Situation | Mode |
| --- | --- |
| The installed client is `0.751.0.7511602` (`version-c1f9d027352b4852`) | Hyperion Emulator |
| Need to attach to a running Roblox `0.751.0.7511605` | Solara |
| Any other Roblox version | not supported |
