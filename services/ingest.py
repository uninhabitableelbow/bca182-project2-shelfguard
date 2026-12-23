"""ShelfGuard ingestion: MQTT -> validation -> disk buffer -> InfluxDB.

Every accepted message is first written to a small SQLite file and removed only after InfluxDB has
confirmed it. So nothing is lost while InfluxDB is down or when this program is restarted.
"""

import json
import logging
import logging.handlers
import signal
import sqlite3
import threading
import time

import paho.mqtt.client as mqtt
from influxdb_client import InfluxDBClient
from influxdb_client.client.write_api import SYNCHRONOUS
from influxdb_client.rest import ApiException
from paho.mqtt.packettypes import PacketTypes
from paho.mqtt.properties import Properties

import payloads
from config import ORG, REAL_DEVICE, settings_from_env

log = logging.getLogger("ingest")
ACK_TIMEOUT_S = 10.0
BATCH = 500


class Spool:
    """Points that wait for InfluxDB (line protocol), and the events already seen."""

    def __init__(self, path):
        self.lock = threading.Lock()
        self.db = sqlite3.connect(path, check_same_thread=False)
        self.db.execute("PRAGMA journal_mode=WAL")
        self.db.execute("CREATE TABLE IF NOT EXISTS points(id INTEGER PRIMARY KEY AUTOINCREMENT, line TEXT NOT NULL)")
        self.db.execute("CREATE TABLE IF NOT EXISTS events(key TEXT PRIMARY KEY, at REAL)")
        self.db.commit()

    def add(self, point, event_key=None):
        """Returns False if this event was stored before (MQTT QoS 1 can deliver twice)."""
        with self.lock, self.db:
            if event_key is not None:
                try:
                    self.db.execute("INSERT INTO events VALUES(?, ?)", (event_key, time.time()))
                except sqlite3.IntegrityError:
                    return False
                self.db.execute("DELETE FROM events WHERE at < ?", (time.time() - 30 * 86400,))
            self.db.execute("INSERT INTO points(line) VALUES(?)", (point.to_line_protocol(),))
        return True

    def oldest(self, limit=BATCH):
        with self.lock:
            return self.db.execute("SELECT id, line FROM points ORDER BY id LIMIT ?", (limit,)).fetchall()

    def remove(self, last_id):
        with self.lock, self.db:
            self.db.execute("DELETE FROM points WHERE id <= ?", (last_id,))

    def size(self):
        with self.lock:
            return self.db.execute("SELECT COUNT(*) FROM points").fetchone()[0]

    def close(self):
        with self.lock:
            self.db.close()


class Writer(threading.Thread):
    """Moves points from the spool to InfluxDB. `write(lines)` raises on failure."""

    def __init__(self, spool, write, rejected_path, retry_s=(1, 2, 5, 10)):
        super().__init__(name="writer", daemon=True)
        self.spool, self.write, self.rejected_path, self.retry_s = spool, write, rejected_path, retry_s
        self.wake, self.stopping = threading.Event(), threading.Event()
        self.failures = self.written = self.rejected = 0

    def _reject(self, line, error):
        self.rejected += 1
        with open(self.rejected_path, "a", encoding="utf-8") as f:
            f.write(json.dumps({"line": line, "error": str(error)[:300]}) + "\n")

    def step(self):
        """Writes one batch. Returns the seconds to wait before the next try (0 = there may be more)."""
        rows = self.spool.oldest()
        if not rows:
            return None
        try:
            self.write([line for _, line in rows])
        except ApiException as e:
            if e.status in (400, 422):  # InfluxDB refuses the data itself: find the bad line, keep the rest
                for row_id, line in rows:
                    try:
                        self.write([line])
                    except ApiException as single:
                        if single.status not in (400, 422):
                            return self._failed(single)
                        self._reject(line, single)
                        log.error("InfluxDB refused a point, saved in %s", self.rejected_path)
                    except Exception as single:
                        return self._failed(single)
                    self.spool.remove(row_id)
                return 0
            return self._failed(e)
        except Exception as e:  # connection refused, timeout, ...
            return self._failed(e)
        self.spool.remove(rows[-1][0])
        self.written += len(rows)
        if self.failures:
            log.info("InfluxDB works again after %d failed tries, %d points still waiting", self.failures, self.spool.size())
            self.failures = 0
        return 0

    def _failed(self, error):
        self.failures += 1
        wait = self.retry_s[min(self.failures, len(self.retry_s)) - 1]
        reason = f"HTTP {error.status}" if isinstance(error, ApiException) else type(error).__name__
        log.warning("InfluxDB write failed (%s), %d points wait on disk, next try in %s s", reason, self.spool.size(), wait)
        return wait

    def run(self):
        while not self.stopping.is_set():
            wait = self.step()
            if wait == 0:
                continue
            self.wake.wait(0.5 if wait is None else wait)
            self.wake.clear()

    def stop(self):
        self.stopping.set()
        self.wake.set()
        self.join(15)


