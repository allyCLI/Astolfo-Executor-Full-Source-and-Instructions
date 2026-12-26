# Publishes the portable launcher to the public GitHub update channel.
#
#   .\tools\publish-update.ps1 -Version 2026.12.16.1
#   .\tools\publish-update.ps1 -Version 2026.12.16.1 -Notes "scheduler fix"
#
# The launcher reads /releases/latest, downloads update.json, verifies its
# ECDSA P-256 signature with the public key embedded in the launcher, then
# downloads the exe named in the signed payload and checks its size and
# SHA-256 before replacing itself.
[CmdletBinding()]
param(
    [string]$Exe = 'dist\Astolfo.exe',
    [string]$Version = '2026.12.16.1',
    [string]$Repo = 'allyCLI/astolfo-executor-updates',
    [string]$PrivateKeyPath = (Join-Path $env:LOCALAPPDATA 'Astolfo\release-signing\release-private.pem'),
    [string]$Notes = '',
    [switch]$Draft,
    [switch]$NoUpload
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if (-not (Test-Path -LiteralPath $Exe -PathType Leaf)) { throw "Launcher not found: $Exe" }
if ([string]::IsNullOrWhiteSpace($PrivateKeyPath) -or
    -not (Test-Path -LiteralPath $PrivateKeyPath -PathType Leaf)) {
    throw "Release private key not found: $PrivateKeyPath"
}

$item = Get-Item -LiteralPath $Exe
$sha256 = (Get-FileHash -LiteralPath $item.FullName -Algorithm SHA256).Hash.ToLowerInvariant()

$payloadObject = [ordered]@{
    schema = 1
    product = 'Astolfo Executor'
    version = $Version
    asset = 'Astolfo.exe'
    size = $item.Length
    sha256 = $sha256
    created_utc = [DateTime]::UtcNow.ToString('O')
}
$payloadJson = $payloadObject | ConvertTo-Json -Compress
$payloadBytes = [Text.Encoding]::UTF8.GetBytes($payloadJson)
$payload = [Convert]::ToBase64String($payloadBytes)

$hasPemImport = $null -ne ([Security.Cryptography.ECDsa].GetMethod('ImportFromPem'))
if ($hasPemImport) {
    $ecdsa = [Security.Cryptography.ECDsa]::Create()
    try {
        $ecdsa.ImportFromPem((Get-Content -LiteralPath $PrivateKeyPath -Raw))
        $signature = [Convert]::ToBase64String($ecdsa.SignData(
            $payloadBytes,
            [Security.Cryptography.HashAlgorithmName]::SHA256,
            [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation))
    } finally {
        $ecdsa.Dispose()
    }
} else {
    # Windows PowerShell 5.1 cannot import a PEM key or emit a P1363
    # signature. Python's cryptography package produces the same bytes the
    # launcher verifies.
    $python = Get-Command python -ErrorAction SilentlyContinue
    if (-not $python) {
        throw 'Signing requires PowerShell 7+ or Python with the cryptography package.'
    }
    $payloadFile = [IO.Path]::GetTempFileName()
    try {
        [IO.File]::WriteAllBytes($payloadFile, $payloadBytes)
        $py = @'
import base64, sys
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec
from cryptography.hazmat.primitives.asymmetric.utils import decode_dss_signature
key_path, payload_path = sys.argv[1], sys.argv[2]
with open(key_path, 'rb') as fh:
    key = serialization.load_pem_private_key(fh.read(), password=None)
with open(payload_path, 'rb') as fh:
    data = fh.read()
r, s = decode_dss_signature(key.sign(data, ec.ECDSA(hashes.SHA256())))
size = (key.curve.key_size + 7) // 8
sig = r.to_bytes(size, 'big') + s.to_bytes(size, 'big')
sys.stdout.write(base64.b64encode(sig).decode('ascii'))
'@
        $signature = (& $python.Source -c $py $PrivateKeyPath $payloadFile 2>&1 | Out-String).Trim()
        if ($LASTEXITCODE -ne 0 -or [string]::IsNullOrWhiteSpace($signature)) {
            throw "Python signing failed: $signature"
        }
    } finally {
        Remove-Item -LiteralPath $payloadFile -Force -ErrorAction SilentlyContinue
    }
}

$manifest = [ordered]@{
    payload = $payload
    signature = $signature
    signature_algorithm = 'ECDSA-P256-SHA256-P1363'
    key_id = 'astolfo-release-ecdsa-v1'
}
$staging = Join-Path $env:TEMP 'astolfo-update-publish'
New-Item -ItemType Directory -Force -Path $staging | Out-Null
$manifestPath = Join-Path $staging 'update.json'
[IO.File]::WriteAllText(
    $manifestPath,
    ($manifest | ConvertTo-Json -Depth 4),
    [Text.UTF8Encoding]::new($false))

Write-Output ("launcher={0} bytes={1}" -f $item.FullName, $item.Length)
Write-Output ("version={0}" -f $Version)
Write-Output ("sha256={0}" -f $sha256)
Write-Output ("manifest={0}" -f $manifestPath)

if ($NoUpload) { return }

$tag = 'v' + $Version
$body = if ([string]::IsNullOrWhiteSpace($Notes)) {
    "Astolfo Executor $Version`n`nFull self-update build. The launcher updates itself from this release; module hotfixes are delivered from the license site."
} else {
    $Notes
}

$arguments = @('release', 'create', $tag, $item.FullName, $manifestPath,
    '--repo', $Repo, '--title', ("Astolfo {0}" -f $Version), '--notes', $body)
if ($Draft) { $arguments += '--draft' } else { $arguments += '--latest' }
& gh @arguments
if ($LASTEXITCODE -ne 0) { throw "gh release create failed with exit code $LASTEXITCODE" }

Write-Output '--- remote release ---'
& gh release view $tag --repo $Repo --json tagName,url,assets | Out-String -Width 200
