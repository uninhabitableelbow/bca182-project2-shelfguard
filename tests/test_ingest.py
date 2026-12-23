"""PC-only tests of the ingestion service. All messages here are synthetic."""

import json
import sqlite3

import pytest
from influxdb_client.rest import ApiException

import payloads
from ingest import Ingest, SequenceCheck, Spool, Writer

NOW = 1_800_000_000_000
DEV = "shelfguard-sim"
BASE = f"bca182/{DEV}/"


def telemetry(**changes):
    return {"v": 1, "device_id": DEV, "boot": 3, "seq": 1, "ts": 0, "temperature_c": 29.4, "humidity_pct": 74.1,
            "light": 12.3, "proximity": 4, "accel": [0, 0, 1.0], "gyro": [0, 0, 0], "tilt_deg": 1.2, "motion_rms": 0.01,
            "motion_peak": 0.03, "door": "closed", "moved": False, "up_s": 900, "faults": 0, **changes}


def event(**changes):
    return {"v": 1, "device_id": DEV, "boot": 3, "seq": 9, "ts": 0, "age_ms": 0, "type": "door_open", "value": 85.0, **changes}


def status(**changes):
    return {"v": 1, "device_id": DEV, "state": "online", "fw": "x", "boot": 3, "ts": 0, "indicator": "AUTO",
            "requested": "AUTO", "buzzer": "OFF", "source": "default", "local_mode": False, "faults": 0, "rssi": -60,
            "heap_min": 16000, "stack_min": 300, "late": 0, "reconnects": 0, "up_s": 5, **changes}


@pytest.fixture
def ingest(tmp_path):
    clock = {"ms": NOW, "s": 100.0}
    spool = Spool(tmp_path / "spool.sqlite")
    ing = Ingest(DEV, spool, lambda: clock["ms"], lambda: clock["s"])
    ing.clock = clock
    yield ing
    spool.close()


def send(ing, topic, data, retained=False):
    raw = data if isinstance(data, bytes) else json.dumps(data).encode()
    return ing.handle(BASE + topic, raw, retained)


def lines(ing):
    return [line for _, line in ing.spool.oldest()]


@pytest.mark.parametrize("ts, expected, source", [
    (0, NOW, "server"), (NOW - 4000, NOW - 4000, "device"), (NOW - 6000, NOW, "server"), (NOW + 6000, NOW, "server"),
])
def test_telemetry_timestamp(ingest, ts, expected, source):
    assert send(ingest, "telemetry", telemetry(ts=ts))
    line = lines(ingest)[0]
    assert line.endswith(f" {expected * 1_000_000}") and f'ts_source="{source}"' in line


@pytest.mark.parametrize("ts, age, expected, source", [
    (NOW - 100, 100, NOW - 100, "device"),
    (NOW - 600_000, 600_000, NOW - 600_000, "device"),            # sent again after 10 minutes offline
    (0, 600_000, NOW - 600_000, "server_minus_age"),
    (NOW - 86_400_000, -1, NOW - 86_400_000, "device_unverified"),  # from an earlier boot
    (0, -1, NOW, "server_late"),
    (NOW + 10_000, -1, NOW, "server_late"),
])
def test_event_timestamp(ts, age, expected, source):
    assert payloads.pick_event_time(ts, age, NOW) == (expected, source)


def test_null_sensor_is_a_gap_not_a_zero(ingest):
    assert send(ingest, "telemetry", telemetry(accel=None, gyro=None, tilt_deg=None, motion_rms=None, motion_peak=None,
                                               moved=None, faults=4))
    assert "accel_x" not in lines(ingest)[0] and "tilt" not in lines(ingest)[0] and "faults=4i" in lines(ingest)[0]


@pytest.mark.parametrize("bad", [
    b"", b"not json", b"[]", b"\xff\xfe", b'{"v":1,"v":1}', b"x" * 513,
    json.dumps(telemetry(v=2)).encode(), json.dumps(telemetry(v=True)).encode(),
    json.dumps(telemetry(device_id="other")).encode(),
    json.dumps(telemetry(temperature_c=999)).encode(), json.dumps(telemetry(temperature_c="29")).encode(),
    json.dumps(telemetry(temperature_c=float("nan"))).encode(), json.dumps(telemetry(humidity_pct=True)).encode(),
    json.dumps(telemetry(accel=[0, 1])).encode(), json.dumps(telemetry(door="ajar")).encode(),
    json.dumps(telemetry(seq=0)).encode(), json.dumps(telemetry(seq=1.5)).encode(), json.dumps(telemetry(ts=-1)).encode(),
    json.dumps({k: v for k, v in telemetry().items() if k != "light"}).encode(),
])
def test_bad_telemetry_is_refused(ingest, bad):
    assert not send(ingest, "telemetry", bad)
    assert ingest.refused == 1 and ingest.spool.size() == 0


