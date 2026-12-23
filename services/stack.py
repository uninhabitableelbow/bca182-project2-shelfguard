"""Starts and stops the whole PC side: broker, database, dashboard, ingestion and control page.

  python services/stack.py init      create the missing passwords and the broker files
  python services/stack.py start     start everything that does not run yet
  python services/stack.py status
  python services/stack.py stop [name ...]

Each program's process id is saved. Only a process with the same id, start time and program file is
stopped, so nothing else on this PC can be hit by mistake.
"""

import contextlib
import json
import os
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

import psutil

from config import ORG, REPO, SECRETS_FILE, TOOLS, Settings, ensure_secrets, load_secrets

MOSQUITTO = TOOLS / "mosquitto" / "dist"
INFLUXD = TOOLS / "influxdb" / "influxd.exe"
GRAFANA = TOOLS / "grafana" / "grafana-12.4.18"
SERVICES = REPO / "services"
NAMES = ["mosquitto", "influxdb", "grafana", "ingest", "control"]


def port_open(port):
    with socket.socket() as s:
        s.settimeout(0.5)
        return s.connect_ex(("127.0.0.1", port)) == 0


def http(url, body=None, token=None, timeout=10):
    request = urllib.request.Request(url, headers={"Authorization": f"Token {token}"} if token else {})
    if body is not None:
        request.data = json.dumps(body).encode()
        request.add_header("Content-Type", "application/json")
    with urllib.request.urlopen(request, timeout=timeout) as r:
        return json.loads(r.read() or b"{}")


