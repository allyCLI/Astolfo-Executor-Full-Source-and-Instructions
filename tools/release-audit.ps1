[CmdletBinding()]
param(
    [string]$InputDirectory = (Join-Path $env:TEMP 'astolfo-portable-payload'),
    [switch]$RequireAuthenticode,
    [switch]$RequireSignedManifest
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $InputDirectory -PathType Container)) {
    throw "Release directory not found: $InputDirectory"
}

$required = @('Astolfo.Core.exe', 'Astolfo Module.dll', 'Astolfo.Mcp.exe', 'ManualMapper.exe', 'decompiler.exe', 'puhh.dll', 'release-manifest.json')
foreach ($name in $required) {
    if (-not (Test-Path -LiteralPath (Join-Path $InputDirectory $name) -PathType Leaf)) {
        throw "Required release file is missing: $name"
    }
}
if (Test-Path -LiteralPath (Join-Path $InputDirectory 'Astolfo.Host.exe')) {
    throw 'Old internal host artifact name Astolfo.Host.exe is still present.'
}

$forbidden = @(Get-ChildItem -LiteralPath $InputDirectory -Recurse -File | Where-Object {
    $_.Extension -in '.pdb', '.map' -or $_.Name -eq 'dev.flag'
})
if ($forbidden) { throw ('Debug/development artifacts found: ' + ($forbidden.Name -join ', ')) }

$manifest = Get-Content -LiteralPath (Join-Path $InputDirectory 'release-manifest.json') -Raw | ConvertFrom-Json
$signed = -not [string]::IsNullOrWhiteSpace([string]$manifest.signature)
if ($RequireSignedManifest -and -not $signed) { throw 'Release manifest is unsigned.' }
$payloadBytes = [Convert]::FromBase64String([string]$manifest.payload)
$payload = [Text.Encoding]::UTF8.GetString($payloadBytes) | ConvertFrom-Json
foreach ($entry in @($payload.files)) {
    $path = Join-Path $InputDirectory ([string]$entry.path)
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) { throw "Manifest file missing: $($entry.path)" }
    $item = Get-Item -LiteralPath $path
    $actual = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash
    if ($item.Length -ne [int64]$entry.size -or $actual -ine [string]$entry.sha256) {
        throw "Manifest hash/size mismatch: $($entry.path)"
    }
}

$peFiles = @(Get-ChildItem -LiteralPath $InputDirectory -File | Where-Object Extension -in '.exe', '.dll')
foreach ($file in $peFiles) {
    $sig = Get-AuthenticodeSignature -LiteralPath $file.FullName
    $hasSignature = $null -ne $sig.SignerCertificate -and $sig.Status -ne 'NotSigned'
    if ($RequireAuthenticode -and -not $hasSignature) {
        throw "Authenticode signature missing: $($file.Name)"
    }
    $authStatus = if ($hasSignature) { [string]$sig.Status } else { 'unsigned' }
    Write-Output ("{0}: sha256={1} authenticode={2}" -f $file.Name, ((Get-FileHash $file.FullName -Algorithm SHA256).Hash), $authStatus)
}
Write-Output ("release audit passed: files={0} manifestSigned={1}" -f @($payload.files).Count, $signed)
