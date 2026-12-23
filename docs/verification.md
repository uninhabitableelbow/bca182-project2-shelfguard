# Verification matrix

Rules: a result is written only after the test was done. **NOT YET MEASURED** = the test was not done on the real board.
Part B was done on the PC only, with a SIMULATED device. It does not prove that the board works.

## A. Real board

Do the tests in the order of [NOTES.md](../NOTES.md), section 5. Write the observed text or number, the date and pass/fail.

| # | Input | Expected | Observed | Pass/fail |
|---|---|---|---|---|
| A1 | Upload, reset | boot text, `ShelfGuard p2-1.0 ready`, all tasks run | 23 Dec: `ready` after 0.4 s, 12 tasks run, MQTT connected after 3.9 s (`board-first-start.log`) | pass |
| A2 | `inventory` | AHT, AP3216C, ICM20608, flash: ok; WHO_AM_I shown | all four ok, WHO_AM_I 0xAF, 0 failed reads | pass |
| A3 | Breathe on the AHT | humidity rises | 24 Dec: 71.5 % to 79.5 % within 40 s, then back (`hands-on-telemetry.txt`) | pass |
| A4 | Lamp on, lamp off | light changes; `door_open` at 30 lux or more, `door_closed` at 10 lux or less | 24 Dec, with the shadow of a hand and not a lamp: every `door_closed` below 10 lux, every `door_open` above 30 lux; matrix seen green when dark (`board-hands-on.log`) | pass |
| A5 | Hand near the sensor | proximity rises, event `near` | 24 Dec: count from about 10 up to 975, event `near`; matrix seen green first, then cyan when the hand stayed close | pass |
| A6 | Tap the board; tilt it more than 10° | event `moved`, red matrix | 24 Dec: tap up to 0.7 g, tilt up to 85°, event `moved`; red blinking seen, stopped afterwards (photo) | pass |
| A7 | Keys UP, DOWN, LEFT, RIGHT | functions of architecture.md, section 4 | 24 Dec: all 4 keys recorded. UP: ON, BLINK, OFF, AUTO, also seen (the white of ON looks cyan). DOWN: buzzer on and off. RIGHT: new tilt reference. LEFT: remote allowed again (`board-hands-on.log`) | pass |
| A8 | `led`, `beep` | both LEDs seen, quiet beep | 24 Dec: beep heard with key DOWN at volume 15 %; not heard at 1 % and 5 %. Small LEDs: red seen during a sensor fault; the network LED is green on this board (photo), going off without Wi-Fi not confirmed by eye | partly |
| A9 | Start the PC programs, reset the board | `MQTT: connected`, blue LED on | MQTT connected without a reset of the board. The network LED (called blue in the code) is green in the photo of the connected board | partly |
| A10 | Look at Grafana | all sensor panels change, LIVE | LIVE and ONLINE, every sensor panel has data of the board; one reading compared: 30.07 °C in the MQTT message and in InfluxDB (`dashboard-REAL-board-20261224.png`) | pass |
| A11 | Web page: indicator BLINK | matrix blinks, ack accepted, actual = BLINK | BLINK, ON, OFF and AUTO accepted and actual state right in the command trials. 24 Dec: remote BLINK sent with the CLI, blinking seen. The web page itself was not used | partly |
| A12 | Web page: buzzer ON, wait | beeps, stops after 10 s, status OFF | 24 Dec: buzzer ON with the CLI at 1 %: accepted, `OFF` when asked 11 s later. With key DOWN at 15 %: beep heard, it stopped by itself. The web page itself was not used | partly |
| A13 | Key UP, then remote ON | ack `local_override`, output unchanged | 24 Dec, remote BLINK instead of ON, sent with the CLI 6 s after a key: refused 5 of 5 times with `local_override`, output unchanged (`remote-vs-key-commands.log`) | pass |
| A14 | 65 s later: remote ON | accepted | 24 Dec: 66 s after the key, remote BLINK accepted, actual BLINK | pass |
| A15 | Unknown mode, broken JSON (section 5.6 of the notes) | `unknown_mode`, `malformed_json`, output unchanged | 7 of 7 cases refused with the right reason, also a repeated id; output stayed BLINK (`bad_commands_*.json`) | pass |
| A16 | `wifi off`, press keys, make an event, `wifi on` | keys and matrix work, event arrives with its real time | 24 Dec: Wi-Fi off for 40 s. 2 presses of UP worked during this time (console). 4 events arrived later with their real time; online again 3 s after `wifi on`. The matrix changed with each press (seen) | pass |
| A17 | `fault imu`, then `fault none` | `null` values, gap in Grafana, `sensor_fault`, then `sensor_ok` | `sensor_fault` 4, no motion values stored during the fault, then `sensor_ok` (`board-faults.log`, dashboard) | pass |
| A18 | `fault aht`, `fault als`, `fault flash`, `fault matrix`, `fault net` | fault bit or new connection, other functions go on | AHT and AP3216C: fault bit, then ok. Flash: bit after 3 failed writes, events kept in RAM, works again after the fault. Matrix: command refused with `output_error`, bit set, then working. Net: new connection after 1 s (`board-faults.log`) | pass |
| A19 | `fault hang` | watchdog reset, boot number + 1, last reset: watchdog | restart by the watchdog (IWDG), boot 1 to 2, reason shown and event sent (`board-watchdog.log`) | pass |
| A20 | Pull the USB cable | OFFLINE in Grafana after about 23 s, then NO DATA | 24 Dec: power off for 7 min. `offline` stored 22 s after the cable was pulled; `online` 4 s after power came back, boot number + 1. Read in InfluxDB; the Grafana page was not looked at during the test | partly |
| A21 | `command_trials.py` (20 commands) | min/median/max of the response time | 20 of 20 accepted and correct; 23.0 / 26.2 / 46.4 ms (`command_trials_20261223_235836.json`). Two runs before it had the buzzer volume at 0: the 4 buzzer ON commands were refused with `output_error`, as designed | pass |
| A22 | `recovery_test.py` | reconnects alone, no reset, stored events arrive | broker off for 31.6 s: first message 1.5 s after its start, no reset, 5 telemetry messages lost, 2 of 2 events arrived (`recovery_*.json`) | pass |
| A23 | `run_30min.py --serial COM3` | about 360 messages, no reset, stable memory | 30 min: 359 of 359 messages (100 %), 0 gaps, 0 resets, longest wait 5.03 s, heap minimum 19328 B at start and end (`run_summary_20261224_003802.json`) | pass |
| A24 | `stats` after the run | jitter and late periods | 0 late periods in all loops; jitter 0.000 / 0.021 / 0.140 / 0.014 ms for sensor, env, telemetry, control; 0 failed reads (`board-after-30min.log`) | pass |
| A25 | `ir 45` | the receiver reports the frame | own frame received: address 00, command 45 | pass |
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
