import sys
from common import *
a=load_answers();Bt=pickle.load(open('Bt.pkl','rb'))
pat=re.compile(sys.argv[1]); homef=sys.argv[2] if len(sys.argv)>2 else None
for r in a:
    if pat.search(r['name']) and (not homef or re.search(homef,r['home'])):
        j=Bt[(r['type'],r['id'])]
        extra={k:j[k] for k in ('refs','used_by','scripts','hints','placed','lostcity') if k in j}
        print(r['file'],r['type'],r['name'],'|',r['home'],r['conf'],'|',r['reason'],'|',json.dumps(extra)[:300])
