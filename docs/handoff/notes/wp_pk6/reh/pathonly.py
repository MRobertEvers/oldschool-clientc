"""pathonly.py A_SERVER B_SERVER A.tsv B.tsv INDEX: for every group of INDEX that differs, is the only
difference the renamed folder paths (b's paths spelled back to a's)?"""
import bz2, gzip, sys
sys.path.insert(0, "/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2")
import dat2hash
ca, cb, ta, tb, index = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4], int(sys.argv[5])
def load(p):
    d = {}
    for l in open(p):
        r = l.split("\t")
        d[(int(r[0]), int(r[1]))] = r[3].strip()
    return d
A, B = load(ta), load(tb)
diff = {k for k in A if k[0] == index and A.get(k) != B.get(k)}
def body(data):
    kind = data[0]; n = int.from_bytes(data[1:5], "big")
    if kind == 0: return data[5:5 + n]
    if kind == 1: return bz2.decompress(b"BZh1" + data[9:9 + n])
    return gzip.decompress(data[9:9 + n])
ga = {(i, g): body(d) for i, g, s, d in dat2hash.groups(ca, diff)}
gb = {(i, g): body(d) for i, g, s, d in dat2hash.groups(cb, diff)}
OLD = ["alkharid", "ardougne_east", "barbarian_village", "draynor", "edgeville", "entrana", "heroes_guild", "karamja",
       "lumbridge", "monastery", "port_sarim", "rimmington", "varrock", "wilderness", "wizard_tower"]
def back(x):
    x = x.replace(b"areas/area_wizard_tower/scripts/wizard_wizard_tower.rs2", b"areas/wizard_tower/scripts/wizard.rs2")
    for o in OLD:
        x = x.replace(b"/areas/area_%s/" % o.encode(), b"/areas/%s/" % o.encode())
    return x
same = sum(1 for k in diff if back(gb[k]) == ga[k])
lens = sum(1 for k in diff if back(gb[k]) != ga[k] and len(back(gb[k])) == len(ga[k]))
print("index %d: %d group(s) differ; equal once the renamed paths are spelled back: %d; other: %d"
      % (index, len(diff), same, len(diff) - same))
for k in sorted(diff):
    if back(gb[k]) != ga[k]:
        a, b = ga[k], back(gb[k])
        i = next((j for j in range(min(len(a), len(b))) if a[j] != b[j]), min(len(a), len(b)))
        print("  e.g. %s: first difference at byte %d: a %r / b %r" % (k, i, a[max(0, i - 30):i + 30], b[max(0, i - 30):i + 30]))
        break
