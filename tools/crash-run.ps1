#Requires -Version 5.1
<#
.SYNOPSIS
    One automated crash-test run: fresh Roblox client, module injected during the
    join, then a watch loop that records whether the client survived.

.DESCRIPTION
    Sets the module's init knobs, launches the Bloxstrap 0.750 client straight
    into a place, manual-maps the module into the new process a moment later and
    polls the process until it either dies or the watch window expires. Everything
    is written under %TEMP%\opencode\crash-runs\<stamp>-<label>.
#>
[CmdletBinding()]
param(
    [ValidateRange(1, 6)][int]$Stage = 6,
    [ValidateRange(0, 600000)][int]$DelayMs = 0,
    [long]$Place = 5424130515,
    [ValidateRange(10, 600)][int]$WatchSeconds = 60,
    [ValidateRange(10, 120)][int]$StartTimeoutSeconds = 60,
    [switch]$KeepExisting,
    [string]$Label = 'run'
)

$ErrorActionPreference = 'Stop'

$root = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$module = Join-Path $env:LOCALAPPDATA 'Astolfo\Astolfo Module.dll'
$mapper = Join-Path $root 'Host\bin\Release\net8.0-windows\ManualMapper.exe'
$moduleLog = Join-Path $env:LOCALAPPDATA 'Astolfo\Logs.log'
$crashLogs = Join-Path $env:LOCALAPPDATA 'Astolfo\Crashlogs'
$robloxLogs = Join-Path $env:LOCALAPPDATA 'Roblox\logs'
$reportsDir = Join-Path $robloxLogs 'crashes\reports'
$knobDir = Join-Path $env:LOCALAPPDATA 'Astolfo'

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$outDir = Join-Path (Join-Path $env:TEMP 'opencode\crash-runs') "$stamp-$Label"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

function Write-Run($message)
{
    $line = '[' + (Get-Date -Format 'HH:mm:ss.fff') + '] ' + $message
    Write-Host $line
    Add-Content -LiteralPath (Join-Path $outDir 'run.log') -Value $line
}

if (-not (Test-Path -LiteralPath $module)) { throw "module missing: $module" }
if (-not (Test-Path -LiteralPath $mapper)) { throw "mapper missing: $mapper" }

$moduleHash = (Get-FileHash -LiteralPath $module -Algorithm SHA256).Hash
Write-Run "module=$module size=$((Get-Item -LiteralPath $module).Length) sha256=$moduleHash"
Write-Run "stage=$Stage delay=${DelayMs}ms place=$Place label=$Label"

# --- snapshot the fingerprint of everything we later diff -------------------
$logBefore = 0
if (Test-Path -LiteralPath $moduleLog) { $logBefore = (Get-Content -LiteralPath $moduleLog).Count }
$reportsBefore = @(Get-ChildItem -LiteralPath $reportsDir -Directory -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name)
$vehBefore = @(Get-ChildItem -LiteralPath $crashLogs -Filter 'Veh_*.log' -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Name)
$oldPids = @(Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Id)

if (-not $KeepExisting)
{
    Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | ForEach-Object {
        Write-Run "closing existing client pid=$($_.Id)"
        try { Stop-Process -Id $_.Id -Force -ErrorAction Stop } catch { Write-Run "close failed: $($_.Exception.Message)" }
    }
    Start-Sleep -Seconds 2
}

# --- knobs the module reads on load ---------------------------------------
Set-Content -LiteralPath (Join-Path $knobDir 'init-stage') -Value $Stage -Encoding ascii
if ($DelayMs -gt 0) { Set-Content -LiteralPath (Join-Path $knobDir 'init-delay-ms') -Value $DelayMs -Encoding ascii }
else
{
    $delayPath = Join-Path $knobDir 'init-delay-ms'
    if (Test-Path -LiteralPath $delayPath) { Remove-Item -LiteralPath $delayPath -Force }
}

# --- launch straight into the place ---------------------------------------
$launchAt = Get-Date
Start-Process "roblox://experiences/start?placeId=$Place"
Write-Run "launched roblox://experiences/start?placeId=$Place"

$pid_ = 0
$proc = $null
$deadline = (Get-Date).AddSeconds($StartTimeoutSeconds)
while ((Get-Date) -lt $deadline)
{
    $candidate = Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue |
        Where-Object { $oldPids -notcontains $_.Id } |
        Sort-Object StartTime -Descending | Select-Object -First 1
    if ($candidate)
    {
        $pid_ = $candidate.Id
        $proc = $candidate
        break
    }
    Start-Sleep -Milliseconds 150
}

if (-not $proc)
{
    Write-Run 'FAILED: no new RobloxPlayerBeta process appeared'
    exit 2
}

