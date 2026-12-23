# Stop only the broker and API that start.ps1 started.
. (Join-Path $PSScriptRoot 'common.ps1')
foreach ($name in 'api', 'broker') {
    $p = Get-Saved $name
    if ($p) {
        if ($name -eq 'broker') {
            # A clean shutdown saves queued events to disk.
            & (Join-Path (Split-Path $Broker) 'mosquitto_signal.exe') -p $p.Id shutdown
            $null = $p.WaitForExit(10000)
        }
        # The Python launcher of a venv has a child process with the real server.
        Get-CimInstance Win32_Process -Filter "ParentProcessId=$($p.Id)" | Where-Object Name -eq 'python.exe' |
            ForEach-Object { Stop-Process -Id $_.ProcessId -Force -Confirm:$false -ErrorAction SilentlyContinue }
        if (-not $p.HasExited) { Stop-Process -Id $p.Id -Force -Confirm:$false -ErrorAction SilentlyContinue }
        Write-Output "$name stopped (pid $($p.Id))."
    } else { Write-Output "$name is not running." }
    $file = Join-Path $Runtime "$name.pid"
    if (Test-Path $file) { Remove-Item $file }
}
