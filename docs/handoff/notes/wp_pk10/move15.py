#!/usr/bin/env python3
"""pk10: the 15 records a world states over a revision record -> the world's whole copy of the
revision file (server/scripts/<world>/replaces/<path>), listed in place of the official file.
Run in the content root. --dry prints the plan only."""
import os, re, sys
DRY = "--dry" in sys.argv
REV = "osrs243"
HDR = re.compile(r'^\[([^\]]+)\]\s*$')
# (world making the copy, official path below server/scripts/osrs243/, [(name, world file)])
CASES = [
    ("torirs", "minigames/minigame_colosseum/configs/colosseum.enum", [("enum_3504", "configs/torirs/torirslive.enum")]),
    ("torirs", "seasonal/configs/halloween.varp", [("varp_hw26", "server/scripts/torirs/halloween2026/halloween2026.varp"),
                                                   ("varp_hw26_2", "server/scripts/torirs/halloween2026/halloween2026.varp")]),
    ("torirs_extras", "general/configs/general.enum", [(n, "configs/torirs_extras/summoning.enum") for n in ("enum_108", "enum_255", "enum_681")]),
    ("torirs_extras", "interface_chrome/configs/stats.enum", [(n, "configs/torirs_extras/summoning.enum") for n in ("enum_1497", "enum_1505")]),
    ("torirs_extras", "interface_skill_guide/configs/skill_guide.enum", [("enum_5917", "configs/torirs_extras/summoning.enum")]),
    ("torirs_extras", "minigames/minigame_pestcontrol/configs/pestcontrol.enum", [("enum_680", "configs/torirs_extras/summoning.enum")]),
    ("torirs_extras", "general/configs/general.varp", [("varp_content_restriction_temp_1", "server/scripts/torirs_extras/summoning/configs/summoning.varp")]),
    ("torirs_extras", "skill_prayer/configs/prayer.varp", [("varp_prayer_general2", "server/scripts/torirs_extras/curses/configs/curses.varp")]),
]
# Which worlds' lists name each copy (torirs_extras names torirs's copies, as it names torirs's files).
LISTED_BY = {"torirs": ("torirs", "torirs_extras"), "torirs_extras": ("torirs_extras",)}
# Comments the moved blocks carry into the copy (above the block).
NOTES = {
    "enum_3504": None,  # torirslive.enum's own comment, read from the file
    "varp_hw26": None,  # halloween2026.varp's file comment, above the first block
}
SUMMONING_NOTE = ["// torirs_extras: Jagex's record with the line for stat 24, Summoning, added last."]

def read(p):
    with open(p, encoding="utf-8") as f:
        return f.read().split("\n")

def blocks(lines):
    """[(name, start, end)]: header line index, index after the last key line."""
    out = []
    cur = None
    for i, l in enumerate(lines):
        m = HDR.match(l)
        if m:
            if cur: out.append(cur)
            cur = [m.group(1), i, i + 1]
        elif cur and l.strip() and not l.strip().startswith(("//", ";", "#")):
            cur[2] = i + 1
    if cur: out.append(cur)
    return [tuple(b) for b in out]

def lead_comment(lines, start):
    """The comment lines directly above line `start` (no blank between)."""
    i = start
    while i > 0 and lines[i - 1].strip().startswith("//"):
        i -= 1
    return i

def kv(lines):
    return [tuple(l.split("=", 1)) for l in lines if "=" in l and not l.strip().startswith("//")]

def merged_varp(rev_lines, world_lines):
    """The old rank merge's result for a single-key type: the revision's lines, each key the
    world states taking the world's value in place, then any key only the world states."""
    w = dict(kv(world_lines))
    out = []
    seen = set()
    for k, v in kv(rev_lines):
        out.append("%s=%s" % (k, w.get(k, v)))
        seen.add(k)
    for k, v in kv(world_lines):
        if k not in seen:
            out.append("%s=%s" % (k, v))
    return out

def fnv(path):
    h = 1469598103934665603
    with open(path, "rb") as f:
        for b in f.read():
            h ^= b
            h = (h * 1099511628211) & 0xFFFFFFFFFFFFFFFF
    return "%016x" % h

