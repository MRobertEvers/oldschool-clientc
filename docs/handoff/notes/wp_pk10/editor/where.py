import json, os, sys
sys.path.insert(0, os.path.expanduser("~/mi-pk10/tools/agent"))
import torirs_agent
label = sys.argv[1]
c = torirs_agent.Client(port=torirs_agent.read_port_file(os.path.expanduser("~/mi-pk10/build/pk10agent/agent_%s/agent.port" % label)))
for ent in sys.argv[2:]:
    l = c.call("links", entity=ent, timeout=300.0)
    rows = [(r.get("rel"), r.get("line"), r.get("note")) for r in l.get("configs", [])]
    o = c.call("open_config", entity=ent, dry_run=True, timeout=300.0)
    print("%s: links %s | open_config -> %s:%s %s" % (ent, rows, o.get("target"), o.get("target_line"), o.get("status", "")))
