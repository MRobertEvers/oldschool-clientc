import sys,json
from common import *
# usage: grepd.py regex [maxprint] [types]
pat=re.compile(sys.argv[1]); mx=int(sys.argv[2]) if len(sys.argv)>2 else 30
types=sys.argv[3].split(',') if len(sys.argv)>3 else None
n=0
for l in open(B+'/descriptors.jsonl',encoding='utf8'):
    if pat.search(l):
        j=json.loads(l)
        if types and j['t'] not in types: continue
        n+=1
        if n<=mx: print(l[:600].rstrip())
print('total',n)
