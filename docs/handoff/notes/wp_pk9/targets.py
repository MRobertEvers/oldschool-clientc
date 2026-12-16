import re,sys,subprocess,os
P=sys.argv[1]
mks=subprocess.check_output(["git","ls-files"]).decode().split("\n")
mks=[m for m in mks if re.search(r"(^|/)(makefile|Makefile)$|\.mk$",m)]
rows=[l.rstrip("\n").split("\t") for l in open(P+"/usage.txt")]
tools=[r[0] for r in rows if r[1]!="MK:"]
for t in tools:
    b=os.path.basename(t)
    hits=[]
    for m in mks:
        try: lines=open(m,encoding="utf-8",errors="replace").read().split("\n")
        except: continue
        tgt=None
        for i,l in enumerate(lines):
            mm=re.match(r"^([A-Za-z0-9_.%/$()-][^:=\s]*)\s*:(?!=)",l)
            if mm and not l.startswith("\t"): tgt=mm.group(1)
            if b in l and l.startswith("\t"):
                hits.append("%s:%s"%(os.path.basename(m),tgt))
            elif b in l and not l.startswith("\t") and not l.startswith("#"):
                hits.append("%s:var-line%d"%(os.path.basename(m),i+1))
    print(t+"\t"+" ".join(sorted(set(hits))))
