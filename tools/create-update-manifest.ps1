[CmdletBinding()]
param(
    [string]$InputDirectory = (Join-Path $env:TEMP 'astolfo-portable-payload'),
    [string]$OutputPath,
    [string]$Version = '2026.12.15',
    [string]$PrivateKeyPath = $env:ASTOLFO_RELEASE_PRIVATE_KEY,
    [string]$KeyId = 'astolfo-release-ecdsa-v1',
    [switch]$RequireSignature
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $InputDirectory -PathType Container)) {
    throw "Release directory not found: $InputDirectory"
}
if ([string]::IsNullOrWhiteSpace($OutputPath)) {
    $OutputPath = Join-Path $InputDirectory 'release-manifest.json'
}
$outputFullPath = [IO.Path]::GetFullPath($OutputPath)
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputFullPath) | Out-Null

$files = @(Get-ChildItem -LiteralPath $InputDirectory -File | Where-Object Name -ne 'release-manifest.json' | Sort-Object Name | ForEach-Object {
    [ordered]@{
        path = $_.Name
        size = $_.Length
        sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
    }
})
if ($files.Count -eq 0) { throw 'Release directory contains no files.' }

$payloadObject = [ordered]@{
    schema = 1
    product = 'Astolfo'
    version = $Version
    created_utc = [DateTime]::UtcNow.ToString('O')
    files = $files
}
$payloadJson = $payloadObject | ConvertTo-Json -Depth 6 -Compress
$payloadBytes = [Text.Encoding]::UTF8.GetBytes($payloadJson)
$payload = [Convert]::ToBase64String($payloadBytes)
$signature = $null
$algorithm = $null

if (-not [string]::IsNullOrWhiteSpace($PrivateKeyPath)) {
    if (-not (Test-Path -LiteralPath $PrivateKeyPath -PathType Leaf)) {
        throw "Release private key not found: $PrivateKeyPath"
    }
    $hasPemImport = $null -ne ([Security.Cryptography.ECDsa].GetMethod('ImportFromPem'))
    if ($hasPemImport) {
        $ecdsa = [Security.Cryptography.ECDsa]::Create()
        try {
            $ecdsa.ImportFromPem((Get-Content -LiteralPath $PrivateKeyPath -Raw))
            $signature = [Convert]::ToBase64String($ecdsa.SignData(
                $payloadBytes,
                [Security.Cryptography.HashAlgorithmName]::SHA256,
                [Security.Cryptography.DSASignatureFormat]::IeeeP1363FixedFieldConcatenation))
            $algorithm = 'ECDSA-P256-SHA256-P1363'
        } finally {
            $ecdsa.Dispose()
        }
    } else {
        # Windows PowerShell 5.1 (.NET Framework) lacks ImportFromPem and the
        # P1363 SignData overload. Use Python's cryptography package to produce
        # the same IEEE P1363 r||s signature the hosts verify.
        $python = Get-Command python -ErrorAction SilentlyContinue
        if (-not $python) {
            throw 'Release signing requires PowerShell 7+ or Python with the cryptography package.'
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
                throw "Python release signing failed: $signature"
            }
            $algorithm = 'ECDSA-P256-SHA256-P1363'
        } finally {
            Remove-Item -LiteralPath $payloadFile -Force -ErrorAction SilentlyContinue
        }
    }
} elseif ($RequireSignature) {
    throw 'A private release key is required. Pass -PrivateKeyPath or set ASTOLFO_RELEASE_PRIVATE_KEY.'
} else {
    Write-Warning 'Creating a hash-only manifest; production packaging must provide a release private key.'
}

$manifest = [ordered]@{
    payload = $payload
    signature = $signature
    signature_algorithm = $algorithm
    key_id = $KeyId
}
$json = $manifest | ConvertTo-Json -Depth 4
[IO.File]::WriteAllText($outputFullPath, $json, [Text.UTF8Encoding]::new($false))
Write-Output ("manifest={0} files={1} signed={2}" -f $outputFullPath, $files.Count, ($null -ne $signature))
