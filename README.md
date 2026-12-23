# ShelfGuard: logging, monitoring and control with the RT-Spark

BCA182 Project 2. The RT-Spark board watches a shelf with electronic parts: temperature, humidity, light (door open),
proximity (hand near) and movement. The data go over Wi-Fi and MQTT to a PC, into InfluxDB, and to a Grafana dashboard. From a web page you
switch the LED matrix and the buzzer of the board. The board answers with the state that it really reached.

Firmware: PlatformIO, STM32Cube HAL, FreeRTOS. No Arduino code.

**Status (24 December 2026): works on the real board (sensors, keys, commands, recovery, faults, 30-minute run). What is only partly tested is in docs/verification.md.**

| Document | Content |
|---|---|
| [docs/report.md](docs/report.md) | report draft |
| [docs/architecture.md](docs/architecture.md) | diagram, tasks, behaviour with faults, security |
| [docs/hardware.md](docs/hardware.md) | all modules of the board, buses, pins |
| [docs/contract.md](docs/contract.md) | MQTT topics, command rules, database fields, timestamps |
| [docs/verification.md](docs/verification.md) | tests: input, expected, observed, pass/fail |
| [NOTES.md](NOTES.md) | versions, test order for the board, what was tested and what was not, licences |

## 1. What you need

- RT-Spark board (STM32F407ZGT6) and a USB cable
- Windows PC with Python 3.12, and Wi-Fi with **2.4 GHz** (the board has no 5 GHz)
- The PC and the board in the same network

Programs (portable, no Windows service). Unpack them so that these files exist. `<tools>` is
`C:/Users/Administrator/bca182-tools`, or the folder in the environment variable `BCA182_TOOLS`.

| Program | Version | File | Source |
|---|---|---|---|
| Mosquitto | 2.1.4 | `<tools>/mosquitto/dist/mosquitto.exe` | mosquitto.org/download |
| InfluxDB OSS | 2.10.3 | `<tools>/influxdb/influxd.exe` | influxdata.com |
| Grafana OSS | 12.4.18 | `<tools>/grafana/grafana-12.4.18/bin/grafana.exe` | grafana.com |

## 2. Install (PowerShell, in the project folder)

```powershell
py -3.12 -m venv C:\Users\Administrator\bca182-tools\venv-p2
$py = 'C:\Users\Administrator\bca182-tools\venv-p2\Scripts\python.exe'
& $py -m pip install -r requirements-dev.txt
py -3.12 -m pip install --user platformio
```

If your Python environment is in another place, set the environment variable `BCA182_PYTHON` to its `python.exe`.

## 3. Passwords

```powershell
& $py services\stack.py init
```

This creates `C:/Users/Administrator/bca182-secrets/secrets.ini` (other place: environment variable `BCA182_SECRETS`) with
random passwords. Open the file and write:

- `[wifi]` `ssid` and `password`
- `[server]` `lan_ip`: the IPv4 address of this PC (`ipconfig`)

The file format is in [docs/secrets.example.ini](docs/secrets.example.ini). Never copy the real file into this folder.

## 4. Firewall (one time, PowerShell **as administrator**)

The board must reach port 1883 of the PC. Do this yourself; no program here changes the firewall.

```powershell
New-NetFirewallRule -DisplayName "BCA182 MQTT 1883" -Direction Inbound -Protocol TCP -LocalPort 1883 -RemoteAddress LocalSubnet -Profile Private -Action Allow
```

The rule works only if Windows calls the network *private* (`Get-NetConnectionProfile`). If it says *Public*, use `-Profile Private,Public`. To remove the rule later:
`Remove-NetFirewallRule -DisplayName "BCA182 MQTT 1883"`.

## 5. Start the PC side

```powershell
services\start.ps1
services\status.ps1
services\stop.ps1
```

If PowerShell refuses scripts, use `& $py services\stack.py start` (or `status`, `stop`).

| Page | Address | Login |
|---|---|---|
| Dashboard | http://127.0.0.1:3000/d/shelfguard | `admin`, `grafana_admin_pass` of secrets.ini |
| Control | http://127.0.0.1:8090 | `control_token` of secrets.ini |

Databases and logs are in `<tools>/influxdb/p2-run` (other place: `BCA182_P2_RUN`). Only one broker can use port 1883:
stop the broker of another project first.

## 6. Build and upload the firmware

```powershell
$pio = "$env:APPDATA\Python\Python312\Scripts\pio.exe"
& $pio test -d firmware -e native              # tests on the PC, no board needed
& $pio run  -d firmware -e rt_spark -j2        # build
& $pio run  -d firmware -e rt_spark -t upload  # upload over ST-LINK
& $pio device monitor -d firmware -e rt_spark  # console, 115200
```

The build reads `secrets.ini`. After a change in this file, build and upload again. **`.pio` then holds your Wi-Fi password:
do not share it.** With an empty `ssid` the firmware builds too and works without network.

Type `help` in the console. Useful: `status`, `inventory`, `tasks`, `mem`, `stats`, `sensors on`, `log`, `wifi off`, `fault imu`.

## 7. Use

- **Dashboard:** choose the time range at the top right. *Data link* says LIVE only if a reading came in the last 20 s.
  Without data the panels say NO DATA; graphs have a hole. Vertical marks are events.
- **Alert:** Grafana > Alerting. Humidity over 80 %RH for 1 minute. No mail is sent; the state is shown in Grafana.
- **Control:** web page, or
  ```powershell
  & $py services\control_cli.py indicator BLINK
  & $py services\control_cli.py buzzer ON
  & $py services\control_cli.py state
  ```
- **Keys on the board:** UP next mode (local wins for 60 s), DOWN buzzer, LEFT ends local mode, RIGHT sets tilt to 0.

## 8. Tests and evidence

```powershell
& $py -m pytest -m "not e2e"                   # about 1 to 2 minutes
& $py -m pytest -m e2e                         # real broker, database, Grafana; SIMULATED device
& $py tools\bad_commands.py                    # the tools below need the real board
& $py tools\command_trials.py
& $py tools\recovery_test.py
& $py tools\run_30min.py --serial COM3
```

The four tools refuse to work without live data of the real board. They save their results in `docs/evidence/`.

## 9. Problems

| You see | Check |
|---|---|
| `Wi-Fi: join failed` | name and password in secrets.ini, 2.4 GHz; build and upload again |
| `TCP connect ... failed` | programs started? firewall rule? `lan_ip` still right? network private? |
| `CONNECT failed ... wrong user or password` | firmware is older than secrets.ini: build and upload again |
| board is ONLINE, but NO DATA in Grafana | `services\status.ps1`; log `<tools>/influxdb/p2-run/ingest/ingest.log` |
| `port ... is used by another program` | stop that program, or the broker of the other project |

## 10. Folders

```
firmware/   App/Logic: rules without hardware (tested on the PC); App/Src: drivers and tasks; test/: native tests
services/   stack.py (start/stop), ingest.py, control_server.py, control_cli.py, mosquitto/, grafana/
tests/      pytest; sim/ is the SIMULATED device
tools/      evidence tools for the real board
docs/       documents; evidence/ is filled by the tools
```

Licence: [LICENSE](LICENSE). Third-party parts: NOTES.md, section 7.
