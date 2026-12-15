"""Round-4 reconciliation helpers (pk6). Reads only pk6's own files, the
answers, the batches and the mapping; imports nothing from the scratch root."""
import collections, csv, glob, json, os, sys
sys.path.insert(0, r"C:\Users\mrobe\Documents\git_repos\occ-maped-pk6\tools")
import organize_records as orec
HERE = os.path.dirname(os.path.abspath(__file__))
IMPL = os.path.normpath(HERE + "/../..")
ORG = IMPL + "/organize"
MAP = r"C:\Users\mrobe\Documents\git_repos\occ-maped-pk6\tools\organize_data"

def tsv(path):
    with open(path, encoding="utf-8") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))

def tree_folders():
    return set(l.strip() for l in open(HERE + "/tree_folders.txt", encoding="utf-8") if l.strip())

def spellings():
    return {r["spelling_used"]: r["canonical_folder"] for r in tsv(MAP + "/reconcile/area_spellings.tsv")}

def key_rows():
    return {(r["batch"], r["type"], r["name"]) for r in tsv(IMPL + "/organize_private/holdout_key.tsv")
            if int(r["batch"]) >= 500}

def evidence():
    ev = {}
    for l in open(IMPL + "/wp_pk6/run1/evidence.jsonl", encoding="utf-8"):
        d = json.loads(l)
        ev[(d["t"], d["n"])] = d
    return ev

def answers(include_holdout=False):
    """(type, name) -> dict(batch, folder, file, conf, reason) of 0500-0622."""
    key = key_rows()
    out = {}
    for p in sorted(glob.glob(ORG + "/answers/0[56][0-9][0-9].tsv")):
        b = os.path.basename(p)[:4]
        for r in tsv(p):
            if not include_holdout and (b, r["type"], r["name"]) in key:
                continue
            out[(r["type"], r["name"])] = dict(batch=b, folder=r["home_folder"].strip().strip("/"),
                                               file=r["home_file"].strip(), conf=r["confidence"],
                                               reason=r["reason"], id=r["id"])
    return out
