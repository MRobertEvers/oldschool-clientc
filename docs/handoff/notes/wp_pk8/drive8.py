"""Drive the revision-session editor (pk8): Submit timed, the record panel, status, Output.

    python3 drive8.py <label> <command> [args]

Commands:
  status                    editor status: revconfig, world, kind, run, status, run_message
  wait_built [seconds]      wait until the session's first build is done (run not running)
  submit [seconds]          action file.submit, timed to the run's end; prints run, run_message, status,
                            and the Output lines since
  open <kind> <name>        Catalog Find, pick row 0, Edit record
  set <field> <value>       Record panel Field/Value, Set field
  save                      Save all; the status and Output lines since
  log [n]                   the last n Output lines
  raw <verb> [json]
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.expanduser("~/mi-pk/tools/agent"))
import torirs_agent  # noqa: E402

label = sys.argv[1]
port_file = os.path.expanduser("~/mi-pk/build/pk8agent/agent_%s/agent.port" % label)
client = torirs_agent.Client(port=torirs_agent.read_port_file(port_file))


def call(verb, **kw):
    return client.call(verb, timeout=900.0, **kw)


def settle():
    call("wait", until="settled", timeout_ms=300000)


def panel(title):
    reply = call("ui", panel=title)
    for p in reply.get("panels", []):
        if p.get("title") == title:
            return p
    return None


def show(title, action):
    p = panel(title)
    if not p or not p.get("visible"):
        call("action", action=action)
        settle()


def lines_since(cursor):
    r = call("log", cursor=cursor)
    return [l.get("text", l) if isinstance(l, dict) else l for l in r.get("lines", [])]


def ed():
    return call("editor")


cmd = sys.argv[2]
if cmd == "status":
    st = ed()
    print(json.dumps({k: st.get(k) for k in ("revconfig", "revision", "world", "world_kind", "writable", "run",
                                             "run_message", "live", "status", "unsaved")}, indent=1))
elif cmd in ("wait_built", "submit"):
    limit = float(sys.argv[3]) if len(sys.argv) > 3 else 900
    st = ed()
    cursor = st.get("console_cursor", 0)
    t0 = time.time()
    if cmd == "submit":
        r = call("action", action="file.submit")
        print("action:", json.dumps(r)[:300])
    seen_running = cmd == "wait_built"
    while time.time() - t0 < limit:
        st = ed()
        if st.get("run") == "running":
            seen_running = True
        elif seen_running or time.time() - t0 > 5:
            break
        time.sleep(0.2)
    took = time.time() - t0
    print("took %.1f s: run=%s live=%s" % (took, st.get("run"), st.get("live")))
    print("run_message:", st.get("run_message"))
    print("status:", st.get("status"))
    for l in lines_since(cursor)[-25:]:
        print("  |", str(l)[:300])
elif cmd == "open":
    kind, name = sys.argv[3], sys.argv[4]
    show("Catalog", "view.catalog")
    call("ui_set", panel="Catalog", label="Find", text="%s:%s" % (kind, name))
    settle()
    p = panel("Catalog")
    lists = [w for w in p.get("widgets", []) if w.get("kind") == "vlist"]
    if lists:
        call("ui_click", widget=lists[0]["id"], row=0)
        settle()
    call("action", action="catalog.edit_record")
    settle()
    time.sleep(1.0)
    settle()
    print("status:", ed().get("status"))
elif cmd == "set":
    field, value = sys.argv[3], sys.argv[4]
    call("ui_set", panel="Record", label="Field", text=field, enter=False)
    call("ui_set", panel="Record", label="Value", text=value, enter=False)
    r = call("ui_click", panel="Record", label="Set field")
    settle()
    st = ed()
    print("set:", json.dumps(r)[:300])
    print("status:", st.get("status"), "unsaved:", st.get("unsaved"))
elif cmd == "save":
    st = ed()
    cursor = st.get("console_cursor", 0)
    r = call("action", action="file.save_all")
    settle()
    st = ed()
    print("save:", json.dumps(r)[:400])
    print("status:", st.get("status"), "unsaved:", st.get("unsaved"))
    for l in lines_since(cursor)[-10:]:
        print("  |", str(l)[:300])
elif cmd == "log":
    st = ed()
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 20
    for l in lines_since(max(0, st.get("console_cursor", 0) - n)):
        print("  |", str(l)[:300])
elif cmd == "raw":
    print(json.dumps(call(sys.argv[3], **(json.loads(sys.argv[4]) if len(sys.argv) > 4 else {})), indent=1)[:6000])
else:
    raise SystemExit("unknown command " + cmd)
