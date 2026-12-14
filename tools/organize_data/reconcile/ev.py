import sys
from common import *
rows,R2=pickle.load(open('r2.pkl','rb'))
st=[r for r in rows if r['home']=='stay']
fin={}
for i,l in enumerate(open(B+'/final_npc.tsv',encoding='utf8')):
    p=l.rstrip('\n').split('\t')
    if i: fin[p[2]]=p[3]
stems=set()
def stemkey(n):
    return n.split('_')[0] if not re.match(r'^(crown|island|brittle|toms|magictraining)',n) else '_'.join(n.split('_')[:2])
want={}
for r in st: want.setdefault(stemkey(r['name']),[]).append(r)
res={s:dict(types=collections.Counter(),tags=collections.Counter(),scr=collections.Counter(),area=collections.Counter(),npc=collections.Counter(),ex=[]) for s in want}
pats={s:re.compile(r'^'+re.escape(s)+r'(_|\d|$)') for s in want}
for l in open(B+'/descriptors.jsonl',encoding='utf8'):
    j=None
    for s,p in pats.items():
        pass
    # fast prefilter
    m=re.search(r'"n":"([^"]*)"',l)
    if not m: continue
    n=m.group(1)
    s=stemkey(n)
    if s not in want: continue
    if not pats[s].match(n): continue
    j=json.loads(l); d=res[s]
    d['types'][j['t']]+=1
    for u in j.get('used_by',[])+j.get('refs',[]):
        if '@' in u: d['tags'][u.split('@')[1]]+=1
        else:
            mm=re.match(r'(\w+) (\S+)',u)
            if mm and mm.group(1)=='dbrow': d['tags'][u]+=1
    for x in j.get('scripts',[]): d['scr'][x.rsplit(':',1)[0]]+=1
    for x in j.get('placed',[]):
        if '@' in x: d['area'][x.split('@')[1].split('(')[0]]+=1
    if j['t']=='npc' and n in fin: d['npc'][fin[n]]+=1
    for h in j.get('hints',[]):
        if h.startswith(('stem_table','single_script','follows','ruling')): d['tags'][h]+=1
for s,d in sorted(res.items(),key=lambda x:-len(want[x[0]])):
    print('##',s,len(want[s]),'types',dict(d['types']),'| tags',dict(d['tags'].most_common(5)),'| scr',dict(d['scr'].most_common(4)),'| area',dict(d['area'].most_common(4)),'| npc',dict(d['npc'].most_common(3)))
