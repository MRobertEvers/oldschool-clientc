import csv
from common import *
a=load_answers()
tax=open(B+'/taxonomy.md',encoding='utf8').read()
rows=set(re.findall(r'^\| ([^ |]+) \|',tax,re.M))
v,props=valid_folders()
decl={}
for l in open(B+'/answers/_folders.tsv',encoding='utf8'):
    p=l.rstrip('\n').split('\t')
    if p[0]!='folder': decl[p[0]]=(p[1] if len(p)>1 else '',p[2] if len(p)>2 else '')
ov=list(csv.reader(open('overrides.tsv',encoding='utf8'),delimiter='\t'))[1:]
final=collections.Counter(r['home'] for r in a)
for t,i,n,old,new,f,why in ov:
    final[old]-=1; final[new]+=1
ALIAS_NEW={'quests/quest_ruffsituation':['quests/quest_dogq (0028)'],'quests/quest_crabquest':['quests/quest_crab (0028), renamed after dbrow quest_crabquest'],
 'minigames/minigame_puropuro':['quests/quest_impetuousimpulses (0009), moved: Puro-Puro minigame, not a quest']}
DESC={
 'quests/quest_ruffsituation':'A Ruff Situation quest (dogs, Talia, the shelter): merges quests/quest_dogq; dbrow quest_ruffsituation names it.',
 'quests/quest_crabquest':'Crab quest (crab_ cutscene crabs, flotsam): was proposed as quests/quest_crab; dbrow quest_crabquest names it.',
 'quests/quest_bloodmoonrises':'The Blood Moon Rises: all myq6_ records (cast, cutscene copies, Vampyrium and Castle Drakan fight); dbrow quest_bloodmoonrises.',
 'quests/quest_graveyard':'The Graveyard quest: graveyard_ echo guards, Raeun and the chained sailors (raeun_*), feast cutscene.',
}
out=['folder\twhat it is\trecords\tmerges / proposals']
allf=set(decl)|set(props)|set(ALIAS_NEW)|{h for h in final if h not in rows and h!='stay' and final[h]>0}
MERGED={'minigames/game_trail','areas/area_dungeon','quests/quest_dogq','quests/quest_crab','quests/quest_impetuousimpulses','areas/karamja','bosses/boss_skotizo','areas/area_heroes_guild'}
for f in sorted(allf):
    if f in rows or f in MERGED: continue
    what=DESC.get(f) or (props[f][0][1] if f in props else decl.get(f,('',''))[0] or decl.get(f,('',''))[1])
    mg=[]
    if f in props: mg+= ['proposal %s'%x for x,_ in props[f]]
    if f in decl: mg.append('_folders.tsv (%s)'%decl[f][0][:40])
    mg+=ALIAS_NEW.get(f,[])
    n=final.get(f,0)
    note=''
    if n==0: note=' [unused after reconcile]'
    out.append('\t'.join([f,what,str(n),'; '.join(mg)+note]))
# merged-away folders
for f,t in [('minigames/game_trail','trail'),('areas/area_dungeon','areas/taverly/dungeon'),('quests/quest_dogq','quests/quest_ruffsituation'),('quests/quest_crab','quests/quest_crabquest'),('quests/quest_impetuousimpulses','minigames/minigame_puropuro'),('areas/karamja','areas/area_karamja (taxonomy lists both)'),('bosses/boss_skotizo','minigames/minigame_skotizo (existing twin)'),('areas/area_heroes_guild','areas/heroes_guild (existing)')]:
    out.append('\t'.join([f,'MERGED AWAY into '+t,'0','do not create']))
open('folders.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print(len(out))
