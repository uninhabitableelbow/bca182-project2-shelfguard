"""PC-only end-to-end test: real Mosquitto, InfluxDB and Grafana processes with a SIMULATED device.

It uses its own folder, ports, passwords, device id (shelfguard-sim) and bucket (shelfguard-test).
The real installation is not touched. Run:  pytest -m e2e tests/test_e2e.py
"""

import base64
import json
import os
import socket
import subprocess
import sys
import threading
import time
import urllib.request

import paho.mqtt.client as mqtt
import pytest
from conftest import REPO
from influxdb_client import InfluxDBClient

import config
from control_link import ControlLink
from simulator import Simulator, build
from stack import Stack

pytestmark = pytest.mark.e2e


def free_ports(count):
    sockets = [socket.socket() for _ in range(count)]
    for s in sockets:
        s.bind(("127.0.0.1", 0))
    ports = [s.getsockname()[1] for s in sockets]
    for s in sockets:
        s.close()
    return ports


def wait_for(check, seconds, what):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        value = check()
        if value:
            return value
        time.sleep(0.3)
    raise AssertionError(f"not within {seconds} s: {what}")


class World:
    def __init__(self, folder):
        secrets_file = folder / "test-secrets.ini"
        config.ensure_secrets(secrets_file)  # random passwords for this run only
        ports = free_ports(4)
        self.settings = config.Settings(
            secrets=config.load_secrets(secrets_file), run_dir=folder / "run", device_id=config.SIM_DEVICE,
            bucket=config.TEST_BUCKET, mqtt_bind="127.0.0.1", mqtt_port=ports[0], influx_port=ports[1],
            grafana_port=ports[2], control_port=ports[3])
        extra = {"GF_AUTH_ANONYMOUS_ENABLED": "true"} if os.environ.get("SG_TEST_ANONYMOUS") else {}
        self.stack = Stack(self.settings, secrets_file, extra)
        self.exe = build(folder)
        k = self.settings.secrets
        self.sim = Simulator(self.exe, ports[0], k["p2_device_user"], k["p2_device_pass"])
        self.influx = InfluxDBClient(self.settings.influx_url, k["influx_token"], org=config.ORG)

    def query(self, measurement, field, extra=""):
        flux = (f'from(bucket: "{config.TEST_BUCKET}") |> range(start: -1h) |> filter(fn: (r) => '
                f'r._measurement == "{measurement}" and r._field == "{field}"{extra}) |> group() |> sort(columns: ["_time"])')
        return [r for t in self.influx.query_api().query(flux) for r in t.records]

    def values(self, measurement, field, extra=""):
        return [r.get_value() for r in self.query(measurement, field, extra)]

    def ingest_log(self):
        return (self.settings.run_dir / "ingest" / "ingest.log").read_text(encoding="utf-8")

    def grafana(self, path, body=None):
        login = base64.b64encode(f"admin:{self.settings.secrets['grafana_admin_pass']}".encode()).decode()
        url = f"http://127.0.0.1:{self.settings.grafana_port}{path}"
        r = urllib.request.Request(url, headers={"Authorization": f"Basic {login}"})
        if body is not None:
            r.data = json.dumps(body).encode()
            r.add_header("Content-Type", "application/json")
        with urllib.request.urlopen(r, timeout=30) as answer:
            return json.load(answer)


@pytest.fixture(scope="module")
def world(tmp_path_factory):
    w = World(tmp_path_factory.mktemp("e2e"))
    try:
        w.stack.start()
        w.sim.start()
        w.link = ControlLink(w.settings)
        assert w.link.start()
        yield w
        w.link.stop()
        w.sim.stop()
    finally:
        w.influx.close()
        w.stack.stop()
        assert not any(w.stack.status().values())


def test_01_telemetry_reaches_the_database(world):
    wait_for(lambda: len(world.values("telemetry", "seq")) >= 5, 30, "5 telemetry points")
    assert 59 < world.values("telemetry", "humidity_pct")[-1] < 61
    assert set(world.values("telemetry", "ts_source")) == {"device"}


