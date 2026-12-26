#Requires -Version 5.1
<#
.SYNOPSIS
    Joins one place with or without the module and reports the CreatorError
    lines the client logged after the join.

.DESCRIPTION
    The module used to break yielding namecalls for every game script, which
    surfaced as "table expected, got Instance" style CreatorError lines. This
    script is the A/B harness: run it with -Inject and without it for the same
    place and compare the grouped error lists.

.PARAMETER PlaceId
    Place to join.

.PARAMETER Inject
    Manual-map the module before the deeplink.

.PARAMETER Seconds
    Quiet observation time after "Replicator created".

.PARAMETER Attempts
    Deeplink attempts, 45 s of quiet time each (the client retries CreatePlayer
    about 12 s after the first attempt).
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][long]$PlaceId,
    [switch]$Inject,
    [int]$Seconds = 35,
    [int]$Attempts = 4,
    [string]$ProxyUrl = '',
    [string]$ModulePath = (Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll'),
    [switch]$JoinFirst,
    [switch]$KeepClient
)

$ErrorActionPreference = 'Stop'

foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY')
{
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

# The direct route to clientsettingscdn.roblox.com is currently timing out on
# this machine while the local forward proxy still reaches it. Without the
# critical settings the client starter exits before it can join anything, so
# tests pass the working proxy explicitly.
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
$logDir = Join-Path $env:LOCALAPPDATA 'Roblox\logs'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'

function Newest-Log([datetime]$Since)
{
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

Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 3

$moduleBefore = 0
if (Test-Path $moduleLog)
{
    $moduleBefore = @(Get-Content -LiteralPath $moduleLog).Count
}

$started = Get-Date
if ($JoinFirst)
{
    # Opening a place through the roblox:// protocol handler while the home app
    # is already running ends in "Deeplinking NoReload!" and nothing happens on
    # this machine. Passing the URL as the process argument joins directly and
    # reliably, so the production flow (join, then inject) uses that.
    Start-Process -FilePath $exe -ArgumentList ('roblox://experiences/start?placeId=' + $PlaceId)
}
else
{
    Start-Process $exe
}
$deadline = (Get-Date).AddSeconds(90)
$player = $null
while ((Get-Date) -lt $deadline)
{
    $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue |
        Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if ($player) { break }
    Start-Sleep -Milliseconds 400
}
if (-not $player) { throw 'client did not start' }
Write-Host ('place=' + $PlaceId + ' pid=' + $player.Id + ' inject=' + [bool]$Inject + ' joinFirst=' + [bool]$JoinFirst)

$file = $null
$joined = $false
if ($JoinFirst)
{
    # Each attempt is a fresh client: the first join is regularly rejected with
    # "Cannot construct player information to send to server CreatePlayer", and
    # that client never retries on its own.
    for ($attempt = 1; $attempt -le $Attempts -and -not $joined; $attempt++)
    {
        if ($attempt -gt 1)
        {
            Get-Process -Id $player.Id -ErrorAction SilentlyContinue | Stop-Process -Force
            Start-Sleep -Seconds 3
            $started = Get-Date
            $file = $null
            Start-Process -FilePath $exe -ArgumentList ('roblox://experiences/start?placeId=' + $PlaceId)
            $windowDeadline = (Get-Date).AddSeconds(90)
            while ((Get-Date) -lt $windowDeadline)
            {
                $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue |
                    Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
                if ($player) { break }
                Start-Sleep -Milliseconds 400
            }
            if (-not $player) { break }
        }

        $waitUntil = (Get-Date).AddSeconds(120)
        while ((Get-Date) -lt $waitUntil)
        {
            Start-Sleep -Seconds 2
            $file = Newest-Log $started
            if ($file)
            {
                $lines = Read-Log $file
                if ($lines | Select-String -SimpleMatch 'Replicator created' -Quiet) { $joined = $true; break }
                if ($lines | Select-String -Pattern 'Cannot construct player information|Client:Disconnect' -Quiet) { break }
            }
            if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) { break }
        }
        Write-Host ('joinFirst attempt=' + $attempt + ' joined=' + $joined + ' pid=' + $player.Id)
    }
}

if (-not $joined -and $JoinFirst)
{
    Write-Host ('joined=False alive=' + [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue))
    if (-not $KeepClient) { Get-Process -Id $player.Id -ErrorAction SilentlyContinue | Stop-Process -Force }
    exit 2
}

$observeFrom = 0
if ($Inject)
{
    Start-Sleep -Seconds 4
    & $mapper $ModulePath --pid $player.Id | Out-Host
    Write-Host ('inject exit=' + $LASTEXITCODE)
    Start-Sleep -Seconds 18
    if ($file) { $observeFrom = @(Read-Log $file).Count }
}
else
{
    Start-Sleep -Seconds 18
}

for ($attempt = 1; $attempt -le $Attempts -and -not $joined -and -not $JoinFirst; $attempt++)
{
    Start-Process ("roblox://experiences/start?placeId=" + $PlaceId)
    $state = 'none'
    $waitUntil = (Get-Date).AddSeconds(45)
    while ((Get-Date) -lt $waitUntil)
    {
        Start-Sleep -Milliseconds 500
        $file = Newest-Log $started
        if ($file)
        {
            $lines = Read-Log $file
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
    Write-Host ('deeplink ' + $attempt + ' state=' + $state)
    if ($state -eq 'dead') { break }
}

$alive = [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue)
Write-Host ('joined=' + $joined + ' alive=' + $alive)
if (-not $joined) { exit 2 }

$signal = $null
$signalLine = $null
if (Test-Path $moduleLog)
{
    $module = @(Get-Content -LiteralPath $moduleLog)
    $signalLine = ($module | Select-String -SimpleMatch ('heartbeat execution pump armed') | Select-Object -Last 1)
    if ($signalLine -and $signalLine.LineNumber -gt $moduleBefore) { $signal = $signalLine.LineNumber }
}

Start-Sleep -Seconds $Seconds
if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue))
{
    Write-Host 'client died during observation'
    exit 3
}

# Only lines produced after the join count. The log timestamp starts with an
# ISO string, so matching the "Replicator created" moment is exact enough.
$lines = Read-Log $file
$joinIndex = 0
for ($i = 0; $i -lt $lines.Count; $i++)
{
    if ($lines[$i] -like '*Replicator created*') { $joinIndex = $i; break }
}
$startIndex = $joinIndex
if ($Inject -and $observeFrom -gt $startIndex) { $startIndex = $observeFrom }
if ($startIndex -lt 0) { $startIndex = 0 }
$tail = $lines[$startIndex..($lines.Count - 1)]
if ($Inject) { Write-Host ('counting CreatorError from line ' + $startIndex + ' of ' + $lines.Count) }

$errors = @($tail | Select-String -SimpleMatch '[FLog::CreatorError]' | ForEach-Object { $_.Line })
Write-Host ('creatorErrors=' + $errors.Count)

$groups = @{}
foreach ($line in $errors)
{
    $text = $line
    $marker = '[FLog::CreatorError] '
    $at = $text.IndexOf($marker)
    if ($at -ge 0) { $text = $text.Substring($at + $marker.Length) }
    $text = $text -replace '0x[0-9a-fA-F]+', '0xX'
    $text = $text -replace '\d+', '#'
    if ($text.Length -gt 200) { $text = $text.Substring(0, 200) }
    if (-not $groups.ContainsKey($text)) { $groups[$text] = 0 }
    $groups[$text] = $groups[$text] + 1
}

foreach ($key in ($groups.Keys | Sort-Object))
{
    Write-Host ('  x' + $groups[$key] + ' ' + $key)
}

Write-Host ('log=' + $file.FullName)
if ($signal) { Write-Host 'moduleSignal=yes' } else { Write-Host 'moduleSignal=no' }

if (-not $KeepClient)
{
    Get-Process -Id $player.Id -ErrorAction SilentlyContinue | Stop-Process -Force
}

exit 0