def test_real_device_refuses_simulated_data(tmp_path):
    spool = Spool(tmp_path / "s.sqlite")
    real = Ingest("shelfguard-7c2e", spool, lambda: NOW)
    data = json.dumps(telemetry(device_id="shelfguard-7c2e", simulated=True)).encode()
    assert not real.handle("bca182/shelfguard-7c2e/telemetry", data)
    assert not real.handle(BASE + "telemetry", json.dumps(telemetry()).encode())
    assert spool.size() == 0
    spool.close()


def test_sequence_gap_reset_and_repeat():
    s = SequenceCheck()
    assert s.check(3, 10, 50) and s.check(3, 11, 55)
    assert s.check(3, 14, 70) and s.missing == 2
    assert not s.check(3, 14, 70)
    assert s.check(4, 1, 5) and s.resets == 1 and s.missing == 2
    assert s.check(4, 1, 3) and s.resets == 2  # boot counter not stored, but the uptime went back


def test_repeated_event_is_stored_once_also_after_restart(ingest, tmp_path):
    assert send(ingest, "event", event())
    assert not send(ingest, "event", event(age_ms=3000))
    again = Ingest(DEV, Spool(tmp_path / "spool.sqlite"), lambda: NOW)
    assert not send(again, "event", event(age_ms=9000))
    assert send(again, "event", event(seq=10))
    again.spool.close()


def test_two_events_in_one_millisecond_get_different_times(ingest):
    send(ingest, "event", event(type="sensor_fault", value=1))
    send(ingest, "event", event(type="sensor_fault", value=2, seq=10))
    first, second = (line.rsplit(" ", 1)[1] for line in lines(ingest))
    assert first != second


def test_status(ingest):
    assert not send(ingest, "status", status(), retained=True)
    assert send(ingest, "status", status())
    assert send(ingest, "status", {"v": 1, "device_id": DEV, "state": "offline"})
    assert "online=1i" in lines(ingest)[0] and "online=0i" in lines(ingest)[1] and "indicator" not in lines(ingest)[1]
    assert not send(ingest, "status", status(indicator="PARTY"))


def ack(command_id="a1", **changes):
    return {"v": 1, "device_id": DEV, "command_id": command_id, "accepted": True, "reason": "", "indicator": "ON",
            "buzzer": "OFF", "ts": 0, **changes}


def test_command_latency_and_missing_ack(ingest):
    send(ingest, "cmd/indicator", {"command_id": "a1", "mode": "ON"})
    ingest.clock["s"] += 0.25
    assert send(ingest, "ack", ack())
    assert "latency_ms=250" in lines(ingest)[0] and 'mode="ON"' in lines(ingest)[0]
    send(ingest, "cmd/buzzer", {"command_id": "a2", "mode": "ON"})
    ingest.clock["s"] += 11
    ingest.expire_commands()
    assert 'reason="no_ack"' in lines(ingest)[1] and "latency" not in lines(ingest)[1]
    send(ingest, "cmd/indicator", b"garbage")
    assert ingest.spool.size() == 2


def api_error(status_code):
    return ApiException(status=status_code, reason="test")


def test_writer_keeps_points_while_the_database_is_down(ingest, tmp_path):
    down, stored = [True], []

    def write(batch):
        if down[0]:
            raise ConnectionError
        stored.extend(batch)

    w = Writer(ingest.spool, write, tmp_path / "rejected.jsonl")
    for n in range(3):
        send(ingest, "telemetry", telemetry(seq=n + 1, up_s=900 + n))
    assert [w.step(), w.step(), w.step(), w.step(), w.step()] == [1, 2, 5, 10, 10]
    assert ingest.spool.size() == 3
    down[0] = False
    assert w.step() == 0 and w.step() is None
    assert len(stored) == 3 and ingest.spool.size() == 0


@pytest.mark.parametrize("code", [401, 429, 500, 503])
def test_writer_retries_server_errors(ingest, tmp_path, code):
    def write(_):
        raise api_error(code)

    send(ingest, "telemetry", telemetry())
    assert Writer(ingest.spool, write, tmp_path / "r").step() == 1 and ingest.spool.size() == 1


def test_writer_puts_a_refused_point_aside(ingest, tmp_path):
    stored = []

    def write(batch):
        if any("light=13" in line for line in batch):
            raise api_error(400)
        stored.extend(batch)

    for n, light in enumerate((12, 13, 14)):
        send(ingest, "telemetry", telemetry(seq=n + 1, light=light, up_s=900 + n))
    assert Writer(ingest.spool, write, tmp_path / "rejected.jsonl").step() == 0
    assert len(stored) == 2 and ingest.spool.size() == 0
    assert "light=13" in (tmp_path / "rejected.jsonl").read_text()


def test_spool_survives_a_restart(ingest, tmp_path):
    send(ingest, "telemetry", telemetry())
    other = sqlite3.connect(tmp_path / "spool.sqlite")
    assert other.execute("SELECT COUNT(*) FROM points").fetchone()[0] == 1
    other.close()
