# Shared by start.ps1 and stop.ps1.
$ErrorActionPreference = 'Stop'
$Backend = Split-Path $PSScriptRoot -Parent
$Secrets = if ($env:BCA182_SECRETS_DIR) { $env:BCA182_SECRETS_DIR } else { Join-Path $HOME 'bca182-secrets' }
$Tools   = Join-Path $HOME 'bca182-tools'
$Python  = Join-Path $Tools 'venv-p1backend\Scripts\python.exe'
$Broker  = Join-Path $Tools 'mosquitto\dist\mosquitto.exe'
$Runtime = Join-Path $Secrets 'p1-runtime'

# A pid file holds "pid start-time". The start time protects against stopping a different
# program that later got the same pid.
function Save-Pid($Name, $Process) {
    "$($Process.Id) $($Process.StartTime.Ticks)" | Out-File (Join-Path $Runtime "$Name.pid") -Encoding ascii
}
function Get-Saved($Name) {
    $file = Join-Path $Runtime "$Name.pid"
    if (-not (Test-Path $file)) { return $null }
    $id, $ticks = (Get-Content $file -TotalCount 1) -split ' '
    try { $p = Get-Process -Id $id -ErrorAction Stop } catch { return $null }
    if ("$($p.StartTime.Ticks)" -eq $ticks) { return $p }
    return $null
}
