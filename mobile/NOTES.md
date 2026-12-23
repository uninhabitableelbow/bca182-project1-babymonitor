# Caregiver app (Android)

This app shows the state of the baby monitor and gives notifications.
It is a classroom prototype. It is not a medical or safety device.

**Status: built, unit tested and lint checked on a PC. The builder of the app did NOT run it on a phone or emulator.**
The coordinator ran the 09:47 build of 2026-12-23 on the TECNO KN8 and reported: install, settings, connection test, foreground service
and notifications work, and one test alarm was shown 0.15 s after the backend received it.
**The newer build (10:03, SHA-256 `c8c69555...`) was NOT yet run on a phone.** Checklist steps without a written result are NOT YET TESTED.

## Where the work stopped (2026-12-23, 10:05)

Done after the first phone test. PC tests only:

- An alert older than 60 s has the title "Earlier alert: ..." and its time. The Live list shows the age.
- The `device_offline` notification goes away, and is not shown late, when the server says the device is online and sent data after the alert.
- The `sensor_fault` notification goes away when the fault bit is clear and a later `sensor_ok` has the same sensor number.
  If this cannot be proved, the fault is shown. The alert stays in the Live list as "over" until it is acknowledged.
- "First step: allow notifications" is the first card on Live and Settings. Android's question opens by itself on the first start.

The code compiles and nothing is half-finished. Next steps:

1. Install in place. The key and the applicationId did not change, so the settings stay:
   `C:/Users/Administrator/bca182-tools/android-sdk/platform-tools/adb.exe install -r C:/xampp/htdocs/bca182-project1-babymonitor/mobile/app/build/outputs/apk/debug/app-debug.apk`
2. Check: unplug the board, wait for the offline notification, plug it in. The notification must go away.
3. Check the first-start question. It needs a new install, which deletes the settings. Do it last, or on another phone.
4. Do the open steps of the phone checklist.

Do not delete `C:/Users/Administrator/bca182-tools/android-home/debug.keystore`. Without it an update in place is not possible.

## Versions

