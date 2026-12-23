"""MQTT side of the control page, the CLI and the test tools: sends commands and waits for the ack."""

import json
import threading
import time
import uuid

import paho.mqtt.client as mqtt

MODES = {"indicator": ("ON", "OFF", "AUTO", "BLINK"), "buzzer": ("ON", "OFF")}


class ControlLink:
    def __init__(self, settings, name="control", on_message=None):
        self.settings, self.base = settings, settings.base_topic
        self.lock = threading.Condition()
        self.connected = False
        self.waiting, self.acks = set(), {}
        self.status = self.telemetry = None      # last decoded message
        self.status_at = self.telemetry_at = None  # monotonic receive time; None = not received live
        self.listener = on_message
        self.client = mqtt.Client(
            mqtt.CallbackAPIVersion.VERSION2, client_id=f"{name}-{uuid.uuid4().hex[:8]}", protocol=mqtt.MQTTv5
        )
        self.client.username_pw_set(settings.secrets["p2_control_user"], settings.secrets["p2_control_pass"])
        self.client.reconnect_delay_set(1, 5)
        self.client.on_connect, self.client.on_disconnect = self._on_connect, self._on_disconnect
        self.client.on_message = self._on_message

    def start(self, wait_s=5.0):
        self.client.connect_async("127.0.0.1", self.settings.mqtt_port, keepalive=15)
        self.client.loop_start()
        with self.lock:
            return self.lock.wait_for(lambda: self.connected, wait_s)

    def stop(self):
        self.client.disconnect()
        self.client.loop_stop()

    def _on_connect(self, client, _userdata, _flags, reason, _props):
        if reason.is_failure:
            return
        client.subscribe([(f"{self.base}/{t}", 1) for t in ("status", "ack", "telemetry", "event")])
        with self.lock:
            self.connected = True
            self.lock.notify_all()

    def _on_disconnect(self, *_):
        with self.lock:
            self.connected = False
            self.lock.notify_all()

    def _on_message(self, _client, _userdata, m):
        at = time.perf_counter()
        try:
            data = json.loads(m.payload)
        except ValueError:
            return
        if not isinstance(data, dict) or data.get("device_id") != self.settings.device_id:
            return
        kind = m.topic.rsplit("/", 1)[-1]
        with self.lock:
            if kind == "status":
                self.status, self.status_at = data, None if m.retain else time.monotonic()
            elif kind == "telemetry":
                self.telemetry, self.telemetry_at = data, time.monotonic()
            elif kind == "ack" and data.get("command_id") in self.waiting:
                self.acks[data["command_id"]] = (data, at)
            self.lock.notify_all()
        if self.listener:
            self.listener(kind, data, bool(m.retain))

    def send(self, target, mode, timeout_s=5.0, command_id=None):
        """Returns a dict: sent, ack (or None), response_ms (publish call -> ack received, on this PC)."""
        if target not in MODES or mode not in MODES[target]:
            raise ValueError("unknown target or mode")
        command_id = command_id or f"c-{uuid.uuid4().hex[:12]}"
        body = json.dumps({"command_id": command_id, "mode": mode}, separators=(",", ":"))
        return self.send_raw(target, body, command_id, timeout_s)

    def send_raw(self, target, body, command_id, timeout_s=5.0):
        """For tests with wrong payloads: sends the text as it is."""
        result = {"command_id": command_id, "target": target, "sent": False, "ack": None, "response_ms": None}
        with self.lock:
            if not self.connected:
                return result
            self.waiting.add(command_id)
        start = time.perf_counter()
        info = self.client.publish(f"{self.base}/cmd/{target}", body, qos=1, retain=False)
        result["sent"] = info.rc == mqtt.MQTT_ERR_SUCCESS
        with self.lock:
            self.lock.wait_for(lambda: command_id in self.acks, timeout_s)
            self.waiting.discard(command_id)
            ack = self.acks.pop(command_id, None)
        if ack:
            result["ack"], result["response_ms"] = ack[0], round((ack[1] - start) * 1000, 2)
        return result

    def state(self):
        with self.lock:
            now = time.monotonic()
            return {
                "device_id": self.settings.device_id,
                "broker_connected": self.connected,
                "status": self.status,
                "status_age_s": None if self.status_at is None else round(now - self.status_at, 1),
                "telemetry": self.telemetry,
                "telemetry_age_s": None if self.telemetry_at is None else round(now - self.telemetry_at, 1),
            }
