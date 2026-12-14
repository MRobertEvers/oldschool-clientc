from final import *
F=pickle.load(open('F0.pkl','rb')); D=pickle.load(open('Dc.pkl','rb'))
name2key={}
for k,v in F.items(): name2key[(k[0],v['name'])]=k
# modal file per (home,type) across rules+answers
modal=collections.defaultdict(collections.Counter)
for k,v in F.items():
    if v['home']!='stay': modal[(v['home'],k[0])][v['hfile']]+=1
def file_for(home,typ):
    c=modal.get((home,typ))
    if c: return c.most_common(1)[0][0]
    t=home.split('/')[-1]; t=re.sub(r'^(area_|minigame_|game_|quest_|boss_|skill_)','',t)
    return 'configs/%s.%s'%(t,typ)
def parse_ub(u):
    m=re.match(r'(\w+) ([^@ ]+)(?:@(\S+))?$',u)
    return (m.group(1),m.group(2),m.group(3)) if m else None
DER=re.compile(r'^(cert_|placeholder_)')
def home_of(typ,name,tag,CH):
    k=name2key.get((typ,name))
    if k:
        v=CH.get(k) or F[k]
        return v['home'],v['hfile'],k
    if tag: return tag,None,None
    return None,None,None
def r1(CH):
    out={}; stats=collections.Counter()
    for k,v in F.items():
        if k[0]!='obj': continue
        n=v['name']; d=D.get(k)
        if not d: continue
        ub=[parse_ub(u) for u in d[1]]
        objs=[(x[1],x[2]) for x in ub if x and x[0]=='obj']
        kind=None
        if n.startswith('cert_'): kind='cert'
        elif n.startswith('placeholder_'): kind='placeholder'
        else:
            if len(d[1])==1 and len(objs)==1 and not d[4]:
                b=objs[0][0]
                if re.match(r'^%s_?\d+$'%re.escape(b),n) or n==b+'s': kind='stack'
        if not kind: continue
        stats['derived_'+kind]+=1
        cands=[o for o in objs if not DER.match(o[0])]
        if not cands: stats['nobase_'+kind]+=1; continue
        want=n.split('_',1)[1] if kind!='stack' else None
        if len(set(c[0] for c in cands))>1:
            m=[c for c in cands if c[0]==want]
            if not m: stats['ambiguous_'+kind]+=1; continue
            cands=m
        b,tag=cands[0]
        bh,bf,bk=home_of('obj',b,tag,CH)
        if bh is None: stats['unresolved_'+kind]+=1; continue
        if bk and F[bk]['src']=='answer' and False: pass
        if bh=='stay': nf='-'
        else: nf=bf if bf else file_for(bh,'obj')
        out[k]=(bh,nf,'R1 %s follows base %s'%(kind,b),kind)
    return out,stats
if __name__=='__main__':
    out,stats=r1({})
    print(stats)
    ch=collections.Counter(); 
    for k,(h,f,w,kind) in out.items():
        v=F[k]
        if v['src']!='answer' or int(v['file'])<51: ch['not_ours_'+v['src']]+=1; continue
        if v['home']!=h or v['hfile']!=f: ch['change_'+kind]+=1
        else: ch['same_'+kind]+=1
    print(ch)
