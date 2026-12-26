# Installation and usage

## Requirements

- Windows 10/11 x64.
- Microsoft Edge WebView2 Runtime (usually already installed on Windows 11).
- A license key and invite code.
- The required Roblox version:
  - Hyperion Emulator (default mode): `0.751.0.7511602` (`version-c1f9d027352b4852`);
  - Solara: `0.751.0.7511605` (`version-52ce6b53b208434f`).

## Launch

1. For Solara, start Roblox and join a game first.
2. Run `Astolfo.exe` from the build folder and accept the UAC prompt: the host needs administrator rights to map the module.
3. Enter the license key and invite code in the login window.
4. Pick a mode from the list:
   - **Hyperion Emulator**: the host starts Roblox in a shadow folder with `puhh.dll` and loads the module about 5 seconds after the client starts;
   - **Solara**: attaches to a running Roblox `0.751.0.7511605`.
5. Wait for the client to appear in the list, select it and click the plug icon (inject).
6. Paste a script into the editor and click Execute.

Auto-attach in settings is off by default and only works in Solara mode.

## Folders

Created next to `Astolfo.exe` (or next to the host exe when launched from a build folder):

- `Workspace`: filesystem sandbox for `readfile`, `writefile`, `listfiles`, `saveinstance` output and logs;
- `Scripts`: default folder for opening and saving scripts;
- `Auto-Execute`: every `*.lua` file in this folder runs after each successful injection.

Service data:

- `%LOCALAPPDATA%\Astolfo`: license, cache, instance tokens (`instances\<pid>.token`), logs;
- `%APPDATA%\Astolfo`: settings, Discord RPC config, `workspace-path.txt`, `mcp\`.

## Closing the host

When the host closes, the module is parked: hooks and the Luau environment are removed, while Roblox keeps running. Starting the host again re-arms the module without restarting Roblox.

## Notes

- The executor supports only the Roblox versions listed above. After a Roblox update the host refuses unsupported builds.
- Do not run untrusted scripts: a script gets access to files in `Workspace` and to network requests.
- Using third-party tools may violate Roblox rules. Your account can be banned.
