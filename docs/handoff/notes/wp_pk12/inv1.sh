cd ~/mi-pk12/OSRS-Content
git ls-files > /tmp/pk12_files.txt
python3 - <<'PY'
import collections,re
F=[l.rstrip("\n").strip('"') for l in open("/tmp/pk12_files.txt")]
P="osrs-content/"
S=[f[len(P):] for f in F if f.startswith(P+"server/")]
print("server files",len(S))
c=collections.Counter()
roots=collections.defaultdict(list)
shape=collections.Counter(); odd=collections.defaultdict(list)
for f in S:
    p=f.split("/")
    if len(p)<4: print("TOP",f); continue
    w=p[2]; c[w]+=1
    rest=p[3:]
    if len(rest)==1: roots[w].append(rest[0]); continue
    # position of scripts/configs
    idx=[i for i,x in enumerate(rest[:-1]) if x in("scripts","configs")]
    if not idx:
        shape[(w,"none")]+=1; odd[(w,"none")].append("/".join(rest))
    elif len(idx)>1:
        shape[(w,"multi")]+=1; odd[(w,"multi")].append("/".join(rest))
    else:
        i=idx[0]
        deeper=len(rest)-1-i-1
        shape[(w,rest[i],"deeper" if deeper else "direct","depth%d"%i)]+=1
        if deeper: odd[(w,"deeper")].append("/".join(rest))
        if i==0: odd[(w,"root-"+rest[i])].append("/".join(rest))
print(c)
for k,v in sorted(shape.items()): print(k,v)
for w in roots: print("ROOT",w,roots[w])
for k,v in odd.items():
    d=collections.Counter("/".join(x.split("/")[:-1]) for x in v)
    print("ODD",k,len(v)); 
    for a,b in sorted(d.items())[:400]: print("    ",b,a)
PY
