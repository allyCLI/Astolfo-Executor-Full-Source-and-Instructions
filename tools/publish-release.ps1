# Build the user-facing portable package and optionally publish the runtime
# artifacts consumed by Astolfo.Core. The user-facing Astolfo.exe is intentionally not
# uploaded to the license file API: it is larger than the site's 8 MiB limit.
# decompiler.exe is uploaded as decompiler.exe.zip for the same reason.
#
# Normal release:
#   .\tools\publish-release.ps1
#
# Release with a protected/obfuscated native module:
#   .\tools\publish-release.ps1 -ModulePath 'C:\releases\Astolfo Module.dll'
#
# Publish module + compressed decompiler + mapper after packaging:
#   $env:ASTOLFO_ADMIN_TOKEN = '<admin token>'
#   .\tools\publish-release.ps1 -Upload
# Build the native Release first:
#   .\tools\publish-release.ps1 -Build -Upload
[CmdletBinding()]
param(
    [string]$ModulePath = 'build\bin\x64\Release\Astolfo Module.dll',
    [string]$DecompilerPath = 'third_party\tovek\decompiler.exe',
    [string]$Token = $env:ASTOLFO_ADMIN_TOKEN,
    [string]$Base = 'https://athaya.alwaysdata.net/astolfo',
    [string]$Project = 'astolfo-xs',
    [switch]$Build,
    [switch]$Upload
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

# Keep inherited proxy settings from redirecting release verification through
# an unrelated endpoint.
Remove-Item Env:http_proxy, Env:https_proxy -ErrorAction SilentlyContinue
$env:no_proxy = '*'

if ($Build) {
    $msbuild = (Get-Command msbuild.exe -ErrorAction SilentlyContinue).Source
    if (-not $msbuild) {
        $candidates = @(
            'C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\MSBuild.exe',
            'C:\Program Files\Microsoft Visual Studio\2022\Community\MSBuild\Current\Bin\MSBuild.exe',
            'C:\Program Files\Microsoft Visual Studio\2022\BuildTools\MSBuild\Current\Bin\MSBuild.exe'
        )
        $msbuild = $candidates | Where-Object { Test-Path -LiteralPath $_ } | Select-Object -First 1
    }
    if (-not $msbuild) { throw 'MSBuild.exe not found. Build the native Release separately or install MSBuild.' }

    & $msbuild 'Astolfo.vcxproj' /p:Configuration=Release /p:Platform=x64 /m /v:minimal
    if ($LASTEXITCODE -ne 0) { throw "Native Release build failed with exit code $LASTEXITCODE" }
    Write-Host 'Native Release build completed.'
}

foreach ($path in @($ModulePath, $DecompilerPath)) {
    if (-not (Test-Path -LiteralPath $path)) {
        throw "Release input not found: $path"
    }
}

$moduleItem = Get-Item -LiteralPath $ModulePath
if ($moduleItem.Length -gt 8MB) {
    throw "Module exceeds the site 8 MiB limit: $($moduleItem.FullName) ($($moduleItem.Length) bytes)"
}

$staging = Join-Path (Get-Location) 'build\release-staging'
New-Item -ItemType Directory -Force -Path $staging | Out-Null
$decompilerArchive = Join-Path $staging 'decompiler.exe.zip'
if ([System.IO.File]::Exists($decompilerArchive)) {
    [System.IO.File]::Delete($decompilerArchive)
}
Compress-Archive -LiteralPath (Get-Item -LiteralPath $DecompilerPath).FullName `
    -DestinationPath $decompilerArchive -CompressionLevel Optimal
$archiveItem = Get-Item -LiteralPath $decompilerArchive
if ($archiveItem.Length -gt 8MB) {
    throw "Compressed decompiler exceeds the site 8 MiB limit: $($archiveItem.Length) bytes"
}

& .\tools\package-portable.ps1 -ModulePath $ModulePath
if (-not $?) { throw 'package-portable.ps1 failed.' }

& .\tools\finish-package.ps1
if (-not $?) { throw 'finish-package.ps1 failed.' }

function Publish-Artifact([string]$Path, [string]$Name) {
    & .\tools\upload-module.ps1 `
        -Path $Path `
        -Name $Name `
        -Token $Token `
        -Base $Base `
        -Project $Project
    if (-not $?) {
        throw "Upload failed for $Name"
    }
}

if ($Upload) {
    if (-not $Token) {
        throw 'Admin token missing: set $env:ASTOLFO_ADMIN_TOKEN or pass -Token.'
    }

    # The same protected module that was embedded into the portable payload
    # is published under the name Host requests at runtime.
    Publish-Artifact $ModulePath 'Astolfo Module.dll'
    Publish-Artifact $decompilerArchive 'decompiler.exe.zip'
    Publish-Artifact 'Host\ManualMapper.exe' 'ManualMapper.exe'

    # Remove the old raw entry if a previous release used the uncompressed
    # name. Host prefers the archive, but leaving both wastes site storage and
    # makes the operator-facing file list ambiguous.
    $headers = @{ Authorization = "Bearer $Token" }
    $listing = Invoke-RestMethod -Uri "$Base/admin/files?project=$Project" -Headers $headers -Method Get
    foreach ($entry in @($listing.items | Where-Object { $_.name -eq 'decompiler.exe' })) {
        Invoke-RestMethod -Uri "$Base/admin/files/delete?project=$Project" -Headers $headers `
            -Method Post -ContentType 'application/json' -Body (@{ id = $entry.id } | ConvertTo-Json) | Out-Null
        Write-Host "removed legacy raw decompiler entry $($entry.id)"
    }
    Write-Host "Published runtime artifacts to project '$Project'."
}
else {
    Write-Host 'Package created locally. Add -Upload to publish Astolfo Module.dll, decompiler.exe.zip and ManualMapper.exe.'
}

Write-Host 'User-facing artifact: dist\Astolfo.exe'
Write-Host 'Internal archive:     dist\Astolfo-build-<date>.zip'
