import sys
from common import *
a=load_answers()
sc=json.load(open(B+'/stem_conflicts.json'))
want=sys.argv[1:] or list(sc)
def sub(n,k):
    p=n.split('_'); return '_'.join(p[:k])
for s in want:
    rs=[r for r in a if r['name'].split('_')[0]==s]
    print('==',s,len(rs),dict(collections.Counter(r['home'] for r in rs)))
    g=collections.defaultdict(collections.Counter)
    for r in rs: g[sub(r['name'],2)][r['home'].replace('areas/','A/').replace('quests/quest_','Q/').replace('minigames/minigame_','M/')]+=1
    items=sorted(g.items())
    # compress: show groups; mixed groups first
    mixed=[(k,c) for k,c in items if len(c)>1]
    print(' mixed:',[(k,dict(c)) for k,c in mixed][:40])
    pure=collections.defaultdict(list)
    for k,c in items:
        if len(c)==1: pure[list(c)[0]].append(k+('' if sum(c.values())==1 else '*%d'%sum(c.values())))
    for h,ks in pure.items(): print('  ',h,':',' '.join(ks)[:700])
