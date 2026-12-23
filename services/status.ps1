# status the ShelfGuard programs on this PC. Optional: names (mosquitto influxdb grafana ingest control).
$python = if ($env:BCA182_PYTHON) { $env:BCA182_PYTHON } else { 'C:\Users\Administrator\bca182-tools\venv-p2\Scripts\python.exe' }
& $python "$PSScriptRoot\stack.py" status @args
exit $LASTEXITCODE
