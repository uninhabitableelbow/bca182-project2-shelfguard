# NOTES

## 1. What was built

- Firmware `p2-1.0` for the RT-Spark: 7 own FreeRTOS tasks, all sensors, MQTT with commands and acks, events in flash,
  LOCAL mode with the keys, watchdog, console with fault injection.
- PC side: Mosquitto with users and access rules, ingestion with a disk buffer, InfluxDB, Grafana dashboard with one alert,
  control page and CLI with a login token, one program that starts and stops everything.
- Tests on the PC, and tools that record evidence with the real board.

The base is the Lab 4 firmware of the same author (drivers, FreeRTOS, lwIP, coreMQTT). Product code and the machine learning of Lab 4 were
removed. Changes in the network code against Lab 4: QoS 1, subscriptions, user and password, last will, keep-alive 15 s, back-off, reset of
the Wi-Fi module, no delay for small packets, connection attempt limited to 5 s.

## 2. Versions

| Part | Version |
|---|---|
| PlatformIO platform ststm32 / framework-stm32cubef4 / gcc-arm-none-eabi | 20.0.0 / 1.28.3 / 1.70201.0 |
| FreeRTOS / lwIP / coreMQTT | 10.3.1 / 2.1.2 / 5.0.2 |
| native tests: MinGW / Unity | 1.50100.0 / 2.6.1 |
| Mosquitto / InfluxDB OSS / Grafana OSS | 2.1.4 / 2.10.3 / 12.4.18 |
| Python / paho-mqtt / influxdb-client / psutil / pyserial | 3.12 / 2.1.0 / 1.49.0 / 7.1.3 / 3.5 |
| pytest / ruff / requests | 8.4.2 / 0.14.5 / 2.32.5 |

InfluxDB and Grafana: the SHA-256 of the downloads was equal to the value published by the vendor.

## 3. What was tested (PC only, 23 December 2026)

| Command | Real output |
|---|---|
| `pio test -d firmware -e native` | 38 of 38 passed (before the last build; only `wifi_netif.c` changed later, it is not part of these tests) |
| `pio run -d firmware -e rt_spark -j2`, empty secrets | SUCCESS, RAM 72640 B (55.42 %), CCM 57360 B (87.52 %), flash 152116 B (14.51 %) |
| `ruff check .` | All checks passed |
| `pytest -m "not e2e"` | 72 passed, 17 deselected |
| `pytest -m e2e` (real Mosquitto, InfluxDB, Grafana; **SIMULATED** device) | 17 passed in 353.72 s |

After the end-to-end run two small changes were made and **the end-to-end test was not repeated**: dashboard details (table
columns, titles) and a finer clock for `latency_ms` in `ingest.py`. The unit tests were repeated and passed.
The dashboard and the control page were looked at in a browser with simulated data, before these changes.

Found and fixed by the tests: a name clash that broke every command of the control page; InfluxDB answers 503 for some
seconds after it says "healthy"; Grafana did not create its data folder; its first start took more than 4 minutes on the busy PC.

## 4. Not tested

- Everything on the real board. All rows of part A in `docs/verification.md` are NOT YET MEASURED.
- cppcheck: started, but stopped before it had a result. No findings are known.
- The build with the real `secrets.ini`; the real installation with `services\start.ps1`; the firewall rule.
- `run_30min.py` with the option `--serial`.


## 5. Test order for the board (coordinator)

Fill in `docs/verification.md` after each step. Stop at the first failure of steps 1 to 5.

1. **Before.** Close every serial monitor. Check that no other project uses port 1883. `lan_ip` in secrets.ini must be the
   present address of this PC. The user makes the firewall rule (README, section 4).
2. **Upload and boot (A1, A2).** Build, upload, open the console. Expect `ShelfGuard p2-1.0 ready`. Then `inventory`, `status`,
   `tasks`, `mem`. If a sensor says FAIL: `i2cscan`.
