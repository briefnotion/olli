#!/usr/bin/env python3
"""Tests for outside_ai against a stub olli (a small server speaking the link protocol).

Run from tools/outside_ai/ after `make`:   python3 tests/test_outside_ai.py

Nothing real is touched: HOME points at a temporary folder (so the profile folder is inside it), olli's port
and the door's port are scratch ports, and the stub plays olli. Never run it with the real olli's port.
"""
import http.client
import json
import os
import socket
import subprocess
import sys
import tempfile
import threading
import time

TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "outside_ai")
PROFILE = "t_outside"


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


class StubOlli:
    """Accepts one connection at a time, answers pings, sends an identity after the register message, and
    records every event and result the tool sends."""

    def __init__(self, port, profile):
        self.profile = profile
        self.server = socket.socket()
        self.server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.server.bind(("127.0.0.1", port))
        self.server.listen(1)
        self.events = []
        self.results = []
        self.registered = None
        self.conn = None
        threading.Thread(target=self._accept_loop, daemon=True).start()

    def _accept_loop(self):
        while True:
            try:
                conn, _ = self.server.accept()
            except OSError:
                return
            self.conn = conn
            threading.Thread(target=self._read_loop, args=(conn,), daemon=True).start()

    def _send(self, conn, obj):
        conn.sendall((json.dumps(obj) + "\n").encode())

    def _read_loop(self, conn):
        buffer = b""
        while True:
            try:
                data = conn.recv(4096)
            except OSError:
                return
            if not data:
                return
            buffer += data
            while b"\n" in buffer:
                line, buffer = buffer.split(b"\n", 1)
                if not line.strip():
                    continue
                message = json.loads(line)
                kind = message.get("type")
                if kind == "register":
                    self.registered = message
                    self._send(conn, {"type": "identity", "name": self.profile, "full_name": "", "about": ""})
                elif kind == "ping":
                    self._send(conn, {"type": "pong"})
                elif kind == "event":
                    self.events.append(message)
                elif kind == "result":
                    self.results.append(message)

    def call(self, call_id, name):
        self._send(self.conn, {"type": "call", "call_id": call_id, "name": name, "arguments": {}})

    def drop(self):
        """Close the connection and stop listening, so the tool can't reconnect."""
        self.server.close()
        if self.conn:
            # shutdown() first: close() alone does not end the connection while another thread is blocked reading it
            self.conn.shutdown(socket.SHUT_RDWR)
            self.conn.close()


def request(port, method, path, body=None, headers=None):
    connection = http.client.HTTPConnection("127.0.0.1", port, timeout=5)
    connection.request(method, path, body=body, headers=headers or {})
    response = connection.getresponse()
    data = response.read()
    connection.close()
    try:
        return response.status, json.loads(data)
    except ValueError:
        return response.status, data


def wait_for(condition, seconds=5.0):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return True
        time.sleep(0.05)
    return False


failures = []


def check(name, condition, detail=""):
    print(("PASS  " if condition else "FAIL  ") + name + ("" if condition else "   " + str(detail)))
    if not condition:
        failures.append(name)


