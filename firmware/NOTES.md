# Baby monitor firmware (RT-Spark, STM32F407ZGT6)

Classroom prototype. It is not a medical or safety device.
Interface to the other parts: `../docs/contract.md`.

**State on 2026-12-23: the first version ran on the board (logs: `../docs/evidence/p1-first-boot.log`, `p1-faults.log`).**
It had one timing bug. The bug is fixed in this version (section 9a). **This version has not run on the board yet.**
**The classifier weights in `../ml/export` were still marked `UNTRAINED` when this was built.** Cry results mean nothing until the ML part exports trained weights. Then only a rebuild is needed.

## 1. What was built

- Audio: microphone M1 -> ES8388 -> I2S -> circular DMA, 15997 Hz. Mono = (L - R) / 2.
- Cry classifier on the board (`../ml/export/cry_detect.c`). No audio leaves the board.
- Sensors: ICM20608 (tilt, moved), AP3216C (light, proximity), AHT (temperature, humidity).
- Alarm rules with acknowledge, mute and test. Output on LED matrix, LEDs and buzzer.
- Wi-Fi, MQTT 5, signed messages, commands with replay check.
- Event log in flash. It is also the offline queue.
- Serial console, watchdog, fault injection.

Code layout:

| Folder | Content |
|---|---|
| `App/Logic` | Logic without hardware or RTOS. Tested on the PC. |
| `App/Src`, `App/Inc` | Tasks and drivers |
| `App/CryStub` | Stub classifier. It never detects a cry. |
| `Core`, `Drivers`, `Middlewares` | CubeMX code and libraries |
| `scripts` | Build scripts |
| `tools/micdump.py` | Saves a test clip on the PC (test build only) |

## 2. Build and run

```
pio run -e rt_spark                 # firmware
pio run -e rt_spark -t upload       # flash (coordinator only)
pio run -e rt_spark_micdump         # test build with the console command micdump
pio test -e native                  # logic tests on the PC
pio check -e rt_spark               # cppcheck
```

- Secrets come from `~/bca182-secrets/secrets.ini`, or from the file named in `BCA182_SECRETS`.
  `scripts/secrets_header.py` writes them to `.pio/build/<env>/generated/p1_secrets.h`. Values are never printed.
- If the file is missing or the ssid is blank, the firmware builds and runs offline.
- `firmware.elf` and `firmware.bin` contain the secrets. Never copy them out of `.pio`.
- Trained model or stub: one line in `platformio.ini`, `[cry] flags = -D CRY_MODEL_STUB=0` (0 = `../ml/export`, 1 = stub).

Versions: platform ststm32 20.0.0, FreeRTOS 10.3.1, lwIP 2.1.2, coreMQTT 5.0.2, native 1.2.1, Unity 2.6.1.

## 3. Keys, matrix and sound

| Key | Action | Feedback |
|---|---|---|
| UP (PC5) | acknowledge | green blinks; grey if there was nothing to acknowledge |
| DOWN (PC1) | mute 5 min / sound on | white blinks / cyan blinks, one or two clicks |
| RIGHT (PC4) | test alarm (5 s) | white blinks, test sound |
| LEFT (PC0) | status page (6 s) | see below |

| Matrix | Meaning |
|---|---|
| dim green | normal |
| red, fast | crying |
| red, slow | a cry ended and nobody acknowledged it |
| amber, blinking | temperature or humidity alarm |
| dim red / dim amber | acknowledged, cause still present |
| purple, slow | device fault |
| blue, slow | no connection to the server |
| last LED white | muted |

Status page: LEDs 0-9 are AHT, AP3216C, ICM20608, microphone, flash, clock, audio without loss, Wi-Fi, server, sound on.
Green = good, red = bad. LEDs 10-18 are a sound level bar. A cry always replaces this page.
Buzzer volume is 15 %. The LCD page is optional. Nothing needs it.

## 4. Pins

