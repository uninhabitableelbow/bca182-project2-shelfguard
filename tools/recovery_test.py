"""Stops the broker, starts it again and measures how the real board recovers.

  python tools/recovery_test.py               30 s without broker
  python tools/recovery_test.py --outage 60
Only the broker that services/stack.py started is stopped. Look at the board during the outage: the
matrix, the keys and the console must go on working. Cover or light the sensor once, so that an event
happens while the network is down: it must arrive afterwards.
"""

import argparse
import time

import config
from live import NoRealData, now_text, open_link, require_board, save
from stack import Stack


def run(stack, link_factory, outage_s=30, limit_s=90, say=print):
    """Returns the measurements. link_factory(listener) returns a connected ControlLink."""
    if not stack.process("mosquitto"):
        raise NoRealData("the broker was not started by services/stack.py")
    seen = []

    def listen(kind, data, retained):
        if not retained:
            seen.append((time.monotonic(), kind, data))

    link = link_factory(listen)
    try:
        end = time.monotonic() + 15
        while not any(k == "telemetry" for _, k, _ in seen) and time.monotonic() < end:
            time.sleep(0.05)
        before = next((d for _, k, d in reversed(seen) if k == "telemetry"), None)
        if before is None:
            raise NoRealData("no telemetry before the test")
    finally:
        link.stop()

    stop_utc, stopped = now_text(), time.monotonic()
    stack.stop(["mosquitto"])
    say(f"broker stopped. {outage_s} s: look at the board and cause an event (light, hand, movement, key).")
    try:
        time.sleep(outage_s)
    finally:
        seen.clear()
        stack.start(["mosquitto"])
    started, start_utc = time.monotonic(), now_text()
    say("broker started, waiting for the board ...")
    link = link_factory(listen)
    try:
        listening = time.monotonic()
        while time.monotonic() - started < limit_s and not any(k == "telemetry" for _, k, _ in seen):
            time.sleep(0.02)
        if any(k == "telemetry" for _, k, _ in seen):
            time.sleep(12)  # stored events follow one after the other
    finally:
        link.stop()

    def first(kind):
        return next(((round(t - started, 2), d) for t, k, d in seen if k == kind), (None, None))

    telemetry_s, after = first("telemetry")
    result = {
        "broker_stopped_utc": stop_utc, "broker_started_utc": start_utc, "outage_s": round(started - stopped, 1),
        "tool_listening_after_s": round(listening - started, 2),
        "first_status_after_s": first("status")[0], "first_telemetry_after_s": telemetry_s,
        "recovered": after is not None,
    }
    if after:
        same_boot = after["boot"] == before["boot"] and after["up_s"] > before["up_s"]
        outage_ms = (started - stopped) * 1000
        result |= {
            "board_did_not_reset": same_boot,
            "telemetry_seq_before_and_after": [before["seq"], after["seq"]],
            "telemetry_lost_during_outage": after["seq"] - before["seq"] - 1 if same_boot else "unknown, the board was reset",
            "sensing_went_on": same_boot and after["seq"] - before["seq"] >= int(outage_ms / 1000 / 5) - 1,
            "late_events": [{"type": d["type"], "seq": d["seq"], "age_ms": d["age_ms"]}
                            for t, k, d in seen if k == "event" and d["age_ms"] > (t - started) * 1000],
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--outage", type=int, default=30, help="seconds without broker (5 to 600)")
    args = parser.parse_args()
    if not 5 <= args.outage <= 600:
        parser.error("--outage must be 5 to 600")
    link = open_link()
    try:
        require_board(link)
    finally:
        link.stop()
    stack = Stack(config.Settings(secrets=config.load_secrets()))
    save("recovery", {"label": "real board", **run(stack, open_link, args.outage)})


if __name__ == "__main__":
    main()
