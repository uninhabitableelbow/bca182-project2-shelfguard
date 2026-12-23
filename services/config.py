"""Settings shared by the ShelfGuard services. Secrets are read from a file outside the repository."""

import configparser
import os
import secrets
import time
from dataclasses import dataclass, field
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent
TOOLS = Path(os.environ.get("BCA182_TOOLS", "C:/Users/Administrator/bca182-tools"))
SECRETS_FILE = Path(os.environ.get("BCA182_SECRETS", "C:/Users/Administrator/bca182-secrets/secrets.ini"))
# Databases, logs and generated broker files. Not in the repository: Apache may serve that folder.
RUN_DIR = Path(os.environ.get("BCA182_P2_RUN", TOOLS / "influxdb" / "p2-run"))

REAL_DEVICE = "shelfguard-7c2e"
REAL_BUCKET = "shelfguard"
SIM_DEVICE = "shelfguard-sim"
TEST_BUCKET = "shelfguard-test"
ORG = "bca182"

# Random values this project needs; missing ones are created, existing ones are never changed.
NEEDED = {
    "mqtt": ["p2_device_pass", "p2_ingest_pass", "p2_control_pass"],
    "p2": ["influx_token", "influx_admin_pass", "grafana_admin_pass", "control_token"],
}
USERS = {"p2_device_user": "p2_device", "p2_ingest_user": "p2_ingest", "p2_control_user": "p2_control"}


@dataclass
class Settings:
    """One complete installation: the real one, or an isolated test one."""

    secrets: dict
    run_dir: Path = RUN_DIR
    device_id: str = REAL_DEVICE
    bucket: str = REAL_BUCKET
    mqtt_bind: str = "0.0.0.0"
    mqtt_port: int = 1883
    influx_port: int = 8086
    grafana_port: int = 3000
    control_port: int = 8090
    ports_note: str = field(default="real installation")

    def __post_init__(self):
        real = (self.device_id == REAL_DEVICE, self.bucket == REAL_BUCKET)
        if real[0] != real[1]:
            raise ValueError("the real bucket accepts only the real device, and a test needs the test bucket")

    @property
    def is_real(self):
        return self.bucket == REAL_BUCKET

    @property
    def base_topic(self):
        return f"bca182/{self.device_id}"

    @property
    def influx_url(self):
        return f"http://127.0.0.1:{self.influx_port}"


def _read(path):
    ini = configparser.ConfigParser(interpolation=None)
    ini.read(path, encoding="utf-8")
    return ini


def _lock(path, timeout=20.0):
    end = time.monotonic() + timeout
    while True:
        try:
            return os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY)
        except FileExistsError:
            if time.monotonic() > end:
                raise TimeoutError(f"{path} exists: another program is writing the secrets") from None
            time.sleep(0.2)


def ensure_secrets(path=SECRETS_FILE):
    """Adds the missing random values to the secrets file."""
    path = Path(path)

    def missing(ini):
        for section, keys in NEEDED.items():
            for key in keys:
                if not ini.get(section, key, fallback=""):
                    yield section, key, None
        for key, name in USERS.items():
            if not ini.get("mqtt", key, fallback=""):
                yield "mqtt", key, name

    if not list(missing(_read(path))):
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    lock_path = path.with_name(path.name + ".lock")
    lock = _lock(lock_path)
    try:
        ini = _read(path)  # again: another worker may have written it
        for section, key, name in list(missing(ini)):
            if not ini.has_section(section):
                ini.add_section(section)
            ini.set(section, key, name or secrets.token_urlsafe(32))
        for section, key in (("wifi", "ssid"), ("wifi", "password"), ("server", "lan_ip")):
            if not ini.has_section(section):
                ini.add_section(section)
            if not ini.has_option(section, key):
                ini.set(section, key, "")
        temporary = path.with_name(path.name + ".tmp")
        with temporary.open("w", encoding="utf-8") as f:
            ini.write(f)
        os.replace(temporary, path)
    finally:
        os.close(lock)
        lock_path.unlink()


def load_secrets(path=SECRETS_FILE):
    ini = _read(path)
    values = {}
    for section, keys in NEEDED.items():
        for key in keys:
            values[key] = ini.get(section, key, fallback="")
    for key in USERS:
        values[key] = ini.get("mqtt", key, fallback="")
    absent = [k for k, v in values.items() if not v]
    if absent:
        raise SystemExit(f"missing in {path}: {', '.join(absent)} (run: python services/stack.py init)")
    return values


def settings_from_env():
    """Settings of a service process. stack.py passes everything that differs from the defaults."""
    e = os.environ
    return Settings(
        secrets=load_secrets(e.get("BCA182_SECRETS", SECRETS_FILE)),
        run_dir=Path(e.get("BCA182_P2_RUN", RUN_DIR)),
        device_id=e.get("SG_DEVICE", REAL_DEVICE),
        bucket=e.get("SG_BUCKET", REAL_BUCKET),
        mqtt_port=int(e.get("SG_MQTT_PORT", "1883")),
        influx_port=int(e.get("SG_INFLUX_PORT", "8086")),
        grafana_port=int(e.get("SG_GRAFANA_PORT", "3000")),
        control_port=int(e.get("SG_CONTROL_PORT", "8090")),
    )
