# Astolfo

Luau script executor for Roblox on Windows x64: an injected module, a WebView2 host, a manual mapper and supporting utilities.

## Status

- Live injection (Solara mode): Roblox `0.751.0.7511605` (`version-52ce6b53b208434f`).
- Hyperion Emulator: launches the installed `0.751.0.7511602` (`version-c1f9d027352b4852`) client from a shadow folder with a replaced `RobloxPlayerBeta.dll` (`puhh.dll`). Files of the installed Roblox are not modified.
- UNC: 99.
- sUNC: 83 passed, 3 failed. The three failures are caused by bytecode issues on the sUNC developers' side.

## Features

- Luau environment: `loadstring`, `getgenv`, `hookfunction`, `newcclosure`, closures and hooks, metatables, reflection, signals (`firesignal`, `getconnections`, `fireclickdetector`, `firetouchinterest`), `getscriptbytecode`, `decompile`, `saveinstance` with `LocalScript` and `ModuleScript` decompilation.
- Filesystem sandbox in `Workspace`, `getcustomasset`, HTTP (`request`, `HttpGet`, `HttpPost`), WebSocket.
- `Drawing`, DX11 overlay (ImGui), built-in script editor.
- RakNet, crypto, `bit`, regular expressions, file dialogs, rconsole.
- Host: Hyperion Emulator and Solara modes, Auto-Execute, MCP server for Claude Desktop and Codex, Discord RPC.

## Repository layout

| Path | Purpose |
| --- | --- |
| `src/` | `Astolfo Module.dll` sources (C++20) |
| `Host/` | `Astolfo.Core.exe`: WinForms + WebView2, injection, license, policy, Discord RPC |
| `Host/ui/` | HTML/CSS/JS UI and UNC/sUNC tests |
| `ManualMapper/` | `ManualMapper.exe` sources (manual DLL mapping into Roblox) |
| `LicenseTool/` | license key and HWID checker |
| `tools/` | build, packaging, publishing, MCP server, portable launcher, debug scripts |
| `third_party/` | Luau, ImGui, cpr, curl, mbedtls, zstd, nlohmann/json, httplib, tovek/decompiler |
| `tests/` | Lua test scripts |
| `docs/` | guides |

## Build

Requirements: Windows 10/11 x64, Visual Studio 18 with MSVC v145, .NET 8 SDK and WebView2 Runtime.

```powershell
MSBuild.exe Astolfo.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
MSBuild.exe ManualMapper\injector.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
Copy-Item ManualMapper\x64\Release\injector.exe Host\ManualMapper.exe -Force
dotnet build Host\Astolfo.Host.csproj -c Release
dotnet build tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release
```

Output: `build\bin\x64\Release\Astolfo Module.dll` and `Host\bin\Release\net8.0-windows\Astolfo.Core.exe`. Portable packaging and VMProtect protection are covered in [docs/build.md](docs/build.md).

## Documentation

- [Installation and usage](docs/install.md)
- [Host modes](docs/modes.md)
- [Building from source](docs/build.md)
- [UNC and sUNC](docs/tests.md)
- [Host bridge contract](Host/README.md)
- [FAQ](docs/faq.md)

## License

GPL-3.0 ([LICENSE](LICENSE)). Third-party components in `third_party/` and binary dependencies (`Host/puhh.dll`, `third_party/tovek/decompiler.exe`) are distributed under their own licenses.
