[CmdletBinding()]
param(
    # Pass the post-obfuscation/protection DLL here. The default is the normal
    # Release output, so an ordinary build needs no extra arguments.
    [string]$ModulePath = 'build\bin\x64\Release\Astolfo Module.dll',
    [string]$VmProtectCon,
    [string]$ManagedProfile = 'tools\vmprotect\Astolfo.ManagedPack.vmp',
    [switch]$ProtectManaged
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if (-not (Test-Path -LiteralPath $ModulePath)) {
    throw "Module not found: $ModulePath"
}
$moduleItem = Get-Item -LiteralPath $ModulePath
if ($moduleItem.Length -gt 8MB) {
    throw "Module is larger than the 8 MiB site limit: $($moduleItem.Length) bytes"
}

# Publish the host and assemble the portable payload in a temp folder. dist\
# only ever holds the two public artifacts (portable exe and build zip); the
# payload zip is an intermediate and lives in build\release-staging.
$pub = Join-Path $env:TEMP 'astolfo-host-publish'
$mcpPub = Join-Path $env:TEMP 'astolfo-mcp-publish'
$payload = Join-Path $env:TEMP 'astolfo-portable-payload'
Remove-Item $pub, $mcpPub, $payload -Recurse -Force -ErrorAction SilentlyContinue

dotnet publish Host\Astolfo.Host.csproj -c Release -r win-x64 --self-contained true `
    -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
    -p:EnableCompressionInSingleFile=true -o "$pub" -v minimal | Out-Null
if (-not (Test-Path (Join-Path $pub 'Astolfo.Core.exe'))) { throw 'host publish failed' }
# A single-file publish leaves only the host exe (plus content files); loose
# CoreCLR/WPF assemblies mean the bundle flag was ignored and the payload
# would balloon to a full framework folder.
$exeSize = (Get-Item (Join-Path $pub 'Astolfo.Core.exe')).Length
if ($exeSize -lt 40MB) { throw "host publish is not a single file ($exeSize bytes)" }
$loose = Get-ChildItem $pub -File -Include coreclr.dll,PresentationFramework.dll,System.Private.CoreLib.dll
if ($loose) { throw 'host publish left loose framework assemblies in the output' }

# MCP is shipped as a self-contained single-file helper. The host copies it to
# %LOCALAPPDATA%\Astolfo\mcp when the user presses "Copy config", so the
# generated Claude/Codex configuration remains valid after the portable
# launcher removes its temporary extraction directory.
dotnet publish tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release -r win-x64 --self-contained true `
    -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
    -p:EnableCompressionInSingleFile=true -o "$mcpPub" -v minimal | Out-Null
if (-not (Test-Path (Join-Path $mcpPub 'Astolfo.Mcp.exe'))) { throw 'MCP publish failed' }

if ($ProtectManaged) {
    if ([string]::IsNullOrWhiteSpace($VmProtectCon)) {
        throw 'ProtectManaged requires -VmProtectCon.'
    }

    $managedRoot = Join-Path $env:TEMP ('astolfo-managed-protected-' + [guid]::NewGuid().ToString('N'))
    $managedBackup = Join-Path $managedRoot 'backup'
    New-Item -ItemType Directory -Force -Path $managedBackup | Out-Null

    # The files protected below are the plain Release DLLs, not the bundle
    # output. Rebuild them from the current sources first: the self-update
    # channel once shipped a 2026.12.16.5 launcher whose embedded host still
    # reported 2026.12.16.4 because this step reused an older DLL.
    dotnet build Host\Astolfo.Host.csproj -c Release -v minimal | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'Host build failed.' }
    dotnet build tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release -v minimal | Out-Null
    if ($LASTEXITCODE -ne 0) { throw 'MCP build failed.' }

    $coreInput = Join-Path (Get-Location) 'Host\bin\Release\net8.0-windows\Astolfo.Core.dll'
    $mcpInput = Join-Path (Get-Location) 'tools\AstolfoMcp\bin\Release\net8.0\Astolfo.Mcp.dll'
    $coreProtected = Join-Path $managedRoot 'Astolfo.Core.dll'
    $mcpProtected = Join-Path $managedRoot 'Astolfo.Mcp.dll'

    & .\tools\protect-managed-assembly.ps1 -VmProtectCon $VmProtectCon `
        -InputAssembly $coreInput -OutputAssembly $coreProtected -Profile $ManagedProfile
    if ($LASTEXITCODE -ne 0) { throw 'Managed Host protection failed.' }
    & .\tools\protect-managed-assembly.ps1 -VmProtectCon $VmProtectCon `
        -InputAssembly $mcpInput -OutputAssembly $mcpProtected -Profile $ManagedProfile
    if ($LASTEXITCODE -ne 0) { throw 'Managed MCP protection failed.' }

    $targets = @(
        [pscustomobject]@{ Source = $coreProtected; Paths = @(
            (Join-Path (Get-Location) 'Host\obj\Release\net8.0-windows\Astolfo.Core.dll'),
            (Join-Path (Get-Location) 'Host\obj\Release\net8.0-windows\win-x64\Astolfo.Core.dll')) },
        [pscustomobject]@{ Source = $mcpProtected; Paths = @(
            (Join-Path (Get-Location) 'tools\AstolfoMcp\obj\Release\net8.0\Astolfo.Mcp.dll'),
            (Join-Path (Get-Location) 'tools\AstolfoMcp\obj\Release\net8.0\win-x64\Astolfo.Mcp.dll')) }
    )
    $restore = @()
    try {
        foreach ($group in $targets) {
            foreach ($target in $group.Paths) {
                if (-not (Test-Path -LiteralPath $target -PathType Leaf)) { continue }
                $backup = Join-Path $managedBackup ([guid]::NewGuid().ToString('N') + '.dll')
                Copy-Item -LiteralPath $target -Destination $backup -Force
                $restore += [pscustomobject]@{ Target = $target; Backup = $backup }
                Copy-Item -LiteralPath $group.Source -Destination $target -Force
            }
        }

        # The SDK has already produced the normal single-file images above.
        # Re-running publish without a build makes the bundle consume the
        # protected managed DLLs instead of compiling them again.
        dotnet publish Host\Astolfo.Host.csproj -c Release -r win-x64 --self-contained true `
            -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
            -p:EnableCompressionInSingleFile=true --no-build -o "$pub" -v minimal | Out-Null
        dotnet publish tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release -r win-x64 --self-contained true `
            -p:PublishSingleFile=true -p:IncludeNativeLibrariesForSelfExtract=true `
            -p:EnableCompressionInSingleFile=true --no-build -o "$mcpPub" -v minimal | Out-Null
    } finally {
        foreach ($item in $restore) {
            Copy-Item -LiteralPath $item.Backup -Destination $item.Target -Force
        }
    }
}

Copy-Item -LiteralPath $ModulePath -Destination (Join-Path $pub 'Astolfo Module.dll') -Force
Copy-Item 'Host\ManualMapper.exe' (Join-Path $pub 'ManualMapper.exe') -Force
Copy-Item 'Host\puhh.dll' (Join-Path $pub 'puhh.dll') -Force
Copy-Item 'third_party\tovek\decompiler.exe' (Join-Path $pub 'decompiler.exe') -Force
Copy-Item (Join-Path $mcpPub 'Astolfo.Mcp.exe') (Join-Path $pub 'Astolfo.Mcp.exe') -Force

# The mapped module imports MSVCP140/VCRUNTIME140(_1). Shipping them next to
# ManualMapper.exe makes the payload work on a Windows install that never got
# the VC++ redistributable: the mapper resolves an import from the module
# folder, then from its own folder, before falling back to the system path.
# Without this the only failure mode is "inject failed: MSVCP140.dll".
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
$vsRoot = if (Test-Path -LiteralPath $vswhere) {
    (& $vswhere -latest -products * -property installationPath | Select-Object -First 1)
}
$crtDir = $null
if (-not [string]::IsNullOrWhiteSpace($vsRoot)) {
    $redist = Join-Path $vsRoot.Trim() 'VC\Redist\MSVC'
    $crtDir = Get-ChildItem $redist -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Get-ChildItem (Join-Path $_.FullName 'x64') -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue } |
        Select-Object -First 1
}
if (-not $crtDir) {
    # System32 keeps the same redistributable binaries; use them only when the
    # Visual Studio redist folder is unavailable.
    $crtDir = Get-Item 'C:\Windows\System32'
}
foreach ($runtime in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') {
    $source = Join-Path $crtDir.FullName $runtime
    if (-not (Test-Path -LiteralPath $source)) {
        throw "VC++ runtime not found: $source"
    }
    Copy-Item -LiteralPath $source -Destination (Join-Path $pub $runtime) -Force
}
# The WebView2 package publishes its API docs next to the binary; they are
# editor help, not runtime data.
Get-ChildItem $pub -File -Filter 'Microsoft.Web.WebView2.*.xml' | Remove-Item -Force
# The decompiler is MIT-licensed. The notice ships only when the optional
# README is enabled; otherwise it stays in the source tree under
# third_party\tovek\LICENSE.txt.

robocopy $pub $payload /MIR /NFL /NDL /NJH /NJS /NP | Out-Null
if ($LASTEXITCODE -ge 8) { throw "robocopy failed with exit code $LASTEXITCODE" }

Write-Output '=== payload ==='
Get-ChildItem $payload | ForEach-Object { $_.Length.ToString().PadLeft(10) + '  ' + $_.Name }
