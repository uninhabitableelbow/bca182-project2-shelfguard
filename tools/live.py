"""Shared by the evidence tools: they work only with live messages of the real board."""

import json
import sys
import time
from datetime import UTC, datetime
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "services"))

import config  # noqa: E402
from control_link import ControlLink  # noqa: E402

EVIDENCE = REPO / "docs" / "evidence"
PERIOD_S = 5


class NoRealData(SystemExit):
    def __init__(self, why):
        super().__init__(f"REFUSED, nothing was measured: {why}")


def now_text():
    return datetime.now(UTC).strftime("%Y-%m-%dT%H:%M:%S.%f")[:-3] + "Z"


def is_simulated(data):
    return bool(data.get("simulated")) or data.get("fw") == "SIMULATED"


def require_board(link, wait_s=20):
    """Returns when three new, increasing telemetry messages of the real board were received."""
    if link.settings.device_id != config.REAL_DEVICE or not link.settings.is_real:
        raise NoRealData("this is a test installation with a simulated device")
    if not link.connected:
        raise NoRealData("no connection to the broker (python services/stack.py start)")
    seen, last, end = [], None, time.monotonic() + wait_s
    while time.monotonic() < end and len(seen) < 3:
        with link.lock:
            data = link.telemetry if link.telemetry_at is not None else None
        if data is not None and data is not last:
            last = data
            if is_simulated(data):
                raise NoRealData("the telemetry is marked as simulated")
            seen.append((data.get("boot"), data.get("seq"), data.get("up_s")))
        time.sleep(0.05)
    if len(seen) < 3:
        raise NoRealData(f"only {len(seen)} telemetry messages of {config.REAL_DEVICE} in {wait_s} s")
    if not all(a[0] == b[0] and a[1] < b[1] and a[2] < b[2] for a, b in zip(seen, seen[1:], strict=False)):
        raise NoRealData("the telemetry counters do not increase")
    return last


def open_link(on_message=None):
    link = ControlLink(config.Settings(secrets=config.load_secrets()), "evidence", on_message)
    link.start()
    return link


def save(name, summary, folder=EVIDENCE):
    folder.mkdir(parents=True, exist_ok=True)
    path = folder / f"{name}_{datetime.now().strftime('%Y%m%d_%H%M%S')}.json"
    path.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(json.dumps({k: v for k, v in summary.items() if k != "trials"}, indent=2))
    print(f"\nsaved: {path}")
    return path
