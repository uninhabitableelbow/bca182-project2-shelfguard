"""Command line control through the local control server.

  python services/control_cli.py state
  python services/control_cli.py indicator BLINK
  python services/control_cli.py buzzer ON

The login token is asked for, or taken from the environment variable SG_CONTROL_TOKEN.
"""

import argparse
import getpass
import json
import os
import sys
import urllib.error
import urllib.request


def call(url, token, body=None):
    request = urllib.request.Request(url, headers={"Authorization": f"Bearer {token}"})
    if body is not None:
        request.data = json.dumps(body).encode()
        request.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(request, timeout=10) as r:
            return r.status, json.load(r)
    except urllib.error.HTTPError as e:
        return e.code, json.load(e)


def main(argv=None):
    parser = argparse.ArgumentParser(description="ShelfGuard remote control")
    parser.add_argument("target", choices=["state", "indicator", "buzzer"])
    parser.add_argument("mode", nargs="?", choices=["ON", "OFF", "AUTO", "BLINK"])
    parser.add_argument("--url", default=f"http://127.0.0.1:{os.environ.get('SG_CONTROL_PORT', '8090')}")
    args = parser.parse_args(argv)
    if (args.target == "state") != (args.mode is None):
        parser.error("give a mode for indicator or buzzer, and none for state")
    token = os.environ.get("SG_CONTROL_TOKEN") or getpass.getpass("control token: ")
    try:
        if args.target == "state":
            code, answer = call(args.url + "/api/state", token)
        else:
            code, answer = call(args.url + "/api/command", token, {"target": args.target, "mode": args.mode})
    except urllib.error.URLError as e:
        print(f"the control server does not answer: {e.reason}", file=sys.stderr)
        return 2
    print(json.dumps(answer, indent=2))
    if code != 200:
        print("no ack from the board" if code == 504 else answer.get("error", code), file=sys.stderr)
        return 1
    return 0 if args.target == "state" or answer["ack"]["accepted"] else 1


if __name__ == "__main__":
    sys.exit(main())
