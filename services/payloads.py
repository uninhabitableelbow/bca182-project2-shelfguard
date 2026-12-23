"""Validation of the device messages and conversion to InfluxDB points (docs/contract.md)."""

import json
import math

from influxdb_client import Point, WritePrecision

MAX_BYTES = 512
CLOCK_TOLERANCE_MS = 5000
OLDEST_EVENT_MS = 30 * 24 * 3600 * 1000
EVENT_TYPES = {
    "door_open", "door_closed", "moved", "near", "humid", "hot", "normal",
    "sensor_fault", "sensor_ok", "local_mode", "boot",
}
INDICATOR_MODES = {"ON", "OFF", "AUTO", "BLINK"}
BUZZER_MODES = {"ON", "OFF"}
SOURCES = {"default", "remote", "local"}
UINT32 = 2**32 - 1


class BadPayload(ValueError):
    """The message does not follow the contract."""


def _no_duplicates(pairs):
    out = dict(pairs)
    if len(out) != len(pairs):
        raise BadPayload("a key appears twice")
    return out


def _no_constant(name):
    raise BadPayload(f"{name} is not JSON")


def decode(raw, device_id):
    if len(raw) > MAX_BYTES:
        raise BadPayload(f"{len(raw)} bytes, the limit is {MAX_BYTES}")
    try:
        data = json.loads(raw.decode("utf-8"), object_pairs_hook=_no_duplicates, parse_constant=_no_constant)
    except (UnicodeDecodeError, json.JSONDecodeError, RecursionError) as e:
        raise BadPayload(f"not JSON: {e}") from None
    if not isinstance(data, dict):
        raise BadPayload("not a JSON object")
    if data.get("v") != 1 or isinstance(data["v"], bool):
        raise BadPayload("v must be 1")
    if data.get("device_id") != device_id:
        raise BadPayload("wrong device_id")
    return data


def _integer(data, key, low=0, high=UINT32):
    value = data.get(key)
    if isinstance(value, bool) or not isinstance(value, int) or not low <= value <= high:
        raise BadPayload(f"{key} must be an integer from {low} to {high}")
    return value


def _is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value)


def _number(data, key, low, high):
    """A number in its physical range, or None when the device says null (sensor failure)."""
    if key not in data:
        raise BadPayload(f"{key} is missing")
    value = data[key]
    if value is None:
        return None
    if not _is_number(value) or not low <= value <= high:
        raise BadPayload(f"{key} is outside {low}..{high}")
    return float(value)


def _vector(data, key, limit):
    if key not in data:
        raise BadPayload(f"{key} is missing")
    value = data[key]
    if value is None:
        return None
    if not isinstance(value, list) or len(value) != 3 or not all(_is_number(x) and abs(x) <= limit for x in value):
        raise BadPayload(f"{key} must hold 3 numbers within +-{limit}")
    return [float(x) for x in value]


def _choice(data, key, allowed):
    value = data.get(key)
    if not isinstance(value, str) or value not in allowed:
        raise BadPayload(f"{key} must be one of {', '.join(sorted(allowed))}")
    return value


def _boolean(data, key):
    if not isinstance(data.get(key), bool):
        raise BadPayload(f"{key} must be true or false")
    return data[key]


def pick_time(ts_ms, now_ms):
    """The board time if it is set and within 5 s of the server clock, else the receive time."""
    if ts_ms and abs(ts_ms - now_ms) <= CLOCK_TOLERANCE_MS:
        return ts_ms, "device"
    return now_ms, "server"


def pick_event_time(ts_ms, age_ms, now_ms):
    """Events can arrive late (sent again after an outage), so their age counts too."""
    if age_ms >= 0:
        if ts_ms and abs(ts_ms + age_ms - now_ms) <= CLOCK_TOLERANCE_MS:
            return ts_ms, "device"
        return now_ms - age_ms, "server" if age_ms <= CLOCK_TOLERANCE_MS else "server_minus_age"
    if ts_ms and now_ms - OLDEST_EVENT_MS <= ts_ms <= now_ms:
        return ts_ms, "device_unverified"  # from an earlier boot: only the board knows when
    return now_ms, "server_late"


