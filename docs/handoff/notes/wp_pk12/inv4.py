"""Where Halloween sits; which rs2012 records each boss uses."""
import collections, os, re, subprocess, sys
os.chdir(os.path.expanduser("~/mi-pk12/OSRS-Content/osrs-content"))
F = [l for l in subprocess.run(["git", "ls-files"], capture_output=True, text=True).stdout.split("\n") if l]


def rd(f):
    return open(f, encoding="utf-8", errors="replace").read()


REC = ("npc", "obj", "loc", "seq", "spotanim", "varp", "varbit", "enum", "struct", "param", "inv", "dbrow", "dbtable", "varc")
print("== halloween records of osrs243 by folder")
c = collections.Counter()
for f in F:
    if f.startswith("server/scripts/osrs243/") and f.rsplit(".", 1)[-1] in REC:
        for n in re.findall(r"^\[([^\]]+)\]", rd(f), re.M):
            if re.search(r"(^|_)hw\d\d|halloween|hween", n):
                p = f.split("/")
                c["/".join(p[3:5]) if p[3] in ("areas", "quests", "minigames", "holidayevents") else p[3]] += 1
for k, v in c.most_common(15):
    print("  ", v, k)
print("holidayevents files:", [f for f in F if "/holidayevents/" in f])
print("scripts mentioning hw/halloween in seasonal:", [f for f in F if "/seasonal/" in f and f.endswith(".rs2")])

print("== rs2012")
D = "configs/torirs_extras/"
blocks = {}   # name -> (type, text)
for f in F:
    m = re.match(re.escape(D) + r"rs2012\.(\w+)$", f)
    if not m:
        continue
    cur = None
    for line in rd(f).split("\n"):
        h = re.match(r"^\[([^\]]+)\]", line)
        if h:
            cur = h.group(1)
            blocks[cur] = [m.group(1), ""]
        elif cur and not line.startswith("//"):
            blocks[cur][1] += line + "\n"
names = set(blocks)
WORD = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")


def uses(text):
    text = re.sub(r"//.*", "", text)
    return {w for w in WORD.findall(text) if w in names}


own = {"td": set(), "qbd": set(), "else": set()}
where = collections.defaultdict(set)
for f in F:
    if not f.startswith("server/scripts/") and not f.startswith("configs/") and not f.startswith("maps/torirs_extras"):
        continue
    if re.match(re.escape(D) + r"rs2012\.", f) or f.endswith((".names", ".pack", ".md", ".tsv")):
        continue
    who = "td" if "rs2012_tormented_demons" in f else "qbd" if "rs2012_qbd" in f else "else"
    for n in uses(rd(f)):
        own[who].add(n)
        where[n].add(f)


def close(seed):
    seen, todo = set(seed), list(seed)
    while todo:
        for n in uses(blocks[todo.pop()][1]):
            if n not in seen:
                seen.add(n)
                todo.append(n)
    return seen


td = close(own["td"] | {n for n in names if re.match(r"rs2012_(td_|tormented_demon_)", n)})
qbd = close(own["qbd"] | {n for n in names if re.match(r"rs2012_qbd_|rs2012_sir_rebrum", n)})
oth = close(own["else"])
only = td - qbd - oth
print("td", len(td), "qbd", len(qbd), "elsewhere", len(oth), "td only", len(only), "neither", len(names - td - qbd - oth))
print("td only by type", collections.Counter(blocks[n][0] for n in only))
print("shared td&qbd", sorted(td & qbd)[:40], "td&else", sorted((td & oth) - qbd)[:60])
print("else files", collections.Counter(f for n in oth for f in where[n]).most_common(20))
print("by-name td not td-only:", [n for n in names if re.match(r"rs2012_(td_|tormented_demon_)", n) and n not in only])
print(sorted(only))
print("type totals", collections.Counter(b[0] for b in blocks.values()))
maps = [f for f in F if f.startswith("maps/torirs_extras")]
print("maps", maps)
m = collections.Counter()
for f in maps:
    for w in re.findall(r"rs2012_loc_\d+", rd(f)):
        m[f] += 1
print("loc names in maps", m)
