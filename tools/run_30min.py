"""Records a long run of the real board: telemetry expected and received, gaps, resets, task health.

  python tools/run_30min.py                       30 minutes, only MQTT
  python tools/run_30min.py --serial COM3         also saves 'tasks', 'stats' and 'mem' of the console
Close the serial monitor before using --serial. Every raw message is saved next to the summary.
"""

import argparse
import json
import queue
import threading
import time
from datetime import datetime

from live import EVIDENCE, PERIOD_S, is_simulated, now_text, open_link, require_board, save


def summarize(records, planned_s, measured_s):
    """records: list of dicts with t (seconds since the start), kind, data, retained."""
    live = [r for r in records if not r.get("retained")]
    telemetry = [r for r in live if r["kind"] == "telemetry"]
    if len(telemetry) < 2:
        raise SystemExit("REFUSED: fewer than 2 telemetry messages, there is nothing to report")
    simulated = any(is_simulated(r["data"]) for r in live if isinstance(r["data"], dict))

    gaps, resets, missing, repeated, expected_seq = [], [], 0, 0, 1
    previous = telemetry[0]["data"]
    for r in telemetry[1:]:
        d = r["data"]
        if d["boot"] != previous["boot"] or d["up_s"] < previous["up_s"]:
            resets.append({"at_s": round(r["t"], 1), "boot": [previous["boot"], d["boot"]], "first_seq": d["seq"]})
            expected_seq += d["seq"]  # the messages of the new boot before this one count as expected
            missing += d["seq"] - 1
        elif d["seq"] <= previous["seq"]:
            repeated += 1
            continue
        else:
            step = d["seq"] - previous["seq"]
            expected_seq += step
            if step > 1:
                missing += step - 1
                gaps.append({"at_s": round(r["t"], 1), "seq_missing": [previous["seq"] + 1, d["seq"] - 1]})
        previous = d
    received = len(telemetry) - repeated
    waits = [b["t"] - a["t"] for a, b in zip(telemetry, telemetry[1:], strict=False)]
    status = [r["data"] for r in live if r["kind"] == "status" and r["data"].get("state") == "online"]
    offline = [round(r["t"], 1) for r in live if r["kind"] == "status" and r["data"].get("state") == "offline"]
    links = [{"at_s": round(r["t"], 1), "state": r["data"]} for r in records if r["kind"] == "tool_link"]

    def first_last(key):
        return [status[0].get(key), status[-1].get(key)] if status else "no status message received"

    complete = measured_s >= planned_s - 1 and planned_s >= 1800
    return {
        "label": "SIMULATED, not the board" if simulated else "real board",
        "result": "30-minute run complete" if complete else f"SHORT RUN of {measured_s / 60:.1f} min, not a 30-minute run",
        "measured_s": round(measured_s, 1),
        "telemetry_expected_by_time": round(measured_s / PERIOD_S),
        "telemetry_expected_by_seq": expected_seq,
        "telemetry_received": received,
        "telemetry_missing": missing,
        "telemetry_repeated": repeated,
        "received_percent_of_seq": round(100 * received / expected_seq, 2),
        "longest_wait_s": round(max(waits), 2),
        "gaps": gaps,
        "resets": resets,
        "board_offline_messages_at_s": offline,
        "tool_lost_broker": links,
        "events_received": sum(r["kind"] == "event" for r in live),
        "health_first_and_last_status": {k: first_last(k) for k in (
            "heap_min", "stack_min", "late", "reconnects", "faults", "rssi")},
        "telemetry_with_faults": sum(bool(r["data"]["faults"]) for r in telemetry),
    }


def read_console(port, stop, lines):
    import serial

    with serial.Serial(port, 115200, timeout=0.5) as console:
        ask_at = 0.0
        while not stop.is_set():
            if time.monotonic() >= ask_at:
                ask_at = time.monotonic() + 300
                for command in (b"tasks\r\n", b"stats\r\n", b"mem\r\n"):
                    console.write(command)
                    time.sleep(0.5)
            text = console.readline().decode("utf-8", "replace").rstrip()
            if text:
                lines.put(text)


def count_in_database(settings, start, stop):
    from influxdb_client import InfluxDBClient

    from config import ORG

    flux = (f'from(bucket: "{settings.bucket}") |> range(start: {start}, stop: {stop}) '
            '|> filter(fn: (r) => r._measurement == "telemetry" and r._field == "seq") |> count()')
    with InfluxDBClient(settings.influx_url, settings.secrets["influx_token"], org=ORG) as client:
        return sum(r.get_value() for t in client.query_api().query(flux) for r in t.records)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--minutes", type=float, default=30)
    parser.add_argument("--serial", metavar="PORT", help="also record the board console, e.g. COM3")
    args = parser.parse_args()
    messages, lines, stop = queue.Queue(), queue.Queue(), threading.Event()
    link = open_link(lambda kind, data, retained: messages.put((time.monotonic(), kind, data, retained)))
    console = None
    try:
        require_board(link)
        if args.serial:
            console = threading.Thread(target=read_console, args=(args.serial, stop, lines), daemon=True)
            console.start()
        while not messages.empty():
            messages.get()
        EVIDENCE.mkdir(parents=True, exist_ok=True)
        raw_path = EVIDENCE / f"run_{datetime.now().strftime('%Y%m%d_%H%M%S')}.jsonl"
        records, planned, connected = [], args.minutes * 60, True
        start, start_text, shown = time.monotonic(), now_text(), 0
        print(f"recording {args.minutes:g} minutes, Ctrl+C ends it early (then it is reported as a short run)")
        with raw_path.open("w", encoding="utf-8") as raw:
            def note(t, kind, data, retained=False):
                records.append({"t": t, "kind": kind, "data": data, "retained": retained})
                raw.write(json.dumps({"utc": now_text(), **records[-1]}) + "\n")

            try:
                while time.monotonic() - start < planned:
                    while not messages.empty():
                        at, kind, data, retained = messages.get()
                        note(round(at - start, 3), kind, data, retained)
                    while not lines.empty():
                        note(round(time.monotonic() - start, 3), "console", lines.get())
                    if link.connected != connected:
                        connected = link.connected
                        note(round(time.monotonic() - start, 3), "tool_link", "connected" if connected else "lost")
                    if time.monotonic() - start > shown + 60:
                        shown += 60
                        print(f"  {shown // 60} min, {sum(r['kind'] == 'telemetry' for r in records)} telemetry messages")
                    time.sleep(0.1)
            except KeyboardInterrupt:
                print("ended early")
        measured, stop_text = time.monotonic() - start, now_text()
    finally:
        stop.set()
        link.stop()
        if console:
            console.join(3)
    summary = summarize(records, planned, measured)
    summary |= {"start_utc": start_text, "stop_utc": stop_text, "raw_file": raw_path.name,
                "console_recorded": any(r["kind"] == "console" for r in records)}
    time.sleep(3)  # let the ingestion write the last points
    try:
        summary["telemetry_in_database"] = count_in_database(link.settings, start_text, stop_text)
    except Exception as e:
        summary["telemetry_in_database"] = f"not checked: {type(e).__name__}"
    save("run_summary", summary)


if __name__ == "__main__":
    main()