| Part | Pins |
|---|---|
| ES8388 / I2S3 | MCK PC7, WS PA15, CK PB3, SD PB5 (AF6), ext_SD PB4 (AF7) |
| Soft I2C2 | SCL PF1, SDA PF0: ES8388 0x10, AP3216C 0x1E, ICM20608 0x68 |
| Soft I2C3 | SCL PE0, SDA PE1: AHT 0x38 |
| SPI2 | SCK PB13, MISO PC2, MOSI PC3 |
| RW007 Wi-Fi | CS PF10, INT PG11, RESET PG15 |
| W25Q flash | CS PB12 |
| Matrix (19 x WS2812) | data PA7 (TIM3_CH2), enable PF2 low |
| Buzzer | PB0 (TIM8_CH2N) |
| LEDs | red PF12, blue PF11, active low |
| Keys | UP PC5, DOWN PC1, LEFT PC0, RIGHT PC4, active low |
| Console | USART1, 115200 8N1 over ST-LINK |
| LCD | FSMC NE3 PG10, D/C PD13, RST PD3, backlight PF9 |

## 5. DMA and interrupts

| DMA1 stream | Channel | Use |
|---|---|---|
| 2 | 2 | I2S3ext receive (microphone), circular, half and full interrupt |
| 5 | 5 | TIM3_CH2, LED matrix |
| 7 | 0 | SPI3 transmit, one zero, circular, no interrupt |

SPI2 is polled, so streams 3 and 4 are free. There is no conflict.

| Interrupt | Priority | Work |
|---|---|---|
| EXTI15_10 (RW007) | 5 | wakes the Wi-Fi transfer task |
| SPI2 | 5 | not used by the polled driver |
| DMA1 Stream2 | 6 | time stamp, wakes the audio task |
| DMA1 Stream5 | 6 | matrix frame finished |
| USART1 | 7 | console input, log output |
| TIM6, SysTick, PendSV | 15 | HAL tick, RTOS |

5 is the highest priority that may call FreeRTOS functions.

## 6. Tasks

| Task | Prio | Stack (words) | Period | Why this priority |
|---|---|---|---|---|
| audio | 47 | 384 | 32 ms (DMA) | a block must be copied before the DMA comes back |
| imu | 45 | 640 | 20 ms | fixed 50 Hz sampling |
| wifi_xfer | 40 | 512 | on demand | the module waits for the host |
| tcpip | 40 | 512 | on demand | lwIP |
| alarm | 38 | 768 | 20 ms | keys, sound and lights react quickly; feeds the watchdog |
| wifi_handle | 32 | 512 | on demand | Wi-Fi events and frames |
| cry | 30 | 768 | 32 ms, result every 0.512 s | long calculation, so below all short tasks |
| env | 26 | 768 | 1 s (AHT 2 s) | slow sensors |
| console | 22 | 1024 | on input | must not disturb the measurements |
| logger | 20 | 768 | on event | a flash erase may be slow |
| net | 18 | 1024 | loop | may block for seconds, so it is last |

- Audio and sensing never wait for the network. They only copy into the shared status, or post to a queue without waiting.
- 34 audio blocks (1.09 s) are the buffer between audio and cry. A lost block is counted and sets fault bit 6.
- Watchdog: 4 s. The alarm task feeds it only if audio, imu, cry and alarm all checked in during the last second.

## 7. Memory (from the linker, not from the board)

| Build | SRAM of 128 KB | CCM of 64 KB | Flash of 1 MB |
|---|---|---|---|
| `rt_spark` | 117432 B (89.6 %) | 64528 B (98.5 %) | 193832 B (18.5 %) |
| `rt_spark_micdump` | 126184 B (96.3 %, tight: short tests only) | 64528 B (98.5 %) | 194952 B (18.6 %) |

- SRAM that is left (about 13 KB) is for the main stack and the newlib heap.

