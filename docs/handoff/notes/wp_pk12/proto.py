import subprocess,collections,sys
F=[l for l in subprocess.run(["git","ls-files"],capture_output=True,text=True).stdout.split("\n") if l]
S=[f for f in F if f.startswith("server/scripts/")]
feats=set()
for f in S:
    r=f.split("/")[3:]
    if r[0]=="replaces": r=r[1:]
    for i,x in enumerate(r[:-1]):
        if x in("scripts","configs"):
            if i: feats.add("/".join(r[:i]))
            break
def m(f,drop=True):
    p=f.split("/"); w=p[2]; r=p[3:]
    if r[0]=="replaces": r=r[1:]
    for i,x in enumerate(r[:-1]):
        if x in("scripts","configs"):
            rest=r[i+1:]
            if drop: rest=[y for y in rest[:-1] if y not in("scripts","configs")]+rest[-1:]
            return ("/".join(r[:i]) or "(root)",w,"/".join(rest))
    for n in range(len(r)-1,0,-1):
        if "/".join(r[:n]) in feats: return ("/".join(r[:n]),w,"/".join(r[n:]))
    return ("?"+"/".join(r[:-1]),w,r[-1])
for drop in(True,False):
    d=collections.defaultdict(list)
    for f in S: d["/".join(m(f,drop))].append(f)
    c={k:v for k,v in d.items() if len(v)>1}
    ci=collections.defaultdict(set)
    for k in d: ci[k.lower()].add(k)
    print("drop",drop,"targets",len(d),"collisions",len(c),"case-only",sum(len(v)>1 for v in ci.values()))
    for k,v in sorted(c.items()): print("  ",k,v)
print("feature-less:",sorted({m(f)[0] for f in S if m(f)[0][0]=="?" or m(f)[0]=="(root)"}))
print("nested feature in feature:",[ (a,b) for a in sorted(feats) for b in sorted(feats) if b.startswith(a+"/")][:40])
# a file vs folder clash: file stem path equal to a dir
print("feats",len(feats))
