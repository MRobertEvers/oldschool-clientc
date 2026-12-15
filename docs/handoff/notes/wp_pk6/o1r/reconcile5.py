"""osrs1 reconciliation (batches 0700-0772) -> osrs1/reconcile/overrides4.tsv.

  U  the owner's empty/unused ruling: an answered osrs1 record with no
     placement, no user and no display text, answered at confidence low
     (its classifier had `near` ids and what the record names, nothing
     else) goes to general/configs/unused.<type> (none of them is empty:
     each names a record).
  N  file names: a file is one osrs243 already has for that folder and type
     (osrs1 mirrors osrs243's files), or the folder's own configs/<short>.<type>
     (in general: configs/scenery.loc for scenery); a family name an agent
     made up from neighbours becomes the folder's own file.
"""
import collections, os, re
import common5 as c

A = c.answers()
ev = c.evidence()
sp = {r["spelling_used"]: r["canonical_folder"] for r in c.tsv(c.MAP + "/reconcile/area_spellings.tsv")}
have = collections.defaultdict(set)
for i, l in enumerate(open(c.MAP + "/resolved.tsv", encoding="utf-8")):
    if not i:
        continue
    t, _, n, h, s = l.rstrip("\n").split("\t")
    rel = h.split("/", 3)[3] if h.startswith("server/scripts/") else ""
    if "/configs/" in rel:
        f, fl = rel.split("/configs/", 1)
        have[(f, t)].add("configs/" + fl)
        have[(sp.get(f, f), t)].add("configs/" + fl)


def short(folder):
    return re.sub(r"^(area|quest|game|minigame|skill|boss|interface)_", "", folder.split("/")[-1])


def own_file(folder, t):
    if folder == "general" and t == "loc":
        return "configs/scenery.loc"
    for s in (short(folder), folder.split("/")[-1]):
        if "configs/%s.%s" % (s, t) in have.get((folder, t), ()):
            return "configs/%s.%s" % (s, t)
    return "configs/%s.%s" % (short(folder), t)


over = []
cnt = collections.Counter()
for key, a in sorted(A.items()):
    t, n = key
    d = ev[key]
    folder = c.orec.home(a["folder"])
    fl = a["file"]
    if not (d.get("used_by") or d.get("placed") or d.get("spawn_files")) and not d.get("text") \
            and a["conf"] == "low":
        over.append((t, a["id"], n, folder, "general", "configs/unused.%s" % t,
                     "U owner's empty/unused ruling: not placed, not used, no display name; answer low (near ids)"))
        cnt["U unused.%s" % t] += 1
        continue
    ok = fl in have.get((folder, t), ()) or fl == own_file(folder, t) or \
        (folder == "general" and fl == "configs/scenery.loc")
    if not ok:
        nf = own_file(folder, t)
        over.append((t, a["id"], n, folder, folder, nf, "N file %s is no file of the folder: its own %s"
                     % (os.path.basename(fl), os.path.basename(nf))))
        cnt["N %s" % t] += 1
        cnt["N files"] += 0
with open(c.HERE + "/overrides4.tsv", "w", encoding="utf-8", newline="\n") as f:
    f.write("type\tid\tname\told_home_folder\tnew_home_folder\tnew_home_file\twhy\n")
    for o in over:
        f.write("\t".join(o) + "\n")
made = collections.Counter((o[3], os.path.basename(a_f)) for o in over if o[6].startswith("N")
                           for a_f in [A[(o[0], o[2])]["file"]])
print("overrides: %d" % len(over), dict(cnt))
print("made-up files replaced: %d distinct (folder, file)" % len(made))
for (fo, fl), v in made.most_common(15):
    print("  %5d %s/configs/%s" % (v, fo, fl))
