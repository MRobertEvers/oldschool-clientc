"""Score round-4 hold-out per type; list misses and the answers' stats."""
import collections, csv, glob, os, sys
sys.path.insert(0, r"C:\Users\mrobe\Documents\git_repos\occ-maped-pk6\tools")
import organize_records as orec
S = os.path.dirname(os.path.abspath(__file__)) + "/../.."
key = {}
for r in csv.DictReader(open(S + "/organize_private/holdout_key.tsv", encoding="utf-8"), delimiter="\t"):
    if int(r["batch"]) >= 500:
        key[(r["batch"], r["type"], r["name"])] = orec.home(r["home_folder"])
ans = {}
conf = collections.Counter()
for p in sorted(glob.glob(S + "/organize/answers/0[56][0-9][0-9].tsv")):
    b = os.path.basename(p)[:4]
    for r in csv.DictReader(open(p, encoding="utf-8"), delimiter="\t"):
        ans[(b, r["type"], r["name"])] = (orec.home(r["home_folder"]), r["confidence"], r["reason"])
by = collections.defaultdict(lambda: [0, 0])
byc = collections.defaultdict(lambda: [0, 0])
miss = []
for k, want in key.items():
    a = ans.get(k)
    ok = a is not None and a[0] == want
    by[k[1]][0] += 1; by[k[1]][1] += ok
    if a:
        byc[a[1]][0] += 1; byc[a[1]][1] += ok
    if not ok:
        miss.append((k[1], k[2], want, a[0] if a else "MISSING", a[1] if a else "", a[2] if a else ""))
tot = sum(v[0] for v in by.values()); good = sum(v[1] for v in by.values())
print("hold-out %d/%d %.1f%%" % (good, tot, 100.0 * good / tot))
for t, (n, ok) in sorted(by.items(), key=lambda x: x[1][1] / x[1][0]):
    print("  %-10s %4d %4d %5.1f%%" % (t, n, ok, 100.0 * ok / n))
print("by answer confidence:", {c: "%d/%d" % (v[1], v[0]) for c, v in byc.items()})
with open(os.path.dirname(os.path.abspath(__file__)) + "/holdout_misses.tsv", "w", encoding="utf-8") as f:
    f.write("type\tname\tkey_home\tanswer\tconf\treason\n")
    for m in sorted(miss):
        f.write("\t".join(m) + "\n")
asp = ("ladders_stairs", "doors", "shop", "shop_universal")
na = collections.defaultdict(lambda: [0, 0])
for k, want in key.items():
    if want.split("/")[0] in asp:
        continue
    a = ans.get(k)
    na[k[1]][0] += 1; na[k[1]][1] += a is not None and a[0] == want
print("non-aspect keys (key home not ladders_stairs/doors/shop*):")
tot = sum(v[0] for v in na.values()); good = sum(v[1] for v in na.values())
print("  all %d/%d %.1f%%" % (good, tot, 100.0 * good / tot))
for t, (n, ok) in sorted(na.items(), key=lambda x: x[1][1] / x[1][0]):
    print("  %-10s %4d %4d %5.1f%%" % (t, n, ok, 100.0 * ok / n))
