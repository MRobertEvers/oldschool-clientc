import sys, re, os
root=sys.argv[1]
def block(path, name):
    out=[]; on=False
    for l in open(os.path.join(root,path)):
        if re.match(r'^\[.*\]\s*$', l):
            if on: break
            on = l.strip()=='['+name+']'
        if on: out.append(l.rstrip('\n'))
    return out
cases=[l.split() for l in open(sys.argv[2]) if l.strip()]
for c in cases:
    name=c[0]
    for p in c[1:]:
        b=block(p,name)
        print(f"--- {p} ({len(b)} lines)")
        for x in b[:int(os.environ.get('N','14'))]: print("   ", x[:150])
