from r3c import *
def build_final():
    rows=pickle.load(open(B+'/reconcile/all471.pkl','rb'))
    F={}  # key -> dict(home,hfile,src,name,file)
    rt=list(csv.reader(open(B+'/rules.tsv',encoding='utf8'),delimiter='\t'))[1:]
    for r in rt:
        F[(r[0],r[1])]=dict(type=r[0],id=r[1],name=r[2],home=r[4],hfile=r[5],src='rule',file='rules',conf='rule',reason=r[3])
    for r in rows:
        F[(r['type'],r['id'])]=dict(r,src='answer')
    for fn in ('overrides.tsv','overrides2.tsv'):
        for i,l in enumerate(open(B+'/reconcile/'+fn,encoding='utf8').read().split('\n')):
            if i==0 or not l.strip(): continue
            p=l.split('\t'); k=(p[0],p[1])
            if k in F: F[k]['home']=p[4]; F[k]['hfile']=p[5]; F[k]['src']='ovr'
    return F
