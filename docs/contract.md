# ShelfGuard interface contract, version 1.1

Scenario: a guard for a shelf or cabinet with electronic parts. Humidity and heat can damage parts. Light means that
the door is open. Proximity means that a hand or an object is near. Movement or tilt means that the shelf was moved.

Data flow: RT-Spark -> MQTT (Mosquitto) -> Python ingestion -> InfluxDB 2 -> Grafana.
Control flow: web page or CLI -> control server -> MQTT -> board -> ack.

## 1. MQTT

Base topic `bca182/shelfguard-7c2e/`, device_id `shelfguard-7c2e`. Payload: JSON, at most 512 bytes. MQTT 5, TCP 1883,
local network only, user name and password, access rules for each user.

| Topic | Sender | QoS, retained | When |
|---|---|---|---|
| `telemetry` | board | 0, no | every 5 s |
| `event` | board | 1, no | when it happens; stored in flash and sent later if the network is down |
| `status` | board, or the broker (last will) | 1, yes | on change and every 30 s; last will `offline` |
| `cmd/indicator`, `cmd/buzzer` | control | 1, must not be retained | on request |
| `ack` | board | 1, no | after each command with a readable `command_id` |

Examples (formats only, these numbers are not measurements):

```json
telemetry {"v":1,"device_id":"shelfguard-7c2e","boot":3,"seq":120,"ts":1798000000123,"temperature_c":29.40,"humidity_pct":74.10,"light":12.3,"proximity":4,"accel":[0.010,0.020,0.990],"gyro":[0.001,0.002,0.000],"tilt_deg":1.2,"motion_rms":0.0100,"motion_peak":0.0300,"door":"closed","moved":false,"up_s":900,"faults":0}
event     {"v":1,"device_id":"shelfguard-7c2e","boot":3,"seq":57,"ts":1798000000123,"age_ms":15,"type":"door_open","value":85.00}
status    {"v":1,"device_id":"shelfguard-7c2e","state":"online","fw":"p2-1.0","boot":3,"ts":1798000000123,"indicator":"AUTO","requested":"AUTO","buzzer":"OFF","source":"default","local_mode":false,"faults":0,"rssi":-60,"heap_min":16000,"stack_min":300,"late":0,"reconnects":0,"up_s":900}
last will {"v":1,"device_id":"shelfguard-7c2e","state":"offline"}
command   {"command_id":"a1","mode":"BLINK"}
ack       {"v":1,"device_id":"shelfguard-7c2e","command_id":"a1","accepted":true,"reason":"","indicator":"BLINK","buzzer":"OFF","ts":1798000000123}
```

| Field | Meaning |
|---|---|
| `boot` | boot counter, stored in flash |
| `seq` in telemetry | starts at 1 at each boot. It also counts while the network is down. A gap is lost telemetry |
| `seq` in event | event number, goes on over reboots |
| `ts` | Unix time in **milliseconds, UTC**. 0 = the board does not know the time |
| `age_ms` | time from the event to the sending. -1 = unknown, the event is from an earlier boot |
| `temperature_c`, `humidity_pct` | latest AHT reading (read every 2 s) |
| `light` | lux, mean of the 1 s readings of the last 5 s |
| `proximity` | 0-1023 counts, highest of the last 5 s. It is not a distance |
| `accel` | g, mean of the last 5 s, gravity included |
| `gyro` | rad/s, the sample with the fastest rotation of the last 5 s |
| `motion_rms`, `motion_peak` | g, movement without gravity, 50 Hz samples of the last 5 s |
| `tilt_deg` | angle to the rest position |
| `null` | the sensor failed. An old value is never repeated |
| `faults` | bits: 1 AHT, 2 AP3216C, 4 ICM20608, 8 flash, 16 LED matrix |
| `indicator`, `buzzer` | **actual** state, confirmed by the output driver (section 2) |
| `requested` | last valid remote indicator command, also if it was refused by LOCAL mode |
| `source` | who set the indicator: `default`, `remote`, `local` |
| `heap_min`, `stack_min` | lowest free RTOS heap ever, smallest free task stack, bytes |
| `late`, `reconnects` | late task periods and MQTT reconnections since boot |

Event types: `door_open`, `door_closed`, `moved`, `near`, `humid`, `hot`, `normal`, `sensor_fault`, `sensor_ok`,
`local_mode`, `boot`.

