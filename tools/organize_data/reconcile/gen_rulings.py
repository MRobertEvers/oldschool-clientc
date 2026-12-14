import csv
from common import *
a=load_answers(); st=pickle.load(open('state.pkl','rb'))
ov=list(csv.reader(open('overrides.tsv',encoding='utf8'),delimiter='\t'))[1:]
amap={(r['type'],r['id']):r for r in a}
H=['pattern','home_folder','home_file','records_moved','evidence','certainty','policy']
out=['\t'.join(H)]
def modalfile(rows):
    c=collections.Counter(r[5] for r in rows if r[0]=='npc')
    return c.most_common(1)[0][0] if c else (collections.Counter(r[5] for r in rows).most_common(1)[0][0] if rows else '-')
for R in st['RULES']:
    rows=[r for r in ov if (' %s '%R['rid']) in r[6]]
    out.append('\t'.join([R['pattern'],R['home'],modalfile(rows),str(len(rows)),R['evidence'],R['cert'],R['policy']]))
def add(p,h,f,n,e,c,pol): out.append('\t'.join([p,h,f,str(n),e,c,pol]))
p0=[r for r in ov if r[6].startswith('P0')]
add('LostCity name-match counterpart (hint lostcity_home, match "name:")','LostCity home translated by folder_map.tsv','per record',len(p0),'descriptors hint lostcity_home from an internal-name match; 469 more already agreed','data','P0')
for f,t,e,c in [
 ('folder minigames/game_trail','trail','`trail` already in taxonomy.md; LostCity game_trail was only declared','majority'),
 ('folder quests/quest_dogq','quests/quest_ruffsituation','dbrow quest_ruffsituation names dogq_talia','data'),
 ('folder quests/quest_crab','quests/quest_crabquest','dbrow quest_crabquest names crab_bottle_multi','data'),
 ('folder quests/quest_impetuousimpulses','minigames/minigame_puropuro','scripts minigames/minigame_puropuro reference ii_*; no quest dbrow exists','data'),
 ('folder areas/karamja','areas/area_karamja','taxonomy: same place, use area_ spelling','data'),
 ('folder bosses/boss_skotizo','minigames/minigame_skotizo','existing twin; holds the 12 cata_ records','majority')]:
    n=sum(1 for r in ov if r[6].startswith(('P1 twin folders: '+f.split()[1],'P1 misnamed folder: '+f.split()[1],'P1 spelling: '+f.split()[1])))
    add(f,t,'(modal file of target)',n,e,c,'P1')
add('npc in shop/port_sarim, shop/catherby, shop/falador, shop/entrana, shop/dwarven_mine','areas/<town> (area_catherby, area_falador, port_sarim, entrana, area_dwarven_mines)','area modal npc file',sum(1 for r in ov if r[6].startswith('P4 shop')),'LostCity shop/<town> folder names the town; area home beats shop folder','data','P4')
add('gemstone_crab.npc / trader_stan.npc / mourner.npc / quetzal_transport.npc holding unrelated records','same folder','configs/<folder>.npc',sum(1 for r in ov if r[6].startswith('P6')),'file named for another family','majority','P6')
for p,h,e,c in [
 (r'^myq3_|^sang_myq3_|^myreque_pt3_','quests/quest_darknessofhallowvale','84 records all agree; myq3 follows data-tied myq4=tasteofhope, myq5=sinsofthefather (myq4_garth, myq5_veliaf_slepe)','majority'),
 (r'^myq4_','quests/quest_tasteofhope','dbrow quest_tasteofhope names myq4_garth','data'),
 (r'^myq5_','quests/quest_sinsofthefather','dbrow quest_sinsofthefather names myq5_veliaf_slepe','data'),
 (r'^kourend_ (sub-stems)','areas/kingstown | area_kourend_underground | area_shayzien','kept: guard/protester/royal people vs underground monsters vs zombies are different content','majority'),
 (r'^port_roberts_ / ^port_task_master_','areas/area_port_roberts | sailing','kept: town people vs sailing port task masters','majority'),
 (r'^fossil_ (sub-stems)','area_fossil_island | minigame_volcanic_mine','kept: lavabeast and mining boulders are the Volcanic Mine','majority'),
 (r'^wild_cave_* / ^wildy_*','minigame_wildyslayer | minigame_revcaves | wilderness | ferox | skill_agility','kept: monster sets differ (slayer cave vs revenant caves), wildy_hub = Ferox, agility skeletons = agility','majority'),
 (r'^varlamore_ (sub-stems)','area_varlamore | skill_thieving | skill_agility | area_neypotzli','kept: thieving house and wyrm agility are skill things; wyrm_dark/light placed in Neypotzli','majority'),
 (r'^deadman_nigel_regular, contact_banker_deadman','varrock | minigame_deadman','kept: followed organised twin deadman_nigel_varrock; deadman bankers used by deadman_banker_*','majority'),
]:
    n=sum(len(1 for _ in [])) if False else 0
    add(p,h,'-',0,e,c,'P1 (no change)')
open('stem_rulings.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print(len(out))