- FreeRTOS heap: 52 KB in CCM. Task stacks and queues are there. DMA buffers are not, because DMA cannot reach CCM.
- Largest items: classifier state 23.0 KB, audio pool 34 KB (23 KB in SRAM, 11 KB in CCM), lwIP pools 12.4 KB and heap 10 KB, Wi-Fi packets 12 KB, DMA buffer 4 KB.
- Free FreeRTOS heap: 8040 B measured with the first version. This version: NOT YET MEASURED. Calculated: about 6 KB, because the heap is 4 KB smaller and three stacks are 2.5 KB smaller.

## 8. Flash use (W25Q)

The last 64 sectors (256 KB) are the event log. The 2 sectors before it hold the settings.
The settings are the boot number, the last command number and the alert limits.
Anything that Lab 4 stored in those last 66 sectors will be overwritten.
If the flash fails, up to 32 events are kept in RAM. They are still sent, but a reset loses them.

## 9. Behaviour that other parts depend on

- Event id = `boot-number`. An event leaves the queue only after the broker's PUBACK.
- If the broker says that nobody is subscribed (reason 0x10), the event stays and is sent again after 10 s.
- `age_s` uses the uptime if the event is from this boot. Otherwise it uses the clock.
  If the clock is unknown, it is the uptime: the event is at least that old.
- Reconnect wait: 2 s, doubling to 60 s. After 5 failed joins the Wi-Fi module is reset.
- A command number is saved before the command runs. The same number and cid is answered again but not run again. An older number is answered with `old n`.
- The console prints `CRYEVT id=.. t_ms=..` for a confirmed cry. `t_ms` is the board's uptime.

## 9a. The 0.7 s stall found on the board, and its fix

Seen after the watchdog reset (boot 2, `p1-faults.log`): alarm 716.8 ms late, one `cry_frame` of 729 ms, 11 audio blocks lost.

Cause: three things together.

1. After a reset, the first search for a waiting event started at the wrong place in the flash log. It read about 8100 empty records (0.6 s of CPU time).
   The first boot had an empty log, so there was no search.
2. The net task (priority 18) did this search while it held two mutexes. For each record it also took the SPI mutex.
   The Wi-Fi driver (priority 40) waited for SPI once, so the net task got priority 40.
3. FreeRTOS 10.3.1 takes such a priority back only when the task holds no mutex at all (`tasks.c`, `xTaskPriorityDisinherit`).
   So the net task kept priority 40 until the search ended.

Evidence:

- `cry_push()` uses no lock, so its 729 ms mean that a task above 30 was computing. imu (45) and audio (47) were on time.
- net used 2.27 % CPU at 27 s (about 0.62 s). In boot 1 it was 0.17 % at 37 s (about 0.06 s). `wifi_xfer` and `tcpip` used almost nothing.
- 717 ms minus the 384 ms buffer is 10.4 blocks of 32 ms. 11 were lost.
- net went online at 19.8 s. Stall 0.72 s + 2 s fault delay = 22.5 s. The `sensor_fault` 6 came at 22.54 s.

The Wi-Fi join, DHCP and the `temp_high` event were not the cause.

Changes:

- The start-up scan now remembers the oldest waiting event. The first search needs one read.
- `log 40` had the same problem when the log has fewer records. It now stops after 128 empty slots.
- The SPI bus uses a semaphore without priority inheritance. The shared status uses a very short critical section.
  So a slow task can no longer keep the priority of Wi-Fi or audio.
- The audio buffer grew from 384 ms to 1.09 s. The classifier may be stopped for 1.0 s without a lost block.
  A longer stop loses one block per 32 ms. Lost blocks are counted, and the classifier then sees a gap in the sound.
- `stats` shows the fewest free audio blocks. Its mean period was slightly too high and is now correct.

Fault times: a fault must be gone for 5 s before `sensor_ok` (`FAULT_OFF_MS`). This is by design. It avoids many events from a loose contact. Measured for the IMU: 5.04 s.
Bit 6 stays on for 10 s after the last lost block. `sensor_ok` 6 follows 5 s later, so about 15 s in total.

