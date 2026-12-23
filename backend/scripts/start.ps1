<#
Start the Project 1 broker (port 1883) and HTTPS API (port 8443) in the background.
  powershell -ExecutionPolicy Bypass -File start.ps1 [-LanIp 192.168.1.20] [-BrokerOnly] [-LocalOnly]
-LanIp saves the address in secrets.ini and puts it in the server certificate.
-LocalOnly listens on 127.0.0.1 only, for a test on this PC. The board and the phone cannot connect then.
This script does not change the Windows Firewall. See NOTES.md for the command that you must approve.
#>
param([string]$LanIp = '', [switch]$BrokerOnly, [switch]$LocalOnly)
. (Join-Path $PSScriptRoot 'common.ps1')
if (-not (Test-Path $Python)) { throw "Missing $Python. See NOTES.md, Setup." }
if (-not (Test-Path $Broker)) { throw "Missing $Broker. See NOTES.md, Setup." }
New-Item -ItemType Directory -Force $Runtime | Out-Null

function Invoke-Setup([string[]]$Arguments) {
    & $Python @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Setup step failed: $($Arguments[0])" }
}

$found = @(Get-NetIPConfiguration | Where-Object { $_.IPv4DefaultGateway -and $_.NetAdapter.Status -eq 'Up' } |
    ForEach-Object { [pscustomobject]@{ Ip = $_.IPv4Address[0].IPAddress; Name = $_.InterfaceAlias } })
$init = @((Join-Path $PSScriptRoot 'init_secrets.py'))
if ($LanIp) { $init += @('--lan-ip', $LanIp) }
Invoke-Setup $init
$saved = ''
$section = ''
foreach ($line in Get-Content (Join-Path $Secrets 'secrets.ini')) {
    if ($line -match '^\[(.+)\]') { $section = $Matches[1] }
    elseif ($section -eq 'server' -and $line -match '^lan_ip\s*=\s*(\S*)') { $saved = $Matches[1] }
}
if ($found.Count -and $found.Ip -notcontains $saved) {
    Write-Warning "Saved LAN IP is '$saved'. This PC now has: $(($found | ForEach-Object { "$($_.Ip) ($($_.Name))" }) -join ', ')"
    Write-Warning "To use it: stop.ps1, then start.ps1 -LanIp $($found[0].Ip) . The board and the app must use the same address."
}
Invoke-Setup @((Join-Path $PSScriptRoot 'make_tls.py'))
$config = @((Join-Path $PSScriptRoot 'make_broker_config.py'))
if ($LocalOnly) { $config += @('--bind', '127.0.0.1'); $env:P1_API_HOST = '127.0.0.1' }
Invoke-Setup $config

function Start-Part($Name, $Port, $Exe, $Arguments, $WorkDir) {
    if (Get-Saved $Name) { Write-Output "$Name is already running."; return }
    $busy = Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($busy) { throw "Port $Port is already used by pid $($busy.OwningProcess). It was not stopped." }
    $log = Join-Path $Runtime "$Name.log"
    if (Test-Path $log) { Move-Item -Force $log "$log.old" }
    $p = Start-Process -FilePath $Exe -ArgumentList $Arguments -WorkingDirectory $WorkDir -WindowStyle Hidden -PassThru `
        -RedirectStandardError $log -RedirectStandardOutput (Join-Path $Runtime "$Name.out.log")
    Save-Pid $Name $p
    for ($i = 0; $i -lt 40; $i++) {
        Start-Sleep -Milliseconds 250
        if ($p.HasExited) { throw "$Name stopped at once. See $log" }
        if (Get-NetTCPConnection -State Listen -LocalPort $Port -ErrorAction SilentlyContinue) {
            Write-Output "$Name started: pid $($p.Id), port $Port, log $log"; return
        }
    }
    throw "$Name did not open port $Port in 10 s. See $log"
}

Start-Part 'broker' 1883 $Broker @('-c', "`"$(Join-Path $Secrets 'p1-broker\mosquitto.conf')`"") $Runtime
if (-not $BrokerOnly) { Start-Part 'api' 8443 $Python @('-m', 'app') $Backend }
if (-not $LocalOnly) { Write-Output "Other devices can connect only if Windows Firewall allows TCP 1883 and 8443 on the private network (NOTES.md)." }
