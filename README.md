# Esp32-Energy-Collector
## Bluetooth energy data collector

This device finds JK BMS and Atorch energy meters nearby, reads them over Bluetooth Low Energy and stores all their parameters in Firebase Realtime Database. By default every device is read once in 5 minutes. For a limited time the readings can be written every 5 to 60 seconds. The structure, scripts and behaviour follow [Esp32-Smart-Light](https://github.com/abajavascript/Esp32-Smart-Light), the data is meant to be shown by [firebase-termo](https://github.com/abajavascript/firebase-termo).

The folder and the main file are named `Esp32-Enegrgy-Collector`: Arduino requires both names to be the same.

### Supported devices

| Device | Protocol source | Status |
| --- | --- | --- |
| JK BMS, hardware 11 and later (JK02_32S) | [jk-bms](https://github.com/abajavascript/jk-bms) | decoder checked on captured frames |
| JK BMS, hardware below 11 (JK02_24S) | [jk-bms](https://github.com/abajavascript/jk-bms) | offsets are not verified on a real device |
| Atorch S1WP, GR2PWS (AC meters) | [atorch-s1wp](https://github.com/abajavascript/atorch-s1wp) | decoder checked on a captured S1WP frame |

Other Atorch meters (for example DC) have another field layout. Their frames are only printed to Serial.

### How it works

- **Search.** At start, once an hour and on the `rescan` command. Also when no device is known, or when a known one did not answer 3 times in a row. The Bluetooth name does not matter: a candidate is any device that advertises service `0xFFE0`.
- **Type.** After connecting, the device waits 3 seconds for an Atorch frame (`FF 55`). If there is none, it sends the JK request for device information and waits for a JK frame (`55 AA EB 90`). A device that answers neither is left alone until the next search.
- **Reading.** Connect, read, disconnect, one device after another. Between the readings the BMS is free for the phone. While the phone is connected to the BMS, the BMS cannot be read; it is tried again in the next cycle.
- **Silent devices.** If a device did not answer last time, a 4 second search runs before the next readings. A lost device is connected to only when a search has seen it since the previous cycle.
- **Recovery.** When a device with a signal of -85 dBm or better is visible but refuses to connect in 2 cycles in a row, and no other device can be read either, Bluetooth is restarted, at most once an hour. The same happens when the search itself does not start. If that does not help, the board restarts, at most once in 6 hours and only when no readings wait for the upload. If the restart of Bluetooth itself hangs for 30 seconds, the board restarts at once. Each step is in the journal as `recover`.
- **Live mode.** The connections stay open until the time is over. Up to 3 devices at once, the others are skipped until the end.
- **Without internet** up to 24 readings wait in RAM with their own time. After that the oldest are lost. A restart clears them.
- **Safety.** Only the two JK read requests `0x96` and `0x97` are ever sent. Passcodes in the JK device information frame are not read. Nothing is written to a device recognized as Atorch.

## Firebase structure

`{esp}` is the MAC of the board, `{ble}` is the Bluetooth MAC of a device, both with dashes. Everything lives under the board.

| Path | Content |
| --- | --- |
| `/sensorsList/{esp}` | `mac`, `ip`, `diagnostics` |
| `/sensors/{esp}/last` | `time`, `devices` (found), `online` (answered last time), `freeHeap`, `minFreeHeap`, `maxAllocHeap` in bytes |
| `/sensors/{esp}/start/time`, `/uptime/{esp}/...` | start and working time |
| `/sensors/{esp}/config` | configuration, see below |
| `/sensors/{esp}/scan` | last search: all devices in range with `name`, `rssi`, `ffe0`, `conn` (accepts connections) |
| `/sensors/{esp}/events/...` | journal: `boot`, `config`, `scan`, `found`, `lost`, `restored`, `live`, `recover` |
| `/sensors/{esp}/devices/{ble}/info` | `type`, `name`, `mac`, `model`, `hw`, `sw` |
| `/sensors/{esp}/devices/{ble}/settings` | JK BMS settings from frame `0x01` (OVP/UVP, currents, temperatures, switches, controls, `time`) |
| `/sensors/{esp}/devices/{ble}/last` | last reading with `time` and `rssi` |
| `/energy/{esp}/{ble}/yyyy/mm/dd/hh/nn/ss` | history, one JSON for one reading |

Time is local (Kyiv). `time` in `devices/{ble}/last` includes seconds, `time` in `/sensors/{esp}/last` does not.

The database rules must allow the user from `secret.h` to write to `/energy`.

Realtime Database limits the stored volume and the traffic, not the number of records, so all parameters are written.

### Reasons in `lost` events

The note of a `lost` event tells how the last attempt ended. `rc` is a NimBLE error code, the time is counted from the start of the attempt.

| Note | Meaning |
| --- | --- |
| `connect timeout 6000ms` | neither a connection nor an error was reported |
| `connect rc=13 5003ms` | connecting failed, 13 is the normal timeout |
| `connect dropped` | the link broke right after connecting |
| `service`, `characteristic`, `subscribe` | connected, but `0xFFE1` could not be used |
| `no data`, `live no data` | connected, but no valid frame arrived; `rx` is the number of bytes received |
| `link lost` | the link broke while waiting for data |
| `s1c0i1x0a2` | JK frames received: settings, cell info, device info, damaged, confirmations of commands |
| `not visible` | the device was not seen by the search, no connection was tried |

### Reading of a JK BMS

| Key | Meaning |
| --- | --- |
| `v`, `i`, `p` | voltage V, current A (negative = discharge), power W |
| `soc`, `soh` | charge and health, % |
| `rem`, `full` | remaining and full capacity, Ah |
| `cyc`, `cycAh` | cycles, total cycle capacity Ah |
| `cells[]`, `res[]` | cell voltages V, wire resistances Ohm |
| `cMin`, `cMax`, `cAvg`, `cDelta` | cell voltage summary, V |
| `tMos`, `t1`..`t5` | temperatures, C. `t3`..`t5` are left out when they read 0 |
| `bal`, `balAct` | balance current A; 0 off, 1 charging, 2 discharging |
| `chg`, `dsg` | charge and discharge MOSFET, 0/1 |
| `err`, `wireWarn` | bit masks of errors and of wire resistance warnings |
| `run` | total working time, s |

### Reading of an Atorch meter

| Key | Meaning |
| --- | --- |
| `v`, `i`, `p` | voltage V, current A, power W |
| `e`, `price` | energy kWh, price as sent by the meter |
| `f`, `pf` | frequency Hz, power factor |
| `t` | temperature, C |
| `run`, `stby` | working time s, standby value as sent by the meter |

## Commands

Write a string to `/commands/{MAC}`, here the MAC keeps its colons. The device replaces it with `Done ...` or `Error ...`.

| Command | Action |
| --- | --- |
| `refresh` | read all devices now and store the diagnostics. In live mode only the diagnostics and the state |
| `rescan` | search for devices now |
| `live:<seconds>:<minutes>` | write every 5..60 seconds for 1..60 minutes, for example `live:5:2` |
| `live:off` | end the live mode earlier |
| `save-config`, `save` | write the configuration to `/sensors/{esp}/config` |
| `load-config`, `load` | read the configuration from there and keep it in the device |
| `reset` | return to the default configuration |

Until the web app has buttons for these, commands other than `refresh` can be entered in the Firebase console.

## Configuration

```json
{"pollInterval":300,"scanInterval":3600,"scanDuration":10,"add":[],"ignore":[]}
```

| Key | Meaning |
| --- | --- |
| `pollInterval` | seconds between readings, 30..86400 |
| `scanInterval` | seconds between searches, 300..86400 |
| `scanDuration` | duration of a search, 3..30 seconds |
| `add` | Bluetooth MACs of devices that do not advertise `0xFFE0`, up to 16 |
| `ignore` | Bluetooth MACs of devices never to connect to, for example of a neighbour, up to 16 |

To change it: send `save-config`, edit `/sensors/{esp}/config`, send `load-config`. A wrong value is refused with `Error ...` and the old configuration stays. Up to 8 devices are kept.

If your device is not found, look for its MAC in `/sensors/{esp}/scan` and put it into `add`.

## Implementation

- Board: ESP-WROOM-32 DevKit, 4 MB flash, no additional parts.
- Partition scheme `min_spiffs`: two OTA slots of 1920 KB. The firmware with Bluetooth does not fit into the default slots of 1280 KB.
- All Bluetooth work runs in its own task (`ABleCollector.cpp`), because connecting blocks for seconds. Firebase is called from `loop()` only.
- `WiFi.setSleep(false)` must not be used: with Bluetooth enabled the ESP32 aborts.
- During OTA the Bluetooth connections are closed.

| File | Purpose |
| --- | --- |
| `Esp32-Enegrgy-Collector.ino` | `setup()`, `loop()`, commands and uploads |
| `ABleCollector.*` | search, connections, live mode, queue of readings |
| `AJkBms.*`, `AAtorch.*` | protocol decoders |
| `AEnergyDevice.*` | structure of a reading and its JSON |
| `AEnergySelfTest.*` | check of the decoders on captured frames |
| `AFirebase.h` | everything written to and read from Firebase |
| `ADeviceConfig.*` | configuration in EEPROM (NVS) |
| `AEventLog.*` | journal of events |
| `ADirectOTA.h` | update over Wi-Fi where the computer connects to the board, port 3233 |
| `AWiFi.*`, `ABasicOTA.h`, `ANTPTime.*`, `ADiagnostics.*`, `AParseJSON.*` | same purpose as in Esp32-Smart-Light |

Passwords are in `secret.h`, which is not stored in git. Without it the defaults from the headers are used.

To check the decoders on the device, uncomment `ENERGY_SELF_TEST` in `AEnergySelfTest.h`. The result is printed to Serial at start.

### Libraries

[Firebase ESP32 Client](https://github.com/mobizt/Firebase-ESP32) 4.4.17, [NimBLE-Arduino](https://github.com/h2zero/NimBLE-Arduino) 1.4.3 (2.x has another API), [NTPClient](https://github.com/arduino-libraries/NTPClient) 3.2.1, Time 1.6.1, [Timezone](https://github.com/JChristensen/Timezone) 1.3.2, [WiFiManager](https://github.com/tzapu/WiFiManager) 2.0.17, ESP32 core 2.0.17.

Build and flashing, including the first flashing over Esp32-Smart-Light: [README-scripts.md](README-scripts.md).
