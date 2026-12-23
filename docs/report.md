# Smart Baby Monitoring System
BCA182 Embedded Systems Programming, Project 1. **24 December 2026.**

Name: ____________________  Section: ____________________

> This is a classroom prototype. It is not a medical or safety device and it cannot replace an adult watching the baby.
> Tests that are not done yet say **NOT DONE YET**. No result in this report is estimated or made up.

## 1. Objective
The system listens for a baby crying, checks the room and tells a caregiver on an Android phone. It uses one RT-Spark board, a server on a PC and an app. The firmware uses STM32Cube HAL, FreeRTOS and PlatformIO.

## 2. Architecture and data flow
```mermaid
flowchart LR
  MIC[Microphone] --> CRY[Cry detector on the board]
  SEN[Temperature, humidity, light, proximity, motion] --> FW[FreeRTOS tasks]
  CRY --> FW
  FW --> OUT[LED matrix, LEDs, buzzer]
  KEYS[Keys] --> FW
  FW <--> FL[(Flash: event log)]
  FW <-->|Wi-Fi, signed MQTT| MQ[Mosquitto]
  MQ <--> API[FastAPI server]
  API <--> DB[(SQLite)]
  API <-->|HTTPS| APP[Android app]
```
1. The board reads the sensors and runs the cry detector. **No audio leaves the board and none is saved.**
2. It sends readings every 5 s and events at once.
3. The server checks each message, saves it and makes alerts.
4. The app shows readings, history and notifications. An acknowledgement goes back to the board.

If Wi-Fi is lost, the board still gives local alarms. It keeps events in flash and sends them later.

## 3. Component inventory
| Part | Use | Evidence or limit |
|---|---|---|
| AHT temperature and humidity | room values and alarms | works on the board |
| AP3216C light and proximity | room light; something covering the station | works. It says nothing about a baby |
| ICM20608 motion | tilt or movement of the **station** | works. It does not measure the baby |
| Microphone M1 with ES8388 codec | cry detection | works |
| RW007 Wi-Fi | link to the server | works, 2.4 GHz |
| 19-LED matrix, red and blue LED | normal, alert and fault states | works; colours in section 8, purple (fault) NOT DONE YET |
| Buzzer | local alarm, volume 15 % | worked in Lab 4 |
| 4 keys | acknowledge, mute, test, status page | all 4 work |
| W25Q64 flash, 8 MB | event log and offline queue | works |
| RTC | time stamps | works. Time is lost without power, the server sets it again |
| LCD | optional page only | stays white. It also did in Lab 2 and Lab 4 with different drivers, so a hardware fault is likely but not proven |
| microSD slot, IR | not used | flash is enough for the log; IR has no use here |

**External modules: none.** The project sheet says the board may have no microphone. This board has one, and the test in `docs/evidence/mic-listen-20261223.log` shows that it works. So an external one was not needed.

### Pins
| Part | Pins |
|---|---|
| ES8388 on I2S3 | MCK PC7, WS PA15, CK PB3, SD PB5, ext_SD PB4 |
| I2C2 (ES8388 0x10, AP3216C 0x1E, ICM20608 0x68) | SCL PF1, SDA PF0 |
| I2C3 (AHT 0x38) | SCL PE0, SDA PE1 |
| SPI2 | SCK PB13, MISO PC2, MOSI PC3; Wi-Fi CS PF10, flash CS PB12 |
| Wi-Fi control | INT PG11, RESET PG15 |
| Matrix, buzzer, LEDs | PA7 (enable PF2), PB0, red PF12, blue PF11 |
| Keys | UP PC5, DOWN PC1, LEFT PC0, RIGHT PC4 |

No extra wiring is needed. The board definition is in `firmware/boards/`.

## 4. Firmware
| Task | Priority | Period | Work |
|---|---|---|---|
| audio | 47 | 32 ms | copies sound blocks from DMA |
| imu | 45 | 20 ms | motion sensor |
| alarm | 38 | 20 ms | keys, lights, sound, watchdog |
| cry | 30 | result every 0.512 s | cry detector |
| env | 26 | 1 s | temperature, humidity, light |
| console | 22 | on input | serial commands |
| logger | 20 | on event | flash log |
| net | 18 | loop | Wi-Fi and MQTT |

- Short tasks with exact timing come first. The network is last because it can wait for seconds.
- DMA and Wi-Fi interrupts only wake a task. The work is done in the task.
- Queues carry sound blocks and events. A mutex or a very short critical section protects shared data.
- The watchdog resets the board if audio, imu, cry or alarm stops.

## 5. Communication and security
- MQTT with user name, password and topic rules. Each message has an HMAC-SHA256 signature and a counter, so changed and repeated messages are refused.
- The board has no TLS because of RAM. Its messages are signed but **not secret**. They depend on the Wi-Fi password.
- The app uses HTTPS with an access token.
- One alert per type in 60 s. This stops alert flooding.
- Passwords are not in the repository. The full message list is in `docs/contract.md`.

## 6. App
The Android app shows temperature, humidity, light, cry state and connection. It has a history, notifications, acknowledge, mute, test and alert limits. Data older than 20 s is marked as old.