## 10. Tests

### PC-only, done on 2026-12-23

`pio test -e native`: **36 test cases: 36 succeeded** (test_alarm, test_crypto with RFC 4231, test_message, test_misc, test_storage).

`pio run -e rt_spark -j2`: SUCCESS, network settings found (`network ON`), weights `UNTRAINED placeholder`.

`pio run -e rt_spark_micdump -j2`: SUCCESS twice, once with a blank ssid and once with a missing secrets file. Both gave an offline build.
After the fix in 9a it was built again with the real settings: SUCCESS. So this build contains the secrets too.

Message check against the backend (PC-only, done once by hand): the C code signed telemetry (also with all sensor values null), status, event and cmd_ack with a dummy key.
`backend/app/wire.py` accepted all five. The C code accepted six commands signed by `wire.py`: five were valid, and mute with 9999 s was refused with an error text. A changed byte was rejected.

### Measured on the board by the coordinator, with other programs

- `tools/mictest`: the codec answers, 24000 stereo frames in 1500-1501 ms, no clipping. L and R are inverted copies (correlation -0.96).
  Room noise is about 45 LSB rms, mostly hum at 100-150 Hz. This firmware uses the same codec, clock and DMA settings.
- Lab 4 Wi-Fi code: joins the 2.4 GHz WPA2 network (security 0x00400004) and gets a DHCP address. A wrong ssid fails in 1-2 s.
  The TCP connection failed (-13), because no broker was running and the firewall was closed.
- This firmware changed the join code: it scans first and joins the strongest match. That change is not tested on the board.

### Measured on the board by the coordinator, first version of this firmware

- All sensors, microphone, Wi-Fi join, MQTT and the time command work.
- Every injected fault was reported and cleared. The watchdog reset worked. Two events from an offline time were delivered.
- Classifier (untrained weights, same calculation): median 17.0 ms, p95 17.1 ms, max 18.7 ms per result. One audio block: median 0.83 ms.
- 133 s after the first start: 0 lost audio blocks, 0 late periods.

### Not tested

- This version on the board: the fix in 9a, the smaller stacks, the new SPI and status locks.
- Anything in section 11 that the logs do not show, for example keys, cry sounds, replay, a broker stop and a long run.

## 11. Board test list for the coordinator (in this order)

Write down the real output of each step.

1. Check that the build prints `classifier weights: trained`. If it says `UNTRAINED`, steps 1-8 and 10-17 still make sense, but step 9 does not.
2. Flash `rt_spark`. Open the monitor at 115200. Expect the start messages, `ICM20608 at`, `ES8388 codec: configured`, `AP3216C: ready`, `AHT..`, `flash: JEDEC`, `console ready`.
3. `status`, `i2cscan`. All sensors must be ok. Expected addresses: 10, 1E, 68 and 38.
4. `mem`, `tasks`, wait 60 s, `tasks` again. Every task needs at least 200 B of free stack. Note the free heap.
5. `audio 10` in a quiet room, then with sound. Expect corr near -1, the level rising with sound, clip 0. A quiet room must not become a mic fault: wait 5 min.
6. `stats reset`, wait 5 min, `stats`. Note the periods, late counts, LOST blocks (should be 0) and the time of `cry_window` (target below 60 ms).
7. Keys: test each key in section 3. Check colours and sound. Repeat ack during `test`.
8. `sensors on`: warm the AHT, cover the light sensor, tilt the board. Then `sensors off`. Check `log`.
9. Play cry and non-cry sounds near the board (at least 40). Use `crywin on`. Note each `CRYEVT` line.
10. `fault imu`, `als`, `aht`, `mic`, `flash`, each for 10 s, then `fault none`. Expect purple, `sensor_fault`, then `sensor_ok`.
11. `fault hang`. Expect a reset after about 5 s and `last reset: WATCHDOG`.
12. Start the broker and the backend and open the firewall for port 1883. Expect `MQTT: connected`. Check that the backend shows telemetry and that the clock is set.
13. Send ack, mute, test and limits from the backend. Check the matrix and the answers. Reboot and check `limits`.
14. Send an old command again. It must be rejected.
15. `wifi off`, then `test` twice, wait 60 s. Expect blue blinking and `events waiting`. Press the reset key. Then the events must arrive once each, with `age_s`. (After the reset Wi-Fi is on again.)
16. Stop the broker for 2 min, then start it. During this time run `stats`: LOST must not grow. The board must reconnect by itself.
17. Run for at least 1 hour. Then `status`, `tasks`, `mem`, `stats`.
18. Optional: `rt_spark_micdump` build and `python tools/micdump.py COM3 5 out.wav`. Listen, then delete the file. Flash `rt_spark` again after it.

