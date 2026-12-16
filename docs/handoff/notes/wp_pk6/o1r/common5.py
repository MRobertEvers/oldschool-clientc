"""osrs1 reconciliation helpers (pk6): batches 0700-0799."""
import collections, csv, glob, json, os, sys
sys.path.insert(0, r"C:\Users\mrobe\Documents\git_repos\occ-maped-pk6\tools")
import organize_records as orec
HERE = os.path.dirname(os.path.abspath(__file__))
IMPL = os.path.normpath(HERE + "/../..")
ORG = IMPL + "/organize"
MAP = r"C:\Users\mrobe\Documents\git_repos\occ-maped-pk6\tools\organize_data"
LO, HI = 700, 799

def tsv(path):
    with open(path, encoding="utf-8") as f:
        return list(csv.DictReader(f, delimiter="\t", quoting=csv.QUOTE_NONE))

def key():
    return {(r["batch"], r["type"], r["name"]): orec.home(r["home_folder"])
            for r in tsv(IMPL + "/organize_private/holdout_key.tsv") if r["batch"].isdigit() and LO <= int(r["batch"]) <= HI}

def evidence():
    ev = {}
    for l in open(IMPL + "/wp_pk6/o1/run/evidence.jsonl", encoding="utf-8"):
        d = json.loads(l)
        ev[(d["t"], d["n"])] = d
    return ev

def answers(include_holdout=False):
    k = key()
    out = {}
    for p in sorted(glob.glob(ORG + "/answers/07[0-9][0-9].tsv")):
        b = os.path.basename(p)[:4]
        for r in tsv(p):
            if not include_holdout and (b, r["type"], r["name"]) in k:
                continue
            out[(r["type"], r["name"])] = dict(batch=b, folder=r["home_folder"].strip().strip("/"),
                                               file=r["home_file"].strip(), conf=r["confidence"],
                                               reason=r["reason"], id=r["id"])
    return out