$launchMs = [int]((Get-Date) - $launchAt).TotalMilliseconds
Write-Run "client pid=$pid_ started=$($proc.StartTime.ToString('HH:mm:ss.fff')) after=${launchMs}ms"

# Inject immediately: the module initializes when the place id shows up, which
# is exactly the window we are bisecting.
$injectAt = Get-Date
$injectOut = & $mapper $module --pid $pid_ 2>&1 | Out-String
$injectCode = $LASTEXITCODE
$injectMs = [int]((Get-Date) - $injectAt).TotalMilliseconds
Write-Run "inject exit=$injectCode time=${injectMs}ms output=$($injectOut.Trim())"
$injectOut | Set-Content -LiteralPath (Join-Path $outDir 'mapper.out') -Encoding utf8

# --- watch -----------------------------------------------------------------
$watchAt = Get-Date
$diedAt = $null
$deadline = $watchAt.AddSeconds($WatchSeconds)
while ((Get-Date) -lt $deadline)
{
    $live = Get-Process -Id $pid_ -ErrorAction SilentlyContinue
    if (-not $live)
    {
        $diedAt = Get-Date
        break
    }
    Start-Sleep -Milliseconds 250
}
$watchEnd = if ($diedAt) { $diedAt } else { Get-Date }
$watchMs = [int]($watchEnd - $watchAt).TotalMilliseconds
$survived = $null -eq $diedAt

if ($survived) { Write-Run "client alive after ${WatchSeconds}s" }
else
{
    $diedAfterInjectMs = [int]($diedAt - $injectAt).TotalMilliseconds
    Write-Run "client exited after ${watchMs}ms (${diedAfterInjectMs}ms after inject)"
}

# --- collect module log ----------------------------------------------------
$logLines = @()
if (Test-Path -LiteralPath $moduleLog) { $logLines = Get-Content -LiteralPath $moduleLog }
$newLines = @()
if ($logLines.Count -gt $logBefore) { $newLines = $logLines[$logBefore..($logLines.Count - 1)] }
$newLines | Set-Content -LiteralPath (Join-Path $outDir 'module.log') -Encoding utf8

$knobLine = $newLines | Where-Object { $_ -match 'init knobs:' } | Select-Object -Last 1
$initLine = $newLines | Where-Object { $_ -match 'initalizeEnvironment stage=' } | Select-Object -Last 1
$stepLines = @($newLines | Where-Object { $_ -match '\[EnvStep\]' })
$lastStep = $stepLines | Select-Object -Last 1
$initDone = @($newLines | Where-Object { $_ -match 'Execution initialized' }).Count -gt 0
$licenseLine = $newLines | Where-Object { $_ -match 'license (accepted|rejected)' } | Select-Object -Last 1

$newVeh = @(Get-ChildItem -LiteralPath $crashLogs -Filter 'Veh_*.log' -ErrorAction SilentlyContinue |
    Where-Object { $vehBefore -notcontains $_.Name } | Select-Object -ExpandProperty Name)
$newReports = @(Get-ChildItem -LiteralPath $reportsDir -Directory -ErrorAction SilentlyContinue |
    Where-Object { $reportsBefore -notcontains $_.Name } | Select-Object -ExpandProperty Name)

Write-Run "license: $($licenseLine -replace '^\[[^\]]+\]\s*', '')"
Write-Run "knobs:   $($knobLine -replace '^\[[^\]]+\]\s*', '')"
Write-Run "init:    $($initLine -replace '^\[[^\]]+\]\s*', '')"
Write-Run "last step: $($lastStep -replace '^\[[^\]]+\]\s*', '')"
Write-Run "init done: $initDone"
Write-Run "new crash reports: $($newReports.Count) $($newReports -join ',')"
Write-Run "new veh logs: $($newVeh.Count) $($newVeh -join ',')"

$result = [ordered]@{
    label       = $Label
    stage       = $Stage
    delayMs     = $DelayMs
    place       = $Place
    pid         = $pid_
    moduleHash  = $moduleHash
    injectCode  = $injectCode
    injectMs    = $injectMs
    injectOut   = $injectOut.Trim()
    survived    = $survived
    diedAfterMs = if ($survived) { $null } else { [int]($diedAt - $injectAt).TotalMilliseconds }
    initLine    = $initLine
    lastStep    = $lastStep
    newReports  = $newReports
    newVeh      = $newVeh
}
$result | ConvertTo-Json -Depth 5 | Set-Content -LiteralPath (Join-Path $outDir 'result.json') -Encoding utf8

Write-Host ''
Write-Run ('SUMMARY ' + ($result | ConvertTo-Json -Depth 5 -Compress))
Write-Run "artifacts: $outDir"
