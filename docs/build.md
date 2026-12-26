# Building from source

## Requirements

- Windows 10/11 x64.
- Visual Studio 18 with the `v145` (MSVC) toolset and Windows SDK 10.
- .NET 8 SDK.
- PowerShell 5.1+.
- Microsoft Edge WebView2 Runtime (to run the host).

`Astolfo.vcxproj` and `ManualMapper\injector.vcxproj` build as `Release|x64`. Run the commands below from the repository root in a shell where `MSBuild.exe` is available (Developer PowerShell for VS), or use the full path to MSBuild. If a different toolset is installed, change `PlatformToolset` in the corresponding vcxproj.

## Module

```powershell
MSBuild.exe Astolfo.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
```

Output: `build\bin\x64\Release\Astolfo Module.dll`.

## ManualMapper

```powershell
MSBuild.exe ManualMapper\injector.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
Copy-Item ManualMapper\x64\Release\injector.exe Host\ManualMapper.exe -Force
```

The host and packaging scripts expect `Host\ManualMapper.exe`, while the project builds `injector.exe`.

## Host

```powershell
dotnet build Host\Astolfo.Host.csproj -c Release
```

Output: `Host\bin\Release\net8.0-windows\Astolfo.Core.exe`. The project copies `Astolfo Module.dll`, `ManualMapper.exe` and `puhh.dll` next to it when those files exist at build time. Running from the build folder uses these files.

## MCP server (optional)

```powershell
dotnet build tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release
```

Output: `tools\AstolfoMcp\bin\Release\net8.0\Astolfo.Mcp.exe`.

## LicenseTool (optional)

```powershell
dotnet build LicenseTool\Astolfo.LicenseTool.csproj -c Release
```

## Portable build

```powershell
.\tools\package-portable.ps1
.\tools\finish-package.ps1
```

`package-portable.ps1` publishes Host and MCP as self-contained single-file apps and assembles the payload in `%TEMP%\astolfo-portable-payload`. It requires the built `Astolfo Module.dll`, `Host\ManualMapper.exe` and `Host\puhh.dll`. `finish-package.ps1` seals the payload into the launcher and recreates the archives.

`dist\` then contains exactly two files:

- `Astolfo.exe`: portable launcher;
- `Astolfo-build-<date>.zip`: payload archive.

The intermediate `Astolfo-PortablePayload.zip` stays in `build\release-staging`. The `finish-package.ps1` parameters `-Version`, `-BuildDate`, `-CertificateThumbprint` and `-RequireSignedManifest` set the version, date, Authenticode signature and signed manifest.

## Protection and publishing

For a VMProtect Professional 3.10.x release:

```powershell
.\tools\protect-release.ps1 -VmProtectCon '<path to VMProtect_Con,2.exe>'
```

The script protects the native module with `tools\vmprotect\Astolfo.NativePack.vmp` (site file limit is 8 MiB) and then builds the portable package. `Astolfo.ManagedPack.vmp` is used for managed assemblies. Do not pass .NET single-file binaries through the native profile: the CLR will not start the protected file.

Publishing runtime files (`Astolfo Module.dll`, `decompiler.exe.zip`, `ManualMapper.exe`) to the site:

```powershell
$env:ASTOLFO_ADMIN_TOKEN = '<admin token>'
.\tools\publish-release.ps1 -Upload
# or a single file:
.\tools\upload-module.ps1 -Path 'build\bin\x64\Release\Astolfo Module.dll'
```

Publishing fails without a token. The token is never stored in the repository.

## If MSBuild or network commands fail due to proxy or certificates

In the current PowerShell session:

```powershell
Remove-Item Env:http_proxy, Env:https_proxy, Env:SSL_CERT_DIR, Env:SSL_CERT_FILE -ErrorAction SilentlyContinue
$env:no_proxy = '*'
```

## Notes

- `Host\puhh.dll` is a prebuilt binary component of Hyperion Emulator and is not built from source.
- `third_party\tovek\decompiler.exe` is a prebuilt decompiler (MIT); its license is in `third_party\tovek\LICENSE.txt`.
- `Host\Astolfo Module.dll` and `Host\ManualMapper.exe` are not tracked: they are copies of the built `src` and `ManualMapper` outputs.
