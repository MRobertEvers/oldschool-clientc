import csv
from common import *
a=load_answers(); st=pickle.load(open('state.pkl','rb'))
rows=list(csv.reader(open('overrides.tsv',encoding='utf8'),delimiter='\t'))[1:]
amap={(r['type'],r['id']):r for r in a}
seen=set(); bad=0
v,props=valid_folders()
fold=set()
for l in open('folders.tsv',encoding='utf8') if os.path.exists('folders.tsv') else []:
    fold.add(l.split('\t')[0])
final={k:(r['home'],r['hfile']) for k,r in amap.items()}
for t,i,n,old,new,f,why in rows:
    k=(t,i)
    assert k in amap,k
    assert k not in seen,('dup',k); seen.add(k)
    assert amap[k]['home']==old and amap[k]['name']==n,('old mismatch',k,old,amap[k]['home'])
    if new!='stay' and new not in v and new not in fold: print('NOT VALID',new); bad+=1
    final[k]=(new,f)
print('overrides',len(rows),'bad',bad)
# split check
for R in st['RULES']:
    pat=re.compile(R['pattern']); ex=re.compile(R['exclude']) if R['exclude'] else None
    c=collections.Counter()
    for k,r in amap.items():
        if pat.search(r['name']) and not (ex and ex.search(r['name'])) and (not R['types'] or r['type'] in R['types']):
            if R['only_from'] and r['home'] not in R['only_from'] and final[k][0]==r['home']: continue
            c[final[k][0]]+=1
    off={h:n for h,n in c.items() if h!=R['home']}
    if off: print(R['rid'],R['pattern'][:30],'still elsewhere:',off)
