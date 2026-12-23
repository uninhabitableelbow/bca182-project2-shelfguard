"""Sends real commands to the board and measures the time until its ack: minimum, median, maximum.

  python tools/command_trials.py              20 trials
  python tools/command_trials.py --trials 50
The time runs on this PC from the publish call to the arrival of the ack. The board sends the ack after
its output driver has confirmed the new state, so the time includes both ways and the output itself.
"""

import argparse
import statistics
import time

from live import NoRealData, now_text, open_link, require_board, save

SEQUENCE = [("indicator", "BLINK"), ("buzzer", "ON"), ("buzzer", "OFF"), ("indicator", "ON"), ("indicator", "OFF"),
            ("indicator", "AUTO")]


def run(link, count, pause_s=1.0):
    trials = []
    for n in range(count):
        target, mode = SEQUENCE[n % len(SEQUENCE)]
        r = link.send(target, mode)
        ack = r["ack"]
        trials.append({
            "trial": n + 1, "utc": now_text(), "command_id": r["command_id"], "target": target, "mode": mode,
            "accepted": ack and ack["accepted"], "reason": ack["reason"] if ack else "no_ack",
            "actual": ack and ack[target], "actual_is_requested": bool(ack) and ack[target] == mode,
            "response_ms": r["response_ms"]})
        t = trials[-1]
        print(f"{n + 1:3}  {target:9} {mode:5}  accepted={t['accepted']}  actual={t['actual']}  "
              f"{t['response_ms']} ms  {t['reason']}")
        time.sleep(pause_s)
    link.send("buzzer", "OFF")
    link.send("indicator", "AUTO")
    return trials


def summarize(trials):
    times = [t["response_ms"] for t in trials if t["response_ms"] is not None]
    if not times:
        raise NoRealData("no command was answered")
    return {
        "trials_sent": len(trials), "answered": len(times), "no_answer": len(trials) - len(times),
        "accepted_and_output_correct": sum(bool(t["accepted"]) and t["actual_is_requested"] for t in trials),
        "rejected": sum(t["accepted"] is False for t in trials),
        "response_ms": {"min": min(times), "median": round(statistics.median(times), 2), "max": max(times)},
        "trials": trials,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--trials", type=int, default=20)
    args = parser.parse_args()
    if args.trials < 10:
        parser.error("the project needs at least 10 trials")
    link = open_link()
    try:
        require_board(link)
        save("command_trials", {"label": "real board", "start_utc": now_text(), **summarize(run(link, args.trials))})
    finally:
        link.stop()


if __name__ == "__main__":
    main()
