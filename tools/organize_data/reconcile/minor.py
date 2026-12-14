import sys
from common import *
a=load_answers()
sc=json.load(open(B+'/stem_conflicts.json'))
want=sys.argv[1:] or list(sc)
def sh(h): return h.replace('areas/area_','A/').replace('areas/','a/').replace('quests/quest_','Q/').replace('minigames/minigame_','M/')
for s in want:
    rs=[r for r in a if r['name'].split('_')[0]==s]
    c=collections.Counter(r['home'] for r in rs)
    print('==',s,len(rs),{sh(k):v for k,v in c.most_common()})
    for h,n in c.most_common()[1:] if len(c)>1 else []:
        names=[r['name'] for r in rs if r['home']==h]
        print('   ',sh(h),n,':',' '.join(names[:9]))
