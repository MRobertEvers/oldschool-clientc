from r3c import *
import pickle
st=pickle.load(open('state3.pkl','rb')); CUR=st['CUR']; A=st['A']; RUL=st['RUL']
F=pickle.load(open('F0.pkl','rb'))
def fin(k):
    if k in CUR: return CUR[k][0]
    return F[k]['home']
for R in RUL:
    pat=re.compile(R['pat']); kn=re.compile(R['keepnames']) if R['keepnames'] else None
    c=collections.Counter(); ex={}
    for k,v in F.items():
        if pat.search(v['name']) and (not R['types'] or k[0] in R['types']):
            if kn and kn.search(v['name']): continue
            h=fin(k)
            if R['only'] and h not in R['only'] and h!=R['home']: continue
            if h!=R['home'] and h not in R['keep']:
                c[(h,'A' if k in A else v['src'])]+=1; ex.setdefault(h,v['name'])
    print(R['rid'],R['home'],dict(c.most_common(6)),list(ex.items())[:3])
