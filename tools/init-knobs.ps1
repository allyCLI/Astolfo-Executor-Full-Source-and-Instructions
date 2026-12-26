#Requires -Version 5.1
<#
.SYNOPSIS
    Prepares the environment-install knobs that the injected module reads on load.

.DESCRIPTION
    The module installs its Luau environment as soon as the DataModel reports a
    place id, which happens while Roblox is still building the join. Two knobs
    let one build bisect that crash without recompiling:

      init-stage     1..4 = plain environment (no hooks, no fastpath clearing)
                     5    = also clear the game tag fastpaths
                     6    = also install the game metatable hooks (default)

      init-delay-ms  wait this long after the place id appears before installing
                     anything (0 = install immediately, the default)

    Both are read from %LOCALAPPDATA%\Astolfo\* when the module starts, so set
    them before pressing "Load Astolfo Module.dll". A running Roblox keeps the
    values it started with.

.PARAMETER Stage
    Environment build stage, 1..6. Default 6 (produces a normal build).

.PARAMETER DelayMs
    Milliseconds to defer the install after a place id is seen. Default 0.

.PARAMETER Clear
    Deletes both knob files, returning to the compiled defaults (stage 6, delay 0).

.EXAMPLE
    .\init-knobs.ps1 -Stage 6 -DelayMs 15000

.EXAMPLE
    .\init-knobs.ps1 -Clear
#>
[CmdletBinding(DefaultParameterSetName = 'Set')]
param(
    [Parameter(ParameterSetName = 'Set')]
    [ValidateRange(1, 6)]
    [int]$Stage = 6,

    [Parameter(ParameterSetName = 'Set')]
    [ValidateRange(0, 600000)]
    [int]$DelayMs = 0,

    [Parameter(ParameterSetName = 'Clear')]
    [switch]$Clear
)

$ErrorActionPreference = 'Stop'

$dir = Join-Path $env:LOCALAPPDATA 'Astolfo'
$stagePath = Join-Path $dir 'init-stage'
$delayPath = Join-Path $dir 'init-delay-ms'

if ($Clear)
{
    foreach ($path in @($stagePath, $delayPath))
    {
        if (Test-Path -LiteralPath $path)
        {
            Remove-Item -LiteralPath $path -Force
            Write-Host "removed $path"
        }
    }
    Write-Host 'init knobs: compiled defaults (stage 6, delay 0)'
    exit 0
}

New-Item -ItemType Directory -Force -Path $dir | Out-Null
Set-Content -LiteralPath $stagePath -Value $Stage -Encoding ascii

if ($DelayMs -gt 0)
{
    Set-Content -LiteralPath $delayPath -Value $DelayMs -Encoding ascii
    Write-Host "init knobs: stage $Stage, delay $DelayMs ms"
}
else
{
    if (Test-Path -LiteralPath $delayPath)
    {
        Remove-Item -LiteralPath $delayPath -Force
    }
    Write-Host "init knobs: stage $Stage, no delay"
}

Write-Host 'Restart Roblox or reinject so the module picks the values up.'
