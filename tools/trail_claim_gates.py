#!/usr/bin/env python3
"""Put the Treasure Trails check into the op1 handler of every clue target.

A clue names an npc to talk to (cluehelper_target_npc) or a loc to search
(cluehelper_target_loc, cluehelper_target_key). Talking to that npc, or
searching that loc, with the clue in the backpack gives the clue's answer
instead of the usual one. That check is content's, in the handler that
answers the click, written as its first lines:

    if (~trail_npc_claim = true) {
        return;
    }

It used to be asked by the engine before every op dispatch
([proc,interact_npc_claim] / [proc,interact_loc_claim]), which made the clue's
dialogue a script started from C in the middle of the interaction -- a script
the debugger could not hold. Asked from the handler, it is part of the
handler's own run.

Which handler answers a click is the engine's trigger lookup: the name
binding, else the record's category binding; for a loc, the child the
multiloc resolved to first and then the map loc. So the gate goes into each
handler that lookup can reach for a target, and a target with none gets a
name binding here that does what the engine did for it before: an npc's
`~npc_default_chat` (facing the player), a loc's `~nothing_interesting_message`.

Idempotent: a handler that already opens with the gate is left alone, and the
generated bindings are rewritten whole each run.

    python3 tools/trail_claim_gates.py [--content OSRS-Content/osrs-content]
"""
import argparse
import os
import re
import sys

GENERATED = "minigames/game_trail/scripts/trail_claim_bindings.rs2"


def parse_blocks(path):
    """`[name]` blocks of a config file -> {name: {key: [values]}}."""
    blocks = {}
    cur = None
    with open(path, encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.rstrip("\n")
            m = re.match(r"^\[([^\]]+)\]\s*$", line)
            if m:
                cur = blocks.setdefault(m.group(1), {})
                continue
            if cur is None or "=" not in line or line.startswith("//"):
                continue
            k, v = line.split("=", 1)
            cur.setdefault(k, []).append(v)
    return blocks


def clue_targets(dbrow):
    npcs, locs = set(), set()
    for row in dbrow.values():
        table = row.get("table", [""])[0]
        for d in row.get("data", []):
            col, _, val = d.partition(",")
            if table == "cluehelper_target_npc" and col in ("npc", "fallback_npc"):
                npcs.add(val)
            elif table == "cluehelper_target_loc" and col in ("loc", "fallback_loc"):
                locs.add(val)
            elif table == "cluehelper_target_key" and col == "loc":
                locs.add(val)
    return npcs, locs


def category_names(path):
    names = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^(\d+)=(\w+)\s*$", line)
            if m:
                names[m.group(1)] = m.group(2)
    return names


HDR = re.compile(r"^\[([a-z_0-9]+),([^\]]+)\]\s*(//.*)?$")
ONE = re.compile(r"^(\[([a-z_0-9]+),([^\]]+)\])\s+(\S.*)$")


def gate(proc):
    return ["if (~%s = true) {" % proc, "    return;", "}"]


def scripts_files(root):
    for dp, dn, fn in os.walk(root):
        dn[:] = [d for d in dn if d != "build"]
        for f in fn:
            if f.endswith(".rs2"):
                yield os.path.join(dp, f)


def bound(root, trigger):
    """{subject: [file, ...]} for every `[trigger,subject]` header."""
    out = {}
    for p in scripts_files(root):
        with open(p, encoding="utf-8") as f:
            for line in f:
                m = HDR.match(line.rstrip("\n")) or ONE.match(line.rstrip("\n"))
                if not m:
                    continue
                t, s = (m.group(1), m.group(2)) if HDR.match(line.rstrip("\n")) else (m.group(2), m.group(3))
                if t == trigger:
                    out.setdefault(s, []).append(p)
    return out


def insert_gates(path, trigger, subjects, proc):
    """Open each `[trigger,<subject in subjects>]` body with the gate."""
    with open(path, encoding="utf-8") as f:
        lines = f.read().split("\n")
    g = gate(proc)
    out, i, n = [], 0, 0
    while i < len(lines):
        m = ONE.match(lines[i])
        if m and m.group(2) == trigger and m.group(3) in subjects and not m.group(4).startswith("//"):
            out += [m.group(1)] + g + [m.group(4)]
            n += 1
            i += 1
            continue
        if HDR.match(lines[i]):
            j = i
            while j < len(lines) and HDR.match(lines[j]):
                j += 1
            run = lines[i:j]
            out += run
            hit = any(HDR.match(l).group(1) == trigger and HDR.match(l).group(2) in subjects for l in run)
            if hit and lines[j:j + 3] != g:
                out += g
                n += 1
            i = j
            continue
        out.append(lines[i])
        i += 1
    if n:
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join(out))
    return n


