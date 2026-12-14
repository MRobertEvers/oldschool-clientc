import sys
from final import *
F=pickle.load(open(B+'/reconcile/F0.pkl','rb')); D=pickle.load(open(B+'/reconcile/Dc.pkl','rb'))
def areas(k):
    c=collections.Counter(); unk=0
    for x in D[k][3] if k in D else []:
        m=re.match(r'(\d+_\d+):(\d+)(?:@([^(]*))?',x)
        if m:
            if m.group(3): c[m.group(3)]+=int(m.group(2))
            else: unk+=int(m.group(2))
    return c,unk
def fam(pat):
    p=re.compile(pat); tot=collections.Counter(); unk=0; n=0; homes=collections.Counter()
    for k,v in F.items():
        if k[0]=='loc' and p.search(v['name']):
            c,u=areas(k); tot+=c; unk+=u; n+=1; homes[v['home']]+=1
    s=sum(tot.values())
    print(pat,'locs',n,'areas',len(tot),'known',s,'unk',unk,[(a,x,'%d%%'%(100*x/s)) for a,x in tot.most_common(5)],dict(homes.most_common(4)))
for a in sys.argv[1:]: fam(a)
