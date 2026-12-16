import json, os, sys, time
sys.path.insert(0, os.path.expanduser("~/mi-pk10/tools/agent"))
import torirs_agent
label = sys.argv[1]
c = torirs_agent.Client(port=torirs_agent.read_port_file(os.path.expanduser("~/mi-pk10/build/pk10agent/agent_%s/agent.port" % label)))
deadline = time.time() + 900
seen = 0
while time.time() < deadline:
    lines = c.call("log", timeout=120.0).get("lines", [])
    for l in lines[seen:]:
        if any(w in l.lower() for w in ("submit", "stated twice", "failed", "applied", "generation", "refus", "pair")):
            print(l[:300])
    seen = len(lines)
    if any(("submit #" in l.lower() or "submit:" in l.lower()) and any(o in l.lower() for o in ("live", "applied", "failed", "no change", "restart")) for l in lines):
        break
    time.sleep(15)
