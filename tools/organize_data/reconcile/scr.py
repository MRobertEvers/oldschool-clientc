import sys
from common import *
a=load_answers();Bt=pickle.load(open('Bt.pkl','rb'))
pat=re.compile(sys.argv[1])
rs=[r for r in a if pat.search(r['name'])]
g=collections.defaultdict(collections.Counter)
for r in rs:
    j=Bt[(r['type'],r['id'])]
    key=sys.argv[2] if len(sys.argv)>2 else 'home'
    for s in j.get('scripts',[]):
        f=s.rsplit(':',1)[0]; g[r['name'].split('_')[0]+'|'+r['home']][f]+=1
for k,c in sorted(g.items()): print(k,c.most_common(6))
