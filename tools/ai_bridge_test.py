#!/usr/bin/env python3
"""End to end: the bridge (evenkeel-mcp) driven the way an AI app drives it (MCP over standard input and output), against
Evenkeel's AI door (proc_test --serve, which opens a disk and listens as the app does with "Allow AI assistants" on).
usage: ai_bridge_test.py BRIDGE PROC_TEST DISK"""
import json, subprocess, sys, time

bridge, proc_test, disk = sys.argv[1:4]
fails = 0
def check(ok, what):
    global fails
    print(("ok    " if ok else "FAIL  ") + what)
    if not ok: fails += 1

class Client:
    def __init__(self):
        self.p = subprocess.Popen([bridge], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.n = 0
    def request(self, method, params=None):
        self.n += 1
        msg = {"jsonrpc": "2.0", "id": self.n, "method": method}
        if params is not None: msg["params"] = params
        self.p.stdin.write(json.dumps(msg) + "\n"); self.p.stdin.flush()
        line = self.p.stdout.readline()
        r = json.loads(line)
        assert r.get("id") == self.n, line
        return r
    def notify(self, method):
        self.p.stdin.write(json.dumps({"jsonrpc": "2.0", "method": method}) + "\n"); self.p.stdin.flush()
    def call(self, name, args=None):
        r = self.request("tools/call", {"name": name, "arguments": args or {}})["result"]
        return r["content"][0]["text"], r["isError"]
    def close(self):
        self.p.stdin.close(); self.p.wait(5)

# 1. Evenkeel not open: the app still sees the tools, and a call says how to switch it on
c = Client()
init = c.request("initialize", {"protocolVersion": "2025-06-18", "capabilities": {}, "clientInfo": {"name": "test", "version": "1"}})["result"]
check(init["serverInfo"]["name"] == "evenkeel" and "tools" in init["capabilities"] and "SY77" in init["instructions"], "initialize: Evenkeel's bridge, with tools and instructions")
check(init["protocolVersion"] == "2025-06-18", "initialize: answers in the protocol version asked for")
c.notify("notifications/initialized")
tools = c.request("tools/list")["result"]["tools"]
names = [t["name"] for t in tools]
print("      tools:", ", ".join(names))
check(len(tools) >= 12 and all("inputSchema" in t and "description" in t for t in tools), "tools/list: every tool with a description and an input schema")
text, err = c.call("evenkeel_status")
check(err and "Allow AI assistants" in text, "with Evenkeel closed, a call says how to switch it on")
r = c.request("no/such/method")
check("error" in r and r["error"]["code"] == -32601, "an unknown method is a JSON-RPC error")

# 2. Evenkeel open and listening
srv = subprocess.Popen([proc_test, "--serve", disk, "120"], stdout=subprocess.PIPE, text=True)
line = srv.stdout.readline()
check(line.startswith("listening on"), "Evenkeel opens its door: " + line.strip())
t0 = time.time()
text, err = c.call("evenkeel_status")
print("      " + text.replace("\n", "\n      "))
check(not err and "Voice being edited" in text, "the same bridge finds Evenkeel once it's open (status)")
text, err = c.call("list_parameters", {"job": "Envelope", "search": "op1 rate 1"})
check(not err and "op1Attack |" in text, "list_parameters through the bridge")
before = text
text, err = c.call("set_parameters", {"changes": [{"id": "op1Attack", "element": 1, "value": 20}], "description": "slower attack"})
print("      " + text.replace("\n", "\n      "))
check(not err and "-> " in text and "slower attack" in text, "set_parameters through the bridge (one undo step)")
text, err = c.call("listen", {"note": 60, "seconds": 1.0})
check(not err and "Attack:" in text, "listen through the bridge")
text, err = c.call("undo")
check(not err and "slower attack" in text, "undo through the bridge")
text, err = c.call("set_parameters", {"changes": [{"id": "op1Attack", "value": 99}]})
check(err and "outside its range" in text, "a bad value comes back as a tool error the AI can read")
print("      round trips took %.1f s" % (time.time() - t0))
c.close()
srv.terminate(); srv.wait(10)
print("all bridge tests passed" if not fails else "FAILURES")
sys.exit(1 if fails else 0)
