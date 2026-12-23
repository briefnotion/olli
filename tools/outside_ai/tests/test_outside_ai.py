#!/usr/bin/env python3
"""Tests for outside_ai against a stub olli (a small server speaking the link protocol).

Run from tools/outside_ai/ after `make`:   python3 tests/test_outside_ai.py

Nothing real is touched: HOME points at a temporary folder (so the profile folder is inside it), olli's port
and the door's port are scratch ports, and the stub plays olli. Never run it with the real olli's port.
"""
import http.client
import json
import os
import re
import socket
import subprocess
import sys
import tempfile
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(HERE, "..", "outside_ai")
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

    def call(self, call_id, name, arguments=None):
        self._send(self.conn, {"type": "call", "call_id": call_id, "name": name, "arguments": arguments or {}})

    def result_for(self, call_id):
        for message in self.results:
            if message.get("call_id") == call_id:
                return message
        return None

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

    ask_tests()

    print()
    if failures:
        print("%d FAILED: %s" % (len(failures), ", ".join(failures)))
        sys.exit(1)
    print("all passed")


def ask_in_thread(port, key, text, store, name):
    """POST /ask in a thread (it blocks until olli answers); the status and body land in store[name]."""
    def run():
        try:
            connection = http.client.HTTPConnection("127.0.0.1", port, timeout=15)
            connection.request("POST", "/ask", body=text, headers={"X-Olli-Key": key})
            response = connection.getresponse()
            store[name] = (response.status, json.loads(response.read()))
            connection.close()
        except Exception as problem:   # shown by the check that waits for the entry
            store[name] = ("error", str(problem))
    thread = threading.Thread(target=run, daemon=True)
    thread.start()
    return thread


def request_id_of(olli, index):
    """The request id the door put in the index-th event it sent olli."""
    if len(olli.events) <= index:
        return None
    match = re.search(r"request (r[0-9a-f]{6}):", olli.events[index]["message"])
    return match.group(1) if match else None


