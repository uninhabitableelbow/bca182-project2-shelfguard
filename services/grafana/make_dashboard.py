"""Writes dashboards/shelfguard.json. Edit this file, not the JSON.  python services/grafana/make_dashboard.py"""

import json
from pathlib import Path

OUT = Path(__file__).parent / "dashboards" / "shelfguard.json"
SOURCE = {"type": "influxdb", "uid": "shelfguard-influx"}
BLUE, ORANGE, AQUA, YELLOW = "#338ced", "#e76624", "#00a888", "#d28e05"
GOOD, WARNING, SERIOUS, CRITICAL, GRAY = "#0aac23", "#fbb315", "#f18a59", "#dc3c3d", "#6e6e6e"

# Windows of at least 10 s hold two readings. An empty window stays empty (null), so lost data is a gap.
SERIES = """every = if int(v: v.windowPeriod) > int(v: 10s) then v.windowPeriod else 10s
from(bucket: v.defaultBucket)
  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)
  |> filter(fn: (r) => r._measurement == "%s" and (%s))
  |> aggregateWindow(every: every, fn: %s, createEmpty: true)
  |> keep(columns: ["_time", "_value", "_field"])"""

panels = []
position = {"x": 0, "y": 0, "row": 0}


def place(width, height):
    if position["x"] + width > 24:
        position["x"], position["y"], position["row"] = 0, position["y"] + position["row"], 0
    grid = {"x": position["x"], "y": position["y"], "w": width, "h": height}
    position["x"] += width
    position["row"] = max(position["row"], height)
    return grid


def panel(kind, title, queries, width, height, description="", defaults=None, options=None, overrides=None, **extra):
    panels.append({
        "id": len(panels) + 1, "type": kind, "title": title, "description": description, "datasource": SOURCE,
        "gridPos": place(width, height),
        "targets": [{"refId": chr(65 + i), "datasource": SOURCE, "query": q} for i, q in enumerate(queries)],
        "fieldConfig": {"defaults": defaults or {}, "overrides": overrides or []}, "options": options or {}, **extra,
    })


def row(title):
    position.update(x=0, y=position["y"] + position["row"], row=0)
    panels.append({"id": len(panels) + 1, "type": "row", "title": title, "collapsed": False, "panels": [], "gridPos": place(24, 1)})
    position.update(x=0, y=position["y"] + 1, row=0)


def steps(*pairs):
    return {"mode": "absolute", "steps": [{"color": color, "value": value} for value, color in pairs]}


def mapping(values):
    return [{"type": "value", "options": {
        key: {"text": text, "color": color, "index": i} for i, (key, text, color) in enumerate(values)}}]


def name(field, label, color):
    return {"matcher": {"id": "byName", "options": field}, "properties": [
        {"id": "displayName", "value": label}, {"id": "color", "value": {"mode": "fixed", "fixedColor": color}}]}


def latest(measurement, field, seconds=20):
    return (f'from(bucket: v.defaultBucket)\n  |> range(start: -{seconds}s)\n'
            f'  |> filter(fn: (r) => r._measurement == "{measurement}" and r._field == "{field}")\n'
            '  |> last()\n  |> keep(columns: ["_time", "_value"])')


def stat(title, query, width, description, unit=None, color=None, decimals=None, fields="", **defaults):
    settings = {"noValue": "NO DATA", "color": {"mode": "thresholds"}, "thresholds": steps((None, GRAY)), **defaults}
    if unit:
        settings["unit"] = unit
    if decimals is not None:
        settings["decimals"] = decimals
    panel("stat", title, [query], width, 4, description, settings, {
        "reduceOptions": {"calcs": ["lastNotNull"], "fields": fields, "values": False},
        "colorMode": color or "none", "graphMode": "none", "textMode": "value", "justifyMode": "center"})