class Stack:
    def __init__(self, settings, secrets_file=SECRETS_FILE, extra_env=None):
        self.s, self.secrets_file, self.extra_env = settings, Path(secrets_file), extra_env or {}
        self.pid_file = settings.run_dir / "pids.json"

    # ------------------------------------------------------------ process bookkeeping
    def _pids(self):
        try:
            return json.loads(self.pid_file.read_text(encoding="utf-8"))
        except (FileNotFoundError, json.JSONDecodeError):
            return {}

    def _save(self, pids):
        temporary = self.pid_file.with_suffix(".tmp")
        temporary.write_text(json.dumps(pids, indent=1), encoding="utf-8")
        os.replace(temporary, self.pid_file)

    def process(self, name):
        """The running process we started, or None."""
        entry = self._pids().get(name)
        if not entry:
            return None
        try:
            p = psutil.Process(entry["pid"])
            if abs(p.create_time() - entry["created"]) < 0.01 and os.path.samefile(p.exe(), entry["exe"]):
                return p
        except (psutil.Error, OSError):
            pass
        return None

    def _launch(self, name, command, env=None, cwd=None):
        logs = self.s.run_dir / "logs"
        logs.mkdir(parents=True, exist_ok=True)
        output = logs / f"{name}.log"
        if output.exists() and output.stat().st_size > 5_000_000:
            os.replace(output, output.with_suffix(".old.log"))
        with output.open("ab") as f:
            child = subprocess.Popen(
                [str(c) for c in command], cwd=cwd or self.s.run_dir, env={**os.environ, **(env or {})},
                stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT,
                creationflags=subprocess.CREATE_NO_WINDOW | subprocess.CREATE_NEW_PROCESS_GROUP,
            )
        p = psutil.Process(child.pid)
        pids = self._pids()
        pids[name] = {"pid": child.pid, "created": p.create_time(), "exe": p.exe()}
        self._save(pids)

    def _wait(self, name, ready, seconds):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            if not self.process(name):
                raise RuntimeError(f"{name} stopped at once, see {self.s.run_dir / 'logs' / (name + '.log')}")
            if ready():
                return
            time.sleep(0.5)
        raise RuntimeError(f"{name} was not ready after {seconds} s")

    # ------------------------------------------------------------ configuration files
    def write_broker_files(self):
        folder = self.s.run_dir / "mosquitto"
        (folder / "data").mkdir(parents=True, exist_ok=True)
        k, base = self.s.secrets, self.s.base_topic
        plain = folder / "passwords.new"
        plain.write_text("".join(
            f"{k[f'p2_{who}_user']}:{k[f'p2_{who}_pass']}\n" for who in ("device", "ingest", "control")), encoding="utf-8")
        try:  # -U replaces the plain passwords by salted hashes; nothing appears on a command line
            subprocess.run([str(MOSQUITTO / "mosquitto_passwd.exe"), "-U", str(plain)], check=True,
                           capture_output=True, creationflags=subprocess.CREATE_NO_WINDOW)
            os.replace(plain, folder / "passwords")
        finally:
            plain.unlink(missing_ok=True)
        (folder / "acl").write_text(
            f"user {k['p2_device_user']}\n"
            + "".join(f"topic write {base}/{t}\n" for t in ("telemetry", "event", "status", "ack"))
            + f"topic read {base}/cmd/#\n\nuser {k['p2_ingest_user']}\ntopic read {base}/#\n\nuser {k['p2_control_user']}\n"
            + "".join(f"topic write {base}/cmd/{t}\n" for t in ("indicator", "buzzer"))
            + "".join(f"topic read {base}/{t}\n" for t in ("telemetry", "event", "status", "ack")), encoding="utf-8")
        template = (SERVICES / "mosquitto" / "mosquitto.conf.in").read_text(encoding="utf-8")
        (folder / "mosquitto.conf").write_text(
            template.replace("@PORT@", str(self.s.mqtt_port)).replace("@BIND@", self.s.mqtt_bind)
            .replace("@DIR@", folder.as_posix()), encoding="utf-8")
        return folder / "mosquitto.conf"

    # ------------------------------------------------------------ the five programs
    def start(self, names=NAMES):
        self.s.run_dir.mkdir(parents=True, exist_ok=True)
        ports = {"mosquitto": self.s.mqtt_port, "influxdb": self.s.influx_port,
                 "grafana": self.s.grafana_port, "control": self.s.control_port}
        for name in NAMES:
            if name not in names or self.process(name):
                continue
            if name in ports and port_open(ports[name]):
                raise RuntimeError(f"port {ports[name]} for {name} is used by another program")
            getattr(self, f"_start_{name}")()
            print(f"{name}: started")

    def _start_mosquitto(self):
        conf = self.write_broker_files()
        self._launch("mosquitto", [MOSQUITTO / "mosquitto.exe", "-c", conf])
        self._wait("mosquitto", lambda: port_open(self.s.mqtt_port), 15)

    def _start_influxdb(self):
        folder = self.s.run_dir / "influx"
        folder.mkdir(exist_ok=True)
        self._launch("influxdb", [
            INFLUXD, "--http-bind-address", f"127.0.0.1:{self.s.influx_port}", "--bolt-path", folder / "influxd.bolt",
            "--sqlite-path", folder / "influxd.sqlite", "--engine-path", folder / "engine", "--reporting-disabled"])

        def ready():
            try:
                # /health says "pass" some seconds before the API works (503), so ask the API itself.
                return "allowed" in http(f"{self.s.influx_url}/api/v2/setup")
            except (urllib.error.URLError, OSError, ValueError):
                return False

        self._wait("influxdb", ready, 90)
        if http(f"{self.s.influx_url}/api/v2/setup")["allowed"]:  # first start: create user, bucket and token
            http(f"{self.s.influx_url}/api/v2/setup", {
                "username": "admin", "password": self.s.secrets["influx_admin_pass"], "org": ORG,
                "bucket": self.s.bucket, "token": self.s.secrets["influx_token"], "retentionPeriodSeconds": 0})
        found = http(f"{self.s.influx_url}/api/v2/buckets?name={self.s.bucket}", token=self.s.secrets["influx_token"])
        if not found.get("buckets"):
            raise RuntimeError(f"InfluxDB has no bucket {self.s.bucket}")

    def _start_grafana(self):
        folder = self.s.run_dir / "grafana"
        for name in ("data", "logs", "plugins"):
            (folder / name).mkdir(parents=True, exist_ok=True)
        env = {
            "GF_SERVER_HTTP_ADDR": "127.0.0.1", "GF_SERVER_HTTP_PORT": str(self.s.grafana_port),
            "GF_PATHS_DATA": str(folder / "data"), "GF_PATHS_LOGS": str(folder / "logs"),
            "GF_PATHS_PLUGINS": str(folder / "plugins"), "GF_PATHS_PROVISIONING": str(SERVICES / "grafana" / "provisioning"),
            "GF_SECURITY_ADMIN_PASSWORD": self.s.secrets["grafana_admin_pass"],
            "GF_ANALYTICS_REPORTING_ENABLED": "false", "GF_ANALYTICS_CHECK_FOR_UPDATES": "false",
            "GF_ANALYTICS_CHECK_FOR_PLUGIN_UPDATES": "false", "GF_PLUGINS_PREINSTALL_DISABLED": "true",
            "GF_NEWS_NEWS_FEED_ENABLED": "false", "GF_SNAPSHOTS_EXTERNAL_ENABLED": "false",
            "GF_DASHBOARDS_MIN_REFRESH_INTERVAL": "5s", "GF_LOG_MODE": "file", "GF_DATABASE_WAL": "true",
            "SG_INFLUX_URL": self.s.influx_url, "SG_INFLUX_ORG": ORG, "SG_BUCKET": self.s.bucket,
            "SG_INFLUX_TOKEN": self.s.secrets["influx_token"], "SG_DASHBOARDS": str(SERVICES / "grafana" / "dashboards"),
            **self.extra_env,
        }
        self._launch("grafana", [GRAFANA / "bin" / "grafana.exe", "server", "--homepath", GRAFANA], env, GRAFANA)

        def ready():
            try:
                return http(f"http://127.0.0.1:{self.s.grafana_port}/api/health")["database"] == "ok"
            except (urllib.error.URLError, OSError, ValueError):
                return False

        self._wait("grafana", ready, 600)  # the first start creates its database: minutes on a busy PC

    def _python(self, name, script):
        env = {
            "BCA182_SECRETS": str(self.secrets_file), "BCA182_P2_RUN": str(self.s.run_dir), "PYTHONUNBUFFERED": "1",
            "SG_DEVICE": self.s.device_id, "SG_BUCKET": self.s.bucket, "SG_MQTT_PORT": str(self.s.mqtt_port),
            "SG_INFLUX_PORT": str(self.s.influx_port), "SG_CONTROL_PORT": str(self.s.control_port),
        }
        self._launch(name, [sys.executable, SERVICES / script], env)

    def _start_ingest(self):
        self._python("ingest", "ingest.py")
        time.sleep(2)
        self._wait("ingest", lambda: True, 5)

    def _start_control(self):
        self._python("control", "control_server.py")
        self._wait("control", lambda: port_open(self.s.control_port), 15)

    def stop(self, names=NAMES):
        for name in reversed(NAMES):
            if name not in names:
                continue
            p = self.process(name)
            if p:
                family = [*p.children(recursive=True), p]
                for q in family:
                    with contextlib.suppress(psutil.NoSuchProcess):
                        q.terminate()
                _, alive = psutil.wait_procs(family, timeout=15)
                if alive:
                    print(f"{name}: did not stop (pid {[q.pid for q in alive]})")
                    continue
                print(f"{name}: stopped")
            pids = self._pids()
            if pids.pop(name, None):
                self._save(pids)

    def status(self):
        return {name: (p.pid if (p := self.process(name)) else None) for name in NAMES}


def real_settings():
    return Settings(secrets=load_secrets())


def main():
    action, names = (sys.argv[1] if len(sys.argv) > 1 else ""), sys.argv[2:] or NAMES
    if action not in ("init", "start", "stop", "status") or not set(names) <= set(NAMES):
        raise SystemExit(__doc__)
    if action in ("init", "start"):
        ensure_secrets()
    stack = Stack(real_settings())
    try:
        if action == "init":
            stack.s.run_dir.mkdir(parents=True, exist_ok=True)
            print(f"secrets: complete\nbroker files: {stack.write_broker_files().parent}")
        elif action == "start":
            stack.start(names)
            print(f"dashboard : http://127.0.0.1:{stack.s.grafana_port}/d/shelfguard  (user admin)\n"
                  f"control   : http://127.0.0.1:{stack.s.control_port}\npasswords : {SECRETS_FILE} [p2]")
        elif action == "stop":
            stack.stop(names)
        else:
            for name, pid in stack.status().items():
                print(f"{name:10} {'running, pid ' + str(pid) if pid else 'not running'}")
    except RuntimeError as e:
        raise SystemExit(f"ERROR: {e}") from None


if __name__ == "__main__":
    main()
