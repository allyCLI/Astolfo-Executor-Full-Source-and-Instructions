# Release pipeline with VMProtect 3.10.x.
# The native module uses the conservative Options=16384 profile: it protects
# and packs the image while keeping manual-map compatibility and the site's
# 8 MiB runtime-file limit. Do not replace this profile with Ultra blindly:
# selected virtualized functions require a separate runtime validation.
#
# Example:
#   .\tools\protect-release.ps1 -VmProtectCon 'C:\path\VMProtect_Con,2.exe'
#   .\tools\protect-release.ps1 -VmProtectCon 'C:\path\VMProtect_Con,2.exe' -Upload
#
# The native module is protected here. Host and Portable are .NET single-file
# applications; passing those images through this native VMProtect profile
# produces BadImageFormatException at CLR startup, so they remain signed,
# self-contained binaries and are validated by smoke tests instead.
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$VmProtectCon,
    [string]$ModulePath = 'build\bin\x64\Release\Astolfo Module.dll',
    [string]$Base = 'https://athaya.alwaysdata.net/astolfo',
    [string]$Project = 'astolfo-xs',
    [string]$Token = $env:ASTOLFO_ADMIN_TOKEN,
    [switch]$ProtectPortable,
    [switch]$Upload
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if (-not (Test-Path -LiteralPath $VmProtectCon)) {
    throw "VMProtect console binary not found: $VmProtectCon"
}
if (-not (Test-Path -LiteralPath $ModulePath)) {
    throw "Module not found: $ModulePath"
}

$projectFile = Join-Path (Get-Location) 'tools\vmprotect\Astolfo.NativePack.vmp'
$moduleItem = Get-Item -LiteralPath $ModulePath
if ($moduleItem.Length -gt 8MB) {
    throw "Input module is already above the site limit: $($moduleItem.Length) bytes"
}

$tempRoot = Join-Path $env:TEMP ('astolfo-vmprotect-release-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null
$protectedModule = Join-Path $tempRoot 'Astolfo Module.dll'

& $VmProtectCon $ModulePath $protectedModule -pf $projectFile
if (-not $?) { throw 'VMProtect failed while protecting Astolfo Module.dll.' }
$protectedModuleItem = Get-Item -LiteralPath $protectedModule
if ($protectedModuleItem.Length -gt 8MB) {
    throw "Protected module exceeds the site limit: $($protectedModuleItem.Length) bytes"
}
Write-Host ("protected module: {0} bytes SHA256={1}" -f
    $protectedModuleItem.Length,
    (Get-FileHash -LiteralPath $protectedModule -Algorithm SHA256).Hash)

& .\tools\package-portable.ps1 -ModulePath $protectedModule `
    -ProtectManaged -VmProtectCon $VmProtectCon
if (-not $?) { throw 'package-portable.ps1 failed.' }

$payload = Join-Path $env:TEMP 'astolfo-portable-payload'
$hostInput = Join-Path $payload 'Astolfo.Core.exe'
Write-Host ("host left as working .NET single-file binary: {0} bytes SHA256={1}" -f
    (Get-Item -LiteralPath $hostInput).Length,
    (Get-FileHash -LiteralPath $hostInput -Algorithm SHA256).Hash)

& .\tools\finish-package.ps1
if (-not $?) { throw 'finish-package.ps1 failed.' }

if ($ProtectPortable) {
    Write-Warning 'ProtectPortable was requested, but VMProtect native protection is disabled for .NET single-file binaries.'
}

if ($Upload) {
    if (-not $Token) {
        throw 'Admin token missing: set $env:ASTOLFO_ADMIN_TOKEN or pass -Token.'
    }

    $staging = Join-Path (Get-Location) 'build\release-staging'
    $decompiler = Join-Path $payload 'decompiler.exe'
    $decompilerArchive = Join-Path $staging 'decompiler.exe.zip'
    if ([IO.File]::Exists($decompilerArchive)) { [IO.File]::Delete($decompilerArchive) }
    Compress-Archive -LiteralPath $decompiler -DestinationPath $decompilerArchive -CompressionLevel Optimal
    if ((Get-Item -LiteralPath $decompilerArchive).Length -gt 8MB) {
        throw 'Compressed decompiler exceeds the site limit.'
    }

    & .\tools\upload-module.ps1 -Path $protectedModule -Name 'Astolfo Module.dll' `
        -Token $Token -Base $Base -Project $Project
    if (-not $?) { throw 'Module upload failed.' }
    & .\tools\upload-module.ps1 -Path $decompilerArchive -Name 'decompiler.exe.zip' `
        -Token $Token -Base $Base -Project $Project
    if (-not $?) { throw 'Decompiler upload failed.' }
    & .\tools\upload-module.ps1 -Path 'Host\ManualMapper.exe' -Name 'ManualMapper.exe' `
        -Token $Token -Base $Base -Project $Project
    if (-not $?) { throw 'ManualMapper upload failed.' }
    Write-Host "Published protected runtime artifacts to project '$Project'."
}

Write-Host 'User-facing artifact: dist\Astolfo.exe'
Write-Host 'Keep the temporary protected inputs under:' $tempRoot