def test_02_commands_are_answered_with_the_actual_state(world):
    r = world.link.send("indicator", "BLINK")
    assert r["ack"]["accepted"] and r["ack"]["indicator"] == "BLINK" and r["response_ms"] > 0
    wait_for(lambda: "BLINK" in world.values("output", "indicator_actual"), 10, "output BLINK")
    wait_for(lambda: r["command_id"] in world.values("command", "command_id"), 10, "command record")
    assert world.values("command", "latency_ms")[-1] > 0
    again = world.link.send_raw("indicator", json.dumps({"command_id": r["command_id"], "mode": "OFF"}), r["command_id"])
    assert again["ack"]["reason"] == "duplicate" and again["ack"]["indicator"] == "BLINK"


@pytest.mark.parametrize("body, reason", [
    ('{"command_id":"bad1","mode":"PARTY"}', "unknown_mode"), ('{"command_id":"bad1","mode":"ON","x":"y"}', "unknown_field"),
    ('{"command_id":"bad1"', "malformed_json"), ('{"command_id":"bad1","mode":"ON"}' + " " * 600, "too_long"),
])
def test_03_wrong_commands_change_nothing(world, body, reason):
    before = world.link.send("indicator", "BLINK")["ack"]["indicator"]
    ack = world.link.send_raw("indicator", body, "bad1")["ack"]
    assert not ack["accepted"] and ack["reason"] == reason and ack["indicator"] == before


def test_04_local_button_wins(world):
    world.sim.button(0)  # BLINK -> OFF, locked for 60 s
    ack = world.link.send("indicator", "ON")["ack"]
    assert ack["reason"] == "local_override" and ack["indicator"] == "OFF"
    world.sim.button(2)
    assert world.link.send("indicator", "ON")["ack"]["accepted"]


def test_05_events(world):
    world.sim.values.update(light=150.0, humidity=90.0, motion=0.4)
    wait_for(lambda: {"door_open", "humid", "moved"} <= {r["type"] for r in world.query("event", "value")}, 20, "3 events")


def test_06_lost_telemetry_is_counted(world):
    world.sim.drop_next = 3
    wait_for(lambda: "(3 messages)" in world.ingest_log(), 15, "gap in the log")


def test_07_database_down_nothing_is_lost(world):
    world.stack.stop(["influxdb"])
    before = world.sim.seq
    time.sleep(8)
    world.stack.start(["influxdb"])
    wait_for(lambda: "InfluxDB works again" in world.ingest_log(), 40, "writer working again")
    last = world.sim.seq
    wait_for(lambda: last in world.values("telemetry", "seq"), 20, "newest point")
    assert set(range(before, last + 1)) <= set(world.values("telemetry", "seq"))


def test_08_broker_down_and_back(world):
    world.stack.stop(["mosquitto"])
    seq = world.sim.seq
    world.sim.values["proximity"] = 500  # an event while offline: it must arrive later
    time.sleep(6)
    world.stack.start(["mosquitto"])
    wait_for(lambda: world.values("telemetry", "seq")[-1] > seq + 5, 40, "telemetry after the broker came back")
    near = wait_for(lambda: world.query("event", "value", ' and r.type == "near"'), 20, "stored event")
    assert len(near) == 1
    wait_for(lambda: world.link.connected, 10, "control link")
    assert world.link.send("buzzer", "OFF")["ack"]["accepted"]


def attempt(port, user, password, action):
    """Connects as a client and returns the reason codes of the connection and of one action."""
    result = {}
    c = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, protocol=mqtt.MQTTv5)
    if user:
        c.username_pw_set(user, password)
    c.on_connect = lambda _c, _u, _f, reason, _p: result.setdefault("connect", reason)
    c.on_publish = lambda _c, _u, _m, reason, _p: result.setdefault("action", reason)
    c.on_subscribe = lambda _c, _u, _m, reasons, _p: result.setdefault("action", reasons[0])
    c.connect("127.0.0.1", port)
    c.loop_start()
    wait_for(lambda: "connect" in result, 5, "CONNACK")
    if not result["connect"].is_failure:
        action(c)
        wait_for(lambda: "action" in result, 5, "answer")
    c.disconnect()
    c.loop_stop()
    return result


def test_09_broker_access_rules(world):
    port, k, base = world.settings.mqtt_port, world.settings.secrets, world.settings.base_topic
    assert attempt(port, None, None, None)["connect"].is_failure
    assert attempt(port, k["p2_device_user"], "wrong", None)["connect"].is_failure
    not_allowed = [("device", f"{base}/cmd/indicator"), ("ingest", f"{base}/telemetry"), ("control", f"{base}/status"),
                   ("device", "bca182/shelfguard-7c2e/telemetry")]
    for who, topic in not_allowed:
        r = attempt(port, k[f"p2_{who}_user"], k[f"p2_{who}_pass"], lambda c, t=topic: c.publish(t, "{}", qos=1))
        assert r["action"].is_failure, (who, topic)


