# Backend notes (Project 1, Smart Baby Monitoring System)

This is a classroom prototype. It is not a medical or safety device.

Data flow: board -> Mosquitto (MQTT, port 1883) -> this service (FastAPI + SQLite) -> HTTPS port 8443 -> Android app.
The interface is in `../docs/contract.md`.

## Files
| Path | Purpose |
|---|---|
| `app/wire.py` | HMAC check and validation of every MQTT field |
| `app/monitor.py` | replay check, storage, alert rules, stale detection, commands |
| `app/api.py` | HTTPS API and event stream |
| `app/db.py` | SQLite tables: readings, events, status, alerts, acks, commands, rejects |
| `broker/` | templates for the broker config and the ACL (no secrets) |
| `scripts/` | secrets, certificates, broker config, `start.ps1`, `stop.ps1` |
| `tools/latency_report.py` | capture-to-notification report from real data |
| `tools/new_device_epoch.py` | use once if the board's flash was erased |
| `tests/simulator.py` | SIMULATED board, for tests only |

Secrets and run files are outside the web root, in `C:/Users/<you>/bca182-secrets/`:
`secrets.ini`, `tls/`, `p1-broker/` (config, ACL, hashed passwords), `p1-runtime/` (database, logs, pid files).

## Setup from zero (PowerShell)
1. Install Python 3.12 and 7-Zip.
2. Download `https://mosquitto.org/files/binary/win64/mosquitto-2.1.4-install-windows-x64.exe`. Do not run it. Unpack it:
   `7z x -o"$HOME\bca182-tools\mosquitto\dist" mosquitto-2.1.4-install-windows-x64.exe`
   Check with `Get-FileHash`: SHA256 `034017c8f8e3b5b86bdbd971f6c5184370311058e4de7b96a0f10204bbb9e7c8`.
3. `py -3.12 -m venv $HOME\bca182-tools\venv-p1backend`
4. `& $HOME\bca182-tools\venv-p1backend\Scripts\pip install -r requirements-dev.txt`
   (`requirements.lock.txt` has the exact version of every package.)
5. `powershell -ExecutionPolicy Bypass -File scripts\start.ps1 -LanIp <address of this PC>`
   The script shows the address that it found. It creates missing secrets, certificates and the broker config.
6. Stop: `powershell -ExecutionPolicy Bypass -File scripts\stop.ps1`

Add `-LocalOnly` to listen on 127.0.0.1 only. The start took up to a minute on this PC when it was busy.

### If the PC address changes (DHCP)
Run `stop.ps1`, then `start.ps1 -LanIp <new address>`. This makes a new server certificate.
The CA stays the same, so the app does not need a new `ca.crt`. The board and the app must get the new address.
To make only the certificate: `python scripts/init_secrets.py --lan-ip <address>`, then `python scripts/make_tls.py`.
A fixed DHCP lease in the router avoids this.

### Windows Firewall (you must approve this; no script does it)
The board and the phone cannot connect until TCP 1883 and 8443 are allowed.
On 2026-12-23 the network profile of this PC was **Public**, so a rule for "Private" alone would do nothing.
Run this in PowerShell as administrator. It allows only devices in the same local network:

    New-NetFirewallRule -DisplayName "BCA182 P1 baby monitor" -Direction Inbound -Action Allow -Protocol TCP -LocalPort 1883,8443 -RemoteAddress LocalSubnet -Profile Private,Public

If you first set your home network to Private in Windows Settings, use `-Profile Private`. Remove the rule after the demo:

    Remove-NetFirewallRule -DisplayName "BCA182 P1 baby monitor"

Windows may show a firewall question at the first start without `-LocalOnly`. "Cancel" can create block rules for
`mosquitto.exe` or `python.exe`, and block rules win over allow rules. Delete them if the board cannot connect.

## Rules that the service follows
- **Authentication.** A message with a bad or missing HMAC is dropped and counted in table `rejects`.
  The last-will text `{"state":"offline"}` is the only unsigned message that is accepted.
- **Replay.** (boot, seq) must increase. It is checked per topic and saved in the database.
- **Validation.** One wrong field drops the whole message. `null` is allowed for sensor values only.
- **Alerts** come from: cry_start, temp_high, temp_low, hum_high, hum_low, moved, sensor_fault, test, device_offline.
  Other events are only in the history.
- **Debounce.** One alert per type in 60 s. A new cry_start may alert sooner after cry_end or an acknowledgement.
  Suppressed events stay in the history.
- **Late events** (older than 10 minutes) are saved with the device time and give no notification.
  The age is corrected when telemetry shows that the board clock is wrong.
- **Offline.** No telemetry for more than 20 s, or the last-will message, makes a `device_offline` event and alert.
  Only telemetry proves that the board is alive. A retained "online" message does not.
