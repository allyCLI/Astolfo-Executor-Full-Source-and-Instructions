#Requires -Version 5.1
<#
.SYNOPSIS
    One experiment run: start client, inject, join a place (with restarts), wait, optionally run a Lua file.
#>
[CmdletBinding()]
param(
    [int]$Stage = 6,
    [long]$PlaceId = 7041939546,
    [int]$Seconds = 35,
    [string]$ProbePath = '',
    [int]$Rounds = 4,
    [int]$HookMask = 7,
    [string]$MaskList = '',
    [string]$ProxyUrl = ''
)

$ErrorActionPreference = 'Stop'

foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')
{
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

# See place-audit.ps1: the direct route to the Roblox settings CDN times out on
# this machine, and the starter exits before creating a window without it.
if (-not [string]::IsNullOrWhiteSpace($ProxyUrl))
{
    $env:http_proxy = $ProxyUrl
    $env:https_proxy = $ProxyUrl
    $env:no_proxy = ''
    $env:HTTP_PROXY = $ProxyUrl
    $env:HTTPS_PROXY = $ProxyUrl
    $env:NO_PROXY = ''
}

$exe = Join-Path $env:LOCALAPPDATA 'Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe'
$mapper = Join-Path $PSScriptRoot '..\Host\bin\Release\net8.0-windows\ManualMapper.exe'
$module = Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'
$knob = Join-Path $env:LOCALAPPDATA 'Astolfo\init-stage'
$logDir = Join-Path $env:LOCALAPPDATA 'Roblox\logs'

Set-Content -LiteralPath $knob -Value ([string]$Stage) -Encoding ascii
Write-Host ("stage knob = " + $Stage)
Set-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'Astolfo\hook-mask') -Value ([string]$HookMask) -Encoding ascii
Write-Host ("hook mask = " + $HookMask)

$player = $null
$joined = $false
$file = $null

for ($round = 1; $round -le $Rounds -and -not $joined; $round++)
{
    if ($MaskList) {
        $maskArr = $MaskList.Split(',')
        $HookMask = [int]$maskArr[($round - 1) % $maskArr.Count]
        Set-Content -LiteralPath (Join-Path $env:LOCALAPPDATA 'Astolfo\hook-mask') -Value ([string]$HookMask) -Encoding ascii
    }
    Write-Host ("=== round $round (mask $HookMask) ===")
    Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Seconds 2
    $started = Get-Date
    Start-Process $exe
    $deadline = (Get-Date).AddSeconds(90)
    $player = $null
    while ((Get-Date) -lt $deadline)
    {
        $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
        if ($player) { break }
        Start-Sleep -Milliseconds 400
    }
    if (-not $player) { Write-Host 'client did not start'; continue }
    Write-Host ("client pid=" + $player.Id)

    Start-Sleep -Seconds 10
    & $mapper $module --pid $player.Id | Out-Host
    Write-Host ('inject exit=' + $LASTEXITCODE)
    Start-Sleep -Seconds 18

    # The client rejects the first CreatePlayer attempt and retries on its own
    # about 12 s later, so give each deeplink 45 s of quiet time instead of
    # re-issuing it every few seconds (a new deeplink restarts the FSM).
    for ($attempt = 1; $attempt -le 4 -and -not $joined; $attempt++)
    {
        Start-Process ("roblox://experiences/start?placeId=" + $PlaceId)
        $state = 'none'
        $waitUntil = (Get-Date).AddSeconds(45)
        while ((Get-Date) -lt $waitUntil)
        {
            Start-Sleep -Milliseconds 500
            $file = Get-ChildItem $logDir -Filter '*Player*.log' |
                Where-Object { $_.LastWriteTime -ge $started -and $_.Length -gt 4096 } |
                Sort-Object LastWriteTime -Descending | Select-Object -First 1
            if ($file) {
                $lines = @(Get-Content -LiteralPath $file.FullName -ErrorAction SilentlyContinue)
                if ($lines | Select-String -SimpleMatch 'Replicator created' -Quiet) { $joined = $true; break }
                if ($lines | Select-String -SimpleMatch 'Joining game' -Quiet)
                {
                    $state = 'joining'
                    if ($lines | Select-String -Pattern 'Cannot construct player information|Session Transition FSM: Error|Client:Disconnect' -Quiet)
                    {
                        $state = 'disconnected'
                    }
                }
            }
            if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) { $state = 'dead'; break }
        }
        Write-Host ("deeplink $attempt state=$state file=" + $(if ($file) { $file.Name } else { '<none>' }))
        if ($state -eq 'dead') { break }
    }
}

Write-Host ("joined=" + $joined)

if ($joined)
{
    $initDeadline = (Get-Date).AddSeconds(40)
    $inited = $false
    while ((Get-Date) -lt $initDeadline)
    {
        Start-Sleep -Milliseconds 500
        if (Test-Path $moduleLog) {
            $tail = Get-Content -LiteralPath $moduleLog | Select-Object -Last 60
            if ($tail | Select-String -SimpleMatch 'heartbeat execution pump armed' -Quiet) { $inited = $true; break }
        if ($tail | Select-String -SimpleMatch 'Bytecode loaded successfully' -Quiet) { $inited = $true; break }
        }
        if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) { break }
    }
    Write-Host ("inited=" + $inited)

    if ($ProbePath -and $inited)
    {
        & python (Join-Path $PSScriptRoot 'exec-probe.py') --pid $player.Id --wait 40 -f $ProbePath | Out-Host
    }

    Start-Sleep -Seconds $Seconds
}

$alive = $player -and [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue)
Write-Host ("alive=" + $alive + " after " + $Seconds + "s")

$newDumps = Get-ChildItem (Join-Path $logDir 'crashes\reports') -Filter '*.dmp' -ErrorAction SilentlyContinue |
    Where-Object { $_.LastWriteTime -ge $started } | Sort-Object LastWriteTime -Descending
if ($newDumps) {
    Write-Host ('new dumps: ' + (($newDumps | ForEach-Object { $_.Name + '@' + $_.LastWriteTime.ToString('HH:mm:ss') }) -join ', '))
}
if ($player) {
    $veh = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Astolfo\Crashlogs') -Filter ("Veh_" + $player.Id + ".log") -ErrorAction SilentlyContinue
    if ($veh) { Write-Host ('veh: ' + $veh.FullName) }
}

exit $(if ($joined -and $alive) { 0 } else { 1 })