def lines(title, fields, unit, description, width=12, fn="mean", measurement="telemetry", limits=None, decimals=None,
          minimum=None, axis=None):
    """fields: list of (field, label, colour). limits: list of (value, colour) drawn as dashed lines."""
    wanted = " or ".join(f'r._field == "{f}"' for f, _, _ in fields)
    defaults = {
        "unit": unit, "noValue": "NO DATA",
        "custom": {"drawStyle": "line", "lineWidth": 2, "fillOpacity": 0, "showPoints": "auto", "pointSize": 4,
                   "spanNulls": False, "axisLabel": axis or "", "axisSoftMin": minimum,
                   "thresholdsStyle": {"mode": "dashed" if limits else "off"}},
        "thresholds": steps((None, "transparent"), *(limits or [])),
    }
    if decimals is not None:
        defaults["decimals"] = decimals
    panel("timeseries", title, [SERIES % (measurement, wanted, fn)], width, 8, description, defaults,
          {"legend": {"displayMode": "list", "placement": "bottom", "showLegend": True},
           "tooltip": {"mode": "multi", "sort": "none"}},
          [name(*f) for f in fields])


row("Now")
stat("Device", 'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
     '  |> filter(fn: (r) => r._measurement == "telemetry" and r._field == "seq")\n  |> last()\n'
     '  |> map(fn: (r) => ({_time: r._time, _value: r.device_id}))', 4,
     "The device whose data is shown. shelfguard-sim is the PC simulator, not the board.", fields="/^_value$/")
stat("Data link", latest("telemetry", "seq"), 3, "LIVE: a reading arrived in the last 20 s.", color="background",
     mappings=[{"type": "range", "options": {"from": 0, "to": 4294967295, "result": {"text": "LIVE", "color": GOOD}}}])
stat("Last status", latest("output", "online", 86400), 3,
     "The last status or last will of the board in 24 hours. Compare it with the data link.", color="background",
     mappings=mapping([("1", "ONLINE", GOOD), ("0", "OFFLINE", CRITICAL)]))
stat("Last data received", 'from(bucket: v.defaultBucket)\n  |> range(start: -30d)\n'
     '  |> filter(fn: (r) => r._measurement == "telemetry" and r._field == "seq")\n  |> last()\n'
     '  |> map(fn: (r) => ({_time: r._time, _value: int(v: r._time) / 1000000}))', 5,
     "Time of the newest reading, whatever time range is selected.", unit="dateTimeAsIso")
stat("Temp.", latest("telemetry", "temperature_c"), 3, "Newest reading, not older than 20 s.", "celsius", decimals=1)
stat("Humidity", latest("telemetry", "humidity_pct"), 3, "Newest reading, not older than 20 s.", "humidity", decimals=1)
stat("Door", latest("telemetry", "door_open"), 3, "From the light level: 30 lux or more means open.", color="value",
     mappings=mapping([("0", "Closed", GOOD), ("1", "OPEN", WARNING)]))

row("Climate")
lines("Temperature", [("temperature_c", "Temperature", BLUE)], "celsius",
      "AHT sensor. Dashed line: the 35 °C limit of the event 'hot'.", limits=[(35, CRITICAL)], decimals=1)
lines("Relative humidity", [("humidity_pct", "Humidity", BLUE)], "humidity",
      "AHT sensor. Dashed line: the 80 % limit of the event 'humid' and of the alert rule.", limits=[(80, CRITICAL)], decimals=1)

row("Door and hand")
lines("Light", [("light", "Light", BLUE)], "lux", "AP3216C. Dashed lines: door open at 30 lux, closed again at 10 lux.",
      limits=[(10, GRAY), (30, WARNING)], decimals=1, minimum=0)
lines("Proximity", [("proximity", "Proximity", BLUE)], "none",
      "AP3216C, 0 to 1023 counts, not a distance. Dashed line: event 'near' at 200.", limits=[(200, WARNING)], minimum=0, axis="counts")

row("Movement (vertical marks are events)")
lines("Movement", [("motion_peak", "Peak", BLUE), ("motion_rms", "RMS", ORANGE)], "accG",
      "ICM20608 at 50 Hz without gravity. Dashed line: event 'moved' at 0.15 g.", fn="max", limits=[(0.15, WARNING)], minimum=0)
