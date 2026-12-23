#!/usr/bin/env python3
# Stand-in for Google's text-to-speech answer, used by tts_google_test. Usage: tts_google_stub.py PORT CONTROL_FILE LOG_FILE
# The first word in CONTROL_FILE picks what the next request gets: ok (default) | error500 | quota (429, retry in 3 s) | slow | garbage
# Every request is logged as one line: the text sent, and "KEYOK" if the key header was the test key.
import base64, http.server, json, sys, time
port, control, log = int(sys.argv[1]), sys.argv[2], sys.argv[3]
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        text = body["contents"][0]["parts"][0]["text"]
        keyok = self.headers.get("x-goog-api-key") == "TESTKEY123" and "TESTKEY123" not in self.path
        with open(log, "a") as f: f.write(("KEYOK " if keyok else "BADKEY ") + text.replace("\n", " ") + "\n")
        try: mode = open(control).read().split()[0]
        except Exception: mode = "ok"
        if mode == "slow": time.sleep(4)
        if mode == "quota":
            out = json.dumps({"error": {"code": 429, "message": "You exceeded your current quota", "details": [{"@type": "type.googleapis.com/google.rpc.RetryInfo", "retryDelay": "3s"}]}}).encode(); code = 429
        elif mode == "error500":
            out = json.dumps({"error": {"code": 500, "message": "backend exploded"}}).encode(); code = 500
        elif mode == "garbage":
            out = b"not json"; code = 200
        else:
            pcm = b"\x01\x00" * 2400      # 0.1 s of "audio"
            out = json.dumps({"candidates": [{"content": {"parts": [{"inlineData": {"mimeType": "audio/L16;codec=pcm;rate=24000", "data": base64.b64encode(pcm).decode()}}]}}]}).encode(); code = 200
        self.send_response(code); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(out))); self.end_headers()
        try: self.wfile.write(out)
        except Exception: pass
http.server.ThreadingHTTPServer(("127.0.0.1", port), H).serve_forever()
