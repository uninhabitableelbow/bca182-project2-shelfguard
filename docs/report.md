# ShelfGuard: logging, monitoring and control with the RT-Spark
BCA182 Embedded Systems Programming, Project 2. **Draft, 23 December 2026.**

Name: ____________________  Section: ____________________

> Results from the real board and results from the PC with a simulated device are in separate tables. Tests that were not done say **NOT DONE YET**.

## 1. Problem
Electronic parts on a shelf can be damaged by humidity and heat. They can also be taken or moved. ShelfGuard watches the shelf, saves the readings and lets the user switch a light or a buzzer on the board from a web page.

| Reading | Why it matters |
|---|---|
| Temperature and humidity | heat and moisture can damage parts |
| Light | light inside the cabinet means that the door is open |
| Proximity | a hand or an object is near |
| Movement and tilt | the shelf was moved |

## 2. Architecture
```mermaid
flowchart LR
  B["RT-Spark board: sensors, keys, lights, buzzer"] <-->|"Wi-Fi, MQTT"| M[Mosquitto]
  M --> I[Ingestion program in Python]
  I --> D[(InfluxDB)]
  D --> G[Grafana dashboard]
  W[Web page or command line] <--> C[Control server]
  C <-->|"command, answer"| M
```
Grafana only shows data. Commands go through the control server and MQTT. The detailed diagram is in `docs/architecture.md`.

## 3. Hardware
| Module | Bus or pins | Use | Evidence |
|---|---|---|---|
| AHT | I2C3, 0x38 | temperature, humidity | worked in Lab 4 |
| AP3216C | I2C2, 0x1E | light, proximity | worked in Lab 4 |
| ICM20608 | I2C2, 0x68 | movement, tilt | worked in Lab 4 |
| 4 keys | PC5, PC1, PC0, PC4 | local control | all 4 work |
| 19-LED matrix | PA7, PF2 | main indicator | worked in Lab 4 |
| Red and blue LED | PF12, PF11 | alarm, network | red works; network LED only partly checked |
| Buzzer | PB0 | signal, 15 % volume | worked in Lab 4 |
| RW007 Wi-Fi | SPI2, PF10 | MQTT | worked with the Project 1 firmware on this board |
| W25Q64 flash | SPI2, PB12 | events, settings | worked in Lab 4 |
| RTC | internal | time | worked in Lab 4; time is lost without power |
| LCD | FSMC | not used | stays white with different drivers; a hardware fault is likely but not proven |
| IR | PF8, PB1 | test command only | own frame received |
| microSD | SDIO | test command only | no card available |
| Audio codec | I2C2, 0x10 | not used | sound is not needed and is private |

"Worked in Lab 4" means with the Lab 4 firmware. It must be shown again with this firmware. All pins are in `docs/hardware.md`.

## 4. Firmware
| Task | Priority | Period | Work |
|---|---|---|---|
| sensor | 45 | 20 ms | motion at 50 Hz, light and proximity each second |
| control | 33 | 20 ms or command | commands, keys, lights, buzzer, watchdog |
| net | 28 | 20 ms at most | Wi-Fi and MQTT |
| env | 26 | 2 s | temperature and humidity |
| telemetry | 24 | 5 s | makes one message |
| console | 22 | on input | serial commands |
| logger | 20 | on event | events in flash |

- The motion task is first because it is short and needs exact timing. The network can wait.
- Queues move readings, commands, answers and events between tasks. Mutexes protect the shared state and each bus.
- `vTaskDelayUntil` keeps the periods. A lost network never stops the sensors.
- Failed sensors send an empty value, never an old one.

## 5. MQTT
Base topic: `bca182/shelfguard-7c2e/`

| Topic | Direction | Content |
|---|---|---|
| `telemetry` | board to PC, every 5 s | all sensor values, time, counter |
| `event` | board to PC | door open, moved, near, humid and others |
| `status` | board to PC | online or offline, actual output, faults |
| `cmd/indicator`, `cmd/buzzer` | PC to board | command id and mode |
| `ack` | board to PC | accepted or refused, reason, actual state |

Command: `{"command_id":"a1","mode":"BLINK"}`. The indicator takes ON, OFF, AUTO and BLINK. The buzzer takes ON and OFF and stops after 10 s. A wrong command changes nothing and gets a reason.

**Priority rule.** A key on the board wins for 60 s. During this time remote indicator commands get the answer `local_override`.

## 6. Database and dashboard
| Measurement | Main fields | Interval |
|---|---|---|
| `telemetry` | temperature_c, humidity_pct, light, proximity, accel, gyro, tilt_deg, motion_rms, motion_peak | 5 s |
| `event` | type, value | when it happens |
| `output` | indicator_actual, indicator_requested, buzzer_actual, online | on change and 30 s |
| `command` | mode, accepted, reason, latency_ms | each command |

The time stamp is the board time if it is within 5 s of the server clock. If not, the arrival time is used. The field `ts_source` says which one. If InfluxDB is off, the ingestion program keeps the data on disk and writes it later.