## 7. Machine learning
**Data.** ESC-50, FSD50K, donateacry-corpus and Mini LibriSpeech. Each clip, licence and split is in `ml/data/manifest.csv`. Use is non-commercial only. Clips of one uploader or speaker are never in two splits.

| Split | Cry clips | Other clips |
|---|---|---|
| Training | 320 | 2,556 |
| Validation | 90 | 640 |
| Test | 105 | 1,043 |

40,000 windows were made from the training clips with changed level, room sound and noise.

**Input.** 16 kHz mono, 2.05 s window, a result every 0.512 s, 32 frequency bands from 290 to 3600 Hz. This range skips the mains hum measured on the board.

**Model.** A small convolutional network in plain C. "Crying" needs 4 of the last 6 windows at 0.60 or more. The settings were chosen on validation clips and frozen before the test (commit 85c68f9).

**Why on the board.** Audio stays private and it works without a network. It fits: 23,568 B of RAM and 17.0 ms (median) for each 512 ms.

### Test result on the PC (run once, unseen clips, simulated board noise)
| | Said cry | Said no cry |
|---|---|---|
| **Cry** | 91 | 14 |
| **Other sound** | 58 | 985 |

| Method | Precision | Recall | F1 |
|---|---|---|---|
| **Our network** | 0.61 | 0.87 | 0.72 |
| Logistic regression | 0.34 | 0.50 | 0.41 |
| Fixed loudness and tone rule | 0.32 | 0.73 | 0.44 |

It found most cries but it also gave false alarms. On validation the precision was 0.75, so new sounds were harder. False alarms by sound: adult crying 4 of 8, screams 7 of 32, singing 8 of 37, cats 9 of 44, child speech 5 of 28. Normal speech gave 0 of 187. The test set had 31 false events per hour, but it is full of difficult sounds, so this is not the rate of a normal room.

**Limits.** Nobody listened to the clips to check the labels. The donateacry clips are the clear ones, which makes the test easier. The noise was simulated.

### Test with the real board and played sounds
30 cry and 30 other clips from the test set were played once from a phone beside the board, in a fixed mixed order. The model was already frozen. All 60 were scored.

| | Said cry | Said no cry |
|---|---|---|
| **Cry** | 29 | 1 |
| **Other sound** | 6 | 24 |

Precision 0.83, recall 0.97, F1 0.89. The median time from the start of a cry clip to the detection was 3.2 s and the longest 8.3 s. The false alarms were a phone alarm, child speech, a cat, singing, laughter and music. When cries came close together the board joined them into one longer alarm. The clips were loud and close, so a cry far from the board may be harder to find. Precision here cannot be compared with the PC test because half of the played clips were cries.

Results per clip: `ml/results/playback_trials.csv`. Board log: `docs/evidence/p1-playback-20261223.log`.

## 8. Test results
### On the real board
| Test | Result |
|---|---|
| Start and sensors | all sensors found; example 33.5 °C, 71.8 %RH, 8.4 lux |
| Start to MQTT connection | about 6 s |
| Task timing (stats after the restart tests) | 0 late periods for audio, imu, alarm and env |
| Worst start delay seen | imu (20 ms) 0.37 ms, alarm (20 ms) 6.5 ms, env (1 s) 6.7 ms |
| Cry detector time | median 17.0 ms, longest 17.4 ms in the last 128 results (final model) |
| 14.5 minutes with played sounds | 0 lost sound blocks, 0 late periods, 0 sensor read errors |
| Free FreeRTOS heap | 6,392 B lowest |
| Smallest free stack of our tasks | 1,136 B (audio) |
| Faults: imu, light, AHT, microphone, flash | each one reported, then cleared after the fault ended |
| Wi-Fi off and on | back online 10 s after switching on; 2 events made offline were delivered |
| Frozen task | watchdog restarted the board |
| Real test alarm | shown on the phone 0.15 s after the server got it; acknowledgement reached the board |

Logs: `docs/evidence/`.

### Long run (1 hour, 23 December 2026, 22:52 to 23:52)
| Check | Result |
|---|---|
| Time | 3,614 s, no restart; the board had then run for 2 h 18 min |
| Sound | 112,545 blocks in the hour, 0 lost |
| Task periods | 0 late for audio, imu, alarm, env and telemetry |
| Sensor read errors | 0 |
| Connection | 1 connection for the whole time, 0 errors; longest gap between readings on the server 6.1 s |
| Memory | free heap 6,392 B at the start and at the end |
| Cry detector time | median 17.0 ms, longest 17.8 ms in the last 128 results |
| False cry alarms | 0 in this hour. Before the run there was 1 at 22:42 in the same room, cause unknown |

The keys were pressed in this hour for the light test. The board also reported `moved` 4 times; nobody wrote down why. Log: `docs/evidence/p1-longrun-20261223.log`.

