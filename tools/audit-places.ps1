#Requires -Version 5.1
<#
.SYNOPSIS
    Runs place-audit.ps1 over several places, retrying a place whose join was
    rejected by Roblox.

.PARAMETER Places
    Place ids to audit.

.PARAMETER Baseline
    Join without the module instead of injecting it.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)][long[]]$Places,
    [int]$Seconds = 35,
    [int]$Rounds = 2,
    [switch]$Baseline
)

$ErrorActionPreference = 'Stop'

foreach ($place in $Places)
{
    $done = $false
    for ($round = 1; $round -le $Rounds -and -not $done; $round++)
    {
        Write-Host ('### place ' + $place + ' round ' + $round + ' baseline=' + [bool]$Baseline)
        & (Join-Path $PSScriptRoot 'place-audit.ps1') -PlaceId $place -Inject:(-not $Baseline) -Seconds $Seconds
        if ($LASTEXITCODE -eq 0) { $done = $true; continue }
        Write-Host ('place ' + $place + ' round ' + $round + ' did not join (exit ' + $LASTEXITCODE + ')')
        Get-Process RobloxPlayerBeta -ErrorAction SilentlyContinue | Stop-Process -Force
        Start-Sleep -Seconds 5
    }
    if (-not $done) { Write-Host ('### place ' + $place + ' gave up') }
}
