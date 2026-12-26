# Finishes the portable build after package-portable.ps1: rebuilds the payload
# zip (embedded by the launcher), republishes the launcher and recreates the
# dated build archive. The payload holds runtime files only; pass -WithReadme
# to add the usage notes file when a text copy is wanted.
param(
    [string]$CertificateThumbprint,
    [string]$TimestampUrl = 'https://timestamp.digicert.com',
    [string]$ReleasePrivateKeyPath = $env:ASTOLFO_RELEASE_PRIVATE_KEY,
    [switch]$RequireAuthenticode,
    [switch]$RequireSignedManifest,
    # The launcher carries its own version for the GitHub self-update channel.
    # It must match the release tag published by tools\publish-update.ps1.
    [string]$Version = '2026.12.19.3',
    [string]$BuildDate = (Get-Date -Format 'yyyy-MM-dd'),
    # The portable extraction folder is user-visible, so the payload ships only
    # runtime files by default. Usage notes live in the host UI, not in a text
    # file that ends up next to the binaries.
    [switch]$WithReadme
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

# The visible launcher was renamed from the legacy Portable label. Remove
# only that exact stale artifact; the dated archive and the new Astolfo.exe
# remain untouched.
$legacyLauncher = Join-Path (Get-Location) 'dist\Astolfo Portable.exe'
if (Test-Path -LiteralPath $legacyLauncher -PathType Leaf) {
    Remove-Item -LiteralPath $legacyLauncher -Force
}

$payload = Join-Path $env:TEMP 'astolfo-portable-payload'
$module = Join-Path $payload 'Astolfo Module.dll'
$hostExe = Join-Path $payload 'Astolfo.Core.exe'
$staging = Join-Path (Get-Location) 'build\release-staging'
New-Item -ItemType Directory -Force -Path $staging | Out-Null

function Short-Hash([string]$path) {
    (Get-FileHash $path -Algorithm SHA256).Hash.Substring(0, 8)
}

if ($RequireAuthenticode -and [string]::IsNullOrWhiteSpace($CertificateThumbprint)) {
    throw 'RequireAuthenticode needs -CertificateThumbprint.'
}
if (-not [string]::IsNullOrWhiteSpace($CertificateThumbprint)) {
    & .\tools\sign-release.ps1 -InputDirectory $payload `
        -CertificateThumbprint $CertificateThumbprint -TimestampUrl $TimestampUrl
    if (-not $?) { throw 'Payload Authenticode signing failed.' }
}

$moduleHash = Short-Hash $module
$hostHash = Short-Hash $hostExe
$decompilerLicense = Get-Content 'third_party\tovek\LICENSE.txt' -Raw -Encoding utf8

$readme = @"
Astolfo build $Version (module $moduleHash, host $hostHash)

Files
  Astolfo.Core.exe      - internal UI process launched by Astolfo.exe.
  Astolfo Module.dll    - executor module injected into RobloxPlayerBeta.
  ManualMapper.exe      - injector used by the host.
  decompiler.exe        - local decompiler, started by the module.
  Astolfo.Mcp.exe        - local MCP server for Codex and Claude.
  README.txt            - this file.

Run
  1. Start Roblox and join a game first (auto-attach is off by default).
  2. Start Astolfo.exe and accept the UAC prompt.
  3. Pick the Roblox client in the list (nickname, avatar, pid) and click the
     plug icon to inject into exactly that window.
  4. Paste a script and press Execute.
  5. Closing the host parks the module (hooks and Lua environment are removed).
     The next host launch re-arms the same mapping; Roblox does not need a restart.

Folders
  Workspace\      - created next to the portable exe; the filesystem sandbox for
                    scripts, saveinstance output and logs.
  Scripts\        - default open/save folder for user scripts.
  Auto-Execute\   - created next to the portable exe; every *.lua file in it is
                    executed after each successful injection (alphabetical).
                    Files are read by the host, so no restart is needed for a
                    new script in the folder; it runs on the next injection.

Discord
  While the host is open it publishes an activity with a Visit button that opens
  https://discord.gg/haM5KSREFv in the browser. The bundled application renders
  as "AstolfoBot" until the Discord application is renamed to "Astolfo Addon"
  in the Discord developer portal, or
  drop another application id into %APPDATA%\Astolfo\discord-client-id.txt, to
  change the displayed name. Details text, the state line, avatar art and the
  buttons are editable in %APPDATA%\Astolfo\discord-rpc.json (a commented
  example is written next to it on first launch).

MCP
  Open Settings in Astolfo and press "Copy config". The self-contained MCP
  helper is copied to %LOCALAPPDATA%\Astolfo\mcp and configuration snippets are
  written to %APPDATA%\Astolfo\mcp for Claude Desktop and Codex.

Saving a place
  saveinstance({ FileName = "map" })     -- writes map.rbxlx to the workspace folder
  saveinstance({ FileName = "map", SaveScripts = false })  -- skip decompiling
  LocalScript and ModuleScript bytecode is decompiled into the file by default
  (SaveScripts is true). Server Script bytecode never reaches the client, so
  those stay empty even in a real save. decompile(script) returns nil plus a
  reason when the bytecode is unavailable. Decompiled output starts with
  "-- decompiled by astolfo" and the invite link.

Notes
  - Module and compressed decompiler updates are delivered from
    https://athaya.alwaysdata.net/astolfo.
  - The licensed file listing is verified by SHA-256; the listed remote artifact
    is authoritative, including a post-obfuscation module image.
  - Closing the host parks the module; launching it again resumes the mapping.
  - The host only injects after the client has been running for 12 seconds so
    the renderer hook survives the loading screen.
  - Humanoid:ApplyDescriptionClientServer does not exist in Roblox 0.750; the
    module provides it as a local shim (body colors and R15 scales).
  - HttpGet errors name the link that failed ("HTTP 404: <url>"), and a host
    that redirects to itself is reported as a redirect loop instead of
    "Maximum redirect count exceeded".

Third-party notices
  decompiler.exe
$decompilerLicense
"@
if ($WithReadme) {
    Set-Content -LiteralPath (Join-Path $payload 'README.txt') -Value $readme -Encoding utf8
} else {
    Remove-Item -LiteralPath (Join-Path $payload 'README.txt') -Force -ErrorAction SilentlyContinue
}

$manifestPath = Join-Path $payload 'release-manifest.json'
if (-not [string]::IsNullOrWhiteSpace($ReleasePrivateKeyPath) -and $RequireSignedManifest) {
    & .\tools\create-update-manifest.ps1 -InputDirectory $payload -OutputPath $manifestPath `
        -Version $Version -PrivateKeyPath $ReleasePrivateKeyPath -RequireSignature
} elseif (-not [string]::IsNullOrWhiteSpace($ReleasePrivateKeyPath)) {
    & .\tools\create-update-manifest.ps1 -InputDirectory $payload -OutputPath $manifestPath `
        -Version $Version -PrivateKeyPath $ReleasePrivateKeyPath
} elseif ($RequireSignedManifest) {
    & .\tools\create-update-manifest.ps1 -InputDirectory $payload -OutputPath $manifestPath `
        -Version $Version -RequireSignature
} else {
    & .\tools\create-update-manifest.ps1 -InputDirectory $payload -OutputPath $manifestPath `
        -Version $Version
}
if (-not $?) { throw 'Release manifest generation failed.' }

$payloadZip = Join-Path $staging 'Astolfo-PortablePayload.zip'
Remove-Item $payloadZip -Force -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $payload,
    $payloadZip,
    [System.IO.Compression.CompressionLevel]::Optimal,
    $false)

$lp = Join-Path $env:TEMP 'astolfo-launcher-publish'
Remove-Item $lp -Recurse -Force -ErrorAction SilentlyContinue
dotnet publish tools\PortableLauncher\Astolfo.PortableLauncher.csproj -c Release -r win-x64 `
    --self-contained true -p:PublishSingleFile=true -p:EnableCompressionInSingleFile=true `
    -p:IncludeNativeLibrariesForSelfExtract=true -p:Version=$Version -o $lp -v minimal | Out-Null

Copy-Item (Join-Path $lp 'Astolfo.exe') 'dist\Astolfo.exe' -Force
if (-not [string]::IsNullOrWhiteSpace($CertificateThumbprint)) {
    & .\tools\sign-release.ps1 -InputDirectory (Join-Path (Get-Location) 'dist') `
        -CertificateThumbprint $CertificateThumbprint -TimestampUrl $TimestampUrl
    if (-not $?) { throw 'Portable Authenticode signing failed.' }
}

# The launcher unpacks the embedded payload and checks the file list; doing it
# here catches a payload that was never embedded or lost a required file.
$smoke = Start-Process -FilePath (Join-Path (Get-Location) 'dist\Astolfo.exe') `
    -ArgumentList '--smoke' -PassThru -Wait
if ($smoke.ExitCode -ne 0) { throw "portable smoke test failed (exit $($smoke.ExitCode))" }

& .\tools\release-audit.ps1 -InputDirectory $payload `
    -RequireAuthenticode:$RequireAuthenticode -RequireSignedManifest:$RequireSignedManifest
if (-not $?) { throw 'Release audit failed.' }

$zip = "dist\Astolfo-build-$BuildDate.zip"
Get-ChildItem 'dist\Astolfo-build-*.zip' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
# The smoke test creates the portable home folders next to the exe; dist is
# reserved for the two public artifacts.
foreach ($name in 'Workspace', 'Auto-Execute', 'Scripts') {
    $folder = Join-Path (Get-Location) ('dist\' + $name)
    if (Test-Path -LiteralPath $folder) { Remove-Item -LiteralPath $folder -Recurse -Force }
}
Remove-Item 'dist\Astolfo.exe.old', 'dist\Astolfo.update.exe' -Force -ErrorAction SilentlyContinue
Remove-Item $zip -Force -ErrorAction SilentlyContinue
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $payload,
    (Join-Path (Get-Location) $zip),
    [System.IO.Compression.CompressionLevel]::Optimal,
    $false)

Write-Output '=== final artifacts ==='
Get-ChildItem 'dist\Astolfo.exe', $zip, $module, $hostExe, $payloadZip |
    ForEach-Object { (Get-FileHash $_.FullName -Algorithm SHA256).Hash + '  ' + $_.Length.ToString().PadLeft(10) + '  ' + $_.Name }
$archive = [System.IO.Compression.ZipFile]::OpenRead((Join-Path (Get-Location) $zip))
Write-Output ('archive entries=' + $archive.Entries.Count)
$archive.Dispose()
