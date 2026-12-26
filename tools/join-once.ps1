#Requires -Version 5.1
<#
.SYNOPSIS
    One reproducible "start client -> optional inject -> join a place" run.

.DESCRIPTION
    Starts the Bloxstrap 0.750 client, optionally manual-maps the module, then
    opens the place through the roblox:// deeplink and reports what the client
    actually did.

    Two things used to make earlier runs look random:

      * the agent shell exports http_proxy/https_proxy, and the client inherits
        them, so Roblox joined through a dead local proxy ("CONNECT tunnel
        failed, response 503", "Cannot construct player information", error 256).
        The proxy variables are removed for the child process here.

      * a deeplink sent while the home app is still booting is dropped. The
        script retries the deeplink until the client log shows "Joining game".

.PARAMETER Inject
    Inject the module before the deeplink (reproduces "inject in the menu, then
    join").

.PARAMETER InjectDelay
    Seconds to wait after the client process appears before injecting.

.PARAMETER HomeWait
    Seconds to wait after the client process appears before the first deeplink.

.PARAMETER WatchSeconds
    Observation time after "Joining game" is seen.
#>
[CmdletBinding()]
param(
    [long]$PlaceId = 5424130515,
    [switch]$Inject,
    [int]$InjectDelay = 18,
    [int]$HomeWait = 25,
    [int]$WatchSeconds = 45,
    [string]$ModulePath = (Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll')
)

$ErrorActionPreference = 'Stop'

# Never let the agent's proxy reach Roblox: joins fail with error 256 through it.
foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')
{
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

$exe = Join-Path $env:LOCALAPPDATA 'Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe'
$mapper = Join-Path $PSScriptRoot '..\Host\bin\Release\net8.0-windows\ManualMapper.exe'
$logDir = Join-Path $env:LOCALAPPDATA 'Roblox\logs'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'

function Newest-Log([datetime]$Since)
{
    # The deeplink goes through Corestrap.exe, which writes its own ~1 KB
    # "Player_*" stub log before handing the URI to the real client. Only the
    # client log has the join lines, so ignore the stubs.
    Get-ChildItem $logDir -Filter '0.750*_Player_*.log' |
        Where-Object { $_.LastWriteTime -ge $Since -and $_.Length -gt 4096 } |
        Sort-Object LastWriteTime -Descending |
        Select-Object -First 1
}

function Read-Log($File)
{
    if (-not $File) { return @() }
    try { return @(Get-Content -LiteralPath $File.FullName -ErrorAction Stop) } catch { return @() }
}

$started = Get-Date
Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 3

Start-Process $exe
$deadline = (Get-Date).AddSeconds(60)
$player = $null
while ((Get-Date) -lt $deadline)
{
    $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($player) { break }
    Start-Sleep -Milliseconds 200
}
if (-not $player) { throw 'client did not start' }
Write-Host ("client pid=" + $player.Id)

if ($Inject)
{
    Start-Sleep -Seconds $InjectDelay
    & $mapper $ModulePath --pid $player.Id | Out-Host
    Write-Host ('inject exit=' + $LASTEXITCODE)
}
else
{
    Start-Sleep -Seconds $HomeWait
}

# Deeplink until the client says it is joining: a link opened while the home app
# is still booting is silently dropped.
$joined = $false
for ($attempt = 1; $attempt -le 5 -and -not $joined; $attempt++)
{
    Start-Process ("roblox://experiences/start?placeId=" + $PlaceId)
    $waitUntil = (Get-Date).AddSeconds(9)
    while ((Get-Date) -lt $waitUntil)
    {
        Start-Sleep -Milliseconds 500
        $file = Newest-Log $started
        $lines = Read-Log $file
        if ($lines | Select-String -SimpleMatch 'Joining game' -Quiet) { $joined = $true; break }
    }
    Write-Host ("deeplink attempt $attempt joined=$joined")
}

$file = Newest-Log $started
Write-Host ('client log: ' + $(if ($file) { $file.Name } else { '<none>' }))

if (-not $joined)
{
    Write-Host 'RESULT: deeplink never started a join'
    exit 2
}

$watchUntil = (Get-Date).AddSeconds($WatchSeconds)
$outcome = 'timeout'
while ((Get-Date) -lt $watchUntil)
{
    Start-Sleep -Seconds 1
    $lines = Read-Log $file
    if ($lines | Select-String -SimpleMatch 'Replicator created' -Quiet) { $outcome = 'joined'; break }
    if ($lines | Select-String -Pattern 'Cannot construct player information|Client:Disconnect|Session Transition FSM: Error' -Quiet)
    {
        $outcome = 'disconnected'
        break
    }
    if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) { $outcome = 'crashed'; break }
}

$alive = [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue)
Write-Host ("outcome=" + $outcome + ' alive=' + $alive)

$lines = Read-Log $file
$lines | Select-String -Pattern 'Joining game|Replicator created|Cannot construct|Disconnect|Session Transition|place ' |
    Select-Object -Last 8 | ForEach-Object { $_.Line.Trim() } | Out-Host

if (Test-Path $moduleLog)
{
    $module = Get-Content $moduleLog
    $start = ($module | Select-String -SimpleMatch ('PID=' + $player.Id) | Select-Object -First 1).LineNumber
    if ($start)
    {
        Write-Host '--- module log ---'
        $module[($start - 1)..($module.Count - 1)] | Where-Object { $_ -notmatch 'EnvStep' } |
            Select-Object -Last 14 | Out-Host
    }
}

Write-Host ('pid=' + $player.Id)
exit ([int]($outcome -ne 'joined'))
