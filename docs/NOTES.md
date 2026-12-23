# Handover, 23 December 2026 (work paused)

Details: [../NOTES.md](../NOTES.md) (versions, results, board test order in section 5, licences).

## Done
Firmware compiles. Services, dashboard, control page, tests, evidence tools and documents are written.
No program of this project is running. No secrets file was changed (`control_token` is still missing in it).

## Done later on 23 December 2026 (PC only)
cppcheck (0 high, 0 medium, 24 low), native tests 38/38, unit tests 72, end-to-end 17, clean build with the real `secrets.ini`,
dashboard checked in a browser with SIMULATED data. The "Device" box said NO DATA; it is fixed. Report draft: `report.md`.

## Next commands (PowerShell, project folder)
```powershell
$py  = 'C:\Users\Administrator\bca182-tools\venv-p2\Scripts\python.exe'
$pio = "$env:APPDATA\Python\Python312\Scripts\pio.exe"
& $py services\stack.py init                   # 1. adds control_token to secrets.ini
& $pio run -d firmware -e rt_spark -j2         # 2. build again if secrets.ini changed
services\start.ps1                             # 3. then NOTES.md, section 5
```
Before step 3: stop the Project 1 broker (port 1883 can have only one owner) and check the firewall rule (README, section 4).

## Unfinished
- On the real board: keys, sensors changed by hand, lights seen by a person, power cut, SD card.
