[CmdletBinding()]
param(
    [string]$OutputDirectory = (Join-Path $env:LOCALAPPDATA 'Astolfo\release-signing'),
    [switch]$Force
)

$ErrorActionPreference = 'Stop'
$privatePath = Join-Path $OutputDirectory 'release-private.pem'
$publicPath = Join-Path $OutputDirectory 'release-public.pem'

if (((Test-Path -LiteralPath $privatePath) -or (Test-Path -LiteralPath $publicPath)) -and -not $Force) {
    throw "Release key already exists in $OutputDirectory. Use -Force only to rotate it."
}

New-Item -ItemType Directory -Force -Path $OutputDirectory | Out-Null

$ecdsa = [Security.Cryptography.ECDsa]::Create()
$ecdsa.GenerateKey([Security.Cryptography.ECCurve]::CreateFromFriendlyName('nistP256'))
try {
    [IO.File]::WriteAllText($privatePath, $ecdsa.ExportPkcs8PrivateKeyPem(), [Text.UTF8Encoding]::new($false))
    [IO.File]::WriteAllText($publicPath, $ecdsa.ExportSubjectPublicKeyInfoPem(), [Text.UTF8Encoding]::new($false))
} finally {
    $ecdsa.Dispose()
}

# Keep the private release key out of the repository and readable only by the
# current Windows account. The public key is intentionally safe to distribute.
icacls $privatePath /inheritance:r /grant:r "${env:USERNAME}:(F)" | Out-Null
Write-Output "private=$privatePath"
Write-Output "public=$publicPath"
