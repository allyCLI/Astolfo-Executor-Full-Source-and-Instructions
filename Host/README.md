# Astolfo Host

`Astolfo.Core.exe` is the C# desktop shell (.NET 8, WinForms + WebView2). It is launched by `Astolfo.exe` or directly from `Host\bin\Release\net8.0-windows`. The UI lives in `Host/ui` and is embedded into the exe at build time.

## Build

```powershell
dotnet build .\Astolfo.Host.csproj -c Release
```

`Astolfo.Host.csproj` copies `puhh.dll`, `ManualMapper.exe` and `..\build\bin\x64\Release\Astolfo Module.dll` to the output folder when present. The module and mapper are built from `src` and `ManualMapper` (see `../docs/build.md`). `puhh.dll` is a prebuilt component of Hyperion Emulator.

## Modes

- **Hyperion Emulator** (default): locates the installed `0.751.0.7511602` (`version-c1f9d027352b4852`) client in `%LOCALAPPDATA%\{Bloxstrap,Fishstrap,Roblox}\Versions`, builds a shadow folder with hardlinks, places `puhh.dll` there as `RobloxPlayerBeta.dll` along with the module and `emu.ini`, and starts the client. Files of the installed Roblox are not modified.
- **Solara**: injects `Astolfo Module.dll` into a running `RobloxPlayerBeta.exe` through `ManualMapper.exe`, without Hyperion patches. Only `0.751.0.7511605` (`version-52ce6b53b208434f`) is supported: the host verifies the SHA-256 of `RobloxPlayerBeta.dll` and refuses other builds.
- **Hyperion Patcher**: disabled.

Auto-attach is off by default and works in Solara mode only. Mapping is performed only by the x64 `ManualMapper.exe` next to the host. The manifest requests administrator rights (`requireAdministrator`).

## Bridge

The module exposes a loopback HTTP/1.1 JSON bridge. The host talks to it directly; WebView2 UI messaging is separate.

- Host: `127.0.0.1`
- Port: `6969`, or an ephemeral port for an additional client
- Token: `%LOCALAPPDATA%\Astolfo\instances\<pid>.token` contains `"<port> <token>"`, token is 32 hex characters. `%LOCALAPPDATA%\Astolfo\port.token` mirrors the token of the client bound to port `6969`.
- Headers: `User-Agent: AstolfoUI/1.0`, `GUID: <token>`, `Content-Type: application/json; charset=utf-8`
- Responses: JSON with `Connection: close`; errors: `401` bad token, `404` unknown route, `405` wrong method, `400` malformed request, `413` request too large.
- Limits: 16 KiB request headers, 32 MiB JSON body, 8 MiB decoded script.

Routes:

- `GET`/`POST /state`: `ok`, `state` (`loading`, `ready`, `parked`), `initialized`, `suspended`, `pid`, `port`, `version`, `multi_client`.
- `POST /request`: `{"request":"pause"}` parks the executor, `{"request":"resume"}` or `{"request":"Attach"}` re-arms it. The response includes `was_suspended` (state before the request).
- `POST /client_manager`: `{"request":"scan_clients"}` returns a map of pid to `username`, `thumb`, `status`, `initialized`, `suspended`, `ready`; `{"request":"enable_mc","value":true|false}` toggles `multi_client`.
- `POST /execute_script`: `{"script":"...","client_id":"<pid>"}` queues a Lua script. Returns `ok:false, suspended:true` when the module is parked, or `initialized:false` while Roblox is still loading.

The old raw TCP length-framed protocol has been removed. The HTTP routes are used by `tools\bridge-send.py`, `tools\bridge-control.py`, `tools\exec-probe.py`, `tools\auto_sunc.py`, `tools\auto_debunc.py`, `tools\send_script.py` and `tools\AstolfoMcp`.

## Workspace and Auto-Execute

`Workspace` is the filesystem sandbox: scripts, `saveinstance` output and the host log. `Auto-Execute` is scanned after every successful injection (and after a parked module is resumed); each `*.lua` file runs in its own `task.spawn`, so a yielding script does not block the others. The portable launcher creates both folders next to itself and passes the path via `--root "<folder>"` (and `ASTOLFO_ROOT` for older hosts). The host publishes the root in `%APPDATA%\Astolfo\workspace-path.txt`; the module reads it at boot. A host started from a build folder keeps the folders next to the executable.

`Scripts` is the default folder for opening and saving scripts. `%LOCALAPPDATA%\Astolfo` stores the license, cache and instance tokens; `%APPDATA%\Astolfo` stores settings and the Discord config.

## Updates and checks

Remote module downloads and automatic updates are disabled in this local build: injection resolves `Astolfo Module.dll` and `ManualMapper.exe` from the payload (or the build folder) and does not start an update request. License and policy checks still run as usual (`https://athaya.alwaysdata.net/astolfo/v1`).

## Requirements

Microsoft Edge WebView2 Runtime is required. The UI assets (`Host/ui`) are embedded into `Astolfo.Core.exe` as resources and served from memory; no `ui` folder is needed next to the exe.

## Discord RPC

`DiscordPresence.cs` connects to the local `discord-ipc-*` pipe and keeps a `SET_ACTIVITY` frame alive while the host runs. The activity shows the invite link, whether a client is attached, and a Visit button that opens `https://discord.gg/haM5KSREFv`.

Discord renders the application name from the application id, not from the RPC payload. The default public id is used and shows as "AstolfoBot". Put a custom id into `%APPDATA%\Astolfo\discord-client-id.txt` to change it. Other fields are read from `%APPDATA%\Astolfo\discord-rpc.json` and re-read about every 15 seconds:

```json
{
  "details": "Astolfo Executor",
  "state": "",
  "largeImage": "https://example.com/avatar.png",
  "largeText": "Astolfo",
  "smallImage": "",
  "smallText": "",
  "buttons": [ { "label": "Visit", "url": "https://discord.gg/haM5KSREFv" } ]
}
```

With empty `details` and `state`, the activity shows `Tab: <current tab>` and `Injected - PID: <Roblox pid>`. `largeImage` accepts an application asset key or an https URL. At most two buttons are allowed. Closing the host clears the activity because the pipe closes.