### Keys and sensors, changed by hand
| Action | What the board recorded |
|---|---|
| UP | acknowledged a real cry alarm, later the test alarm |
| RIGHT | test alarm (pressed twice) |
| DOWN, DOWN | muted for 5 min, then sound on |
| LEFT | status page |
| Finger on the light sensor | light 8.4 to 0.0 lux, proximity 0 to 1023, `dark` event |
| Warm breath | humidity 76.5 to 83.7 %RH, temperature +0.2 °C |
| Board on its side | tilt 0.4 to 96.3 degrees, `moved` event, back to 1.4 degrees |

Log: `docs/evidence/p1-keys-sensors-20261223.log`.

Light colours seen by a person in a second round of key presses:

| State | Set in the program | Seen |
|---|---|---|
| Normal | dim green | green |
| Test alarm (RIGHT) | white | blue or cyan |
| Acknowledge (UP) | green | brighter green |
| Mute (DOWN) | white, green around it | blue or cyan inside, green outside |
| Sound on (DOWN) | cyan | blue or cyan |
| Status page (LEFT) | green = good, red = bad, blue sound bar | green, some blue at the side, no red |

The dim white looks blue or cyan to the eye, so mute and sound on are hard to tell apart by colour. The clicks are different: one for mute, two for sound on.

### Alert time from the board to the phone
A phone played 10 cry clips beside the board. The board had to detect each cry and the same phone had to show the alert. "Shown" is the time when Android accepted the notification.

| 10 trials with the app open on the screen | Median | Shortest | Longest |
|---|---|---|---|
| Board detects the cry to notification | 0.19 s | 0.18 s | 0.46 s |
| Sound starts to notification (9 trials) | 3.8 s | 1.7 s | 10.4 s |

All 10 alerts were shown. In trial 7 the first play of the clip was missed. The player repeated the clip and the second play was detected, so that trial took 10.4 s. In trial 1 the start of the sound could not be measured.

**Problem found: this phone stops the app in the background.** The first two runs had another app on the screen. The phone (TECNO, HiOS) froze our app about 5 to 10 s after it left the screen and then closed its connection.
- Run 1: 7 of 10 trials gave an alert to measure. 6 were shown: 5 in 0.2 to 0.5 s and one after 3.4 s. One was not shown before the test script acknowledged it 3 s later. One cry was missed by the board. Two trials do not count because the last alarm was still on.
- Run 2 was stopped early. The board detected 2 cries. The first alert was not shown in 30 s. Both were seen when the app was opened again.
- "Unrestricted" battery use, auto-start and locking the app in recent apps were all on. The phone still froze it.

So on this phone the alerts are reliable only while the app is open on the screen. Other phones were not tested.

Data: `docs/evidence/p1-alerts-run*` and `p1-phone-freeze.log`.

**A bug that testing found.** After a restart the board stopped for 0.7 s and lost 11 sound blocks. The network task was searching the flash log with a raised priority. After the fix the board was restarted 4 times, once by the watchdog. It lost 0 blocks.

### Full demo with one Wi-Fi failure, 24 December
The phone showed its live camera picture in a small window above the app, and its screen was recorded. A script on the PC tapped the buttons in the app, played the cry clip on the phone and switched the Wi-Fi of the board off and on.

| Step | Result |
|---|---|
| Cry sound, everything online | detected after 3.3 s, light red, alert on the phone |
| Acknowledge in the app | alarm ended, light green again |
| Event history | cry and acknowledge time shown |
| Mute and unmute from the app | both reached the board |
| Board Wi-Fi off | app shows "Monitor device is offline" |
| Cry sound without Wi-Fi | board detected it after 3.5 s and the light turned red |
| Board Wi-Fi on | online again after 9 s; the missed cry came into the app with its original time |

Logs: `docs/evidence/p1-demo-steps-20261224.log` and `p1-demo-board-20261224.log`. The video is handed in with this report.

### On the PC
| Test | Result |
|---|---|
| Firmware logic | 36 of 36 passed |
| Server (simulated board) | 151 passed |
| App | 40 unit tests passed, lint 0 errors |
| C detector against Python | 153 signals, 0 different decisions |
| cppcheck (firmware) | 0 high, 0 medium, 21 low (style only) |
| ruff, bandit (server) | ruff clean; bandit 0 high, 0 medium, 10 low |

### Not done yet
| Test | State |
|---|---|
| Purple light for a sensor fault | NOT DONE YET. Red (crying) and amber (room too warm) can be seen in the camera picture |
| Check against a reference thermometer | NOT DONE YET; the sensor is near warm parts of the board |

## 9. Limits and safety
- A missed cry is possible. In the PC test 14 of 105 were missed.
- No alert does not mean that the room is safe. The app shows when the board is offline or a sensor failed.
- Keep the station and its cable out of the sleeping area. Never attach it to a baby.
- The phone and the PC must be in the same network.
- Keep the app open on the screen. The test phone stops it in the background and then alerts come late or not at all.

## 10. Sources and help
Library versions, licences and adapted code are listed in `firmware/NOTES.md`, `backend/NOTES.md`, `mobile/NOTES.md` and `ml/NOTES.md`. The Wi-Fi driver is ported from the RT-Thread `rw007` package (Apache-2.0). Claude Code (AI assistant) wrote code, tests and documents for this project.

Repository: https://github.com/uninhabitableelbow/bca182-project1-babymonitor
