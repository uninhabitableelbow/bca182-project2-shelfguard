"""Local control page: http://127.0.0.1:8090. Every request needs the login token from the secrets file.

Browser: the token is typed once and exchanged for a session cookie. CLI: Authorization: Bearer <token>.
"""

import hmac
import json
import logging
import secrets
import threading
import time
from http.cookies import CookieError, SimpleCookie
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from config import settings_from_env
from control_link import MODES, ControlLink

log = logging.getLogger("control")
PAGE = (Path(__file__).parent / "web" / "control.html").read_bytes()
SESSION_S = 8 * 3600
MAX_BODY = 1024


class ControlServer(ThreadingHTTPServer):
    daemon_threads = True

    def __init__(self, port, token, link):
        super().__init__(("127.0.0.1", port), Handler)
        self.token, self.link = token, link
        self.sessions, self.lock = {}, threading.Lock()
        self.last_failure = 0.0
        self.hosts = {f"127.0.0.1:{self.server_port}", f"localhost:{self.server_port}"}

    def token_ok(self, given):
        return hmac.compare_digest(given.encode(), self.token.encode())

    def new_session(self):
        sid = secrets.token_urlsafe(32)
        with self.lock:
            now = time.monotonic()
            self.sessions = {k: v for k, v in self.sessions.items() if v > now}
            self.sessions[sid] = now + SESSION_S
        return sid

    def session_ok(self, sid):
        with self.lock:
            return self.sessions.get(sid, 0) > time.monotonic()

    def end_session(self, sid):
        with self.lock:
            self.sessions.pop(sid, None)


class Handler(BaseHTTPRequestHandler):
    timeout = 10  # seconds without data: a silent client does not keep a thread
    server_version, sys_version = "ShelfGuard", ""

    def log_message(self, fmt, *args):
        log.info("%s", fmt % args)

    def reply(self, code, body, kind="application/json", cookie=None):
        if not isinstance(body, bytes):
            body = json.dumps(body).encode()
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Content-Security-Policy",
                         "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'")
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.end_headers()
        self.wfile.write(body)

    def session_id(self):
        try:
            cookie = SimpleCookie(self.headers.get("Cookie", "")).get("sg_session")
        except CookieError:
            return ""
        return cookie.value if cookie else ""

    def allowed(self):
        kind, _, given = self.headers.get("Authorization", "").partition(" ")
        if kind == "Bearer" and self.server.token_ok(given.strip()):
            return True
        return self.server.session_ok(self.session_id())

    def same_site(self):
        """Other web pages open in the browser must not be able to use this server."""
        if self.headers.get("Host") not in self.server.hosts:
            return False
        origin = self.headers.get("Origin")
        return origin is None or origin.removeprefix("http://") in self.server.hosts

    def read_json(self):
        length = self.headers.get("Content-Length", "")
        if not length.isdigit():
            return None
        # A refused body is still read (up to 64 KiB): Windows would else reset the connection before the answer.
        raw = self.rfile.read(min(int(length), 65536))
        if int(length) > MAX_BODY or self.headers.get_content_type() != "application/json":
            return None
        try:
            data = json.loads(raw)
        except ValueError:
            return None
        return data if isinstance(data, dict) else None

    def do_GET(self):
        if not self.same_site():
            self.reply(403, {"error": "forbidden"})
        elif self.path == "/":
            self.reply(200, PAGE, "text/html; charset=utf-8")
        elif self.path == "/api/state":
            if self.allowed():
                self.reply(200, self.server.link.state())
            else:
                self.reply(401, {"error": "login needed"})
        else:
            self.reply(404, {"error": "not found"})

    def do_POST(self):
        data = self.read_json()
        if not self.same_site():
            self.reply(403, {"error": "forbidden"})
        elif data is None:
            self.close_connection = True
            self.reply(400, {"error": "a small JSON object is needed"})
        elif self.path == "/api/login":
            self.do_login(data)
        elif not self.allowed():
            self.reply(401, {"error": "login needed"})
        elif self.path == "/api/logout":
            self.server.end_session(self.session_id())
            self.reply(200, {"ok": True}, cookie="sg_session=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict")
        elif self.path == "/api/command":
            self.run_command(data)
        else:
            self.reply(404, {"error": "not found"})

    def do_login(self, data):
        with self.server.lock:  # one wrong token per second, for all clients together
            wait = self.server.last_failure + 1.0 - time.monotonic()
            if wait > 0:
                time.sleep(wait)
        token = data.get("token")
        if isinstance(token, str) and self.server.token_ok(token):
            cookie = f"sg_session={self.server.new_session()}; Path=/; Max-Age={SESSION_S}; HttpOnly; SameSite=Strict"
            self.reply(200, {"ok": True}, cookie=cookie)
        else:
            self.server.last_failure = time.monotonic()
            log.warning("login refused")
            self.reply(401, {"error": "wrong token"})

    def run_command(self, data):
        target, mode = data.get("target"), data.get("mode")
        if set(data) != {"target", "mode"} or not isinstance(target, str) or mode not in MODES.get(target, ()):
            self.reply(400, {"error": "unknown target or mode"})
            return
        result = self.server.link.send(target, mode)
        log.info("command %s %s %s -> %s", result["command_id"], target, mode, result["ack"] or "no ack")
        self.reply(200 if result["ack"] else 504, result)


def main():
    settings = settings_from_env()
    logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(message)s")
    link = ControlLink(settings)
    link.start(0)
    server = ControlServer(settings.control_port, settings.secrets["control_token"], link)
    log.info("control page: http://127.0.0.1:%d (device %s)", server.server_port, settings.device_id)
    try:
        server.serve_forever()
    finally:
        link.stop()


if __name__ == "__main__":
    main()
