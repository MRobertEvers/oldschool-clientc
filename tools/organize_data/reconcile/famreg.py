import sys
from common import *
pat=re.compile(sys.argv[1]); skip=set(sys.argv[2].split(',')) if len(sys.argv)>2 else set()
c=collections.Counter(); ex=[]
for l in open(B+'/descriptors.jsonl',encoding='utf8'):
    j=json.loads(l)
    if pat.search(j['n']):
        c[j['t']]+=1
        if j['t'] not in skip:
            ex.append(j)
print(c)
for j in ex[:60]:
    print(j['t'],j['n'],json.dumps({k:v for k,v in j.items() if k in('refs','used_by','scripts','hints','table','text')})[:260])