def test_10_control_page_and_cli(world):
    env = {**os.environ, "SG_CONTROL_TOKEN": world.settings.secrets["control_token"],
           "SG_CONTROL_PORT": str(world.settings.control_port)}

    def cli(*words):
        return subprocess.run([sys.executable, str(REPO / "services/control_cli.py"), *words], check=False, env=env,
                              capture_output=True, text=True)

    r = cli("indicator", "AUTO")
    assert r.returncode == 0 and json.loads(r.stdout)["ack"]["indicator"] == "AUTO"
    assert json.loads(cli("state").stdout)["status"]["state"] == "online"


def run_query(world, query, start="now-15m"):
    body = {"from": start, "to": "now", "queries": [{
        "refId": "A", "datasource": {"uid": "shelfguard-influx"}, "query": query, "intervalMs": 10000, "maxDataPoints": 500}]}
    return world.grafana("/api/ds/query", body)["results"]["A"]


def test_11_every_dashboard_panel_has_data(world):
    dashboard = world.grafana("/api/dashboards/uid/shelfguard")["dashboard"]
    empty = []
    for panel in dashboard["panels"]:
        for target in panel.get("targets", []):
            result = run_query(world, target["query"])
            assert not result.get("error"), (panel["title"], result)
            frames = result["frames"]
            columns = [column for f in frames for field, column in zip(f["schema"]["fields"], f["data"]["values"], strict=True)
                       if field["type"] != "time"]
            if not any(v is not None for column in columns for v in column):
                empty.append(panel["title"])
    assert empty == []
    assert run_query(world, dashboard["annotations"]["list"][0]["target"]["query"])["frames"]


def test_12_humidity_alert_fires(world):
    def state():
        groups = world.grafana("/api/prometheus/grafana/api/v1/rules")["data"]["groups"]
        rule = groups[0]["rules"][0]
        return rule["state"] == "firing" and rule["health"] == "ok"

    world.sim.values["humidity"] = 90.0
    wait_for(state, 150, "alert firing")


def test_13_offline_and_no_data(world):
    link_query = next(p for p in world.grafana("/api/dashboards/uid/shelfguard")["dashboard"]["panels"]
                      if p["title"] == "Data link")["targets"][0]["query"]
    if os.environ.get("SG_TEST_HOLD"):  # time to look at the pages by hand
        print(f"\ngrafana port {world.settings.grafana_port}, control port {world.settings.control_port}", flush=True)
        time.sleep(float(os.environ["SG_TEST_HOLD"]))
    assert run_query(world, link_query)["frames"][0]["data"]["values"]
    world.sim.stopping.set()
    world.sim.thread.join(5)
    world.sim.client.loop_stop()          # the program "hangs": no keep-alive, so the last will must follow
    wait_for(lambda: world.values("output", "online")[-1] == 0, 30, "last will stored as offline")
    time.sleep(20)
    frames = run_query(world, link_query)["frames"]
    assert not any(f["data"]["values"] and f["data"]["values"][0] for f in frames), "old data must not look live"
    world.sim.client.reconnect()
    world.sim.client.loop_start()


def test_14_the_evidence_tools_work_but_refuse_a_simulated_device(world):
    import bad_commands
    import command_trials
    import recovery_test

    import live

    with pytest.raises(live.NoRealData):
        live.require_board(world.link)
    wait_for(lambda: world.sim.client.is_connected(), 10, "simulator online")
    assert all(c["pass"] for c in bad_commands.run(world.link, live.now_text()))
    s = command_trials.summarize(command_trials.run(world.link, 10, 0.1))
    assert s["accepted_and_output_correct"] == 10
    print("\nPC-only, SIMULATED device, response ms:", s["response_ms"])

    world.sim.stopping.clear()
    world.sim.thread = threading.Thread(target=world.sim._run, daemon=True)
    world.sim.thread.start()

    def link(listener):
        new = ControlLink(world.settings, "recovery", listener)
        new.start()
        return new

    r = recovery_test.run(world.stack, link, outage_s=6)
    assert r["recovered"] and r["board_did_not_reset"] and r["telemetry_lost_during_outage"] > 0
    print("PC-only, SIMULATED device, recovery:", r)
