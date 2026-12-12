#!/usr/bin/env python3
"""Generate the All Settings write table the server checks a player's write against.

The All Settings panel (interface 134) applies a row in the CLIENT: the row's
op runs one of the cache's apply hubs, and the hub writes varbits. Jagex's
client sends nothing for that write (rev-239 deob, Statics.method11984: the
POP_VARBIT opcode writes the client's var array and fires the change event,
no packet); Jagex's SERVER applies the row again from the IF_BUTTONX the click
sends. Ours mirrors the client's write instead (TORIRS_CONTROL_SETTINGS_VARBIT,
src/net/torirs_control.h), and the server lets it through only for a varbit an
All Settings row can write, with a value that row can write. This script
derives that set from the cache's own data -- nothing here is a hand list:

  * the rows: enum_422 (every tab, in the order the panel lists them) ->
    each tab struct's param_745 enum -> the row structs; param_1077 is the
    row's setting id, param_1078 its kind;
  * the apply hubs: every clientscript whose FIRST statement is
    `%varbit_settings_selected_setting = $arg` (the panel's own "this row is
    being applied" marker -- the same test the client uses to learn the hub);
  * a row's effect: the hub's `case <setting id> :` body, followed through
    every `~proc` it calls;
  * a value's range: from the write's own expression -- `calc(1 - %varbX)` is
    0..1, a literal is itself, `min(K, ...)` / `~min(K, ...)` is 0..K; anything
    else is the varbit's whole bit width (all.varbit).

Output: server/scripts/osrs243/interface_settings_side/configs/settings_player_vars.enum,
one enum `settings_player_varbit`: varbit id -> the largest value a row writes.
The engine reads it at start (torirs_server_settings.c).

    python3 tools/settings/gen_settings_player_vars.py [--content DIR] [--check] [--report]

--check exits non-zero when the checked-in enum differs from what the cache
says (run after a cache bump). --report prints every row kind and what applying
it touches, with counts.
"""
import argparse
import collections
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_CONTENT = os.path.join(HERE, "..", "..", "OSRS-Content", "osrs-content")
OUT_REL = os.path.join("server", "scripts", "osrs243", "interface_settings_side", "configs",
                       "settings_player_vars.enum")

HUB_MARK = re.compile(r"^%varbit_settings_selected_setting = \$\w+;$")
HEADER = re.compile(r"^\[(proc|clientscript),([^\]]+)\]")
CALL = re.compile(r"~(\w+)\(?")
# A var's name carries no id (docs/PACK_REVCONFIG.md, "Names, not ids, on
# disk"): `%varbit_<name>`, `%varp_<name>`; the id is its table's (NAME_IDS).
VARB_WRITE = re.compile(r"%(varbit_\w+) = (.+);$")
VARP_WRITE = re.compile(r"%(varp_\w+) = (.+);$")
# (kind, full name) -> id, and (kind, id) -> full name; filled by load().
NAME_IDS = {}
ID_NAMES = {}
VARC_WRITE = re.compile(r"%varc(?:int|string|str)?(\d+)\w* = ")
OPTION_SET = re.compile(r"\b(deviceoption_set|gameoption_set|clientoption_set|setdefaultwindowmode|setwindowmode)\b")

KIND_NAMES = {
    0: "toggle", 1: "slider", 2: "dropdown", 3: "keybind", 4: "input",
    5: "header", 6: "button", 7: "see-more", 8: "text", 9: "colour", 10: "custom row",
}