lines("Tilt", [("tilt_deg", "Tilt", BLUE)], "degree", "Angle to the rest position. Dashed line: event 'moved' at 10 degrees.",
      fn="max", limits=[(10, WARNING)], decimals=1, minimum=0)
lines("Acceleration", [("accel_x", "X", BLUE), ("accel_y", "Y", ORANGE), ("accel_z", "Z", AQUA)], "accG",
      "Mean of each 5 s, gravity included.", decimals=2)
lines("Rotation rate", [("gyro_x", "X", BLUE), ("gyro_y", "Y", ORANGE), ("gyro_z", "Z", AQUA)], "rotrads",
      "The sample with the fastest rotation in each 5 s.", decimals=2)

row("Connectivity")
panel("timeseries", "Telemetry received per minute", [
    'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
    '  |> filter(fn: (r) => r._measurement == "telemetry" and r._field == "seq")\n'
    '  |> aggregateWindow(every: 1m, fn: count, createEmpty: true)\n  |> keep(columns: ["_time", "_value", "_field"])'],
    12, 8, "12 per minute are expected (one every 5 s). The first and the last minute are incomplete.",
    {"unit": "none", "min": 0, "noValue": "NO DATA",
     "custom": {"drawStyle": "bars", "fillOpacity": 80, "lineWidth": 0, "barAlignment": -1,
                "thresholdsStyle": {"mode": "dashed"}},
     "thresholds": steps((None, "transparent"), (12, GOOD))},
    {"legend": {"showLegend": False}, "tooltip": {"mode": "single"}}, [name("seq", "Received", BLUE)])
lines("Wi-Fi signal", [("rssi", "RSSI", BLUE)], "dBm", "From the status message, every 30 s. Closer to 0 is better.",
      measurement="output", decimals=0)
panels[-1]["fieldConfig"]["defaults"]["custom"]["spanNulls"] = 90000  # sent every 30 s: join points up to 90 s apart
panel("state-timeline", "Board state", [
    'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
    '  |> filter(fn: (r) => r._measurement == "output" and r._field == "online")\n'
    '  |> keep(columns: ["_time", "_value", "_field"])'],
    24, 4, "Status messages and last will. A hole means that nothing was heard for more than 45 s.",
    {"noValue": "NO DATA", "mappings": mapping([("1", "ONLINE", GOOD), ("0", "OFFLINE", CRITICAL)]),
     "custom": {"fillOpacity": 80, "lineWidth": 0, "insertNulls": 45000}},
    {"showValue": "auto", "mergeValues": True, "rowHeight": 0.8, "legend": {"showLegend": False}},
    [name("online", "Board", BLUE)])

row("Commands and output")
panel("state-timeline", "Commanded and actual output", [
    'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
    '  |> filter(fn: (r) => r._measurement == "output" and '
    f'r._field == "{field}")\n  |> keep(columns: ["_time", "_value", "_field"])'
    for field in ("indicator_requested", "indicator_actual", "buzzer_actual", "source")],
    24, 7, "Requested: last valid remote command. Actual: the state that the output driver confirmed.",
    {"noValue": "NO DATA", "custom": {"fillOpacity": 80, "lineWidth": 0, "insertNulls": 45000},
     "mappings": mapping([("AUTO", "AUTO", BLUE), ("ON", "ON", ORANGE), ("BLINK", "BLINK", AQUA), ("OFF", "OFF", GRAY),
                          ("default", "at boot", GRAY), ("remote", "remote", BLUE), ("local", "local button", YELLOW)])},
    {"showValue": "auto", "mergeValues": True, "rowHeight": 0.8, "legend": {"showLegend": False}},
    [{"matcher": {"id": "byName", "options": f}, "properties": [{"id": "displayName", "value": label}]} for f, label in (
        ("indicator_requested", "Indicator, requested"), ("indicator_actual", "Indicator, actual"),
        ("buzzer_actual", "Buzzer, actual"), ("source", "Set by"))])


