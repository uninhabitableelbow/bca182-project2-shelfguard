import sys
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
for folder in ("services", "tools", "tests/sim"):
    sys.path.insert(0, str(REPO / folder))

SECRETS = {
    "p2_device_user": "p2_device", "p2_device_pass": "d", "p2_ingest_user": "p2_ingest", "p2_ingest_pass": "i",
    "p2_control_user": "p2_control", "p2_control_pass": "c", "influx_token": "t", "influx_admin_pass": "a",
    "grafana_admin_pass": "g", "control_token": "test-token-only",
}  # not real passwords