3. **Sensors without network (A3 to A6).** `wifi off`, then `sensors on`. Breathe on the sensor, use a lamp, a hand, tap, tilt.
   Leave the board flat and press RIGHT for tilt 0. `sensors off`, `log 20`.
4. **Keys and outputs (A7, A8, A25, A26).** UP, DOWN, LEFT, RIGHT, then `led`, `beep`, `ir 45`, `sd`. The keys were never tested
   before on this board: if one does not react, look at the `inventory` line of the keys while you hold it.
5. **Network (A9, A10).** `services\start.ps1`, `services\status.ps1`. Console: `wifi on`. Expect `MQTT: connected`, then
   `time` must show UTC from SNTP (needs internet; without it `ts` is 0 and the server time is used).
   Open Grafana and compare one value with the console.
   - `TCP connect ... failed`: firewall, `lan_ip`, network profile.
   - `CONNECT failed`: password. - `refused a subscription`: access rules.
6. **Commands (A11 to A15).** Web page: BLINK, ON, OFF, AUTO, buzzer ON. Key UP, then remote ON within 60 s. Then
   `tools\bad_commands.py`.
7. **Faults (A16 to A18).** `wifi off`, make an event, press keys, `wifi on`. Then each `fault ...` command, with
   `fault none` after each one.
8. **Trials (A21).** `tools\command_trials.py`.
9. **Recovery (A22).** `tools\recovery_test.py`. Make an event during the 30 s.
10. **Watchdog and power (A19, A20).** `fault hang`, then pull the USB cable for 1 minute.
11. **Long run (A23, A24).** Restart the board, close the serial monitor, `tools\run_30min.py --serial COM3`.
    Do not touch the board. Take the Grafana screenshot (time range 1 hour) right after it.
12. `services\stop.ps1`.

## 6. Known limits

- Nothing of this firmware was tested on the board by its author. MQTT on the board is the biggest open risk.
- "Actual" output means that the driver finished. Nobody measures the light or the sound.
- Telemetry during an outage is lost on purpose (gap in `seq`). Events are kept: 4096 in flash.
- `door_open` uses light. In a dark room an open door is not seen. A dark cabinet with a closed door is needed.
- The event limits are project choices. The room was at about 73 %RH in Lab 4, so `humid` (80 %) can come by itself.
- MQTT without encryption, one administrator token for InfluxDB, no user accounts for the control page (one token).
- The PC programs are ended hard (Windows). The ingestion keeps its data on disk; the broker saves its state every 30 s.
- The response time contains the 20 ms poll of the network task and the Wi-Fi module.
- Only one project can use port 1883 at a time.
- The LCD is not used (white screen in Lab 2 and Lab 4).

## 7. Sources and licences

| Part | Source | Licence | Change |
|---|---|---|---|
| HAL, CMSIS, CubeMX start code | STMicroelectronics, Arm | BSD-3-Clause, Apache-2.0 | configuration |
| FreeRTOS kernel | Amazon | MIT | configuration; heap in CCM |
| lwIP | SICS and authors | BSD-3-Clause | configuration |
| coreMQTT | Amazon | MIT | as used in Lab 4; own transport in `mqtt_link.c` |
| `rw007.c` (SPI protocol) | RT-Thread `rw007` package | Apache-2.0 | port to FreeRTOS and HAL, reset function |
| pin numbers | RT-Thread board support packages for RT-Spark | Apache-2.0 | only facts |
| Unity | ThrowTheSwitch | MIT | none |
| paho-mqtt | Eclipse | EPL-2.0 / EDL-1.0 | none, installed by pip |
| influxdb-client, psutil, pyserial, requests, pytest, ruff | PyPI | MIT, BSD-3, BSD-3, Apache-2.0, MIT, MIT | none, installed by pip |
| Mosquitto | Eclipse | EPL-2.0 / EDL-1.0 | none, not in this repository |
| InfluxDB OSS 2 | InfluxData | MIT | none, not in this repository |
| Grafana OSS | Grafana Labs | AGPL-3.0 | none, not in this repository |

Claude Code (AI assistant) wrote code, tests and documents. No other student's project was used.