def ask_tests():
    print()
    print("---- POST /ask and reply_to_outside ----")
    home = tempfile.mkdtemp(prefix="outside_ai_ask_test_")
    env = dict(os.environ, HOME=home)
    profile_dir = os.path.join(home, "olli_files_" + PROFILE)
    olli_port, door_port = free_port(), free_port()
    subprocess.run([TOOL, "--profile", PROFILE, "--new-caller", "claude-code"], env=env, capture_output=True, text=True)
    key = open(os.path.join(profile_dir, "outside_ai_key_claude-code.txt")).read().strip()
    # Several asks follow each other quickly here; raise this caller's per-minute limit so the cap on asks waiting at once is what gets tested.
    config_path = os.path.join(profile_dir, "outside_ai.json")
    config = json.load(open(config_path))
    config["callers"]["claude-code"]["max_per_minute"] = 15
    json.dump(config, open(config_path, "w"))
    tool = subprocess.Popen([TOOL, "--olli-port", str(olli_port), "--port", str(door_port), "--ask-timeout", "3"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    olli = StubOlli(olli_port, PROFILE)
    wait_for(lambda: olli.registered is not None)
    time.sleep(0.8)
    good = {"X-Olli-Key": key}

    names = [t["name"] for t in (olli.registered or {}).get("tools", [])]
    check("tool registers reply_to_outside, with get_outside_requests still first", names == ["get_outside_requests", "reply_to_outside"], names)

    # A normal ask and answer.
    store = {}
    ask_in_thread(door_port, key, "what time do you think it is", store, "a1")
    check("the ask reaches olli as an event", wait_for(lambda: len(olli.events) == 1), olli.events)
    rid = request_id_of(olli, 0)
    message = olli.events[0]["message"] if olli.events else ""
    check("the event names the caller, the request id and the reply tool", rid is not None and "claude-code (a program, not the user)" in message and "reply_to_outside" in message and ("request_id " + str(rid)) in message, message)
    time.sleep(0.5)
    check("the caller is still waiting before olli answers", "a1" not in store, store)

    status, body = request(door_port, "POST", "/say", "meanwhile, a say", good)
    check("a /say works while an ask is waiting", status == 200 and body.get("queued") is True, (status, body))

    olli.call("k1", "reply_to_outside", {"request_id": rid, "text": "It is 12:41."})
    check("olli's reply is delivered to the waiting caller", wait_for(lambda: "a1" in store), store)
    check("the caller gets 200, ok, the id and olli's sentence", store.get("a1") == (200, {"ok": True, "request_id": rid, "reply": "It is 12:41."}), store.get("a1"))
    check("olli is told it was delivered", wait_for(lambda: olli.result_for("k1") is not None) and "Delivered" in olli.result_for("k1").get("result", ""), olli.results)

    # The same id again, and an id never issued: errors for olli's model to read.
    olli.call("k2", "reply_to_outside", {"request_id": rid, "text": "again"})
    check("a second reply to an answered id is an error", wait_for(lambda: olli.result_for("k2") is not None) and "error" in olli.result_for("k2"), olli.results)
    olli.call("k3", "reply_to_outside", {"request_id": "rabcdef", "text": "who?"})
    check("an id nobody asked is an error", wait_for(lambda: olli.result_for("k3") is not None) and "error" in olli.result_for("k3"), olli.results)
    olli.call("k4", "reply_to_outside", {"text": "no id"})
    check("a reply with no id is an error", wait_for(lambda: olli.result_for("k4") is not None) and "error" in olli.result_for("k4"), olli.results)

    # The id is matched without caring about case or spaces, long and empty replies are handled.
    before = len(olli.events)
    ask_in_thread(door_port, key, "a long answer please", store, "a2")
    wait_for(lambda: len(olli.events) == before + 1)
    rid2 = request_id_of(olli, before)
    olli.call("k5", "reply_to_outside", {"request_id": "  " + str(rid2).upper() + " ", "text": ""})
    check("an empty reply text is refused and the caller keeps waiting", wait_for(lambda: olli.result_for("k5") is not None) and "error" in olli.result_for("k5") and "a2" not in store, olli.results)
    olli.call("k6", "reply_to_outside", {"request_id": "  " + str(rid2).upper() + " ", "text": "z" * 3000})
    check("an id with spaces and capitals still matches; a long reply is cut to 1000", wait_for(lambda: "a2" in store) and store["a2"][0] == 200 and len(store["a2"][1]["reply"]) == 1000, store.get("a2"))

    # The same question asked twice is not dropped as a repeat (only /say repeats are).
    before = len(olli.events)
    ask_in_thread(door_port, key, "what time do you think it is", store, "a3")
    check("asking the same question again is allowed", wait_for(lambda: len(olli.events) == before + 1), olli.events)
    rid3 = request_id_of(olli, before)
    check("each ask gets its own id", rid3 is not None and rid3 != rid)

    # No answer in time: 504, and a late answer is an error.
    check("an unanswered ask ends with 504 after the time limit", wait_for(lambda: "a3" in store, 6) and store["a3"][0] == 504 and store["a3"][1].get("ok") is False, store.get("a3"))
    olli.call("k7", "reply_to_outside", {"request_id": rid3, "text": "too late"})
    check("a late reply is an error for olli", wait_for(lambda: olli.result_for("k7") is not None) and "error" in olli.result_for("k7"), olli.results)

    # The caller gives up (closes the connection): nothing is left waiting, a reply is an error.
    before = len(olli.events)
    raw = socket.create_connection(("127.0.0.1", door_port), timeout=5)
    payload = "give up on this"
    raw.sendall(("POST /ask HTTP/1.1\r\nHost: x\r\nX-Olli-Key: %s\r\nContent-Length: %d\r\n\r\n%s" % (key, len(payload), payload)).encode())
    wait_for(lambda: len(olli.events) == before + 1)
    rid4 = request_id_of(olli, before)
    raw.close()
    time.sleep(0.5)
    olli.call("k8", "reply_to_outside", {"request_id": rid4, "text": "anyone?"})
    check("a reply for a caller who left is an error", wait_for(lambda: olli.result_for("k8") is not None) and "error" in olli.result_for("k8"), olli.results)

    # At most 4 waiting at once.
    before = len(olli.events)
    for n in range(4):
        ask_in_thread(door_port, key, "waiting number %d" % n, store, "w%d" % n)
        time.sleep(0.15)
    wait_for(lambda: len(olli.events) == before + 4)
    status, body = request(door_port, "POST", "/ask", "one too many", good)
    check("a 5th waiting ask -> 429", status == 429, (status, body))

    # olli goes away with asks waiting: all of them are answered with an error right away.
    olli.drop()
    check("when olli disconnects every waiting caller gets 503", wait_for(lambda: all(("w%d" % n) in store for n in range(4)), 6) and all(store["w%d" % n][0] == 503 for n in range(4)), {k: v for k, v in store.items() if k.startswith("w")})

    log = open(os.path.join(profile_dir, "outside_ai_log.txt")).read()
    check("the log shows the asks, replies, timeouts and the caller who left", all(word in log for word in ["asked r", "replied r", "no reply r", "caller gave up r"]), log)
    check("the key is nowhere in the log", key not in log)
    tool.terminate()
    output = tool.communicate(timeout=5)[0]
    check("the key never appears in the tool's own output", key not in output)

    # olli_say --ask end to end, against a fresh door and stub.
    olli_port, door_port = free_port(), free_port()
    tool = subprocess.Popen([TOOL, "--olli-port", str(olli_port), "--port", str(door_port), "--ask-timeout", "5"], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    olli = StubOlli(olli_port, PROFILE)
    wait_for(lambda: olli.registered is not None)
    time.sleep(0.8)
    say_env = dict(env, OLLI_SAY_DIR=profile_dir, OLLI_SAY_PORT=str(door_port))
    runner = subprocess.Popen([os.path.join(HERE, "..", "olli_say"), "--ask", "--wait", "10", "blink the lights"], env=say_env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    wait_for(lambda: len(olli.events) == 1)
    olli.call("s1", "reply_to_outside", {"request_id": request_id_of(olli, 0), "text": "Blinked them."})
    out, err = runner.communicate(timeout=10)
    check("olli_say --ask prints olli's reply and exits 0", runner.returncode == 0 and "Blinked them." in out, (runner.returncode, out, err))
    runner = subprocess.Popen([os.path.join(HERE, "..", "olli_say"), "--ask", "--wait", "10", "nobody answers"], env=say_env, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    out, err = runner.communicate(timeout=15)
    check("olli_say --ask exits non-zero when olli does not answer", runner.returncode != 0 and "did not reply" in out, (runner.returncode, out, err))
    olli.drop()
    tool.terminate()
    tool.communicate(timeout=5)


if __name__ == "__main__":
    main()
