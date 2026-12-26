# FAQ

### Why does sUNC show 3 failed?

Those are bytecode issues on the sUNC developers' side. Astolfo's result is 83 passed, 3 failed; UNC is 99.

### Hyperion Emulator says puhh.dll is missing

Put `puhh.dll` next to `Astolfo.Core.exe` (in the repository it is `Host\puhh.dll`) and rebuild or repackage the host.

### Hyperion Emulator cannot find Roblox

An installed `0.751.0.7511602` (`version-c1f9d027352b4852`) client is required in `%LOCALAPPDATA%\Bloxstrap\Versions`, `%LOCALAPPDATA%\Fishstrap\Versions` or `%LOCALAPPDATA%\Roblox\Versions`. The host checks the SHA-256 of `RobloxPlayerBeta.exe`.

### Solara refuses to inject

The mode supports only `0.751.0.7511605` (`version-52ce6b53b208434f`). The host verifies the SHA-256 of `RobloxPlayerBeta.dll` and blocks injection into other builds.

### "Invalid invite code" or license errors

The key and invite code are checked at `https://athaya.alwaysdata.net/astolfo/v1`. The key is bound to the device (HWID). Check keyboard layout and whitespace; use the device reset in the UI if your key supports it when moving to another PC.

### Why does it ask for administrator rights?

The `Astolfo.Core` manifest requires `requireAdministrator`: manual DLL mapping into the Roblox process is not possible without administrator rights.

### I closed the host and scripts stopped working

This is expected: closing the host parks the module and removes its hooks and environment. Start the host again; Roblox does not need to restart.

### Is WebView2 required?

Yes, Microsoft Edge WebView2 Runtime. It is usually already installed on Windows 11. The UI is embedded into `Astolfo.Core.exe`; a separate `ui` folder is not needed.

### Where are files stored?

- `Workspace` next to the launcher or host: script files, `saveinstance` output, logs;
- `%LOCALAPPDATA%\Astolfo`: license, cache, `instances\<pid>.token`, `Crashlogs`, `Logs.log`;
- `%APPDATA%\Astolfo`: settings, `discord-rpc.json`, `discord-client-id.txt`, `workspace-path.txt`, `mcp\`.

### Does it work on other Roblox versions?

No. Offsets and checks target `0.751.0.7511605` (Solara) and `0.751.0.7511602` (Hyperion Emulator). The host refuses to inject into unsupported builds.

### Are there automatic updates?

Remote module updates are disabled in this local build. License and policy checks still run.