def table(title, query, description, columns):
    """columns: list of (field, heading, width). Grafana would else sort the columns by name."""
    panel("table", title, [query], 12, 9, description, {"noValue": "-", "custom": {"align": "left"}},
          {"showHeader": True, "cellHeight": "sm"},
          [{"matcher": {"id": "byName", "options": heading}, "properties": [{"id": "custom.width", "value": width}]}
           for _, heading, width in columns],
          transformations=[{"id": "organize", "options": {
              "indexByName": {field: i for i, (field, _, _) in enumerate(columns)},
              "renameByName": {field: heading for field, heading, _ in columns}}}])


table("Commands", 'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
      '  |> filter(fn: (r) => r._measurement == "command")\n'
      '  |> pivot(rowKey: ["_time"], columnKey: ["_field"], valueColumn: "_value")\n  |> group()\n'
      '  |> sort(columns: ["_time"], desc: true)\n  |> limit(n: 100)\n'
      '  |> keep(columns: ["_time", "target", "mode", "accepted", "reason", "latency_ms", "command_id"])',
      "Each command with the answer of the board. latency_ms: command seen by the server until ack seen by the server.",
      [("_time", "Time", 165), ("target", "Target", 80), ("mode", "Mode", 65), ("accepted", "Accepted", 80),
       ("reason", "Reason", 120), ("latency_ms", "Latency, ms", 95), ("command_id", "Command id", 130)])
table("Events", 'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
      '  |> filter(fn: (r) => r._measurement == "event")\n'
      '  |> pivot(rowKey: ["_time"], columnKey: ["_field"], valueColumn: "_value")\n  |> group()\n'
      '  |> sort(columns: ["_time"], desc: true)\n  |> limit(n: 100)\n'
      '  |> keep(columns: ["_time", "type", "value", "seq", "boot", "ts_source"])',
      "Events of the board. Time from: which clock gave the time.",
      [("_time", "Time", 165), ("type", "Event", 110), ("value", "Value", 80), ("seq", "Number", 75),
       ("boot", "Boot", 60), ("ts_source", "Time from", 140)])

row("Board health")
lines("Free memory, lowest value since boot", [("heap_min", "RTOS heap", BLUE), ("stack_min", "Smallest free stack", ORANGE)],
      "bytes", "A line that keeps falling is a memory leak.", measurement="output", minimum=0)
lines("Late periods and reconnections", [("late", "Late task periods", BLUE), ("reconnects", "Reconnections", ORANGE)],
      "none", "Counters since boot.", measurement="output", fn="max", minimum=0, decimals=0)
for p in panels[-2:]:
    p["fieldConfig"]["defaults"]["custom"]["spanNulls"] = 90000

dashboard = {
    "uid": "shelfguard", "title": "ShelfGuard", "tags": ["bca182"], "schemaVersion": 41, "version": 1,
    "editable": False, "graphTooltip": 1, "refresh": "5s", "time": {"from": "now-15m", "to": "now"},
    "timepicker": {"refresh_intervals": ["5s", "10s", "30s", "1m"]}, "timezone": "browser",
    "annotations": {"list": [{
        "name": "Events", "enable": True, "iconColor": WARNING, "datasource": SOURCE,
        "target": {"refId": "Anno", "query":
                   'from(bucket: v.defaultBucket)\n  |> range(start: v.timeRangeStart, stop: v.timeRangeStop)\n'
                   '  |> filter(fn: (r) => r._measurement == "event" and r._field == "value")\n  |> group()\n'
                   '  |> map(fn: (r) => ({_time: r._time, text: r.type}))'},
        "mappings": {"time": {"source": "field", "value": "_time"}, "text": {"source": "field", "value": "text"}},
    }]},
    "links": [], "panels": panels, "templating": {"list": []},
}

if __name__ == "__main__":
    OUT.write_text(json.dumps(dashboard, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    print(f"{OUT}: {len(panels)} panels")
