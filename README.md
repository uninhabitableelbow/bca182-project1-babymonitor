# Smart Baby Monitoring System (BCA182 Project 1)

**Work in progress.** A classroom prototype. It is not a medical or safety device.

An RT-Spark board (STM32F407) reads room conditions and listens for crying. It sends signed messages to a server on a PC. An Android app shows the readings and alerts.

| Part | Folder | Status |
|---|---|---|
| Board firmware (STM32Cube HAL, FreeRTOS, PlatformIO) | `firmware/` | Runs on the board. Sensors, microphone, Wi-Fi and alerts work. An audio stall after a restart was fixed and retested on the board. |
| Server (Mosquitto, FastAPI, SQLite) | `backend/` | Works with the real board |
| Android app | `mobile/` | One real test alarm reached a phone. The newest build is tested on the PC only. |
| Cry detector | `ml/` | **First small training run only.** On the validation clips (PC only): recall 0.92, precision 0.69. The same clips were used to pick the threshold, so real results may be lower. Too many false alarms. Not tested on the board yet. |

Still to do: larger cry model training, final test, 40+ test sounds, 10 timed alert trials, long run, report.
Setup steps are in each folder's `NOTES.md`. Board logs are in `docs/evidence/`. Passwords and keys are kept outside this repository.