| Event | Starts at | Ends at | Condition |
|---|---|---|---|
| door_open / door_closed | 30 lux or more | 10 lux or less | 2 readings in a row (1 s apart) |
| near | 200 counts | 100 | 2 readings in a row |
| humid / normal | 80 %RH | 75 | 2 readings in a row (2 s apart) |
| hot / normal | 35 °C | 33 | 2 readings in a row |
| moved | 0.15 g, or 10° tilt | - | at most one event in 5 s of movement |
| sensor_fault / sensor_ok | 3 failed readings | 1 good reading | value = fault bit |

These are project choices, not values from a standard. The console command `limits` changes them. The dashed lines in Grafana
show the default values.

## 2. Command rules

1. Only `{"command_id":"...","mode":"..."}` is valid. `command_id`: 1 to 32 of `A-Z a-z 0-9 _ -`.
   Indicator modes: `ON`, `OFF`, `AUTO`, `BLINK`. Buzzer modes: `ON`, `OFF`. `ON` of the buzzer ends after 10 s.
2. A wrong command changes nothing. If the `command_id` can be read, the ack has `accepted:false` and a reason:
   `too_long`, `malformed_json`, `unknown_field`, `duplicate_field`, `missing_field`, `bad_command_id`, `unknown_mode`,
   `retained_command`, `local_override`, `output_error`.
3. The last 16 command ids are remembered. A repeated id gets an ack with the reason `duplicate` and is not applied again.
   Its `accepted` is the result of the first one.
4. **The local button wins.** A press sets LOCAL mode for 60 s. Remote indicator commands then get `local_override`.
   The buzzer is not locked. When LOCAL mode ends, the output keeps its state.
5. At boot: indicator `AUTO`, buzzer `OFF`. When the network is lost: the state is kept, sensing goes on.
6. "Actual" means: the LED matrix data transfer has finished, or the buzzer timer registers have the value. The board has
   no sensor that sees its own light or hears its buzzer.

## 3. InfluxDB

Organization `bca182`, bucket `shelfguard`. The bucket takes only the device `shelfguard-7c2e`. Tests use another
database with the bucket `shelfguard-test` and the device `shelfguard-sim`.

| Measurement | Tags | Fields | Interval |
|---|---|---|---|
| `telemetry` | device_id | temperature_c, humidity_pct, light, proximity, accel_x/y/z, gyro_x/y/z, tilt_deg, motion_rms, motion_peak, door_open, moved, seq, boot, up_s, faults, ts_source | 5 s |
| `event` | device_id, type | value, seq, boot, ts_source | when it happens |
| `output` | device_id | indicator_actual, indicator_requested, buzzer_actual, source, local_mode, online, rssi, heap_min, stack_min, late, reconnects, faults, boot, up_s | on change and 30 s |
| `command` | device_id, target | command_id, mode, accepted, reason, latency_ms | each command |

A `null` is not written, so the graph has a hole. `latency_ms` is the time on the server between the command and the ack.
A command without an ack for 10 s is stored with the reason `no_ack`.

**Timestamps.** The field `ts_source` says where the time comes from.

| Data | Rule | `ts_source` |
|---|---|---|
| telemetry, status | `ts` within 5 s of the server clock: `ts` | `device` |
| telemetry, status | else: time of arrival | `server` |
| event | `ts + age_ms` within 5 s of the server clock: `ts` | `device` |
| event | else, age known: arrival minus age | `server` (age up to 5 s), `server_minus_age` |
| event | age unknown, `ts` in the last 30 days | `device_unverified` |
| event | nothing known: time of arrival | `server_late` |

`output` has no `ts_source` field. For events, the event number is added as nanoseconds, so that two events of the same
millisecond do not replace each other.

## 4. Changes from version 1

| Change | Reason |
|---|---|
| `ts` in milliseconds UTC, 0 = unknown | the unit was not defined |
| `null` for a failed sensor, fault bits | without it an old value would look like a new one |
| separate `seq` for telemetry and events | with one shared counter an event would look like lost telemetry |
| `age_ms` and the event time rule | an event that is sent after an outage must keep its real time |
| `retained_command` is refused | the broker would repeat an old command at each reconnection |
| list of reasons, form of `command_id` | needed for strict checks and tests |
| more fields in `status` and `output` | the 30-minute run needs memory, late periods and reconnections |
| telemetry is not stored during an outage | the gap in `seq` shows the loss honestly; events are stored |