Grafana shows the current state, climate, light and proximity, movement, connection, requested and actual output, commands, events and memory. The time range can be selected. An alert starts if humidity is over 80 % for 1 minute.

![Dashboard with SIMULATED data, not from the board](evidence/pc-only-SIMULATED-dashboard-20261223.png)

*Dashboard check on the PC. **The data is simulated** (`shelfguard-sim`). The Events table is empty because the simulator had no event in this short run.*

## 7. Security
The broker needs a user name and password, and each program has its own topic rules. The control page needs a token. InfluxDB, Grafana and the control page can only be opened on the PC. MQTT has no encryption, so it must stay in the home network. No password is in the repository.

## 8. Tests
### Done on the PC, simulated device
| Test | Result |
|---|---|
| Firmware logic | 38 of 38 passed |
| Python unit tests | 72 passed |
| End-to-end with real Mosquitto, InfluxDB and Grafana | 17 passed |
| Clean firmware build | success; RAM 56.8 %, flash 17.0 % |
| cppcheck | 0 high, 0 medium, 24 low (style only) |
| Wrong commands | all 4 kinds refused, output unchanged |
| InfluxDB off for 8 s | no data lost |
| Broker off and on | reconnected, event saved once |

**A bug that the check found.** The Device box said NO DATA although data arrived. The test missed it because it checked the query and not the picture. The box is fixed, and the picture above shows the fixed version.

### Real board
| Test | State |
|---|---|
| Upload and start | works; all sensors found, MQTT connected 3.9 s after the start |
| Breath on the board | humidity 71.5 % to 79.5 % |
| Shadow of a hand | light almost 0, `door_closed`; `door_open` when the hand was gone |
| Hand close | proximity count up to 975, event `near`, cyan light |
| Tap and tilt | up to 0.7 g and 85°, event `moved`, red blinking light |
| 4 keys | all work |
| Key against remote command | refused 5 of 5 times in the first 60 s after a key, accepted after 66 s |
| Light and buzzer | colours and blinking seen; beep heard at 15 % volume, it stopped by itself |
| Small red and network LED | red seen during a sensor fault; the network LED is green on this board (photo), going off without Wi-Fi not confirmed by eye |
| Power off for 7 minutes | PC stored `offline` after 22 s; online again 4 s after power came back |
| Task timing in 30 minutes | 0 late periods; jitter 0.000 ms (sensor, 20 ms), 0.021 ms (env, 2 s), 0.140 ms (telemetry, 5 s), 0.014 ms (control, 20 ms) |
| Reading in MQTT, InfluxDB and Grafana | yes; one reading compared: 30.07 °C in the message and in the database |
| Wrong commands | 7 of 7 refused with the right reason, output unchanged |
| 20 command trials | 20 accepted and correct; 23.0 ms / 26.2 ms / 46.4 ms (min / median / max) |
| Broker off for 32 s | back 1.5 s after the broker started, no restart; 5 readings lost, both events arrived later |
| Wi-Fi off and on, 2 times | online again after 5 s and 3 s; all 6 events arrived later with their real time. The keys also worked without Wi-Fi |
| Faults (3 sensors, flash, lights, connection) | each one reported and then cleared |
| Frozen program | the watchdog restarted the board |
| 30-minute run | 359 messages expected, 359 received (100 %), no gap, no restart, memory did not shrink |

In two trial runs before, the buzzer volume was set to 0 for the night. The board then refused buzzer ON with `output_error`, because the output did not reach the requested state. At 1 % and 5 % the beep could not be heard. The events in the broker test and in the first Wi-Fi test were caused with the fault command, not by hand.

The full test matrix is in `docs/verification.md`.

![Board with amber light](evidence/photo-board-amber-20261224.jpg)

*The board at rest in a lit room. Light means "door open", so the light is amber.*

![Board with red light](evidence/photo-board-moved-20261224.jpg)

*Right after a tap: red means "moved". Both photos are cropped, and the label of the Wi-Fi module is covered because it shows an ID.*

![Dashboard with real data of the board](evidence/dashboard-REAL-board-20261224.png)

*Real data of the board, 24 December 2026, last hour. The board was started at 23:55. The yellow lines are events. The first 13 minutes are the command, network and fault tests. After them comes the 30-minute run.*

## 9. Limits
- An open door is not seen in a dark room, because light is used.
- Proximity is a count, not a distance.
- `moved` can come without a touch. In 73 minutes at rest there were 5 such events, all at 0.15 to 0.16 g, just at the limit of 0.15 g. The cause is not known. A higher limit should help, but I did not test it.
- The IR receiver sometimes reports a repeat frame when no remote is used. ShelfGuard does not use IR for control.
- "Actual state" means that the output driver finished. The board cannot see its own light or hear its buzzer.
- Readings made during a network failure are not sent later. The gap is counted. Events are kept and sent.

## 10. Sources and help
Libraries, licences and adapted code are in `NOTES.md`, section 7. The Wi-Fi driver is ported from the RT-Thread `rw007` package (Apache-2.0). Claude Code (AI assistant) wrote code, tests and documents for this project.

Repository: https://github.com/uninhabitableelbow/bca182-project2-shelfguard