| Part | Version |
|---|---|
| Temurin JDK | 17.0.21.1+2 (SHA-256 checked) |
| Gradle (wrapper) | 8.14.4 (SHA-256 checked by the wrapper) |
| Android Gradle Plugin | 8.13.2 |
| Kotlin and Compose compiler plugin | 2.2.21 |
| Android platform / build-tools / platform-tools | 36 (rev 2) / 36.0.0 / 37.0.3 |
| Android command-line tools | 24.0, build 17093898 (size and SHA-1 checked with Google's repository list) |
| minSdk / targetSdk | 26 (Android 8.0) / 36 (Android 16) |
| Compose BOM, activity-compose, lifecycle, core-ktx | 2025.10.01, 1.11.0, 2.9.4, 1.17.0 |
| Coroutines, OkHttp | 1.10.2, 4.12.0 |
| Tests only | JUnit 4.13.2, MockWebServer and okhttp-tls 4.12.0, org.json 20250517 |

## Licences accepted on this PC

- **Android Software Development Kit License Agreement** (`android-sdk-license`). Google's tool wrote this acceptance when the
  packages were installed. It covers platform-tools, platform 36 and build-tools 36.0.0. No other SDK licence was accepted.
  Text: https://developer.android.com/studio/terms
- No emulator image and no Android Studio were installed. Usage statistics of the Android tools are off (`hasOptedIn: false`).
- Libraries: AndroidX, Compose, Kotlin, Coroutines, Gradle and OkHttp use Apache 2.0. JUnit uses EPL 1.0 (tests only).
  org.json is public domain (tests only). Temurin uses GPL 2 with the Classpath Exception.

The app code was written for this project. No other project was copied. The icons are simple shapes drawn for this app.
The SSE parser follows the public WHATWG HTML text.

## Build from zero

The files on this PC are in `C:/Users/Administrator/bca182-tools`: `jdk`, `android-sdk`, `gradle` (cache), `android-env.sh`.

1. Unzip a Temurin JDK 17 (https://adoptium.net).
2. Unzip the Android command-line tools (https://developer.android.com/studio) to `<sdk>/cmdline-tools/latest`.
3. Set `JAVA_HOME` (the JDK), `ANDROID_HOME` (the SDK) and, if you like, `GRADLE_USER_HOME` (the cache folder).
4. Install the packages. In version 24 the old `sdkmanager` only calls the new `android` tool:
   `android --sdk=<sdk> sdk install platform-tools platforms/android-36 build-tools/36.0.0`
5. Create the server certificate first (`backend/scripts/make_tls.py`). The app needs `ca.crt` at build time.
6. In Git Bash:

```
. C:/Users/Administrator/bca182-tools/android-env.sh
cd C:/xampp/htdocs/bca182-project1-babymonitor/mobile
./gradlew --no-daemon testDebugUnitTest lintDebug assembleDebug
```

Result: `app/build/outputs/apk/debug/app-debug.apk`, signed with the local debug key.
The first build downloads several hundred MB and took 14 minutes here. Later builds take 3 to 6 minutes.

### The certificate

The build copies `<user home>/bca182-secrets/tls/ca.crt` to a raw resource under `app/build/` (ignored by Git).
Another path: `-PcaCert=C:/path/ca.crt`. The build stops if the file has a private key in it.
If the file does not exist, the build still works, prints a warning, and the app says that the certificate is missing.
**If the CA is made again, build and install the app again.** A new server certificate from the same CA needs no new app.
The token and the server address are not in the APK. They are typed in the app.

## Install over USB

1. Turn on USB debugging on the phone and connect it. Accept the question on the phone.
2. `C:/Users/Administrator/bca182-tools/android-sdk/platform-tools/adb.exe devices` must show `device`.
3. `adb.exe install -r app/build/outputs/apk/debug/app-debug.apk`

`-r` keeps the settings. If Android reports a different signature, uninstall the old app first.
On some Tecno phones a security question also appears on the phone. Accept it.

## Screens

- **Live:** one status line, open alerts with *Acknowledge*, room values, device state, server and device connection, time of the last update.
  Values older than 20 s, or without a live connection, are grey and say "Old data" with their age.
  The status line says "unknown" when the server, the device or the microphone does not work. It never says that all is fine.
- **History:** newest first, type filter, text search, *Load older events*, acknowledged state.
  Tap an event to see the readings from one minute before to one minute after.
- **Settings:** address, token, connection test, start/stop monitoring, notification and battery settings, limits, mute, test alarm.

## How alerts work

- A foreground service reads `/api/v1/stream`. It connects again after 1, 2, 4, 8, 16 and then 30 s (each up to 20 % different),
  and at once when the phone gets a network. A stream that is silent for 25 s counts as lost.
- Notification channels: *Baby crying* (alarm sound and **alarm volume**), *Room conditions*, *Device and connection faults*,
  *Test alarms*, *Information*, *Monitoring status*.
- Each alert is shown once. The key is the alert id plus the receive second, so a new server database cannot hide new alerts.
  It is stored, so a restart does not repeat old alerts.
- After an interruption only the newest missed alert of each type gives a notification. The Live screen lists all open alerts.
- If the server is lost for 30 s, or the device is silent for 30 s and the server sent no alert, the app gives its own fault notification.
  When all works again it gives a silent "working again" message.
- The backend adds two types that are not in `docs/contract.md`. `device_offline` is shown as a device fault. `device_online` is shown as a recovery in History.
- `shown_ts` is the time just after Android accepted the notification. It is not the time when the screen lit up or the sound started.
  It is corrected with the clock offset from `GET /state` (shortest round trip of the last ten minutes; error at most half of that round trip).
  If Android blocks the notification, nothing is reported as shown.
- For the latency test, `adb logcat -s BabyMonitor` prints alert id, type, board event id and phone time. It prints no token and no readings.

## Permissions

| Permission | Why |
|---|---|
| INTERNET | HTTPS to the local server |
| ACCESS_NETWORK_STATE | Connect again as soon as a network is back |
| POST_NOTIFICATIONS | Asked on Android 13+. Without it there are no alerts, and the app says so |
| FOREGROUND_SERVICE, FOREGROUND_SERVICE_CONNECTED_DEVICE | Keep listening when the app is closed |
| CHANGE_NETWORK_STATE | Android 14+ requires one permission from a fixed list for the `connectedDevice` type. The app does not change networks |
| WAKE_LOCK | Keep the processor awake to notice a lost connection |

`connectedDevice` is Android's type for work with an external device over a network. It has no time limit.
`dataSync` was not used: Android 15+ stops it after 6 hours in 24.

Checked for Android 16 (API 36) in the official documents: this service type has no timeout, edge-to-edge layout is handled with
system bar and camera cut-out insets, and the Back action uses the new API. Android 16 does not need a local network permission.
Android 17 needs `ACCESS_LOCAL_NETWORK`, but only for apps with target 37.

## Security

- HTTPS only. Only the project CA is trusted, not the certificates of the phone. The host name or IP check stays on. Redirects are not followed.
- The token is encrypted with AES-GCM. The key stays in the Android Keystore. The app never shows a saved token again.
- The saved token is not sent to a different address: a new address needs the token again. Backup of app data is off.
- Android's `EncryptedSharedPreferences` is deprecated, so the Keystore is used directly.

## Tests on the PC

Command: `./gradlew --no-daemon testDebugUnitTest lintDebug assembleDebug` (2026-12-23). Real result: `BUILD SUCCESSFUL in 7m 5s`,
**40 tests passed, 0 failed**.

```
DedupTest: listIsLimited, reusedIdFromNewDatabaseIsNew, sameAlertOnceAlsoAfterRestart
InputTest: addresses, limitChecks, tokenRules
JsonTest: badMessagesThrowBadData, errorDetailTextAndList, eventsPageAndNullFields, stateIsParsedAndNullStaysNull, stateWithoutReadingOrFlagsIsNotFresh
NetworkTest: blockedNotificationIsNotReportedAsShown, certificateForAnotherAddressIsRefused, certificateFromAnotherAuthorityIsRefused, endedProblemsAreNotShownAsNewAndOldNotificationsGo, engineReconnectsShowsOnceAndReportsCorrectedTime, eventQueryIsEncoded, healthIsSentWithoutToken, httpErrorsAreExplained, missingCertificateFileIsReported, postBodiesFollowTheContract, redirectIsNotFollowed, refusedTokenIsShownAsLostConnection, sendsTokenAndParsesState, silentStreamTimesOut, timeoutAndUnreachableAreExplained
SseTest: byteOrderMarkIsIgnored, eventWithoutDataOrWithoutEndIsNotSent, eventsCommentsAndMultiLineData
StatusTest: backendDeviceEventsAreFaultAndRecovery, cryAndFaults, endedOfflineAlertIsNotTheHeadline, onlyFreshConnectedDataIsOk, phoneNoticesLostServerAndSilentDevice, sensorRecoveryNeedsTheSameSensorAndALaterEvent, unknownEventTypeIsNeverSilent
TimingTest: backoffGrowsStopsAt30sAndResets, clockOffsetForgetsOldSamplesAndIgnoresClockJumps, clockOffsetUsesShortestRoundTrip, staleAfter20Seconds
```

During development one test failed twice (`silentStreamTimesOut`). The test was wrong, not the app: the fake server used HTTP/2 and ended the stream.
The test now uses HTTP/1.1 like the real backend.

Android lint: **0 errors, 11 warnings**. All 11 say that a newer version of Gradle or a library exists. The versions were kept on purpose,
because they work together. Two earlier warnings about parameter order were fixed. Report: `app/build/reports/lint-results-debug.txt`.

Build without the certificate (`-PcaCert=C:/does/not/exist.crt`): `BUILD SUCCESSFUL`, with the expected warning.
APK check: the API token and the server address are not in the APK. The public CA certificate is.

All values in the tests are invented and exist only in `app/src/test`. The app itself has no sample data.
The network tests use a local fake server, not our backend.
The Android parts (service, notifications, Keystore, screens) have no automatic tests. They need the phone checklist.

## Phone checklist

Write date, result and evidence for each step. Test phone: TECNO SPARK 50 5G (KN8), Android 16, API 36.

**Prepare the phone (HiOS can stop the service, so do this first).** Names can differ between HiOS versions.
HiOS advice source: https://dontkillmyapp.com/tecno. **Checked on this phone on 2026-12-23: steps 2, 3 and 6 were done and HiOS still froze the app 5 to 10 s after it left the screen.** Keep the app open during tests.

1. Connect the phone to the same Wi-Fi as the PC.
2. Android settings > Apps > BCA182 Baby Monitor > Battery: choose *Unrestricted* or *No restrictions*.
3. Phone Master > Toolbox > *Auto-start management*: allow the app.
4. Battery settings: turn off power saving management for this app. Turn off *Power Marathon* / *Power Boost* during tests.
5. *Sleep Mode Optimization*: turn it off. It can turn on airplane mode at night, and then no alert can arrive.
6. Open recent apps and lock the app (lock icon). Do not use "clean" or "boost" buttons.
7. Set the **alarm** volume to an audible level. The cry alert uses it.

**First start**

8. Open the app. Android asks for notifications: allow them. Live must say "Not set up", not "No alert now".
9. Settings: enter `192.168.1.12:8443` and the token (`api_token` in the secrets file). Tap *Save*, then *Test connection*.
10. Test a wrong token and a wrong address. Each must give a clear error. Then enter the right ones again.
11. Tap *Start monitoring*. A "Baby monitor is listening" notification must stay.
12. Check that no text is hidden behind the status bar, the camera or the navigation bar, upright and sideways.

**Normal use**

13. Live values change about every 5 s. Compare them with the device or its serial output.
14. Tap *Test alarm*. A "Test alarm" notification must appear.
15. Play a licensed cry sound near the board. "Baby crying" must appear. Tap *Acknowledge* in the notification. History must show it as acknowledged.
16. Do step 15 again with the app closed and the screen locked, and again after 30 minutes with the screen off and the USB cable removed.
17. Do at least 10 cry trials for the delivery test. Record successes, failures and times.
18. History: filter by type, search `cry`, load older events, open an event and see its readings.
19. Change a limit, save it, tap *Load again*. Test mute and unmute.

**Failures**

20. Unplug the board. After about 20 s Live must say "unknown" and "Old data", and a fault notification must appear. Plug it in: the fault notification goes away and a silent recovery message appears.
21. Stop the server. Within about 1 minute "no server connection" must appear. Acknowledge must fail with a clear text. Start it: the app connects again by itself.
22. Turn the phone's Wi-Fi off and on. The app must connect again. An alert from that time must appear late, and only once.
23. Turn notifications off for the app. Live must show "First step: allow notifications". Turn them on again.
24. Restart the phone. **Monitoring does not start by itself.** Open the app once and check that it starts.
25. Largest font size, dark theme and TalkBack: all text readable, all buttons usable.

## Known limits

- Alerts need the phone and the PC on the same local network.
- After a phone restart, or if HiOS stops the app, there are no alerts until the app is opened.
- Holding the processor awake uses more battery. The amount is NOT YET MEASURED.
- Android can make repeated notifications quieter. Check this during the 10 trials.
- If Android or HiOS stops the app, it cannot warn about itself. Look for the "listening" notification.
- The app is in English only. The APK is a debug build for class use, not for a store.
- Server times are shown in the phone's time zone.