def strip_gates(path):
    """Remove every gate this tool wrote (the three lines after a header)."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    if "trail_npc_claim = true" not in text and "trail_loc_claim = true" not in text:
        return
    lines = text.split("\n")
    out, i = [], 0
    while i < len(lines):
        out.append(lines[i])
        if HDR.match(lines[i]) and lines[i + 1:i + 4] in (gate("trail_npc_claim"), gate("trail_loc_claim")):
            i += 4
            continue
        i += 1
    with open(path, "w", encoding="utf-8") as f:
        f.write("\n".join(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--content", default=os.path.join(os.path.dirname(__file__), "..", "..",
                                                       "OSRS-Content", "osrs-content"))
    a = ap.parse_args()
    content = os.path.abspath(a.content)
    scripts = os.path.join(content, "server", "scripts")
    gen_path = os.path.join(scripts, GENERATED)
    if os.path.exists(gen_path):
        os.remove(gen_path)

    # Start from no gates: a target whose op changed must lose its old one.
    for p in scripts_files(scripts):
        strip_gates(p)

    dbrow = parse_blocks(os.path.join(content, "configs", "osrs243", "all.dbrow"))
    npcs, locs = clue_targets(dbrow)
    npc_cfg = parse_blocks(os.path.join(content, "configs", "osrs243", "all.npc"))
    loc_cfg = parse_blocks(os.path.join(content, "configs", "osrs243", "all.loc"))
    sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
    import name_ids  # noqa: E402  (tools/name_ids.py)
    cats = category_names(os.path.join(name_ids.tree_pack(content), "category.pack"))

    def cat_of(cfg, name):
        c = cfg.get(name, {}).get("category", ["default"])[0]
        return "_" + cats[c] if c in cats else None

    def children(name):
        rec = loc_cfg.get(name, {})
        out = []
        for k, vs in rec.items():
            if re.match(r"^multiloc\d*$", k):
                out += [v for v in vs if v not in ("-1", "default", "null")]
        return out

    generated = []
    edits = {}

    def place(trigger, have, name, extra_subjects=()):
        """Gate every handler the lookup reaches for `name`; True if one exists."""
        found = False
        for subj in (name,) + tuple(extra_subjects):
            if subj is None:
                continue
            if subj in have.get(trigger, {}):
                for p in have[trigger][subj]:
                    edits.setdefault((p, trigger), set()).add(subj)
                found = True
        return found

    def ops(cfg, name):
        return [cfg.get(name, {}).get("op%d" % i, ["default"])[0] for i in range(1, 6)]

    def op_of(cfg, name, verbs, kids):
        """The op whose verb a clue means, on the record or (a multi) a child."""
        for rec in [name] + kids:
            o = ops(cfg, rec)
            for v in verbs:
                if v in o:
                    return o.index(v) + 1
        return None

    def npc_children(name):
        rec = npc_cfg.get(name, {})
        out = []
        for k, vs in rec.items():
            if re.match(r"^multinpc\d*$", k):
                out += [v for v in vs if v not in ("-1", "default", "null")]
        return out

    # Every handler in the tree, by trigger -> subject -> files. Each target's
    # op is its talk or search verb, not a fixed op1: a spirit tree is talked
    # to with op2 and an open chest searched with op2, and a claim asked only
    # on op1 (the engine hook's rule) never answered either.
    have = {}
    for i in range(1, 6):
        have["opnpc%d" % i] = bound(scripts, "opnpc%d" % i)
        have["oploc%d" % i] = bound(scripts, "oploc%d" % i)

    for n in sorted(npcs):
        if n not in npc_cfg:
            print("trail_claim_gates: clue npc %s is not an npc record" % n, file=sys.stderr)
            continue
        op = op_of(npc_cfg, n, ("Talk-to",), npc_children(n))
        if op is None:
            print("trail_claim_gates: clue npc %s has no Talk-to; not gated" % n, file=sys.stderr)
            continue
        trigger = "opnpc%d" % op
        if not place(trigger, have, n, (cat_of(npc_cfg, n),)):
            generated += ["[%s,%s]" % (trigger, n)] + gate("trail_npc_claim") + ["~npc_default_talk;", ""]

    for l in sorted(locs):
        if l not in loc_cfg:
            print("trail_claim_gates: clue loc %s is not a loc record" % l, file=sys.stderr)
            continue
        kids = children(l)
        op = op_of(loc_cfg, l, ("Search", "Open", "Talk-to"), kids)
        if op is None:
            o = ops(loc_cfg, l)
            op = 1 if o[0] not in ("default", "hidden") else None
        if op is None:
            print("trail_claim_gates: clue loc %s has no op to search it by; not gated" % l, file=sys.stderr)
            continue
        trigger = "oploc%d" % op
        # The children the multiloc can resolve to are looked up first; a
        # child with no binding of its own falls through to the map loc's, so
        # the map loc gets one either way.
        for c in kids:
            place(trigger, have, c, (cat_of(loc_cfg, c),))
        if not place(trigger, have, l, (cat_of(loc_cfg, l),)):
            generated += ["[%s,%s]" % (trigger, l)] + gate("trail_loc_claim") + ["~nothing_interesting_message;", ""]

    total = 0
    for (p, trigger), subjects in sorted(edits.items()):
        proc = "trail_npc_claim" if trigger.startswith("opnpc") else "trail_loc_claim"
        total += insert_gates(p, trigger, subjects, proc)

    with open(gen_path, "w", encoding="utf-8") as f:
        f.write("// GENERATED by oldschool-clientc tools/trail_claim_gates.py -- do not edit.\n"
                "//\n"
                "// Treasure Trails targets whose talk or search op nothing else binds: the\n"
                "// clue's answer\n"
                "// when the clue is held, otherwise what the click did before this file\n"
                "// existed (see the tool's docstring).\n\n")
        f.write("\n".join(generated))
    print("trail_claim_gates: %d clue npcs, %d clue locs; %d handler(s) gated, %d binding(s) generated"
          % (len(npcs), len(locs), total, sum(1 for l in generated if l.startswith("["))))


if __name__ == "__main__":
    main()
