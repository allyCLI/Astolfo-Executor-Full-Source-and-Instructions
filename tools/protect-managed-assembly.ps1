[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$VmProtectCon,
    [Parameter(Mandatory = $true)]
    [string]$InputAssembly,
    [Parameter(Mandatory = $true)]
    [string]$OutputAssembly,
    [string]$Profile = 'tools\vmprotect\Astolfo.ManagedPack.vmp'
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $VmProtectCon -PathType Leaf)) {
    throw "VMProtect console binary not found: $VmProtectCon"
}
if (-not (Test-Path -LiteralPath $InputAssembly -PathType Leaf)) {
    throw "Managed assembly not found: $InputAssembly"
}
if (-not (Test-Path -LiteralPath $Profile -PathType Leaf)) {
    throw "Managed VMProtect profile not found: $Profile"
}

$directory = Split-Path -Parent ([IO.Path]::GetFullPath($OutputAssembly))
New-Item -ItemType Directory -Force -Path $directory | Out-Null
& $VmProtectCon $InputAssembly $OutputAssembly -pf (Resolve-Path -LiteralPath $Profile).Path
if ($LASTEXITCODE -ne 0 -or -not (Test-Path -LiteralPath $OutputAssembly -PathType Leaf)) {
    throw "VMProtect failed for managed assembly: $InputAssembly"
}

try {
    $assembly = [Reflection.AssemblyName]::GetAssemblyName((Resolve-Path -LiteralPath $OutputAssembly).Path)
    Write-Output ("protected {0}: {1} bytes, assembly={2}" -f
        (Split-Path -Leaf $InputAssembly),
        (Get-Item -LiteralPath $OutputAssembly).Length,
        $assembly.Name)
} catch {
    throw "VMProtect output is not a valid managed assembly: $($_.Exception.Message)"
}
