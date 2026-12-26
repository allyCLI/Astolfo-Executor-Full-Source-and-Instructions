# Reproduces the reporter's flow: inject into a client that is already inside a
# running game, instead of injecting in the menu and joining afterwards.
[CmdletBinding()]
param(
    [long]$PlaceId = 7041939546,
    [int]$WatchSeconds = 60,
    [int]$Attempts = 6,
    [string]$ModulePath = (Join-Path $PSScriptRoot '..\build\bin\x64\Release\Astolfo Module.dll')
)

$ErrorActionPreference = 'Stop'
foreach ($name in 'http_proxy', 'https_proxy', 'all_proxy', 'HTTP_PROXY', 'HTTPS_PROXY', 'ALL_PROXY') {
    Remove-Item -LiteralPath ("env:" + $name) -ErrorAction SilentlyContinue
}

$exe = Join-Path $env:LOCALAPPDATA 'Bloxstrap\Versions\version-70bb79661b974de9\RobloxPlayerBeta.exe'
$mapper = Join-Path $PSScriptRoot '..\Host\bin\Release\net8.0-windows\ManualMapper.exe'
$module = (Resolve-Path $ModulePath).Path
$logDir = Join-Path $env:LOCALAPPDATA 'Roblox\logs'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'

Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
Start-Sleep -Seconds 3
$started = Get-Date
Start-Process $exe

$player = $null
$deadline = (Get-Date).AddSeconds(90)
while ((Get-Date) -lt $deadline) {
    $player = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Where-Object { $_.MainWindowHandle -ne 0 } | Select-Object -First 1
    if ($player) { break }
    Start-Sleep -Milliseconds 400
}
if (-not $player) { throw 'client did not start' }
Write-Host ("client pid=" + $player.Id)

$joined = $false
for ($attempt = 1; $attempt -le $Attempts -and -not $joined; $attempt++) {
    Start-Process ("roblox://experiences/start?placeId=" + $PlaceId)
    $waitUntil = (Get-Date).AddSeconds(50)
    while ((Get-Date) -lt $waitUntil) {
        Start-Sleep -Milliseconds 500
        $file = Get-ChildItem $logDir -Filter '*Player*.log' |
            Where-Object { $_.LastWriteTime -ge $started -and $_.Length -gt 4096 } |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ($file) {
            $lines = @(Get-Content -LiteralPath $file.FullName -ErrorAction SilentlyContinue)
            if ($lines | Select-String -SimpleMatch 'Replicator created' -Quiet) { $joined = $true; break }
            if ($lines | Select-String -Pattern 'Cannot construct player information|Client:Disconnect' -Quiet) {
                Write-Host ("attempt ${attempt}: join rejected")
                break
            }
        }
        if (-not (Get-Process -Id $player.Id -ErrorAction SilentlyContinue)) { throw 'client died during join' }
    }
}
Write-Host ("joined=" + $joined)
if (-not $joined) { Write-Host 'no join, aborting'; exit 2 }

# The reporter injects while the game is live, so let the game run first.
Start-Sleep -Seconds 12
& $mapper $module --pid $player.Id | Out-Host
Write-Host ('inject exit=' + $LASTEXITCODE)

$logStart = (Get-Content $moduleLog).Count
Start-Sleep -Seconds $WatchSeconds

$alive = [bool](Get-Process -Id $player.Id -ErrorAction SilentlyContinue)
Write-Host ("alive=" + $alive + " after " + $WatchSeconds + "s")
Get-Content $moduleLog | Select-Object -Skip $logStart | Where-Object {
    $_ -match 'Session Start|init knobs|gate: game loaded|Luau flags|queued for the engine|deferred environment|initalizeEnvironment enter|Draining|Execution initialized|pump armed|memory exception|exception 0x|Veh'
} | ForEach-Object { $_ -replace '\s+', ' ' }
$veh = Get-ChildItem (Join-Path $env:LOCALAPPDATA 'Astolfo\Crashlogs') -Filter ("Veh_" + $player.Id + ".log") -ErrorAction SilentlyContinue
if ($veh) { Write-Host ('veh: ' + $veh.FullName) }
exit $(if ($alive) { 0 } else { 1 })
