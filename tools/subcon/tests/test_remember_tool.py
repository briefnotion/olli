# Runs the real subcon binary against a fake olli (the one in tools/mcp_bridge/tests) and a fake Ollama on test ports, with a
# throwaway profile folder, and checks the remember list end to end: get_remember_list is registered and answers from the file
# (and sees a hand edit at once), and the first run - two minutes after the profile is known - reads the chat log, asks the
# (fake) model, and writes the list. Takes about 2.5 minutes because of that first-run delay.
# From tools/subcon/:  python3 -I tests/test_remember_tool.py [path-to-subcon-binary]     (no network, no real model)
import http.server, json, os, shutil, subprocess, sys, tempfile, threading, time
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "mcp_bridge", "tests"))
from fake_olli import Endpoint
SUBCON = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(HERE), "subcon")
fails = 0
def check(cond, msg):
    global fails
    print(("  ok   " if cond else "  FAIL ") + msg)
    if not cond: fails += 1

# --- a fake Ollama: one canned answer, and a record of what it was asked ---
asked = []
ANSWER = {"add": [{"kind": "fact", "text": "Drives a Ford truck", "until": "", "quote": "remember that my truck is a Ford", "explicit": True}],
          "update": [], "drop": []}
class Handler(http.server.BaseHTTPRequestHandler):
    def do_POST(self):
        body = self.rfile.read(int(self.headers.get("Content-Length", 0)))
        asked.append(json.loads(body))
        reply = json.dumps({"done": True, "message": {"role": "assistant", "content": json.dumps(ANSWER)}}).encode()
        self.send_response(200); self.send_header("Content-Type", "application/json"); self.send_header("Content-Length", str(len(reply))); self.end_headers()
        self.wfile.write(reply)
    def log_message(self, *a): pass
httpd = http.server.HTTPServer(("127.0.0.1", 47797), Handler)
threading.Thread(target=httpd.serve_forever, daemon=True).start()

root = tempfile.mkdtemp(prefix="subcon_remember_test_")
d = os.path.join(root, "olli_files_tester")          # the chat log will name the user "Tester"
os.makedirs(os.path.join(d, "subcon"))
list_path = os.path.join(d, "subcon", "remember_list.txt")
open(list_path, "w").write("! Prefers short answers.\nreminder | until 2099-01-01 | Dentist\n")
open(os.path.join(d, "chat_log.txt"), "w").write("Olli: \n\nTester: remember that my truck is a Ford\nOlli: Noted.\n")
olli = Endpoint(47795, "olli")
p = subprocess.Popen([SUBCON, "--dir", d, "--olli-port", "47795", "--listen-port", "47796", "--no-think-cycle",
                      "--ollama-host", "127.0.0.1", "--ollama-port", "47797"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
def call(name, cid):
    olli.send({"type": "call", "call_id": cid, "name": name, "arguments": {}})
    return olli.wait(lambda m: m.get("type") == "result" and m.get("call_id") == cid, 15)
try:
    end = time.time() + 30
    while time.time() < end and not olli.registers: olli.pump(0.1)
    check(bool(olli.registers), "subcon registered with the fake olli")
    check("get_remember_list" in olli.tool_names(), "get_remember_list is registered next to the other tools")
    time.sleep(1)

    r = call("get_remember_list", "r1")
    answer = json.loads(r["result"]) if r else {}
    check(answer.get("count") == 2, "the list has the 2 lines in the file: %s" % answer)
    check("preference" not in json.dumps(answer) and "Prefers short answers." in answer.get("items", []), "the user's own line comes through as plain text")
    check("reminder, until 2099-01-01: Dentist" in answer.get("items", []), "a dated line is told with its date")
    check(bool(r and r.get("special_instruction")), "the answer carries an instruction for olli's voice")

    # A hand edit shows at once: no caching.
    open(list_path, "a").write("preference | Likes cyan\n")
    r = call("get_remember_list", "r2")
    check(json.loads(r["result"]).get("count") == 3, "a line added by hand is seen on the very next call")

    # The first run is due about two minutes after the profile became known.
    print("  ... waiting for the first run (about 2 minutes)")
    end = time.time() + 170
    while time.time() < end and not asked: olli.pump(0.5)
    check(len(asked) == 1, "the fake Ollama was asked once by the first run: %d" % len(asked))
    if asked:
        prompt = asked[0]["messages"][0]["content"]
        check("remember that my truck is a Ford" in prompt and "Noted." not in prompt, "it was given the user's words and not olli's")
        check(asked[0].get("think") is False and isinstance(asked[0].get("format"), dict), "thinking off and a JSON schema was sent")
    time.sleep(2)
    r = call("get_remember_list", "r3")
    items = json.loads(r["result"]).get("items", []) if r else []
    check("fact: Drives a Ford truck" in items, "the model's answer reached the list: %s" % items)
    check("Prefers short answers." in items and "preference: Likes cyan" in items, "the user's own lines and hand edit survived the run")
    check(os.path.exists(os.path.join(d, "subcon", "remember_state.json")), "remember_state.json was written")
    check(p.poll() is None, "subcon is still running")
finally:
    p.terminate()
    try: p.wait(timeout=10)
    except Exception: p.kill()
    httpd.shutdown()
    shutil.rmtree(root, ignore_errors=True)
print("remember tool test: %s" % ("all ok" if fails == 0 else "%d FAILED" % fails))
sys.exit(1 if fails else 0)
