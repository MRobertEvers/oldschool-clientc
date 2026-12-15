import sys
from final import *
F=pickle.load(open(B+'/reconcile/F0.pkl','rb'))
def dist(pat,mx=7):
    p=re.compile(pat); g=collections.defaultdict(collections.Counter); ex=collections.defaultdict(list)
    for k,v in F.items():
        if p.search(v['name']):
            g[v['home']][k[0]]+=1
            if len(ex[v['home']])<3: ex[v['home']].append(v['name'])
    print('==',pat,sum(sum(c.values()) for c in g.values()))
    for h,c in sorted(g.items(),key=lambda x:-sum(x[1].values()))[:mx]: print('   ',h,dict(c),ex[h])
for a in sys.argv[1:]: dist(a)