def _point(measurement, device_id, time_ms, extra_ns=0):
    return Point(measurement).tag("device_id", device_id).time(time_ms * 1_000_000 + extra_ns, WritePrecision.NS)


def telemetry_point(data, now_ms):
    n = {
        "temperature_c": _number(data, "temperature_c", -40, 85),
        "humidity_pct": _number(data, "humidity_pct", 0, 100),
        "light": _number(data, "light", 0, 25000),
        "proximity": _number(data, "proximity", 0, 1023),
        "tilt_deg": _number(data, "tilt_deg", 0, 180),
        "motion_rms": _number(data, "motion_rms", 0, 60),
        "motion_peak": _number(data, "motion_peak", 0, 60),
    }
    for key, limit in (("accel", 16), ("gyro", 40)):
        vector = _vector(data, key, limit)
        if vector:
            n.update({f"{key}_{axis}": value for axis, value in zip("xyz", vector, strict=True)})
    if data.get("door", "") is not None:
        n["door_open"] = int(_choice(data, "door", {"open", "closed"}) == "open")
    if data.get("moved", "") is not None:
        n["moved"] = int(_boolean(data, "moved"))
    n["seq"] = _integer(data, "seq", 1)
    n["boot"] = _integer(data, "boot")
    n["up_s"] = _integer(data, "up_s")
    n["faults"] = _integer(data, "faults")
    time_ms, source = pick_time(_integer(data, "ts", 0, 2**53), now_ms)
    point = _point("telemetry", data["device_id"], time_ms).field("ts_source", source)
    for key, value in n.items():
        if value is not None:  # a failed sensor writes nothing: a gap in the graph, not a zero
            point.field(key, value)
    return point


def event_point(data, now_ms):
    kind = _choice(data, "type", EVENT_TYPES)
    value = _number(data, "value", -1e9, 1e10)
    time_ms, source = pick_event_time(_integer(data, "ts", 0, 2**53), _integer(data, "age_ms", -1, 2**31), now_ms)
    if value is None:
        raise BadPayload("value must be a number")
    seq = _integer(data, "seq", 1)
    return (
        # InfluxDB replaces a point with the same time and tags. The event number, as nanoseconds,
        # keeps two events of one millisecond apart.
        _point("event", data["device_id"], time_ms, seq % 1_000_000)
        .tag("type", kind)
        .field("value", value)
        .field("seq", seq)
        .field("boot", _integer(data, "boot"))
        .field("ts_source", source)
    )


def output_point(data, now_ms):
    if _choice(data, "state", {"online", "offline"}) == "offline":
        return _point("output", data["device_id"], now_ms).field("online", 0)
    time_ms, _ = pick_time(_integer(data, "ts", 0, 2**53), now_ms)
    point = (
        _point("output", data["device_id"], time_ms)
        .field("online", 1)
        .field("indicator_actual", _choice(data, "indicator", INDICATOR_MODES))
        .field("indicator_requested", _choice(data, "requested", INDICATOR_MODES))
        .field("buzzer_actual", _choice(data, "buzzer", BUZZER_MODES))
        .field("source", _choice(data, "source", SOURCES))
        .field("local_mode", int(_boolean(data, "local_mode")))
        .field("rssi", _integer(data, "rssi", -200, 100))
    )
    for key in ("faults", "heap_min", "stack_min", "late", "reconnects", "boot", "up_s"):
        point.field(key, _integer(data, key))
    return point


def check_ack(data):
    command_id = data.get("command_id")
    if not isinstance(command_id, str) or not 1 <= len(command_id) <= 32:
        raise BadPayload("command_id must be a text of 1 to 32 characters")
    _boolean(data, "accepted")
    if not isinstance(data.get("reason"), str) or len(data["reason"]) > 40:
        raise BadPayload("reason must be a short text")
    _choice(data, "indicator", INDICATOR_MODES)
    _choice(data, "buzzer", BUZZER_MODES)
    return data


def command_point(device_id, target, command_id, mode, accepted, reason, latency_ms, now_ms):
    point = (
        _point("command", device_id, now_ms)
        .tag("target", target)
        .field("command_id", command_id)
        .field("mode", mode)
        .field("accepted", accepted)
        .field("reason", reason)
    )
    return point if latency_ms is None else point.field("latency_ms", round(float(latency_ms), 2))
