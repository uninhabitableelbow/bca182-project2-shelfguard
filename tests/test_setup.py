"""PC-only tests: secrets file, separation of test and real data, broker files, dashboard, C message samples."""

import json
import re
import subprocess

import pytest
from conftest import REPO, SECRETS

import config
import payloads
import stack
from simulator import GCC, Logic, build


def test_secrets_are_created_once_and_never_changed(tmp_path):
    path = tmp_path / "s.ini"
    path.write_text("[wifi]\nssid = a%b\npassword = keep%me\n[p2]\ninflux_token = old\n", encoding="utf-8")
    config.ensure_secrets(path)
    first = path.read_text(encoding="utf-8")
    values = config.load_secrets(path)
    assert "ssid = a%b" in first and "password = keep%me" in first and values["influx_token"] == "old"
    assert values["p2_device_user"] == "p2_device" and len(values["control_token"]) >= 32
    config.ensure_secrets(path)
    assert path.read_text(encoding="utf-8") == first and not list(tmp_path.glob("*.lock"))


def test_the_real_bucket_takes_only_the_real_device():
    for device, bucket in ((config.SIM_DEVICE, config.REAL_BUCKET), (config.REAL_DEVICE, config.TEST_BUCKET)):
        with pytest.raises(ValueError):
            config.Settings(secrets=SECRETS, device_id=device, bucket=bucket)


def test_broker_files_hold_no_plain_password(tmp_path):
    secrets = {k: v + "-long-secret" if k.endswith("_pass") else v for k, v in SECRETS.items()}
    s = config.Settings(secrets=secrets, run_dir=tmp_path)
    stack.Stack(s).write_broker_files()
    text = "".join(p.read_text(encoding="utf-8") for p in (tmp_path / "mosquitto").iterdir() if p.is_file())
    assert "long-secret" not in text and "allow_anonymous false" in text and "$" in text and "shelfguard-sim" not in text


def test_stop_never_touches_a_process_it_did_not_start(tmp_path):
    s = stack.Stack(config.Settings(secrets=SECRETS, run_dir=tmp_path))
    child = subprocess.Popen(["ping", "-n", "30", "127.0.0.1"], stdout=subprocess.DEVNULL)
    try:  # same pid in the file, but another start time: the number was used again by Windows
        s._save({"grafana": {"pid": child.pid, "created": 1.0, "exe": "C:/Windows/System32/PING.EXE"}})
        s.stop()
        assert child.poll() is None
    finally:
        child.kill()
        child.wait()


def test_dashboard_file_is_current_and_complete():
    import importlib.util

    spec = importlib.util.spec_from_file_location("make_dashboard", REPO / "services/grafana/make_dashboard.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    saved = json.loads((REPO / "services/grafana/dashboards/shelfguard.json").read_text(encoding="utf-8"))
    assert saved == module.dashboard
    text = json.dumps(saved)
    for need in ("temperature_c", "humidity_pct", "light", "proximity", "motion_peak", "tilt_deg", "indicator_requested",
                 "indicator_actual", "Last data received", "online"):
        assert need in text
    places = [(p["gridPos"]["x"], p["gridPos"]["y"]) for p in saved["panels"]]
    assert len(set(places)) == len(places)


def test_no_secret_in_the_repository():
    path = config.SECRETS_FILE
    if not path.exists():
        pytest.skip("no secrets file on this PC")
    ini = config._read(path)
    values = [v for s in ini.sections() for k, v in ini.items(s) if len(v) >= 8 and not k.endswith("_user") and k != "lan_ip"]
    for file in REPO.rglob("*"):
        if file.is_file() and ".pio" not in file.parts and file.stat().st_size < 5_000_000:
            data = file.read_bytes()
            assert not any(v.encode() in data for v in values), f"a secret value is in {file}"


@pytest.fixture(scope="module")
def logic(tmp_path_factory):
    if not GCC.exists():
        pytest.skip("MinGW from PlatformIO is not installed (run: pio test -e native)")
    program = Logic(build(tmp_path_factory.mktemp("logic")))
    yield program
    program.close()


def test_firmware_messages_pass_the_server_validation(logic):
    now = 1_800_000_000_000

    def through(message):
        return payloads.decode(json.dumps(message).encode(), config.SIM_DEVICE)

    assert payloads.telemetry_point(through(logic.message("telemetry", 1, 2, 3, now, 29.5, 70, 5, 0, 0.1, 1)), now)
    assert payloads.output_point(through(logic.message("status", 1, 3, now)), now)
    source = (REPO / "firmware/App/Logic/events.c").read_text(encoding="utf-8")
    names = set(re.findall(r'"(\w+)"', source.split("text[EV_TYPE_COUNT]")[-1].split("}")[0])) - {"none"}
    assert names == payloads.EVENT_TYPES
    for name in names:
        assert payloads.event_point(through(logic.message("event", 1, 2, now, 0, name, 1.0)), now)


def test_firmware_command_answers(logic):
    def command(target, text, now, retained=0):
        return logic.message("command", target, retained, now, 0, text.encode().hex() or "-")

    good = command(0, '{"command_id":"a1","mode":"ON"}', 1000)
    assert payloads.check_ack(good)["accepted"] and good["indicator"] == "ON"
    assert command(0, '{"command_id":"a1","mode":"OFF"}', 1100)["reason"] == "duplicate"
    assert command(0, '{"command_id":"a2","mode":"PARTY"}', 1200)["reason"] == "unknown_mode"
    assert command(0, '{"command_id":"a3","mode":"OFF"}', 1300, retained=1)["reason"] == "retained_command"
    assert command(0, "nonsense", 1400) is None
    logic.ask("button", 0, 2000)
    assert command(0, '{"command_id":"a4","mode":"ON"}', 3000)["reason"] == "local_override"
    assert command(1, '{"command_id":"a5","mode":"ON"}', 3100)["buzzer"] == "ON"
    logic.ask("tick", 13200)
    assert command(0, '{"command_id":"a6","mode":"ON"}', 13300)["buzzer"] == "OFF"
