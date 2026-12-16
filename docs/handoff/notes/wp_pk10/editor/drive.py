"""Drive the organized-tree editor (package er): open records from the
Catalog into the Record panel, read their layers, edit, save, shoot.

    python3 drive.py <label> <command> [args]

Commands:
  open <kind> <name>            Catalog Find "<kind>:<name>", pick row 0, Edit record; prints the Record panel's tabs
  set <field> <value>           Record panel: Field/Value, Set field
  save                          Save all (file.save_all action), then wait settled
  shot <path>                   a screenshot
  status                        editor status sentence, unsaved docs
"""
import json
import os
import sys
import time

sys.path.insert(0, os.path.expanduser("~/mi-pk10/tools/agent"))
import torirs_agent  # noqa: E402

label = sys.argv[1]
port_file = os.path.expanduser("~/mi-pk10/build/pk10agent/agent_%s/agent.port" % label)
client = torirs_agent.Client(port=torirs_agent.read_port_file(port_file))


def call(verb, **kw):
    return client.call(verb, timeout=600.0, **kw)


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


def record_summary():
    p = panel("Record")
    out = {"visible": p.get("visible") if p else None, "tabs": [], "labels": []}
    for w in (p or {}).get("widgets", []):
        if w.get("kind") == "tabstrip":
            out["tabs"] = w.get("options") or w.get("tabs") or w.get("text")
        if w.get("kind") in ("label", "kv") and w.get("text"):
            out["labels"].append((w.get("label"), str(w.get("text"))[:120]))
    return out


cmd = sys.argv[2]
if cmd == "open":
    kind, name = sys.argv[3], sys.argv[4]
    show("Catalog", "view.catalog")
    call("ui_set", panel="Catalog", label="Find", text="%s:%s" % (kind, name))
    settle()
    p = panel("Catalog")
    lists = [w for w in p.get("widgets", []) if w.get("kind") == "vlist"]
    rows = lists[0].get("rows") if lists else None
    print("catalog rows:", json.dumps(rows)[:400] if rows is not None else json.dumps(lists)[:400])
    if lists:
        call("ui_click", widget=lists[0]["id"], row=0)
        settle()
    call("action", action="catalog.edit_record")
    settle()
    time.sleep(1.0)
    settle()
    print(json.dumps(record_summary(), indent=1)[:3000])
    st = call("editor")
    print("status:", st.get("status"))
elif cmd == "set":
    field, value = sys.argv[3], sys.argv[4]
    call("ui_set", panel="Record", label="Field", text=field, enter=False)
    call("ui_set", panel="Record", label="Value", text=value, enter=False)
    r = call("ui_click", panel="Record", label="Set field")
    settle()
    st = call("editor")
    print("set:", json.dumps(r)[:300])
    print("status:", st.get("status"), "unsaved:", st.get("unsaved"), json.dumps(st.get("unsaved_docs"))[:600])
elif cmd == "save":
    r = call("action", action="file.save_all")
    settle()
    st = call("editor")
    print("save:", json.dumps(r)[:300])
    print("status:", st.get("status"), "unsaved:", st.get("unsaved"))
elif cmd == "copy":
    new = sys.argv[3]
    call("ui_set", panel="Catalog", label="New name", text=new, enter=False)
    r = call("ui_click", panel="Catalog", label="Copy to new")
    settle()
    st = call("editor")
    print("copy:", json.dumps(r)[:300])
    print("status:", st.get("status"), "unsaved:", st.get("unsaved"))
elif cmd == "rows":
    p = panel("Record")
    for w in (p or {}).get("widgets", []):
        if w.get("kind") == "vlist":
            for row in (w.get("rows") or []):
                if sys.argv[3] in json.dumps(row):
                    print(json.dumps(row)[:200])
        if w.get("kind") == "label" and w.get("text") and "param" in str(w.get("text")):
            print("label:", w.get("text"))
elif cmd == "shot":
    print(json.dumps(call("shot", path=sys.argv[3]))[:300])
elif cmd == "status":
    st = call("editor")
    print(json.dumps({k: st.get(k) for k in ("status", "revconfig", "world", "world_kind", "unsaved", "unsaved_docs")}, indent=1))
elif cmd == "ui":
    print(json.dumps(panel(sys.argv[3]), indent=1)[:int(sys.argv[4]) if len(sys.argv) > 4 else 6000])
elif cmd == "raw":
    print(json.dumps(call(sys.argv[3], **json.loads(sys.argv[4]) if len(sys.argv) > 4 else {}), indent=1)[:6000])
else:
    raise SystemExit("unknown command " + cmd)
