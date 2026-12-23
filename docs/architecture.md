# Architecture and design

## 1. System

```mermaid
flowchart LR
  subgraph board["RT-Spark board, STM32F407 (STM32Cube HAL + FreeRTOS)"]
    AHT["AHT: temperature, humidity"] --> ENV[env task]
    ALS["AP3216C: light, proximity"] --> SEN[sensor task]
    IMU["ICM20608: movement"] --> SEN
    KEYS[4 keys] --> CTL[control task]
    CTL --> OUT["19-LED matrix, 2 LEDs, buzzer"]
    ENV --> TEL[telemetry task]
    SEN --> TEL
    SEN -->|events| LOGT[logger task]
    ENV -->|events| LOGT
    CTL -->|events| LOGT
    LOGT <--> FLASH[(SPI flash)]
    TEL -->|queue| NET[net task]
    LOGT -->|unsent events| NET
    NET -->|commands| CTL
    CTL -->|ack, status| NET
    NET <--> WIFI["RW007 Wi-Fi module"]
  end
  WIFI <-->|"Wi-Fi, MQTT 5, TCP 1883"| MQ
  subgraph pc["PC (Windows)"]
    MQ["Mosquitto: users + access rules"] --> ING["ingest.py: check, time, disk buffer"]
    ING --> DB[("InfluxDB 2")]
    DB --> GRA["Grafana: dashboard + alert"]
    PAGE["web page or CLI"] -->|login token| SRV[control_server.py]
    SRV <-->|command / ack| MQ
  end
  USER((User)) --> GRA
  USER --> PAGE
  USER --> KEYS
```

Only Mosquitto can be reached from the network. InfluxDB, Grafana and the control page listen on 127.0.0.1.

## 2. Tasks on the board

| Task | Priority | Stack (words) | Trigger | Work |
|---|---|---|---|---|
| sensor | 45 | 768 | `vTaskDelayUntil` 20 ms | ICM20608 at 50 Hz, AP3216C every 1 s, event rules |
| control | 33 | 896 | queue, or 20 ms | commands, keys, LOCAL mode, matrix, LEDs, buzzer, watchdog |
| net | 28 | 1536 | poll, 20 ms at most | Wi-Fi, MQTT, all messages in and out, reconnection |
| env | 26 | 512 | `vTaskDelayUntil` 2 s | AHT |
| telemetry | 24 | 640 | `vTaskDelayUntil` 5 s | closes the 5 s window, makes one record |
| console | 22 | 1024 | UART interrupt, stream buffer | commands for diagnosis and evidence |
| logger | 20 | 768 | event queue | events, settings and boot counter in flash |
| wifi_xfer 40, wifi_handle 32, tcpip 40, Tmr Svc 2 | | | | RW007 driver, lwIP, FreeRTOS timers |

One word is 4 bytes. FreeRTOS: a higher number runs first.

**Why these priorities.** The 50 Hz sampling needs exact timing and is short, so it is on top. The control task is next: keys
and commands must feel immediate. The network can wait: MQTT has its own buffers. Telemetry, console and flash have
seconds of time. The driver and lwIP tasks are above `net` because `net` waits for them.

**Sharing data.**

| Tool | Used for |
|---|---|
| mutex `app_lock` | shared state; held only for a short copy |
| mutex for each I2C bus and for SPI2 | SPI2 is shared by Wi-Fi and flash |
| queue, 1 place, newest value wins | telemetry -> net |
| queues | commands net -> control; acks control -> net; events -> logger |
| stream buffer | UART interrupt -> console |

**The network never stops the sensing.** Each hand-over to `net` is a queue send with the timeout 0. Only `net` waits for a
socket.

**Watchdog.** The hardware watchdog (4 s) is fed only if sensor, control and telemetry are alive. `net` is not in this
list on purpose: a dead network must not reset the board.

## 3. Behaviour with faults

| Fault | Reaction |
|---|---|
| Wi-Fi or broker lost | sensing, keys and outputs go on; new tries after 1, 2, 4 ... 30 s; after 4 failed joins the Wi-Fi module is reset |
| message lost | telemetry: gap in `seq`, counted by the ingestion. Events: sent again until the broker confirms |
| board without power | the broker sends the last will `offline` after about 23 s (1.5 x the 15 s keep-alive) |
| sensor fails | `null` in the message, fault bit, magenta matrix; new start of the sensor is tried |
| flash fails | events stay in RAM, boot counter in an RTC register |
| InfluxDB off | the ingestion keeps all points in an SQLite file and writes them later |
| ingestion off for less than 1 hour | the broker keeps the QoS 1 messages; telemetry (QoS 0) of this time is lost |
| wrong message | refused, counted, written to the log |

## 4. Local control and indicator

| Key | Function |
|---|---|
| UP | next indicator mode: AUTO, ON, BLINK, OFF. Starts LOCAL mode (60 s) |
| DOWN | buzzer on/off |
| LEFT | ends LOCAL mode |
| RIGHT | the present position becomes the rest position (tilt 0) |

| Matrix in AUTO | Meaning |
|---|---|
| magenta | sensor fault |
| red, blinking | shelf moved |
| amber | door open |
| cyan | hand or object near |
| blue | humid or hot |
| green | normal |

One white LED on the matrix: LOCAL mode. Red LED: alarm. Blue LED: on = MQTT works, slow blinking = trying, off = no network.
Buzzer: a beep of 150 ms each second, at most 10 s, volume 15 % or less.

## 5. Security

- The broker takes no anonymous user. Board, ingestion and control each have their own user and access rules.
  The board cannot send commands. The control user cannot send telemetry.
- The control page needs a token. It refuses requests from other web pages.
- No password is in this repository. The build writes them only into `.pio`. **The firmware file contains the Wi-Fi
  password: do not share `.pio` or `firmware.bin`.**
- Limits: MQTT is not encrypted (no TLS), so use only your own network. Grafana and the ingestion use one InfluxDB
  administrator token. Both are local.
