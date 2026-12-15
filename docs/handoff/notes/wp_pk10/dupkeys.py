import os, sys, re, collections
root=sys.argv[1]
hdr=re.compile(r'^\[([^\]]+)\]\s*$')
seen=set(); out=collections.Counter(); ex={}
for w in ["osrs1","osrs243","torirs","torirs_extras"]:
    pk=os.path.join(root,"pack",w)
    rev = "osrs1" if w=="osrs1" else "osrs243"
    for f in os.listdir(pk):
        if not f.endswith(".packsources") or f.startswith(("script.","spawn.")): continue
        for line in open(os.path.join(pk,f)):
            p=line.strip()
            if not p or p.startswith(("//",";","#")) or p in seen: continue
            seen.add(p)
            revfile = p.startswith(f"server/scripts/{rev}/")
            name=None; keys=collections.Counter(); lines=[]
            def flush():
                if name is None: return
                c=collections.Counter(lines)
                for (k,v),n in c.items():
                    if n>1: out[("identical-line", revfile, k)]+=1; ex.setdefault(("identical-line",revfile,k),(p,name,v))
                pk_=collections.Counter((k, v.split(',')[0] if k in('param','server_param') else None) for k,v in lines)
                for (k,s),n in pk_.items():
                    if n>1 and s is not None and len(set(v for kk,v in lines if kk==k and v.split(',')[0]==s))>1:
                        out[("param-subkey-differs",revfile,k)]+=1; ex.setdefault(("param-subkey-differs",revfile,k),(p,name,s))
            for l in open(os.path.join(root,p),encoding='utf-8',errors='replace'):
                m=hdr.match(l)
                if m: flush(); name=m.group(1); lines=[]; continue
                s=l.split('//')[0].strip()
                if '=' in s and name: k,v=s.split('=',1); lines.append((k.strip(),v.strip()))
            flush()
for k,n in sorted(out.items(), key=lambda x:-x[1]): print(n,k,ex[k])