world_files = {}   # world file -> [names removed]
report = []
copies = {}        # world -> [(official, copy, note)]
for world, rel, recs in CASES:
    official = "server/scripts/%s/%s" % (REV, rel)
    copy = "server/scripts/%s/replaces/%s" % (world, rel)
    olines = read(official)
    oblocks = {n: (s, e) for n, s, e in blocks(olines)}
    total = len(oblocks)
    new = list(olines)
    # replace from the last block up so indices stay right
    for name, wf in sorted(recs, key=lambda r: -oblocks[r[0]][0]):
        wlines = read(wf)
        wb = {n: (s, e) for n, s, e in blocks(wlines)}
        ws, we = wb[name]
        body_w = wlines[ws + 1:we]
        s, e = oblocks[name]
        body_r = olines[s + 1:e]
        if official.endswith(".varp"):
            body = merged_varp(body_r, body_w)
        else:
            # an enum: the world's block is the whole record (every key the revision's states)
            kr = {k for k, _ in kv(body_r)}
            kw = {k for k, _ in kv(body_w)}
            assert kr <= kw, (name, kr - kw)
            body = [l for l in body_w if l.strip()]
        c0 = lead_comment(wlines, ws)
        note = wlines[c0:ws]
        if wf.endswith("summoning.enum"):
            note = SUMMONING_NOTE
        if wf.endswith("halloween2026.varp") and name == "varp_hw26_2":
            note = []
        if wf.endswith("summoning.varp"):
            note = ["// torirs_extras: " + l[3:] if i == 0 else l for i, l in enumerate(note)]
        new[s:e] = note + ["[%s]" % name] + body
        world_files.setdefault(wf, []).append(name)
        report.append("%s %s: %s <- %s (%d lines; comment %d lines)" % (world, name, copy, wf, len(body), len(note)))
    copies.setdefault(world, []).append((official, copy, fnv(official)))
    print("COPY %s: %d records, %d changed, %d others" % (copy, total, len(recs), total - len(recs)))
    if not DRY:
        os.makedirs(os.path.dirname(copy), exist_ok=True)
        with open(copy, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(new))
for r in report: print(r)

# take the blocks out of the world files
deleted = []
for wf, names in world_files.items():
    lines = read(wf)
    for n, s, e in sorted(blocks(lines), key=lambda b: -b[1]):
        if n not in names: continue
        c0 = lead_comment(lines, s)
        # the block, its comment, and one blank line after it
        end = e + 1 if e < len(lines) and not lines[e].strip() else e
        del lines[c0:end]
    left = [b for b in blocks(lines)]
    if not left:
        deleted.append(wf)
        print("DELETE %s (no record left)" % wf)
        if not DRY: os.remove(wf)
    else:
        # a leading blank line left at the top goes
        while lines and not lines[0].strip(): del lines[0]
        print("EDIT %s: %d record(s) left" % (wf, len(left)))
        if not DRY:
            with open(wf, "w", encoding="utf-8", newline="\n") as f:
                f.write("\n".join(lines))

# the lists
def edit_list(path, swaps, drops):
    lines = read(path)
    if lines and lines[-1] == "": lines.pop()
    head = []
    i = 0
    while i < len(lines) and (not lines[i].strip() or lines[i].startswith(("//", ";", "#"))) and not lines[i].startswith("// official-hash"):
        head.append(lines[i]); i += 1
    entries = []   # (path, [notes])
    notes = []
    for l in lines[i:]:
        if l.startswith("// official-hash"): notes.append(l); continue
        if not l.strip(): continue
        assert not l.startswith(("//", ";", "#")), (path, l)
        entries.append((l.strip(), notes)); notes = []
    paths = {p: n for p, n in entries}
    for off, cp, h in swaps:
        assert off in paths, (path, off)
        del paths[off]
        paths[cp] = ["// official-hash %s of %s when the copy was made" % (h, off)]
    for d in drops:
        assert d in paths, (path, d)
        del paths[d]
    out = head + [l for p in sorted(paths) for l in paths[p] + [p]]
    if not DRY:
        with open(path, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(out) + "\n")
    print("LIST %s: %d swapped, %d dropped" % (path, len(swaps), len(drops)))

for lw in ("torirs", "torirs_extras"):
    for typ in ("enum", "varp"):
        lp = "pack/%s/%s.packsources" % (lw, typ)
        swaps = [c for w, cs in copies.items() if lw in LISTED_BY[w] for c in cs if c[0].endswith("." + typ)]
        listed = set(l.strip() for l in read(lp))
        drops = [d for d in deleted if d.endswith("." + typ) and d in listed]
        edit_list(lp, swaps, drops)

# the id tables: the 9 enum names the worlds pinned only for except()
for wf, names in (("configs/torirs/enum.names", ["enum_3504"]),
                  ("configs/torirs_extras/enum.names", ["enum_3504", "enum_108", "enum_255", "enum_680", "enum_681", "enum_1497", "enum_1505", "enum_5917"])):
    lines = read(wf)
    keep = [l for l in lines if not (re.match(r"^\d+=", l) and l.split("=", 1)[1].strip() in names)]
    print("NAMES %s: %d line(s) out" % (wf, len(lines) - len(keep)))
    if not DRY:
        with open(wf, "w", encoding="utf-8", newline="\n") as f:
            f.write("\n".join(keep))
for pf in ("pack/torirs/2_configs.client.pack", "pack/torirs/2_configs.server.pack",
           "pack/torirs_extras/2_configs.client.pack", "pack/torirs_extras/2_configs.server.pack"):
    t = open(pf, encoding="utf-8").read()
    n = len(re.findall(r' except\("[^"]*"\)', t))
    t2 = re.sub(r' except\("[^"]*"\)', "", t)
    print("PACK %s: %d except() out" % (pf, n))
    if not DRY:
        with open(pf, "w", encoding="utf-8", newline="\n") as f:
            f.write(t2)