## 12. cppcheck

`pio check -e rt_spark` on 2026-12-23: PASSED. 0 high, 0 medium, 21 low (all style): 17 in `App/Src`, 2 in `App/Logic`, 2 in `../ml/export`.
Libraries and CubeMX code are not checked.

| Finding | Count | Decision |
|---|---|---|
| could be `const` (constVariable, constParameter...) | 11 | kept; five of them are fixed by a library or callback type |
| unused struct member | 8 | kept: they are fields of a hardware or wire format |
| variable scope, `cry_detect.c` | 2 | belongs to the ML part |

## 13. Known limits

- No TLS on the board. Messages are signed but not secret. They rely on the Wi-Fi encryption.
- The Wi-Fi password can have at most 31 bytes (limit of the RW007 command).
- The buzzer may be heard by the microphone. Its effect on the classifier is not tested.
- Without a coin cell the clock is lost at power-off. The backend sets it with the `time` command.
- The board does not use the `ts` of a command to check how old it is. It only uses `n`.
- If the flash and the backup registers are both lost, the last command number is lost too. An old command could then run once.
- `audio gain` and `volume` are not kept after a reset.

Points in the contract that were not exact. This is how the firmware reads them:

- `alarm` is one of `none`, `cry`, `temp_high`, `temp_low`, `hum_high`, `hum_low`, `test`.
- The argument of `mute` is called `seconds`. The new clock value of `time` is the field `ts`.
- The value of `sensor_fault` and `sensor_ok` is the bit number in `faults`. The value of `boot` is the reset cause: 1 power-on, 2 reset pin, 3 software, 4 watchdog, 5 brown-out.
- The default `cry_thr` is 0.6, the same as in the backend. The classifier's own threshold can be different. The backend default should follow the trained model.

## 14. Sources and licences

| Part | Source | Licence | Change |
|---|---|---|---|
| Drivers, start-up, board support | own Lab 4 firmware | own work | product code removed; fixes in Wi-Fi, flash, log and clock code |
| `rw007.c` | RT-Thread-packages/rw007 | Apache-2.0 | ported to FreeRTOS and HAL; module can be restarted |
| coreMQTT 5.0.2 | FreeRTOS/coreMQTT | MIT | none |
| FreeRTOS 10.3.1 | freertos.org | MIT | configuration only |
| lwIP 2.1.2 | savannah.nongnu.org/projects/lwip | BSD-3-Clause | configuration only |
| STM32 HAL, CMSIS | ST, Arm | BSD-3-Clause, Apache-2.0 | none |
| Pin map | RT-Thread BSP and SDK for RT-Spark | Apache-2.0 | facts only |
| Calendar formulas (`timeutil.c`) | Howard Hinnant, chrono date algorithms | public domain | written in C |
| High-pass filter formulas (`audio_level.c`) | Robert Bristow-Johnson, Audio EQ Cookbook | public formulas | - |
| SHA-256, HMAC | FIPS 180-4, RFC 2104; test values RFC 4231 | own code | - |
| `cry_detect.c` | `../ml` in this project | see `../ml` | none |
