"""PC-only tests of the control server, with a fake MQTT link."""

import json
import threading
import urllib.error
import urllib.request

import pytest
from conftest import SECRETS

import control_cli
from control_server import ControlServer

TOKEN = SECRETS["control_token"]


class FakeLink:
    def __init__(self):
        self.sent, self.answer = [], {"accepted": True, "reason": "", "indicator": "ON", "buzzer": "OFF"}

    def send(self, target, mode):
        self.sent.append((target, mode))
        return {"command_id": "x", "target": target, "sent": True, "ack": self.answer, "response_ms": 5.0}

    def state(self):
        return {"device_id": "test", "broker_connected": True}


@pytest.fixture
def server():
    s = ControlServer(0, TOKEN, FakeLink())
    thread = threading.Thread(target=s.serve_forever, daemon=True)
    thread.start()
    yield s
    s.shutdown()
    s.server_close()


def request(server, path, body=None, **headers):
    r = urllib.request.Request(f"http://127.0.0.1:{server.server_port}{path}", headers=headers)
    if body is not None:
        r.data = body if isinstance(body, bytes) else json.dumps(body).encode()
        r.add_header("Content-Type", headers.get("Content-Type", "application/json"))
    try:
        with urllib.request.urlopen(r, timeout=5) as answer:
            return answer.status, answer.read(), answer.headers
    except urllib.error.HTTPError as e:
        return e.code, e.read(), e.headers


BEARER = {"Authorization": f"Bearer {TOKEN}"}
ON = {"target": "indicator", "mode": "ON"}


def test_only_local_address(server):
    assert server.server_address[0] == "127.0.0.1"


def test_login_is_needed(server):
    assert request(server, "/api/state")[0] == 401
    assert request(server, "/api/command", ON)[0] == 401
    assert request(server, "/api/command", ON, Authorization="Bearer wrong")[0] == 401
    assert request(server, "/api/command", ON, Cookie="sg_session=guess")[0] == 401
    assert server.link.sent == []


def test_login_session_and_logout(server):
    assert request(server, "/api/login", {"token": "wrong"})[0] == 401
    assert request(server, "/api/login", {"token": 5})[0] == 401
    code, _, headers = request(server, "/api/login", {"token": TOKEN})
    cookie = headers["Set-Cookie"]
    assert code == 200 and "HttpOnly" in cookie and "SameSite=Strict" in cookie and TOKEN not in cookie
    cookie = cookie.split(";")[0]
    assert request(server, "/api/command", ON, Cookie=cookie)[0] == 200
    request(server, "/api/logout", {}, Cookie=cookie)
    assert request(server, "/api/state", Cookie=cookie)[0] == 401


def test_other_web_pages_are_refused(server):
    assert request(server, "/api/command", ON, **BEARER, Origin="http://evil.example")[0] == 403
    assert request(server, "/api/state", **BEARER, Host="evil.example")[0] == 403
    assert request(server, "/api/command", b"{}", **BEARER, **{"Content-Type": "text/plain"})[0] == 400


@pytest.mark.parametrize("body", [
    {"target": "indicator", "mode": "PARTY"}, {"target": "buzzer", "mode": "AUTO"}, {"target": "door", "mode": "ON"},
    {"target": ["indicator"], "mode": "ON"}, {"target": "indicator"}, {**ON, "extra": 1}, {"target": "indicator", "mode": {}},
    b"[]", b"{", b"x" * 2000,
])
def test_bad_commands_are_not_sent(server, body):
    assert request(server, "/api/command", body, **BEARER)[0] == 400
    assert server.link.sent == []


def test_no_answer_from_the_board_is_reported(server):
    server.link.answer = None
    code, body, _ = request(server, "/api/command", ON, **BEARER)
    assert code == 504 and json.loads(body)["ack"] is None


def test_page_holds_no_token(server):
    code, body, headers = request(server, "/")
    assert code == 200 and TOKEN.encode() not in body and headers["X-Frame-Options"] == "DENY"


def test_cli(server, monkeypatch, capsys):
    url = f"http://127.0.0.1:{server.server_port}"
    monkeypatch.setenv("SG_CONTROL_TOKEN", TOKEN)
    assert control_cli.main(["indicator", "ON", "--url", url]) == 0
    assert '"accepted": true' in capsys.readouterr().out
    server.link.answer = {"accepted": False, "reason": "local_override", "indicator": "OFF", "buzzer": "OFF"}
    assert control_cli.main(["indicator", "ON", "--url", url]) == 1
    server.link.answer = None
    assert control_cli.main(["buzzer", "ON", "--url", url]) == 1
    monkeypatch.setenv("SG_CONTROL_TOKEN", "wrong")
    assert control_cli.main(["state", "--url", url]) == 1