def main():
    home = tempfile.mkdtemp(prefix="outside_ai_test_")
    env = dict(os.environ, HOME=home)
    profile_dir = os.path.join(home, "olli_files_" + PROFILE)
    olli_port, door_port = free_port(), free_port()

    # ---- --new-caller ----
    out = subprocess.run([TOOL, "--profile", PROFILE, "--new-caller", "claude-code"], env=env, capture_output=True, text=True)
    key_path = os.path.join(profile_dir, "outside_ai_key_claude-code.txt")
    check("--new-caller exits 0", out.returncode == 0, out.stderr)
    check("--new-caller makes the key file with mode 0600", os.path.exists(key_path) and oct(os.stat(key_path).st_mode & 0o777) == "0o600")
    key = open(key_path).read().strip()
    check("the key is 64 hex characters and is not printed", len(key) == 64 and key not in out.stdout)
    again = subprocess.run([TOOL, "--profile", PROFILE, "--new-caller", "claude-code"], env=env, capture_output=True, text=True)
    check("adding the same caller twice is refused", again.returncode != 0)

    # ---- before olli is there: the door answers 503 ----
    tool = subprocess.Popen([TOOL, "--olli-port", str(olli_port), "--port", str(door_port)], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    time.sleep(0.6)
    status, _ = request(door_port, "POST", "/say", '{"text":"hi"}', {"Content-Type": "application/json", "X-Olli-Key": key})
    check("503 while olli is not connected and no profile is known", status == 503, status)

    # ---- olli connects and names the profile ----
    olli = StubOlli(olli_port, PROFILE)
    check("tool registers get_outside_requests", wait_for(lambda: olli.registered is not None) and olli.registered["tools"][0]["name"] == "get_outside_requests")
    time.sleep(0.6)

    good = {"Content-Type": "application/json", "X-Olli-Key": key}

    status, body = request(door_port, "POST", "/say", '{"text":"blink the lights"}', {"Content-Type": "application/json"})
    check("no key -> 401", status == 401, (status, body))
    status, body = request(door_port, "POST", "/say", '{"text":"blink the lights"}', {"Content-Type": "application/json", "X-Olli-Key": "x" * 64})
    check("wrong key -> 401", status == 401, (status, body))
    check("nothing reached olli from refused calls", len(olli.events) == 0, olli.events)

    status, body = request(door_port, "POST", "/say", '{"text":"blink the lights"}', good)
    check("good JSON call -> 200 queued", status == 200 and body.get("queued") is True, (status, body))
    check("olli got exactly one event", wait_for(lambda: len(olli.events) == 1), olli.events)
    event = olli.events[0] if olli.events else {}
    check("event text is labelled with the caller", event.get("message") == "Message from claude-code (a program, not the user): blink the lights", event)
    check("event has no action and the no-origin id", "action" not in event and event.get("origin_id") == "no_origin_call", event)

    status, body = request(door_port, "POST", "/say", "say a Shakespeare line", {"X-Olli-Key": key})
    check("plain-text body -> 200 queued", status == 200 and body.get("queued") is True, (status, body))
    check("plain text arrives as the message", wait_for(lambda: len(olli.events) == 2) and olli.events[1]["message"].endswith(": say a Shakespeare line"), olli.events)

    status, body = request(door_port, "POST", "/say", '{"text":"blink the lights"}', good)
    check("the same text twice in 30 s -> dropped (200, queued false)", status == 200 and body.get("queued") is False and body.get("duplicate") is True, (status, body))
    time.sleep(0.3)
    check("a dropped repeat sends nothing", len(olli.events) == 2, olli.events)

    status, body = request(door_port, "POST", "/say", json.dumps({"text": "line one\nline two\x07 bell   gap"}), good)
    check("control characters and newlines become single spaces", status == 200 and wait_for(lambda: len(olli.events) == 3) and olli.events[2]["message"].endswith(": line one line two bell gap"), olli.events)

    status, body = request(door_port, "POST", "/say", json.dumps({"text": "x" * 301}), good)
    check("text over max_text -> 413", status == 413, (status, body))
    status, body = request(door_port, "POST", "/say", json.dumps({"text": "   \n  "}), good)
    check("empty text -> 400", status == 400, (status, body))
    status, body = request(door_port, "POST", "/say", "y" * 5000, good)
    check("body over 4096 bytes -> 413", status == 413, (status, body))
    status, body = request(door_port, "POST", "/say", '{"text":"hi"}', dict(good, Origin="http://example.com"))
    check("a request with an Origin header -> 403", status == 403, (status, body))
    status, body = request(door_port, "POST", "/nope", "{}", good)
    check("unknown path -> 404", status == 404, (status, body))

    status, body = request(door_port, "GET", "/status", None, {"X-Olli-Key": key})
    check("GET /status with key", status == 200 and body.get("olli_connected") is True and body.get("profile") == PROFILE, (status, body))
    status, body = request(door_port, "GET", "/status")
    check("GET /status without key -> 401", status == 401, (status, body))

    # Rate limit: 3 messages accepted so far, the limit is 6 a minute.
    codes = []
    for n in range(6):
        status, body = request(door_port, "POST", "/say", json.dumps({"text": "message number %d" % n}), good)
        codes.append(status)
    check("the 7th message in a minute -> 429 (3 earlier + 3 more accepted)", codes == [200, 200, 200, 429, 429, 429], codes)
    time.sleep(0.3)
    check("only the accepted ones reached olli", len(olli.events) == 6, len(olli.events))

    # The registered tool.
    olli.call("c1", "get_outside_requests")
    check("get_outside_requests answers", wait_for(lambda: len(olli.results) == 1), olli.results)
    answer = olli.results[0].get("result", "") if olli.results else ""
    check("the answer lists the last 10 log lines, accepted and refused", "message number 0" in answer and "queued" in answer and "refused: rate limit" in answer, answer)
    check("the answer never contains the key", key not in answer)

    # The log.
    log = open(os.path.join(profile_dir, "outside_ai_log.txt")).read()
    check("the log has a line for refusals and accepted calls", "refused: bad or missing key" in log and "queued" in log and "refused: browser request" in log, log)
    check("the key is nowhere in the log", key not in log)

    # olli drops: the door closes.
    olli.drop()
    time.sleep(1.5)
    status, body = request(door_port, "POST", "/say", '{"text":"anyone there"}', good)
    check("after olli disconnects the door answers 503", status == 503, (status, body))

    tool.terminate()
    output = tool.communicate(timeout=5)[0]
    check("the key never appears in the tool's own output", key not in output)

    print()
    if failures:
        print("%d FAILED: %s" % (len(failures), ", ".join(failures)))
        sys.exit(1)
    print("all passed")


if __name__ == "__main__":
    main()
