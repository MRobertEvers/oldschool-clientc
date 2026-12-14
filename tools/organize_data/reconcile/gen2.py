import csv
from common import *
allr=pickle.load(open('all51.pkl','rb'))
rows,R2=pickle.load(open('r2.pkl','rb'))
c=collections.Counter(r['home'] for r in allr)
SP=[('areas/varrock','areas/area_varrock'),('areas/lumbridge','areas/area_lumbridge'),('areas/draynor','areas/area_draynor'),('areas/port_sarim','areas/area_port_sarim'),
('areas/rimmington','areas/area_rimmington'),('areas/barbarian_village','areas/area_barbarian_village'),('areas/heroes_guild','areas/area_heroes_guild'),('areas/edgeville','areas/area_edgeville'),
('areas/entrana','areas/area_entrana'),('areas/monastery','areas/area_monastery'),('areas/karamja','areas/area_karamja'),('areas/taverly/dungeon','areas/area_dungeon'),
('areas/alkharid','areas/area_alkharid'),('areas/ardougne_east','areas/area_ardougne_east'),('areas/wilderness','areas/area_wilderness'),('areas/wizard_tower','areas/area_wizard_tower'),
('trail','minigames/game_trail'),('minigames/minigame_barbassault','minigames/minigame_barbarianassault'),('quests/quest_dogq','quests/quest_ruffsituation'),('quests/quest_crab','quests/quest_crabquest'),
('quests/quest_impetuousimpulses','minigames/minigame_puropuro'),('bosses/boss_skotizo','minigames/minigame_skotizo'),('quests/quest_piratetreasure','quests/quest_piratestreasure')]
out=['spelling_used\tcanonical_folder\trecords_0000_0050\tnote']
note={'trail':'taxonomy.md merged line: trail -> minigames/game_trail (reverses round 1)','areas/taverly/dungeon':'LostCity areas/area_taverly/dungeon; folder_map gives areas/area_dungeon (reverses round 1 alias)',
'areas/karamja':'taxonomy SAME PLACE list','quests/quest_piratetreasure':'renamed by round 2 to follow dbrow quest_piratestreasure'}
for s,t in SP:
    out.append('\t'.join([s,t,str(c.get(s,0)),note.get(s,'')]))
open('area_spellings.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print(*out,sep='\n')
