"""Sends wrong commands to the real board. Each one must be refused and must not change the output.

  python tools/bad_commands.py
"""

from live import now_text, open_link, require_board, save

CASES = [  # name, payload ({id} = the command id), expected reason
    ("unknown mode", '{{"command_id":"{id}","mode":"PARTY"}}', "unknown_mode"),
    ("unknown field", '{{"command_id":"{id}","mode":"ON","x":"1"}}', "unknown_field"),
    ("mode missing", '{{"command_id":"{id}"}}', "missing_field"),
    ("mode is a number", '{{"command_id":"{id}","mode":1}}', "malformed_json"),
    ("JSON not complete", '{{"command_id":"{id}"', "malformed_json"),
    ("too long", '{{"command_id":"{id}","mode":"ON"}}' + " " * 600, "too_long"),
]


def run(link, start_text):
    first = link.send("indicator", "BLINK")
    cases = []
    for n, (name, text, expected) in enumerate(CASES):
        command_id = f"bad-{start_text[11:19].replace(':', '')}-{n}"
        ack = link.send_raw("indicator", text.format(id=command_id), command_id)["ack"]
        ok = bool(ack) and not ack["accepted"] and ack["reason"] == expected and ack["indicator"] == "BLINK"
        cases.append({"case": name, "expected": expected, "observed": ack["reason"] if ack else "no ack",
                      "output": ack and ack["indicator"], "pass": ok})
    old_id = first["command_id"]
    again = link.send_raw("indicator", f'{{"command_id":"{old_id}","mode":"OFF"}}', old_id)["ack"]
    cases.append({"case": "same command_id again", "expected": "duplicate", "observed": again["reason"] if again else "no ack",
                  "output": again and again["indicator"],
                  "pass": bool(again) and again["reason"] == "duplicate" and again["indicator"] == "BLINK"})
    link.send("indicator", "AUTO")
    return cases


def main():
    link = open_link()
    try:
        require_board(link)
        start = now_text()
        save("bad_commands", {"label": "real board", "start_utc": start, "cases": run(link, start)})
    finally:
        link.stop()


if __name__ == "__main__":
    main()