- **Commands** are signed. `n` is saved before sending and is at least the current Unix time, so it still increases
  if the database is lost.
- **Limits** are sent to the board only after somebody saved them in the app. They are sent again until the board
  answers, and after each board restart. The defaults are the same as in the firmware.
- **Clock.** The backend sends `time` when the board clock is not set or is wrong by more than 30 s (at most every 30 s).
- **Busy database.** MQTT messages wait in memory and are retried in order. The API answers 503.
- **Retention.** Readings 14 days; events, alerts, acknowledgements, status and commands 180 days.

## API details that the contract does not fix
- An alert has the same `id` as its event. `device_ts` is `null` if the time is not known.
- Extra event types made by the backend: `device_offline`, `device_online`.
- `mute` and `test` wait up to 3 s for the board and return `{"cid","sent","confirmed","ok","err"}`.
  They return 503 if the board is offline or the broker is down. Nothing is queued for later.
- `/health` returns status 503 when the broker or the database is not available.
- `/readings` returns the newest `limit` readings (maximum 2000), oldest first. `/events` has a maximum of 200.
- The stream has `id:` on alerts. A client that sends `Last-Event-ID` gets the open alerts that it missed (10 minutes).

## Security choices and limits
- The MQTT link has no TLS (board RAM). HMAC protects against changes and forgery, not against reading. MQTT passwords
  cross the LAN in clear text, so Wi-Fi encryption matters. Somebody who has the device password can send a false
  "offline" message, because the last will is unsigned. The next telemetry corrects it.
- Anonymous MQTT is refused. The ACL gives each user only its own topics. Passwords are stored hashed for the broker.
- The API uses HTTPS and one shared bearer token. There are no user accounts and no rate limit.
- The CA key is on this PC without a passphrase. Anyone who can read `bca182-secrets/` can read all secrets.
- An acknowledgement in the app also sends `ack` to the board. The command has no alert id, so it silences the
  current board alarm, even if you acknowledged an older alert.
- Debounce is per type. If two different sensors fail within 60 s, only the first gives a notification.
  The `faults` field and the history show both.
- If the backend was down and the board clock was not set, a queued event can look new when the backend returns.
- Queued events in the broker are saved by a clean stop, and every 60 s. A power cut can lose the last ones.

## Tests (2026-12-23, this PC, PC-only, SIMULATED data)
Python 3.12.10, Mosquitto 2.1.4. Package versions: `requirements.lock.txt`.

| Command | Result |
|---|---|
| `python -m pytest -q` | 151 passed, 1 warning in 243.29 s (a deprecation warning from the test client) |
| `ruff check .` | All checks passed. The first run had 16 findings. |
| `bandit -r app scripts tools` | 0 high, 0 medium, 10 low |

- The tests use their own secrets, ports and a `*SIMULATED*` database in a temporary folder.
  The service refuses to use the real database with the `-sim` device, and the other way round.
- `tests/test_e2e.py` uses a real Mosquitto process and the real HTTPS service process on localhost. It covers: alert to
  stream client, acknowledgement to the board, wrong users and topics, forged and repeated messages, backend down, broker down
  and up, board crash.
- The time from backend receive to a stream client on the same PC was about 0.12 s (one simulated event). This is **not** the
  capture-to-notification time.
- ruff: real findings were fixed (imports, long lines, a loop variable in a test). Marked as accepted in the code: listening on all
  addresses (the phone needs it) and one fixed `subprocess` call. Excluded in `pyproject.toml`: size and complexity rules (PLR).
- bandit: all 10 low findings are B105 in `scripts/init_secrets.py`. They are the words `"token"` and `None` in a table that says which
  random value to create. They are not passwords. Five `# nosec` comments mark reviewed lines (fixed SQL column names, the
  listening address, `mosquitto_passwd`).
- `start.ps1` and `stop.ps1` were run with `-LocalOnly` on the real ports 1883 and 8443. Health was OK and both programs stopped.

Not tested: the real board, the real phone, connections from another device, the firewall rule, long runs.
Capture-to-notification time: NOT YET MEASURED.

## Notification trials (needed: at least 10)
1. Start the services. Check that the board clock is set (telemetry `ts` is not 0).
2. Save the board console to a file. It must have the `CRYEVT id=...` lines.
3. Trigger at least 10 cries. Let each one end, or acknowledge it, before the next.
4. `python tools/latency_report.py --serial-log <console file> --csv <output file>`

The report says "NOT ENOUGH DATA" until there are 10 complete trials.

## Attribution
All code in this folder was written for this project with AI help (Claude Code). No code was copied from other projects.
Libraries: FastAPI, Starlette, Uvicorn, Pydantic, cryptography, paho-mqtt. Broker: Eclipse Mosquitto (EPL-2.0 / EDL-1.0), not in this repository.
