cd ~/mi-pk12/OSRS-Content/osrs-content
python3 - <<'PY'
import subprocess,collections
F=subprocess.run(["git","ls-files","server/scripts"],capture_output=True,text=True).stdout.split("\n")
for w in("osrs243","osrs1"):
    print("==",w)
    for f in F:
        p=f.split("/")
        if len(p)<4 or p[2]!=w: continue
        r=p[3:]
        if r[0]=="selftest": continue
        if not any(x in("scripts","configs") for x in r[:-1]) or r[0].startswith("_") or r[0]=="configs": print("  ","/".join(r))
# features
feat=collections.defaultdict(set)
for f in F:
    p=f.split("/")
    if len(p)<5: continue
    r=p[3:]
    feat[r[0]].add(p[2])
print({k:sorted(v) for k,v in sorted(feat.items())})
PY
ls -la server; git ls-files server/pack | head -3
head -40 pack/torirs/script.packsources; cat pack/torirs/spawn.packsources | head -8; tail -5 pack/torirs/spawn.packsources
cat pack/torirs/npc.packsources | grep -v osrs243
for w in osrs1 osrs243 torirs torirs_extras; do echo "$w: $(cat pack/$w/*.packsources | grep -vc '^//') lines; scripts/ lines in .pack: $(grep -h 'scripts/' pack/$w/*.pack | wc -l)"; ls pack/$w | wc -l; done
ls pack/torirs
grep -n 'scripts/' pack/torirs/12*.pack | head -5; grep -rn "server/scripts\|configs/" pack/torirs/*.ini | head -60
cat meta.ini content.ini decompile.ini | head -60
