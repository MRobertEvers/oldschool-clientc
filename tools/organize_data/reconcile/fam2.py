import sys
from common import *
rows,R2=pickle.load(open('r2.pkl','rb'))
pat=re.compile(sys.argv[1])
for fkey in [sys.argv[2]] if len(sys.argv)>2 else ['']:
    pass
g=collections.defaultdict(lambda:[collections.Counter(),collections.Counter(),0,[]])
for r in rows:
    if r['type']=='loc' and pat.search(r['name']):
        k=re.match(sys.argv[2] if len(sys.argv)>2 else r'^[a-z]+\d*',r['name']).group(0)
        d=g[k]; d[1][r['home']]+=1; d[2]+=1
        for x in R2[('loc',r['id'])].get('placed',[]):
            m=re.match(r'(\d+_\d+):(\d+)(?:@([^(]*))?',x)
            if m: d[0][m.group(3) or 'unk']+=int(m.group(2))
for k,d in sorted(g.items()): print(k,d[2],dict(d[1]),'| placed',dict(d[0].most_common(6)))
