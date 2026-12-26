[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$InputDirectory,
    [Parameter(Mandatory = $true)]
    [string]$CertificateThumbprint,
    [string]$TimestampUrl = 'https://timestamp.digicert.com'
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $InputDirectory -PathType Container)) {
    throw "Release directory not found: $InputDirectory"
}

$thumbprint = ($CertificateThumbprint -replace '\s', '').ToUpperInvariant()
$certificate = Get-ChildItem "Cert:\CurrentUser\My\$thumbprint" -ErrorAction SilentlyContinue |
    Select-Object -First 1
if (-not $certificate) {
    $certificate = Get-ChildItem "Cert:\LocalMachine\My\$thumbprint" -ErrorAction SilentlyContinue |
        Select-Object -First 1
}
if (-not $certificate) { throw "Code-signing certificate not found: $thumbprint" }
if (-not $certificate.HasPrivateKey) { throw "Certificate has no private key: $thumbprint" }

$targets = @(Get-ChildItem -LiteralPath $InputDirectory -File | Where-Object Extension -in '.exe', '.dll')
if ($targets.Count -eq 0) { throw 'No PE files found to sign.' }

foreach ($file in $targets) {
    $params = @{
        FilePath = $file.FullName
        Certificate = $certificate
        HashAlgorithm = 'SHA256'
    }
    if (-not [string]::IsNullOrWhiteSpace($TimestampUrl)) {
        $params.TimestampServer = $TimestampUrl
    }
    $result = Set-AuthenticodeSignature @params
    if ($result.Status -eq 'NotSigned' -or -not $result.SignerCertificate) {
        throw "Authenticode signing failed: $($file.Name) ($($result.Status))"
    }
    Write-Output ("signed {0}: {1}" -f $file.Name, $result.Status)
}
