import sys
from common import *
a=load_answers();Bt=pickle.load(open('Bt.pkl','rb'))
pat=re.compile(sys.argv[1]); mx=int(sys.argv[2]) if len(sys.argv)>2 else 15
rs=[r for r in a if pat.search(r['name'])]
print(len(rs),collections.Counter(r['home'] for r in rs).most_common())
refs=collections.Counter()
for r in rs:
    j=Bt[(r['type'],r['id'])]
    for k in ('refs','used_by','scripts'):
        for x in j.get(k,[]) if isinstance(j.get(k),list) else []: refs[(k,x)]+=1
print(refs.most_common(mx*2))