class SequenceCheck:
    """Watches the telemetry counter: lost messages, resets, repeated messages."""

    def __init__(self):
        self.boot = self.seq = self.up_s = None
        self.received = self.missing = self.resets = 0

    def check(self, boot, seq, up_s):
        """Returns False for a repeated or old message."""
        if self.boot is None:
            log.info("first telemetry: boot %d seq %d", boot, seq)
        elif boot != self.boot or up_s < self.up_s:
            self.resets += 1
            log.warning("RESET: boot %d seq %d -> boot %d seq %d", self.boot, self.seq, boot, seq)
        elif seq <= self.seq:
            log.warning("REPEATED or late telemetry: seq %d after %d, ignored", seq, self.seq)
            return False
        elif seq > self.seq + 1:
            lost = seq - self.seq - 1
            self.missing += lost
            log.warning("GAP: boot %d seq %d to %d missing (%d messages)", boot, self.seq + 1, seq - 1, lost)
        self.boot, self.seq, self.up_s = boot, seq, up_s
        self.received += 1
        return True


class Ingest:
    """Handles the messages of one device. Independent of the MQTT client, so it can be tested alone."""

    def __init__(self, device_id, spool, now_ms=lambda: time.time_ns() // 1_000_000, monotonic=time.perf_counter):
        self.device_id, self.spool, self.now_ms, self.monotonic = device_id, spool, now_ms, monotonic
        self.base = f"bca182/{device_id}/"
        # perf_counter: time.monotonic moves in steps of 15 ms on Windows, too coarse for the latency.
        self.sequence = SequenceCheck()
        self.commands = {}
        self.lock = threading.Lock()
        self.refused = 0
        self.last_command_ms = 0

    def handle(self, topic, raw, retained=False):
        """Returns True if something was stored."""
        if not topic.startswith(self.base):
            return False
        kind = topic[len(self.base):]
        try:
            if kind in ("cmd/indicator", "cmd/buzzer"):
                self._command(kind[4:], raw)
                return False
            data = payloads.decode(raw, self.device_id)
            if data.get("simulated") and self.device_id == REAL_DEVICE:
                raise payloads.BadPayload("simulated data is never stored as real data")
            if kind == "telemetry":
                return self._telemetry(data, retained)
            if kind == "event":
                return self._event(data, retained)
            if kind == "status":
                return self._status(data, retained)
            if kind == "ack":
                return self._ack(data, retained)
        except payloads.BadPayload as e:
            self.refused += 1
            log.warning("refused %s message: %s", kind, e)
        return False

    def _telemetry(self, data, retained):
        if retained:
            raise payloads.BadPayload("telemetry must not be retained")
        point = payloads.telemetry_point(data, self.now_ms())
        if not self.sequence.check(data["boot"], data["seq"], data["up_s"]):
            return False
        return self.spool.add(point)

    def _event(self, data, retained):
        if retained:
            raise payloads.BadPayload("events must not be retained")
        point = payloads.event_point(data, self.now_ms())
        key = f"{data['device_id']}/{data['boot']}/{data['seq']}/{data['type']}/{data['value']}"
        stored = self.spool.add(point, key)
        log.info("event #%d %s value %s%s", data["seq"], data["type"], data["value"], "" if stored else " (repeated, ignored)")
        return stored

    def _status(self, data, retained):
        point = payloads.output_point(data, self.now_ms())
        if retained:  # an old message kept by the broker: it says nothing about now
            log.info("broker's stored status: %s", data["state"])
            return False
        if data["state"] == "offline":
            log.warning("device is OFFLINE")
        return self.spool.add(point)

    def _command(self, target, raw):
        try:
            data = json.loads(raw)
            command_id, mode = data["command_id"], data["mode"]
            if not isinstance(command_id, str) or not isinstance(mode, str):
                raise ValueError
        except (ValueError, KeyError, TypeError):
            log.info("a command without a readable command_id was sent to %s", target)
            return
        with self.lock:
            self.commands[command_id[:32]] = (target, mode[:32], self.monotonic())

    def _store_command(self, *args):
        now = max(self.now_ms(), self.last_command_ms + 1)  # two results in one ms must not overwrite each other
        self.last_command_ms = now
        return self.spool.add(payloads.command_point(self.device_id, *args, now))

    def _ack(self, data, retained):
        payloads.check_ack(data)
        if retained:
            return False
        with self.lock:
            target, mode, sent = self.commands.pop(data["command_id"], ("unknown", "", None))
        latency = None if sent is None else (self.monotonic() - sent) * 1000
        log.info("ack %s %s accepted=%s %s", data["command_id"], mode, data["accepted"], data["reason"])
        return self._store_command(target, data["command_id"], mode, data["accepted"], data["reason"], latency)

    def expire_commands(self):
        with self.lock:
            now = self.monotonic()
            old = {k: v for k, v in self.commands.items() if now - v[2] > ACK_TIMEOUT_S}
            for key in old:
                del self.commands[key]
        for command_id, (target, mode, _) in old.items():
            log.warning("no ack for command %s within %.0f s", command_id, ACK_TIMEOUT_S)
            self._store_command(target, command_id, mode, False, "no_ack", None)


def make_client(settings, ingest):
    client = mqtt.Client(
        mqtt.CallbackAPIVersion.VERSION2, client_id=f"ingest-{settings.device_id}", protocol=mqtt.MQTTv5
    )
    client.username_pw_set(settings.secrets["p2_ingest_user"], settings.secrets["p2_ingest_pass"])
    client.reconnect_delay_set(1, 15)

    def on_connect(c, _userdata, _flags, reason, _props):
        if reason.is_failure:
            log.error("MQTT connection refused: %s", reason)
            return
        log.info("MQTT connected")
        c.subscribe(f"{settings.base_topic}/#", qos=1)

    def on_subscribe(_c, _userdata, _mid, reasons, _props):
        if any(r.is_failure for r in reasons):
            log.error("MQTT subscription refused: %s", reasons)

    def on_disconnect(_c, _userdata, _flags, reason, _props):
        log.warning("MQTT disconnected (%s), trying again", reason)

    def on_message(_c, _userdata, m):
        try:
            ingest.handle(m.topic, m.payload, bool(m.retain))
        except Exception:  # one message must never stop the service
            log.exception("could not process a message on %s", m.topic)

    client.on_connect, client.on_subscribe = on_connect, on_subscribe
    client.on_disconnect, client.on_message = on_disconnect, on_message
    return client


def main():
    settings = settings_from_env()
    folder = settings.run_dir / "ingest"
    folder.mkdir(parents=True, exist_ok=True)
    handler = logging.handlers.RotatingFileHandler(folder / "ingest.log", maxBytes=5_000_000, backupCount=3, encoding="utf-8")
    logging.basicConfig(
        level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s", handlers=[handler, logging.StreamHandler()]
    )
    logging.getLogger("influxdb_client").setLevel(logging.ERROR)

    spool = Spool(folder / "spool.sqlite")
    influx = InfluxDBClient(settings.influx_url, settings.secrets["influx_token"], org=ORG, timeout=5000)
    api = influx.write_api(write_options=SYNCHRONOUS)
    writer = Writer(spool, lambda lines: api.write(settings.bucket, record=lines), folder / "rejected.jsonl")
    ingest = Ingest(settings.device_id, spool)
    log.info("start: device %s -> bucket %s, %d points wait on disk", settings.device_id, settings.bucket, spool.size())
    writer.start()

    client = make_client(settings, ingest)
    session = Properties(PacketTypes.CONNECT)
    session.SessionExpiryInterval = 3600  # the broker keeps QoS 1 messages while this program restarts
    client.connect_async("127.0.0.1", settings.mqtt_port, keepalive=30, clean_start=False, properties=session)
    client.loop_start()

    stop = threading.Event()
    for name in (signal.SIGINT, signal.SIGTERM, getattr(signal, "SIGBREAK", signal.SIGTERM)):
        signal.signal(name, lambda *_: stop.set())
    last_report = time.monotonic()
    while not stop.wait(1.0):
        ingest.expire_commands()
        if time.monotonic() - last_report >= 60:
            last_report = time.monotonic()
            s = ingest.sequence
            log.info("totals: telemetry %d, missing %d, resets %d, refused %d, written %d, waiting %d",
                     s.received, s.missing, s.resets, ingest.refused, writer.written, spool.size())
    client.disconnect()
    client.loop_stop()
    writer.stop()
    spool.close()
    log.info("stopped")


if __name__ == "__main__":
    main()
