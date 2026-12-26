#Requires -Version 5.1
<#
.SYNOPSIS
    Two-place stability test: join place A, then switch to place B in the same
    client and verify the environment re-initializes and the client survives.
#>
[CmdletBinding()]
param(
    [long]$PlaceA = 7041939546,
    [long]$PlaceB = 5424130515,
    [int]$Stage = 6,
    [int]$HookMask = 7,
    [int]$Seconds = 60,
    [string]$ProbePath = ''
)

$ErrorActionPreference = 'Stop'
foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY') {
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

$exe = Join-Path $env:LOCALAPPDATA 'Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe'
$mapper = Join-Path $PSScriptRoot '..\Host\bin\Release\net8.0-windows\ManualMapper.exe'
$module = Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'
$knob = Join-Path $env:LOCALAPPDATA 'Astolfo\init-stage'
$maskKnob = Join-Path $env:LOCALAPPDATA 'Astolfo\hook-mask'
$logDir = Join-Path $env:LOCALAPPDATA 'Roblox\logs'

Set-Content -LiteralPath $knob -Value ([string]$Stage) -Encoding ascii
Set-Content -LiteralPath $maskKnob -Value ([string]$HookMask) -Encoding ascii

function Wait-Join {
    param([int]$ProcessId, [long]$PlaceId, [datetime]$Since, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    $file = $null
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
        $file = Get-ChildItem $logDir -Filter '*Player*.log' |
            Where-Object { $_.LastWriteTime -ge $Since -and $_.Length -gt 4096 } |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if (-not $file) { continue }
        $lines = @(Get-Content -LiteralPath $file.FullName -ErrorAction SilentlyContinue)
        $joinLine = $lines | Select-String -SimpleMatch ("place " + $PlaceId) -Quiet
        if ($joinLine -and ($lines | Select-String -SimpleMatch 'Replicator created' -Quiet)) {
            return @{ ok = $true; file = $file.Name }
        }
        if (-not (Get-Process -Id $ProcessId -ErrorAction SilentlyContinue)) {
            return @{ ok = $false; state = 'dead'; file = $(if ($file) { $file.Name } else { '<none>' }) }
        }
    }
    return @{ ok = $false; state = 'timeout'; file = $(if ($file) { $file.Name } else { '<none>' }) }
}

function Module-LineCount {
    param([string]$Pattern)
    if (-not (Test-Path $moduleLog)) { return 0 }
    return @((Get-Content -LiteralPath $moduleLog | Select-String -SimpleMatch $Pattern)).Count
}

function Wait-ModuleLine {
    param([string]$Pattern, [int]$Baseline, [int]$TimeoutSec)
    $deadline = (Get-Date).AddSeconds($TimeoutSec)
    while ((Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 500
        if ((Module-LineCount $Pattern) -gt $Baseline) { return $true }
    }
    return $false
}

Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 2
$started = Get-Date
Start-Process $exe
$deadline = (Get-Date).AddSeconds(90)
$player = $null
while ((Get-Date) -lt $deadline) {
    $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if ($player) { break }
    Start-Sleep -Milliseconds 400
}
if (-not $player) { Write-Host 'client did not start'; exit 2 }
Write-Host ("client pid=" + $player.Id)

Start-Sleep -Seconds 10
& $mapper $module --pid $player.Id | Out-Host
Write-Host ('inject exit=' + $LASTEXITCODE)
Start-Sleep -Seconds 18

Start-Process ("roblox://experiences/start?placeId=" + $PlaceA)
$joinA = Wait-Join -ProcessId $player.Id -PlaceId $PlaceA -Since $started -TimeoutSec 90
Write-Host ("A place=" + $PlaceA + " joined=" + $joinA.ok + " state=" + $joinA.state + " file=" + $joinA.file)
if (-not $joinA.ok) {
    Write-Host ("client alive=" + [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue))
    exit 1
}

$initBaseline = Module-LineCount 'initalizeEnvironment'
$initedA = Wait-ModuleLine -Pattern 'initalizeEnvironment' -Baseline $initBaseline -TimeoutSec 40
Write-Host ("A inited=" + $initedA)
if (-not $initedA) {
    Write-Host ("client alive=" + [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue))
    exit 1
}

if ($ProbePath) {
    & python (Join-Path $PSScriptRoot 'exec-probe.py') --pid $player.Id --wait 20 -f $ProbePath | Out-Host
}

# Switch place in the same client.
$switchAt = Get-Date
$beforeSwitch = @(Get-Content -LiteralPath $moduleLog -ErrorAction SilentlyContinue).Count
$hookBaseline = Module-LineCount 'initialize_hooks'
Start-Process ("roblox://experiences/start?placeId=" + $PlaceB)
$joinB = Wait-Join -ProcessId $player.Id -PlaceId $PlaceB -Since $switchAt -TimeoutSec 120
Write-Host ("B place=" + $PlaceB + " joined=" + $joinB.ok + " state=" + $joinB.state + " file=" + $joinB.file)

$initedB = Wait-ModuleLine -Pattern 'initalizeEnvironment' -Baseline $initBaseline -TimeoutSec 60
Write-Host ("B inited=" + $initedB)

Start-Sleep -Seconds $Seconds
$alive = [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue)
Write-Host ("alive=" + $alive + " after " + $Seconds + "s in place B")

$newDumps = Get-ChildItem (Join-Path $logDir 'crashes\reports') -Filter '*.dmp' -ErrorAction SilentlyContinue |
    Where-Object { $_.LastWriteTime -ge $started } | Sort-Object LastWriteTime -Descending
if ($newDumps) {
    Write-Host ('new dumps: ' + (($newDumps | ForEach-Object { $_.Name + '@' + $_.LastWriteTime.ToString('HH:mm:ss') }) -join ', '))
}
$veh = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Astolfo\Crashlogs') -Filter ("Veh_" + $player.Id + ".log") -ErrorAction SilentlyContinue
if ($veh) { Write-Host ('veh: ' + $veh.FullName) }

exit $(if ($joinA.ok -and $initedA -and $joinB.ok -and $alive) { 0 } else { 1 })
