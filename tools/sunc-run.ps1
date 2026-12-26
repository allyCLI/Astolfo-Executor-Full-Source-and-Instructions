#Requires -Version 5.1
<#
.SYNOPSIS
    Start a fresh client, inject, join the sUNC place, launch the official runner
    and wait for sunc-done.txt / sunc-result.txt.
#>
[CmdletBinding()]
param(
    [long]$PlaceId = 90441122676618,
    [int]$HookMask = 7,
    [int]$Stage = 6,
    [int]$ResultTimeoutSec = 900,
    [string]$ProxyUrl = ''
)

$ErrorActionPreference = 'Stop'
# Match the module's workspace resolution: the portable launcher records the
# real folder in %APPDATA%\Astolfo\workspace-path.txt, and only a manual-map
# run without that pointer falls back to the app-data folder.
$workspace = Join-Path $env:APPDATA 'Astolfo\workspace'
$pointer = Join-Path $env:APPDATA 'Astolfo\workspace-path.txt'
if (Test-Path $pointer) {
    $configured = (Get-Content -LiteralPath $pointer -Encoding UTF8 -TotalCount 1)
    if ($configured) {
        $configured = $configured.Trim().Trim('"')
        if ($configured -and [System.IO.Path]::IsPathRooted($configured)) { $workspace = $configured }
    }
}
$doneFile = Join-Path $workspace 'sunc-done.txt'
$resultFile = Join-Path $workspace 'sunc-result.txt'

& powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'exp.ps1') `
    -Stage $Stage -HookMask $HookMask -PlaceId $PlaceId -Seconds 15 -Rounds 2 -ProxyUrl $ProxyUrl
if ($LASTEXITCODE -ne 0) {
    Write-Host 'exp.ps1 did not reach a live in-place client'
    exit 1
}

$player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue |
    Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
if (-not $player) {
    Write-Host 'no client process'
    exit 1
}
Write-Host ("sunc client pid=" + $player.Id)

Remove-Item -LiteralPath $doneFile, $resultFile -Force -ErrorAction SilentlyContinue

& python (Join-Path $PSScriptRoot 'exec-probe.py') --pid $player.Id --wait 20 `
    -f (Join-Path $PSScriptRoot '..\Host\ui\tests\sunc.lua') | Out-Host

$deadline = (Get-Date).AddSeconds($ResultTimeoutSec)
$done = $false
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    if (Test-Path $doneFile) { $done = $true; break }
    if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) {
        Write-Host 'client died during sUNC'
        break
    }
}

Write-Host ("sunc done=" + $done)
if (Test-Path $resultFile) {
    Get-Content -LiteralPath $resultFile -Encoding utf8 | Select-Object -First 40 | Out-Host
}
Write-Host ("client alive=" + [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue))
exit $(if ($done) { 0 } else { 1 })
