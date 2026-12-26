#Requires -Version 5.1
<#
.SYNOPSIS
    Reproduces the "inject in the menu, then join a place" crash N times.

.DESCRIPTION
    Each run starts the player at the lua-app home, injects the module with
    ManualMapper, joins a place through the roblox:// deeplink (the same process
    handles it, exactly like clicking Play), waits, then records whether the
    client survived.

    The module reads its init knobs from %LOCALAPPDATA%\Astolfo when it is
    injected, so every run sets them first (tools\init-knobs.ps1).

.PARAMETER Runs
    How many times to repeat the scenario.

.PARAMETER Stage
    Environment build stage passed to init-knobs.ps1 (1..6).

.PARAMETER DelayMs
    Delay after the place id appears, passed to init-knobs.ps1.

.PARAMETER PlaceId
    Place to join. Default 5424130515.

.PARAMETER WaitSeconds
    Observation time after the deeplink. Default 45.

.EXAMPLE
    .\join-crash-test.ps1 -Runs 3 -Stage 6 -DelayMs 0
#>
[CmdletBinding()]
param(
    [int]$Runs = 3,
    [ValidateRange(1, 6)][int]$Stage = 6,
    [ValidateRange(0, 600000)][int]$DelayMs = 0,
    [long]$PlaceId = 5424130515,
    [int]$WaitSeconds = 45
)

$ErrorActionPreference = 'Stop'

# The agent shell exports http_proxy/https_proxy; a client that inherits them
# joins through a dead local proxy and dies with error 256 before CreatePlayer.
foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')
{
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $env:LOCALAPPDATA 'Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe'
$mapper = Join-Path $root 'Host\bin\Release\net8.0-windows\ManualMapper.exe'
$module = Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll'
$astolfo = Join-Path $env:LOCALAPPDATA 'Astolfo'
$log = Join-Path $astolfo 'Logs.log'
$robloxLogs = Join-Path $env:LOCALAPPDATA 'Roblox\logs'

function Get-ClientLog([datetime]$Since)
{
    # Corestrap writes a ~1 KB "Player_*" stub for every deeplink before it
    # hands the URI over, so only full logs count here.
    Get-ChildItem $robloxLogs -Filter '0.750*_Player_*.log' |
        Where-Object { $_.LastWriteTime -ge $Since -and $_.Length -gt 4096 } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
}

function Join-Place([long]$Id, [datetime]$Since)
{
    # A deeplink that arrives while the home app is still booting is dropped
    # with "Unsafe call with no engine context", and Corestrap itself can spend
    # ~30 s on its connectivity checks before it hands the URI over, so give
    # each attempt time to land instead of firing several at once.
    for ($attempt = 1; $attempt -le 3; $attempt++)
    {
        Start-Process ("roblox://experiences/start?placeId=" + $Id)
        $until = (Get-Date).AddSeconds(45)
        while ((Get-Date) -lt $until)
        {
            Start-Sleep -Seconds 1
            $file = Get-ClientLog $Since
            if ($file -and (Select-String -LiteralPath $file.FullName -SimpleMatch 'Joining game' -Quiet))
            {
                Write-Host ("deeplink attempt ${attempt}: join started")
                return $true
            }
        }
        Write-Host ("deeplink attempt ${attempt}: no join in 45 s")
    }
    return $false
}

foreach ($path in @($exe, $mapper, $module))
{
    if (-not (Test-Path -LiteralPath $path)) { throw "missing $path" }
}

function Wait-Player([int]$Seconds = 60)
{
    $deadline = (Get-Date).AddSeconds($Seconds)
    while ((Get-Date) -lt $deadline)
    {
        $p = Get-Process RobloxPlayerBeta -EA SilentlyContinue | Select-Object -First 1
        if ($p) { return $p }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

$results = @()
for ($run = 1; $run -le $Runs; $run++)
{
    Write-Host ''
    Write-Host "=== run $run/$Runs (stage $Stage, delay $DelayMs ms, place $PlaceId) ==="

    $startedAt = (Get-Date).AddSeconds(-5)
    Get-Process RobloxPlayerBeta -EA SilentlyContinue | Stop-Process -Force
    Start-Sleep -Seconds 3

    & powershell -NoProfile -ExecutionPolicy Bypass -File (Join-Path $PSScriptRoot 'init-knobs.ps1') -Stage $Stage -DelayMs $DelayMs | Out-Host

    Start-Process $exe
    $player = Wait-Player
    if (-not $player) { throw 'client did not start' }
    $pid2 = $player.Id
    Write-Host ("client pid=" + $pid2)

    Start-Sleep -Seconds 35
    & $mapper $module --pid $pid2 | Out-Host
    Write-Host ('inject exit=' + $LASTEXITCODE)
    Start-Sleep -Seconds 3

    if (-not (Join-Place $PlaceId $startedAt)) { Write-Host 'join never started' }
    Start-Sleep -Seconds $WaitSeconds

    $alive = [bool](Get-Process -Id $pid2 -EA SilentlyContinue)
    $veh = Get-ChildItem (Join-Path $astolfo 'Crashlogs') -Filter ("Veh_$pid2.log") -EA SilentlyContinue
    $session = @()
    if (Test-Path -LiteralPath $log)
    {
        $lines = Get-Content -LiteralPath $log
        $start = ($lines | Select-String -SimpleMatch ("PID=" + $pid2) | Select-Object -First 1).LineNumber
        if ($start) { $session = $lines[($start - 1)..($lines.Count - 1)] }
    }
    $initialized = @($session | Select-String -SimpleMatch 'Execution initialized').Count
    $banner = @()
    $recent = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Roblox\logs') -Filter '0.750*.log' |
        Where-Object { $_.LastWriteTime -gt $startedAt }
    foreach ($candidate in $recent)
    {
        $banner += Select-String -Path $candidate.FullName -Pattern '=== Astolfo Hook' -EA SilentlyContinue
    }

    $row = [pscustomobject]@{
        Run = $run
        Pid = $pid2
        Alive = $alive
        Init = $initialized -gt 0
        Banner = $banner.Count -gt 0
        Veh = if ($veh) { $veh.Length } else { 0 }
    }
    $results += $row
    $row | Format-Table -AutoSize | Out-Host
}

Write-Host ''
Write-Host '=== summary ==='
$results | Format-Table -AutoSize | Out-Host
$crashes = @($results | Where-Object { -not $_.Alive }).Count
Write-Host ("crashes: $crashes / $Runs")
exit ([int]($crashes -gt 0))
