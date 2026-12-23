# Handover, 23 December 2026 (work paused)

Details: [../NOTES.md](../NOTES.md) (versions, results, board test order in section 5, licences).

## Done
Firmware compiles. Services, dashboard, control page, tests, evidence tools and documents are written.
No program of this project is running. No secrets file was changed (`control_token` is still missing in it).

## Next commands (PowerShell, project folder)
```powershell
$py  = 'C:\Users\Administrator\bca182-tools\venv-p2\Scripts\python.exe'
$pio = "$env:APPDATA\Python\Python312\Scripts\pio.exe"
& $pio check -d firmware -e rt_spark           # 1. cppcheck: was not finished
& $py -m pytest -m e2e                         # 2. repeat after the last small changes (6 to 10 minutes)
& $pio test -d firmware -e native              # 3. final repeat
& $pio run -d firmware -e rt_spark -t clean
& $pio run -d firmware -e rt_spark -j2         # 4. clean build with the real secrets.ini
& $py services\stack.py init                   # 5. adds control_token to secrets.ini
services\start.ps1                             # 6. then NOTES.md, section 5
```
The last build used EMPTY Wi-Fi data. Build again (step 4) before the upload.
Before step 6: stop the Project 1 broker (port 1883 can have only one owner). The user must make the firewall rule
(README, section 4).

## Unfinished
- cppcheck result is not known and not recorded.
- The new table columns of the dashboard were not looked at in a browser.
- All tests with the real board: NOT YET MEASURED.
