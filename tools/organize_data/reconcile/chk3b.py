from r3c import *
import pickle
rows=pickle.load(open('all471.pkl','rb')); amap={(r['type'],r['id']):r for r in rows}
tax=open(B+'/taxonomy.md',encoding='utf8').read()
t=set(re.findall(r'^\| ([^ |]+) \|',tax,re.M))
decl=set(l.split('\t')[0] for l in open(B+'/answers/_folders.tsv',encoding='utf8'))
fo=set()
for fn in ('folders.tsv','folders2.tsv','folders3.tsv'):
    for l in open(fn,encoding='utf8'): fo.add(l.split('\t')[0])
sp=set(l.split('\t')[0] for l in open('area_spellings.tsv',encoding='utf8'))|set(l.split('\t')[1] for l in open('area_spellings.tsv',encoding='utf8'))
valid=t|decl|fo|{'stay','general'}
ov=list(csv.reader(open('overrides3.tsv',encoding='utf8'),delimiter='\t'))[1:]
seen=set(); bad=collections.Counter()
for ty,i,n,old,new,f,why in ov:
    k=(ty,i); r=amap.get(k)
    if not r: bad['missing']+=1; continue
    if int(r['file'])<51: bad['round1/2 record']+=1
    if r['name']!=n or r['home']!=old: bad['old mismatch']+=1
    if k in seen: bad['dup']+=1
    seen.add(k)
    if new not in valid and new not in sp: bad['invalid home '+new]+=1
    if new=='stay' and f!='-': bad['stay file']+=1
    if new!='stay' and f=='-': bad['nofile']+=1
print('overrides',len(ov),'problems',dict(bad))
