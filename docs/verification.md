# Verification matrix

Rules: a result is written only after the test was done. **NOT YET MEASURED** = the test was not done on the real board.
Part B was done on the PC only, with a SIMULATED device. It does not prove that the board works.

## A. Real board

Do the tests in the order of [NOTES.md](../NOTES.md), section 5. Write the observed text or number, the date and pass/fail.

| # | Input | Expected | Observed | Pass/fail |
|---|---|---|---|---|
| A1 | Upload, reset | boot text, `ShelfGuard p2-1.0 ready`, all tasks run | NOT YET MEASURED | - |
| A2 | `inventory` | AHT, AP3216C, ICM20608, flash: ok; WHO_AM_I shown | NOT YET MEASURED | - |
| A3 | Breathe on the AHT | humidity rises | NOT YET MEASURED | - |
| A4 | Lamp on, lamp off | light changes; `door_open` at 30 lux or more, `door_closed` at 10 lux or less | NOT YET MEASURED | - |
| A5 | Hand near the sensor | proximity rises, event `near` | NOT YET MEASURED | - |
| A6 | Tap the board; tilt it more than 10° | event `moved`, red matrix | NOT YET MEASURED | - |
| A7 | Keys UP, DOWN, LEFT, RIGHT | functions of architecture.md, section 4 | NOT YET MEASURED | - |
| A8 | `led`, `beep` | both LEDs seen, quiet beep | NOT YET MEASURED | - |
| A9 | Start the PC programs, reset the board | `MQTT: connected`, blue LED on | NOT YET MEASURED | - |
| A10 | Look at Grafana | all sensor panels change, LIVE | NOT YET MEASURED | - |
| A11 | Web page: indicator BLINK | matrix blinks, ack accepted, actual = BLINK | NOT YET MEASURED | - |
| A12 | Web page: buzzer ON, wait | beeps, stops after 10 s, status OFF | NOT YET MEASURED | - |
| A13 | Key UP, then remote ON | ack `local_override`, output unchanged | NOT YET MEASURED | - |
| A14 | 65 s later: remote ON | accepted | NOT YET MEASURED | - |
| A15 | Unknown mode, broken JSON (section 5.6 of the notes) | `unknown_mode`, `malformed_json`, output unchanged | NOT YET MEASURED | - |
| A16 | `wifi off`, press keys, make an event, `wifi on` | keys and matrix work, event arrives with its real time | NOT YET MEASURED | - |
| A17 | `fault imu`, then `fault none` | `null` values, gap in Grafana, `sensor_fault`, then `sensor_ok` | NOT YET MEASURED | - |
| A18 | `fault aht`, `fault als`, `fault flash`, `fault matrix`, `fault net` | fault bit or new connection, other functions go on | NOT YET MEASURED | - |
| A19 | `fault hang` | watchdog reset, boot number + 1, last reset: watchdog | NOT YET MEASURED | - |
| A20 | Pull the USB cable | OFFLINE in Grafana after about 23 s, then NO DATA | NOT YET MEASURED | - |
| A21 | `command_trials.py` (20 commands) | min/median/max of the response time | NOT YET MEASURED | - |
| A22 | `recovery_test.py` | reconnects alone, no reset, stored events arrive | NOT YET MEASURED | - |
| A23 | `run_30min.py --serial COM3` | about 360 messages, no reset, stable memory | NOT YET MEASURED | - |
| A24 | `stats` after the run | jitter and late periods | NOT YET MEASURED | - |
| A25 | `ir 45` | the receiver reports the frame | NOT YET MEASURED | - |
| A26 | `sd` with a card | card size | NOT YET MEASURED (no card) | - |

## B. PC only, SIMULATED device, 23 December 2026

Real Mosquitto, InfluxDB and Grafana processes, own ports, passwords and test bucket. `pytest -m e2e`: 17 passed.

| Input | Expected | Observed | Pass/fail |
|---|---|---|---|
| Telemetry | stored in InfluxDB with the device time | as expected | pass |
| Command BLINK, then the same id again | actual BLINK; `duplicate`, not applied | as expected | pass |
| 4 wrong commands | refused with the right reason, output unchanged | as expected | pass |
| Local key, then remote ON | `local_override` | as expected | pass |
| Light, humidity, movement high | `door_open`, `humid`, `moved` | as expected | pass |
| 3 messages dropped | gap of 3 in the log | as expected | pass |
| InfluxDB off for 8 s | no point lost | as expected | pass |
| Broker off, event during this time | reconnection, event stored once | as expected | pass |
| No user, wrong password, forbidden topics | refused by the broker | as expected | pass |
| CLI | ack and state shown | as expected | pass |
| All dashboard queries | no error, data in each panel | as expected | pass |
| Humidity 90 % | alert "firing" | as expected | pass |
| Device hangs | last will stored, "Data link" without data | as expected | pass |
| Evidence tools | refuse the simulated device | as expected | pass |
