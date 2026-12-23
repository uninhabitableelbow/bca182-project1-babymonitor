# Project 1 interface contract (v1)
Data flow: mic + sensors -> RT-Spark (cry classifier runs ON the board, no audio leaves it) -> MQTT -> backend (FastAPI + SQLite) -> HTTPS -> Android app.

## MQTT (Mosquitto, port 1883, LAN, username/password + ACL)
Base topic `bca182/p1/babymon-01/`. Message = one-line UTF-8 JSON (max 512 bytes) + "\n" + 64 lowercase hex chars:
HMAC-SHA256(key, topic + "\n" + json). Receivers drop messages with a bad or missing HMAC and count them. This gives authenticity and
integrity, not secrecy; the board link relies on Wi-Fi encryption (documented limit: no TLS on the board because of RAM).
`ts` = Unix seconds UTC from the RTC, or 0 if the clock is not set; the backend also stores its own receive time. `boot` = boot counter kept in flash,
`seq` = message counter; (boot, seq) must increase, otherwise the message is a replay/duplicate.
| Topic | Direction | QoS/retain | JSON |
|---|---|---|---|
| telemetry | board -> backend, every 5 s | 0 | {"v":1,"boot":3,"seq":120,"ts":0,"temp_c":29.4,"rh":74.1,"lux":12.3,"prox":4,"tilt_deg":1.2,"moved":false,"cry_p":0.03,"cry":"none","alarm":"none","muted":false,"rssi":-60,"up_s":900,"heap_min":16000,"faults":0} |
| event | board -> backend | 1 | {"v":1,"boot":3,"seq":121,"ts":0,"id":"3-17","type":"cry_start","value":0.91,"age_s":0} |
| status | board -> backend; also LWT | 1, retained | {"v":1,"boot":3,"seq":1,"state":"online","fw":"p1-1.0"}; LWT is unsigned `{"state":"offline"}` and is the only unsigned message accepted |
| cmd | backend -> board | 1 | {"v":1,"cid":"c1a2","n":45,"ts":1766450000,"cmd":"ack"} ; cmd = ack, mute (arg seconds 0-3600), test, set_limits (temp_lo,temp_hi,rh_lo,rh_hi,cry_thr), time (arg ts) |
| cmd_ack | board -> backend | 1 | {"v":1,"boot":3,"seq":130,"cid":"c1a2","ok":true,"err":"","alarm":"none","muted":false} |
`n` strictly increases (backend keeps it in the DB); the board stores the last n in flash and rejects n <= last. null replaces an invalid sensor value.
cry: none | possible | crying. Event types: cry_start, cry_end, temp_high, temp_low, hum_high, hum_low, dark, light, moved, sensor_fault, sensor_ok, ack_local, boot, test.
faults bits: 0 AHT, 1 AP3216C, 2 ICM20608, 3 microphone, 4 flash, 5 clock not set, 6 audio overrun.
Events that happen offline are queued in flash and sent after reconnect with their `ts` and `age_s`. Backend de-duplicates events by `id`.

## Cry classifier C API (ml/export/cry_detect.h/.c + cry_model_data.h, portable C99, no malloc, float32)
16 kHz mono int16 input. All state in one caller-owned struct; total RAM (state + scratch) <= 24 KB, flash <= 120 KB, target < 60 ms per hop on a 168 MHz Cortex-M4F.
  void  cry_init(cry_state_t *s);
  int   cry_push(cry_state_t *s, const int16_t *pcm, size_t n, cry_result_t *out); /* returns 1 when a new window result is ready */
  typedef struct { float p_cry; float level_dbfs; uint32_t window; } cry_result_t;
Hop 512 samples (32 ms) per FFT frame is allowed; a new result at least every 1.0 s from a ~2-3 s window. Event confirmation (consecutive positives) is separate:
  void cry_confirm_init(cry_confirm_t*); int cry_confirm_update(cry_confirm_t*, float p); /* 0 none, 1 possible, 2 crying */

## HTTPS API (FastAPI, port 8443, header `Authorization: Bearer <api_token>`, self-signed CA created locally)
GET /api/v1/state -> {"server_time":..,"device":{"online":true,"last_seen":..,"age_s":3,"stale":false,"fw":".."},"reading":{telemetry fields},"active_alerts":[alert],"limits":{..}}   (stale when age > 20 s)
GET /api/v1/events?limit=50&before_id=&type=&q=&from=&to= -> {"items":[{"id":1,"device_event_id":"3-17","type":"cry_start","value":0.91,"device_ts":..,"received_ts":..,"acked_ts":null,"acked_by":null}],"next_before_id":null}
GET /api/v1/readings?from=&to=&limit=500 -> {"items":[...]}
POST /api/v1/alerts/{id}/ack {"by":"caregiver"} -> alert   (also sends cmd ack)
GET/PUT /api/v1/limits ; POST /api/v1/mute {"seconds":300} ; POST /api/v1/test
GET /api/v1/stream -> Server-Sent Events: `state` (on change, at least every 10 s) and `alert` {"id":..,"type":..,"value":..,"device_ts":..,"received_ts":..}
GET /health -> no auth, {"ok":true,"broker":true,"db":true}
All times are Unix seconds (float allowed). Errors: {"detail":"text"} with a correct status code. No Firebase: the app's foreground service listens to /stream and shows local notifications.
Alert debounce (backend): same type at most once per 60 s; cry alerts re-arm after cry_end or acknowledgement.
Capture-to-notification timing: the board prints `CRYEVT id=3-17 t_ms=...` on the console, the backend stores received_ts, the app logs shown_ts per alert id to POST /api/v1/alerts/{id}/shown {"shown_ts":..}.
