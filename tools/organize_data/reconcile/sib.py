import sys
from common import *
pat=re.compile(sys.argv[1]); mx=int(sys.argv[2]) if len(sys.argv)>2 else 12
n=0; fold=collections.Counter()
for l in open(B+'/descriptors.jsonl',encoding='utf8'):
    m=re.search(r'"n":"([^"]*)"',l)
    if m and pat.search(m.group(1)):
        j=json.loads(l); n+=1
        tags=[u.split('@')[1] for u in j.get('used_by',[])+j.get('refs',[]) if '@' in u]
        sc=[x.rsplit(':',1)[0] for x in j.get('scripts',[])]
        ar=[x.split('@')[1].split('(')[0] for x in j.get('placed',[]) if '@' in x]
        for x in set(tags+sc): fold[x]+=1
        if n<=mx: print(j['t'],j['n'],'|',tags[:3],sc[:3],ar[:2],[h for h in j.get('hints',[]) if h.startswith(('single','follows','stem'))][:2])
print(n,fold.most_common(8))
