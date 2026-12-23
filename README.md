# Smart Baby Monitoring System (BCA182 Project 1)

**Work in progress.** A classroom prototype. It is not a medical or safety device.

An RT-Spark board (STM32F407) reads room conditions and listens for crying. It sends signed messages to a server on a PC. An Android app shows the readings and alerts.

| Part | Folder | Status |
|---|---|---|
| Board firmware (STM32Cube HAL, FreeRTOS, PlatformIO) | `firmware/` | Runs on the board. Sensors, microphone, Wi-Fi and alerts work. An audio stall after a restart was fixed and retested on the board. |
| Server (Mosquitto, FastAPI, SQLite) | `backend/` | Works with the real board |
| Android app | `mobile/` | One real test alarm reached a phone. With the app open, 10 of 10 cry alerts were shown, 0.19 s (median) after detection. **The test phone (TECNO) freezes the app in the background, so keep it open on the screen.** |
| Cry detector | `ml/` | Trained. Final test on the PC: 91 of 105 cries found (recall 0.87), 58 of 1,043 other clips flagged by mistake (precision 0.61). Played to the real board from a phone: 29 of 30 cries found, 6 of 30 other sounds flagged by mistake. |

Still to do: keys and lights, sensor changes, long run. The report draft is in `docs/report.md`.
Setup steps are in each folder's `NOTES.md`. Board logs are in `docs/evidence/`. Passwords and keys are kept outside this repository.
