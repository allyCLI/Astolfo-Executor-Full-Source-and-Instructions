param(
    [string]$Exe = (Join-Path $env:TEMP 'astolfo-host-publish3\Astolfo.Core.exe'),
    [int]$Seconds = 60
)

# Starts the host, samples its message pump responsiveness, then stops it.
$proc = Start-Process -FilePath $Exe -PassThru
"started pid=$($proc.Id)"

$samples = @()
$deadline = (Get-Date).AddSeconds($Seconds)
while ((Get-Date) -lt $deadline) {
    Start-Sleep -Seconds 5
    $live = Get-Process -Id $proc.Id -ErrorAction SilentlyContinue
    if (-not $live) {
        "process exited"
        break
    }
    $value = $live.Responding
    $samples += $value
    "t+{0,3}s responding={1}" -f [int]((Get-Date) - $proc.StartTime).TotalSeconds, $value
}

$bad = @($samples | Where-Object { -not $_ }).Count
"samples=$($samples.Count) notResponding=$bad"
Get-Process -Id $proc.Id -ErrorAction SilentlyContinue | ForEach-Object { $_.Kill() }
"stopped"
