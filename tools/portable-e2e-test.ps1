$ErrorActionPreference = 'Continue'
$exe = Join-Path (Join-Path $PSScriptRoot '..') 'dist\Astolfo.exe'

$launcher = Start-Process -FilePath $exe -PassThru
"launcher pid=$($launcher.Id)"

$hostProc = $null
for ($i = 0; $i -lt 40 -and -not $hostProc; $i++) {
    Start-Sleep -Milliseconds 500
    $hostProc = Get-Process Astolfo.Core -ErrorAction SilentlyContinue |
        Where-Object { $_.StartTime -gt (Get-Date).AddMinutes(-3) } |
        Select-Object -First 1
}
if (-not $hostProc) { 'host did not start'; exit 2 }
"host pid=$($hostProc.Id)"

try {
    "host path=$($hostProc.Path)"
    "host sha256=$((Get-FileHash $hostProc.Path -Algorithm SHA256).Hash)"
} catch {
    "host path unavailable: $($_.Exception.Message)"
}

$bad = 0; $n = 0
for ($i = 0; $i -lt 8; $i++) {
    Start-Sleep -Seconds 5
    $live = Get-Process -Id $hostProc.Id -ErrorAction SilentlyContinue
    if (-not $live) { 'host exited'; break }
    $n++
    if (-not $live.Responding) { $bad++ }
    "t+{0,3}s responding={1}" -f (($i + 1) * 5), $live.Responding
}
"samples=$n notResponding=$bad"

Get-Process -Id $hostProc.Id -ErrorAction SilentlyContinue | ForEach-Object { $_.Kill(); 'host stopped' }
Start-Sleep -Seconds 5
Get-Process -Id $launcher.Id -ErrorAction SilentlyContinue | ForEach-Object { $_.Kill(); 'launcher stopped' }