def read_blocks(path):
    blocks = {}
    cur = None
    with open(path, errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            m = re.match(r"^\[(.+)\]$", line)
            if m:
                cur = m.group(1)
                blocks[cur] = []
                continue
            if cur is not None and "=" in line:
                blocks[cur].append(line.split("=", 1))
    return blocks


def struct_params(structs, name):
    out = {}
    for k, v in structs.get(name, []):
        if k == "param":
            p, val = v.split(",", 1)
            out[p] = val
    return out


def enum_values(enums, name):
    return [v.split(",", 1)[1] for k, v in enums.get(name, []) if k == "val"]


def read_scripts(scripts_dir):
    """name -> list of body lines (stripped), for every .cs2 script."""
    scripts = {}
    for fn in sorted(os.listdir(scripts_dir)):
        if not fn.endswith(".cs2"):
            continue
        name = None
        body = []
        with open(os.path.join(scripts_dir, fn), errors="replace") as f:
            for line in f:
                s = line.strip()
                m = HEADER.match(s)
                if m:
                    if name:
                        scripts[name] = body
                    name = m.group(2)
                    body = []
                    continue
                if s and not s.startswith("//") and name:
                    body.append(s)
        if name:
            scripts[name] = body
    return scripts


def hub_cases(body):
    """setting id -> body lines of its case in the hub's top-level switch."""
    cases = {}
    keys = None
    depth = 0
    in_switch = False
    for s in body:
        if not in_switch:
            if s.startswith("switch_int ("):
                in_switch = True
                depth = 1
            continue
        if depth == 1:
            m = re.match(r"^case (.+) :$", s)
            if m:
                keys = [k.strip() for k in m.group(1).split(",")]
                for k in keys:
                    if k != "default":
                        cases.setdefault(int(k), [])
                continue
            if s == "}":
                break
        depth += s.count("{") - s.count("}")
        if keys:
            for k in keys:
                if k != "default":
                    cases[int(k)].append(s)
    return cases


def closure(lines, scripts, seen=None):
    """Every line run by `lines` and the procs it calls, transitively."""
    if seen is None:
        seen = set()
    out = list(lines)
    for s in lines:
        for callee in CALL.findall(s):
            if callee in seen or callee not in scripts:
                continue
            seen.add(callee)
            out.extend(closure(scripts[callee], scripts, seen))
    return out


def value_max(expr, kind, var):
    """The largest value this write's expression can produce, or None for 'any'."""
    e = expr.strip()
    if re.fullmatch(r"-?\d+", e):
        return int(e)
    if e == "calc(1 - %%%s)" % ID_NAMES.get((kind, var), "?"):
        return 1
    m = re.fullmatch(r"~?min\((\d+), .+\)", e)
    if m:
        return int(m.group(1))
    return None


def load(content):
    configs = os.path.join(content, "configs")
    enums = read_blocks(os.path.join(configs, "osrs243", "all.enum"))
    structs = read_blocks(os.path.join(configs, "osrs243", "all.struct"))
    varbit_blocks = read_blocks(os.path.join(configs, "osrs243", "all.varbit"))
    for kind, files in (("varb", [os.path.join(configs, "osrs243", "all.varbit.compack")]),
                        ("varp", [os.path.join(configs, "osrs243", "all.varp.compack")])):
        for path in files:
            if not os.path.exists(path):
                continue
            for line in open(path, errors="replace"):
                m = re.match(r"^(\d+)=(\S+)", line)
                if m:
                    NAME_IDS[(kind, m.group(2))] = int(m.group(1))
                    ID_NAMES[(kind, int(m.group(1)))] = m.group(2)
    # Our varps (pack/<rev>/varp.names, every lane's too), with the build's ids.
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    import name_ids  # noqa: E402
    for name, ident in name_ids.id_map(content, "varp").items():
        NAME_IDS[("varp", name)] = ident
        ID_NAMES[("varp", ident)] = name
    widths = {}
    bases = {}
    for name, kv in varbit_blocks.items():
        vid = NAME_IDS.get(("varb", name))
        if vid is None:
            continue
        d = dict(kv)
        widths[vid] = int(d["endbit"]) - int(d["startbit"]) + 1
        bases[vid] = NAME_IDS.get(("varp", d["basevar"]), -1)

    rows = []
    for tab in enum_values(enums, "enum_422"):
        tp = struct_params(structs, tab)
        for row in enum_values(enums, tp["param_745"]):
            p = struct_params(structs, row)
            rows.append({
                "tab": tab, "struct": row,
                "id": int(p.get("param_1077", "-1")),
                "kind": int(p.get("param_1078", "-1")),
                "label": p.get("param_1086", ""),
                "live": p.get("param_1085") == "yes",
                "choices": len(enum_values(enums, p["param_1091"])) if "param_1091" in p else 0,
            })

    # The tree's clientscripts: scripts/<rev>/ (first seen, name_ids.tree_asset_dir).
    scripts = read_scripts(name_ids.tree_asset_dir(content, "scripts"))
    hubs = {}
    for name, body in scripts.items():
        if body and HUB_MARK.match(body[0]):
            hubs[name] = hub_cases(body)
    return rows, scripts, hubs, widths, bases


def effects(lines):
    varbits = []
    varps = []
    for s in lines:
        m = VARB_WRITE.search(s)
        if m and m.group(1) != "varbit_settings_selected_setting":
            varbits.append((NAME_IDS[("varb", m.group(1))], m.group(2)))
        m = VARP_WRITE.search(s)
        if m:
            varps.append((NAME_IDS[("varp", m.group(1))], m.group(2)))
    options = [s for s in lines if OPTION_SET.search(s)]
    varcs = [s for s in lines if VARC_WRITE.search(s)]
    return varbits, varps, options, varcs


def var_max(kind, var, expr, width_max):
    v = value_max(expr, kind, var)
    if v is None or v > width_max:
        return width_max, True
    return v, False


def build(content):
    """(rows, scripts, hubs, widths, bases, allowed) where allowed maps
    ('varb'|'varp', id) -> (largest value, whether that is the var's whole range)."""
    rows, scripts, hubs, widths, bases = load(content)
    choices = {r["id"]: r["choices"] for r in rows if r["kind"] == 2 and r["choices"]}
    allowed = {}
    for hub, cases in hubs.items():
        for sid, lines in cases.items():
            varbits, varps, _, _ = effects(closure(lines, scripts))
            for kind, writes in (("varb", varbits), ("varp", varps)):
                for var, expr in writes:
                    if kind == "varb":
                        width_max = (1 << widths[var]) - 1 if widths[var] < 31 else 0x7FFFFFFF
                    else:
                        width_max = 0x7FFFFFFF
                    # A dropdown row's choice, passed straight through: one of
                    # the row's own options (param_1091, the option enum).
                    if sid in choices and re.fullmatch(r"\$\w+", expr.strip()):
                        width_max = min(width_max, choices[sid] - 1)
                    vmax, whole = var_max(kind, var, expr, width_max)
                    old = allowed.get((kind, var))
                    if old is None or vmax > old[0]:
                        allowed[(kind, var)] = (vmax, whole)
    return rows, scripts, hubs, widths, bases, allowed


def render(allowed):
    lines = [
        "// GENERATED by tools/settings/gen_settings_player_vars.py -- do not edit.",
        "//",
        "// Every var an All Settings row's apply hub writes in the client (the cache",
        "// clientscripts whose first statement is %varb9657 = <row>, followed through",
        "// every proc they call), keyed on the var, -> the largest value a row writes",
        "// to it. A player's settings write (TORIRS_CONTROL_SETTINGS_VAR) is let",
        "// through only for a var listed here, with a value in 0..that",
        "// (torirs_server_world.c, world_settings_var_in).",
    ]
    for kind, name in (("varb", "settings_player_varbit"), ("varp", "settings_player_varp")):
        lines += ["", "[%s]" % name, "inputtype=int", "outputtype=int", "default=-1"]
        for (k, var) in sorted(allowed):
            if k == kind:
                lines.append("val=%d,%d" % (var, allowed[(k, var)][0]))
    return "\n".join(lines) + "\n"


GENERATED_VARP = os.path.join("server", "scripts", "osrs243", "_explicit", "configs",
                              "server_fields.generated.varp")


def declared_varps(content):
    """varp id -> {"scope": (value, file), "transmit": (value, file)}: what the
    server's .varp configs say, an authored block's key over the generated
    layer's (cp_merge_rank_for), as the pack build merges them."""
    out = collections.defaultdict(dict)
    root = os.path.join(content, "server", "scripts")
    for dp, _, fns in os.walk(root):
        for fn in sorted(fns):
            if not fn.endswith(".varp"):
                continue
            generated = ".generated." in fn
            path = os.path.join(dp, fn)
            for name, kv in read_blocks(path).items():
                varp = NAME_IDS.get(("varp", name))
                if varp is None:
                    continue
                for k, v in kv:
                    if k not in ("scope", "transmit"):
                        continue
                    have = out[varp].get(k)
                    if have is None or (have[2] and not generated):
                        out[varp][k] = (v, os.path.relpath(path, content), generated)
    return out


def persisted(decl, varp):
    d = decl.get(varp, {})
    return d.get("scope", ("temp",))[0] == "perm" and d.get("transmit", ("no",))[0] == "yes"


def carriers(allowed, bases):
    """Every varp a settings write lands in: a varbit's base, or the varp itself."""
    out = set()
    for kind, var in allowed:
        out.add(bases[var] if kind == "varb" else var)
    return out


def varp_plan(content, allowed, bases):
    """(fix, keep, undeclared): carriers whose scope/transmit come from the
    generated layer and are not perm/yes (fixed there, by hand per its header),
    carriers an authored block keeps temp or unsent (left, and reported), and
    carriers no .varp declares at all."""
    decl = declared_varps(content)
    fix, keep, undeclared = [], [], []
    for varp in sorted(carriers(allowed, bases)):
        if persisted(decl, varp):
            continue
        d = decl.get(varp)
        if not d:
            undeclared.append(varp)
        elif any(not d[k][2] and d[k][0] != want for k, want in (("scope", "perm"), ("transmit", "yes")) if k in d):
            keep.append((varp, {k: v[:2] for k, v in d.items()}))
        else:
            fix.append(varp)
    return fix, keep, undeclared


def fix_generated(content, varps):
    """scope=perm, transmit=yes on each varp's block in the generated layer."""
    path = os.path.join(content, GENERATED_VARP)
    lines = open(path).read().split("\n")
    want = set(varps)
    cur = None
    done = set()
    out = []
    for line in lines:
        m = re.match(r"^\[(varp_\w+)\]$", line)
        if m:
            cur = NAME_IDS.get(("varp", m.group(1)))
        elif line.startswith("["):
            cur = None
        if cur in want and line == "scope=temp":
            line = "scope=perm"
            done.add(cur)
        if cur in want and line == "transmit=no":
            line = "transmit=yes"
            done.add(cur)
        out.append(line)
    open(path, "w").write("\n".join(out))
    return done


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--content", default=DEFAULT_CONTENT)
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--report", action="store_true")
    ap.add_argument("--fix-varps", action="store_true",
                    help="give every generated-layer carrier scope=perm, transmit=yes")
    args = ap.parse_args()
    content = os.path.abspath(args.content)
    rows, scripts, hubs, widths, bases, allowed = build(content)
    text = render(allowed)
    out = os.path.join(content, OUT_REL)
    if args.report:
        report(rows, scripts, hubs, widths, bases, allowed, content)
        return 0
    fix, keep, undeclared = varp_plan(content, allowed, bases)
    if args.fix_varps:
        done = fix_generated(content, fix)
        print("generated layer: scope=perm, transmit=yes on %d carrier varps: %s"
              % (len(done), " ".join(map(str, sorted(done)))))
        fix, keep, undeclared = varp_plan(content, allowed, bases)
    if args.check:
        have = open(out).read() if os.path.exists(out) else ""
        bad = []
        if have != text:
            bad.append("settings_player_vars.enum is stale")
        if fix or undeclared:
            bad.append("carriers not persisted: generated %s, undeclared %s" % (fix, undeclared))
        if bad:
            sys.exit("; ".join(bad) + " -- run tools/settings/gen_settings_player_vars.py [--fix-varps]")
        print("settings_player_vars.enum: %d vars, in step with the cache; carriers kept by "
              "authored blocks: %s" % (len(allowed), [v for v, _ in keep]))
        return 0
    if not args.fix_varps:
        with open(out, "w") as f:
            f.write(text)
        print("wrote %s: %d vars from %d hubs" % (out, len(allowed), len(hubs)))
    if fix or undeclared:
        print("not persisted, fixable: generated layer %s; undeclared %s" % (fix, undeclared))
    for varp, d in keep:
        print("kept by an authored block: varp %d %s" % (varp, d))
    return 0


KIND_HUB = {0: "settings_clicked_toggle", 1: "settings_set_slider", 2: "settings_set_dropdown",
            3: "settings_set_keybind", 4: "settings_set_dropdown", 6: "settings_clicked_button"}


def report(rows, scripts, hubs, widths, bases, allowed, content):
    decl = declared_varps(content)
    kinds = collections.Counter(r["kind"] for r in rows)
    print("rows %d: %s" % (len(rows), ", ".join("%s %d" % (KIND_NAMES.get(k, k), n)
                                                 for k, n in kinds.most_common())))
    print("hubs: %s" % ", ".join(sorted(hubs)))
    verdicts = collections.Counter()
    detail = collections.defaultdict(list)
    for r in rows:
        hub = KIND_HUB.get(r["kind"])
        if hub is None:
            verdicts[(KIND_NAMES[r["kind"]], "nothing to apply")] += 1
            continue
        lines = hubs.get(hub, {}).get(r["id"])
        if lines is None:
            v = "no client apply" + (" (struct says server applies)" if r["live"] else "")
            verdicts[(KIND_NAMES[r["kind"]], v)] += 1
            detail[v].append(r["id"])
            continue
        vb, vp, opt, vc = effects(closure(lines, scripts))
        parts = []
        cars = [bases[v] for v, _ in vb] + [v for v, _ in vp]
        if cars:
            ok = all(persisted(decl, c) for c in cars)
            parts.append(("varbit" if vb else "varp") + (" (saved)" if ok else " (NOT saved)"))
            if not ok:
                detail["var not saved"].append((r["id"], sorted(set(c for c in cars if not persisted(decl, c)))))
        if opt:
            parts.append("client option")
        if vc:
            parts.append("varc")
        if not parts:
            parts.append("writes nothing")
            detail["writes nothing"].append(r["id"])
        verdicts[(KIND_NAMES[r["kind"]], " + ".join(parts))] += 1
    for (k, v), n in sorted(verdicts.items()):
        print("%-10s %-50s %d" % (k, v, n))
    whole = sum(1 for v in allowed.values() if v[1])
    print("allowed vars: %d (%d varbits, %d varps); %d at the var's whole range"
          % (len(allowed), sum(1 for k, _ in allowed if k == "varb"),
             sum(1 for k, _ in allowed if k == "varp"), whole))
    fix, keep, undeclared = varp_plan(content, allowed, bases)
    print("carrier varps %d: not saved fixable %d %s, undeclared %s, kept by authored blocks %s"
          % (len(carriers(allowed, bases)), len(fix), fix, undeclared, keep))
    for k, v in detail.items():
        print("--", k, len(v), str(v)[:1200])


if __name__ == "__main__":
    sys.exit(main())
