"""SIMULATED ShelfGuard device for tests on the PC. It is not the board and its numbers are not measurements.

The decisions (command check, priority, events, message texts) come from the firmware's own C files;
the network part is Python. Every message says "simulated": true and uses the device shelfguard-sim.
"""

import json
import math
import os
import subprocess
import threading
import time
from pathlib import Path

import paho.mqtt.client as mqtt

REPO = Path(__file__).resolve().parents[2]
GCC = Path.home() / ".platformio/packages/toolchain-gccmingw32/bin/gcc.exe"
DEVICE = "shelfguard-sim"
TARGETS = {"indicator": 0, "buzzer": 1}


def build(folder):
    exe = Path(folder) / "logic.exe"
    logic = REPO / "firmware/App/Logic"
    # The compiler needs its own bin folder in PATH to find its DLLs.
    env = {**os.environ, "PATH": f"{GCC.parent}{os.pathsep}{os.environ['PATH']}"}
    subprocess.run([str(GCC), "-std=gnu11", "-O1", "-mno-ms-bitfields", "-static", f"-I{logic}",
                    str(Path(__file__).with_name("logic.c")), *map(str, sorted(logic.glob("*.c"))), "-lm", "-o", str(exe)],
                   check=True, env=env)
    return exe


class Logic:
    def __init__(self, exe):
        self.lock = threading.Lock()
        self.process = subprocess.Popen([str(exe), DEVICE], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True,
                                        creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

    def ask(self, *words):
        with self.lock:
            self.process.stdin.write(" ".join(str(w) for w in words) + "\n")
            self.process.stdin.flush()
            answer = []
            while (line := self.process.stdout.readline().rstrip("\r\n")) != ".":
                if not line:
                    raise RuntimeError("the logic program stopped")
                answer.append(line)
            return answer

    def message(self, *words):
        for line in self.ask(*words):
            if line.startswith("JSON "):
                return {**json.loads(line[5:]), "simulated": True}
        return None

    def close(self):
        self.process.stdin.close()
        self.process.wait(5)
        self.process.stdout.close()


class Simulator:
    def __init__(self, exe, port, user, password, period_s=1.0, boot=1):
        self.logic, self.port, self.period_s, self.boot = Logic(exe), port, period_s, boot
        self.base = f"bca182/{DEVICE}"
        self.start_time = time.monotonic()
        self.seq = self.event_seq = 0
        self.values = {"temperature": 30.0, "humidity": 60.0, "light": 2.0, "proximity": 0, "motion": 0.01, "tilt": 0.5}
        self.pending_events, self.sent_events = [], {}
        self.drop_next = 0
        self.stopping = threading.Event()
        self.lock = threading.RLock()
        c = self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=DEVICE, protocol=mqtt.MQTTv5)
        c.username_pw_set(user, password)
        c.will_set(f"{self.base}/status",
                   json.dumps({"v": 1, "device_id": DEVICE, "state": "offline", "simulated": True}), 1, True)
        c.reconnect_delay_set(1, 2)
        c.on_connect, c.on_message, c.on_publish = self._connected, self._message, self._acked
        c.on_disconnect = lambda *_: self.sent_events.clear()
        self.thread = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self.client.connect_async("127.0.0.1", self.port, keepalive=5)
        self.client.loop_start()
        self.thread.start()
        return self

    def stop(self, graceful=True):
        self.stopping.set()
        self.thread.join(5)
        if graceful:
            self.client.disconnect()
        else:  # like a power cut: no DISCONNECT, so the broker sends the last will
            self.client.socket().close()
        self.client.loop_stop()
        self.logic.close()

    def up_ms(self):
        return int((time.monotonic() - self.start_time) * 1000)

    @staticmethod
    def ts():
        return time.time_ns() // 1_000_000

    def _publish(self, topic, data, qos, retain=False):
        text = json.dumps(data, separators=(",", ":"))
        return self.client.publish(f"{self.base}/{topic}", text, qos, retain)

    def publish_status(self):
        self._publish("status", self.logic.message("status", self.boot, self.up_ms() // 1000, self.ts()), 1, True)

    def _connected(self, client, _userdata, _flags, reason, _props):
        if not reason.is_failure:
            client.subscribe([(f"{self.base}/cmd/indicator", 1), (f"{self.base}/cmd/buzzer", 1)])
            self.publish_status()

    def _message(self, _client, _userdata, m):
        ack = self.logic.message("command", TARGETS[m.topic.rsplit("/", 1)[-1]], int(m.retain), self.up_ms(), self.ts(),
                                 m.payload.hex() or "-")
        if ack:
            self._publish("ack", ack, 1)
            self.publish_status()

    def button(self, number):
        """0 = next indicator mode, 1 = buzzer, 2 = end LOCAL mode."""
        self.logic.ask("button", number, self.up_ms())
        self.publish_status()

    def _queue(self, lines):
        for line in lines:
            _, kind, value = line.split()
            self.event_seq += 1
            self.pending_events.append((self.event_seq, kind, value, self.ts(), time.monotonic()))

    def _acked(self, _client, _userdata, mid, _reason, _props):
        with self.lock:
            number = self.sent_events.pop(mid, None)
            self.pending_events = [e for e in self.pending_events if e[0] != number]

    def _run(self):
        while not self.stopping.wait(self.period_s):
            with self.lock:
                v = self.values
                self.logic.ask("tick", self.up_ms())
                self._queue(self.logic.ask("climate", v["temperature"], v["humidity"]) + self.logic.ask("light", v["light"])
                            + self.logic.ask("proximity", v["proximity"])
                            + self.logic.ask("motion", v["motion"], v["tilt"], self.up_ms()))
                self.seq += 1
                if self.drop_next:
                    self.drop_next -= 1
                elif self.client.is_connected():  # like the board: telemetry is not kept while offline
                    wave = 0.3 * math.sin(self.seq / 10)
                    self._publish("telemetry", self.logic.message(
                        "telemetry", self.boot, self.seq, self.up_ms() // 1000, self.ts(), v["temperature"] + wave,
                        v["humidity"] + wave, v["light"], v["proximity"], v["motion"], v["tilt"]), 0)
                if self.client.is_connected():
                    for number, kind, value, ts, at in self.pending_events:
                        if number not in self.sent_events.values():
                            age = int((time.monotonic() - at) * 1000)
                            data = self.logic.message("event", self.boot, number, ts, age, kind, value)
                            self.sent_events[self._publish("event", data, 1).mid] = number
