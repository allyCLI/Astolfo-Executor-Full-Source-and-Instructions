# Publishes the built module to the download site.
#
#   $env:ASTOLFO_ADMIN_TOKEN = '<admin token>'      # or -Token
#   .\tools\upload-module.ps1                       # module, default name
#   .\tools\upload-module.ps1 -Path <file> -Name 'decompiler.exe'
#
# The site keeps one entry per name; an existing entry with the same name is
# removed first because the API has no in-place replace.
[CmdletBinding()]
param(
    [string]$Path = 'build\bin\x64\Release\Astolfo Module.dll',
    [string]$Name = 'Astolfo Module.dll',
    [string]$Token = $env:ASTOLFO_ADMIN_TOKEN,
    [string]$Base = 'https://athaya.alwaysdata.net/astolfo',
    [string]$Project = 'astolfo-xs'
)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

if (-not $Token) { throw 'Admin token missing: set $env:ASTOLFO_ADMIN_TOKEN or pass -Token.' }
if (-not (Test-Path $Path)) { throw "Missing file: $Path" }

$item = Get-Item $Path
if ($item.Length -gt 8MB) { throw "File is larger than the 8 MiB site limit: $($item.Length) bytes" }

$headers = @{ Authorization = "Bearer $Token" }
$listUrl = "$Base/admin/files?project=$Project"

$listing = Invoke-RestMethod -Uri $listUrl -Headers $headers -Method Get
$existing = $listing.items | Where-Object { $_.name -eq $Name }
foreach ($entry in $existing) {
    Write-Host ("removing {0} ({1})" -f $entry.id, $entry.name)
    Invoke-RestMethod -Uri "$Base/admin/files/delete?project=$Project" -Headers $headers `
        -Method Post -ContentType 'application/json' -Body (@{ id = $entry.id } | ConvertTo-Json) | Out-Null
}

$bytes = [System.IO.File]::ReadAllBytes($item.FullName)
$body = @{
    name           = $Name
    content_base64 = [System.Convert]::ToBase64String($bytes)
    content_type   = 'application/octet-stream'
} | ConvertTo-Json -Compress

$uploaded = Invoke-RestMethod -Uri "$Base/admin/files?project=$Project" -Headers $headers `
    -Method Post -ContentType 'application/json' -Body $body

$hash = (Get-FileHash $item.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
Write-Host ("uploaded {0} {1} bytes" -f $Name, $item.Length)
Write-Host ("local  sha256 {0}" -f $hash)
if ($uploaded.sha256) { Write-Host ("remote sha256 {0}" -f $uploaded.sha256) }

$after = Invoke-RestMethod -Uri $listUrl -Headers $headers -Method Get
$after.items | ForEach-Object {
    "  {0,-24} {1,10} {2}" -f $_.name, $_.size, $_.sha256
}
"  storage {0} / {1}" -f $after.storage_bytes, $after.storage_limit
