import sys,csv
src=open('build3.py').read()
pre=src.split('# ------------------------------------------------------------------ write overrides3')[0]
ns={}
exec(compile(pre,'b3','exec'),ns)
CUR=ns['CUR'];A=ns['A'];F=ns['F'];CHAIN=ns['CHAIN'];RUL=ns['RUL'];SPELL=ns['SPELL'];MERGEALIAS=ns['MERGEALIAS'];MERGE=ns['MERGE'];decided1=ns['decided1'];stats1=ns['stats1'];stats2=ns['stats2']
B=ns['B'];re=ns['re'];collections=ns['collections'];pickle=ns['pickle'];os=ns['os']
# --- R1 stats
dA=[k for k in decided1 if k in A]
chg1=sum(1 for k in dA if any(l.startswith('R1') for l in CHAIN.get(k,[])))
print('R1 decided total',len(decided1),'in answers 0051+',len(dA),'answers changed',chg1)
# --- folders3
tax=open(B+'/taxonomy.md',encoding='utf8').read()
rows=set(re.findall(r'^\| ([^ |]+) \|',tax,re.M))
decl={}
for l in open(B+'/answers/_folders.tsv',encoding='utf8'):
    p=l.rstrip('\n').split('\t'); decl[p[0]]=p
f1=set(l.split('\t')[0] for l in open('folders.tsv',encoding='utf8')); f2=set(l.split('\t')[0] for l in open('folders2.tsv',encoding='utf8'))
props=collections.defaultdict(list)
import glob
for f in sorted(glob.glob(B+'/answers/*.proposals.tsv')):
    n=os.path.basename(f)[:4]
    for i,l in enumerate(open(f,encoding='utf8').read().split('\n')):
        p=l.split('\t')
        if i and p[0] and int(n)>=51: props[p[0]].append((n,p[1] if len(p)>1 else ''))
valid=rows|set(decl)|f1|f2|{'stay','general'}
final=collections.Counter(h for h,f in CUR.values())
orig=collections.Counter(v['home'] for v in A.values())
out=['folder\twhat it is\trecords_final_0051_0471\tmerges / proposals\tstatus']
NEW=sorted(h for h in set(final)|set(orig)|set(props) if h not in valid and h!='stay')
DESC={'areas/area_deaths_office':'Death\'s Office (death_office_*, death_coffer_access, deaths_mirror): LostCity has no folder; kept as an area',
 'areas/area_grimstone':'Grimstone mine and cave (grimstone_*)','areas/area_sunbleak_island':'Sunbleak Island cave scenery (sunbleak_*)',
 'bosses/boss_amoxliatl':'Amoxliatl boss (amoxliatl_*): items, locs, pet','bosses/boss_gryphon':'Gryphon boss (gryphon_*)',
 'macro_events':'LostCity macro events folder (folder_map: declared new); the per-event macro_* folders already exist, so only 41 loose records use it',
 'macro_gravedigger':'Gravedigger random event (macro_digger_*, gravedigger_*); follows the macro_<event> convention',
 'minigames/minigame_adventurepaths':'Adventure Paths minigame (adventurepath_*, adventurers_*); merges minigame_adventurepath',
 'minigames/minigame_bingo':'Bingo event (bingo_*)','minigames/minigame_speedrunning':'Speedrunning trophies and points (speedrun_*)',
 'minigames/minigame_tai_bwo_wannai_cleanup':'Tai Bwo Wannai Cleanup minigame (tbw_*); merges quests/quest_taibwowannaicleanup',
 'minigames/minigame_tithe_farm':'Tithe Farm minigame; merges minigame_tithefarm','minigames/minigame_trouble_brewing':'Trouble Brewing minigame (brew_*); merges minigame_troublebrewing',
 'quests/quest_anl':'unnamed quest with the content code anl_ (cabbage, potions, bandit cactus): name unknown, kept under its code',
 'quests/quest_barbariantraining':'Barbarian Training (brut_* items; dbrow miniquest_barbariantraining names brut_otto)',
 'quests/quest_shellofafriend':'Shell of a Friend (snailquest_*); named from dbrow quest_shellofafriend; replaces proposal quest_snailquest',
 'quests/quest_shieldofarrav':'Shield of Arrav (qip_soa_*); dbrow quest_shieldofarrav','quests/quest_touristtrap':'Tourist Trap (tourtrap_*, th* items); dbrow quest_touristtrap',
 'transport_fairyrings':'Fairy ring map elements (mapelement_962..)','holidayevents/xmas2004':'LostCity holidayevents/xmas2004 (folder_map: declared new)',
 'quests/quest_observatory':'MERGED AWAY into quests/quest_itgronigen (LostCity name)','quests/quest_digsite':'MERGED AWAY into quests/quest_itexam (LostCity name)',
 'areas/area_varrock':'spelling only: see area_spellings.tsv','areas/area_draynor':'spelling only: see area_spellings.tsv','areas/area_lumbridge':'spelling only','areas/area_monastery':'spelling only','areas/area_port_sarim':'spelling only'}
for h in NEW:
    st='new'
    if h in MERGEALIAS: st='merged away into '+MERGEALIAS[h]
    elif h in SPELL: st='spelling of '+SPELL[h]
    mg=['proposal %s'%x for x,_ in props.get(h,[])]
    what=DESC.get(h) or (props[h][0][1] if h in props else '')
    out.append('\t'.join([h,what,str(final.get(h,0)),'; '.join(mg),st]))
open('folders3.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print('folders3',len(out)-1)
# --- area_spellings.tsv (extends round 2's)
import csv as _c
prev=[l.rstrip('\n').split('\t') for l in open('area_spellings.tsv',encoding='utf8')][1:]
raw=collections.Counter()
for r in pickle.load(open('all471.pkl','rb')): raw[r['home']]+=1
for k,v in F.items():
    if v['src']=='rule': raw[v['home']]+=1
rowsS={}
for s,t,n,note in [(p[0],p[1],p[2],p[3] if len(p)>3 else '') for p in prev]: rowsS[s]=(t,note)
for s,t in list(SPELL.items())+list(MERGEALIAS.items()):
    rowsS.setdefault(s,(t,''))
for s,t in MERGEALIAS.items():
    rowsS[s]=(t, 'folder merged in round 3' if s in MERGE else rowsS.get(s,('', ''))[1])
rowsS['areas/area_dorgeshkaan']=('areas/dorgeshkaan','square table hint spelling; LostCity has no such area, taxonomy keeps areas/dorgeshkaan')
rowsS['areas/area_taverly/dungeon']=('areas/area_dungeon','')
out=['spelling_used\tcanonical_folder\trecords_0000_0471\tnote']
for s,(t,note) in sorted(rowsS.items()):
    if s!=t: out.append('\t'.join([s,t,str(raw.get(s,0)),note]))
# identity rows for canonical area_ forms agents used
for s in ['areas/area_varrock','areas/area_draynor','areas/area_lumbridge','areas/area_monastery','areas/area_port_sarim']:
    out.append('\t'.join([s,s,str(raw.get(s,0)),'canonical (agents used it although taxonomy.md does not list it)']))
open('area_spellings.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print('spellings',len(out)-1)
pickle.dump(dict(dA=len(dA),chg1=chg1),open('stats3.pkl','wb'))

# --- stem_rulings3.tsv
tc=collections.Counter()
for k,ch in CHAIN.items():
    for l in set(x.split(' ')[0] for x in ch): tc[l]+=1
out=['pattern\thome_folder\thome_file\trecords_moved\tevidence\tcertainty\tpolicy']
for R in RUL:
    hf='configs/%s.<type>'%(R['fam'] or 'family') if R['home']=='general' else 'configs/<short>.<type>'
    out.append('\t'.join([R['pat'],R['home'],hf,str(tc.get(R['rid'],0)),R['ev'],R['cert'],'R3']))
for m,(t,lab) in MERGE.items():
    n=sum(1 for k,ch in CHAIN.items() if any(x==lab for x in ch))
    cert='data' if 'dbrow' in lab or 'LostCity' in lab or 'round-2' in lab or 'scripts' in lab else 'majority'
    out.append('\t'.join(['folder '+m,t,'-',str(n),lab,cert,'R4']))
out.append('\t'.join(['folder minigames/minigame_group_ironman','player','configs/group_ironman.<type>',str(sum(1 for k,ch in CHAIN.items() if any('group ironman' in x for x in ch))),'56 of 68 gim_ records already in player','majority','R4']))
out.append('\t'.join(['^mourning_ (loc/obj/npc)','quests/quest_mourningsendparti | quests/quest_mourningsendpartii','-',str(tc.get('R3-mourning',0)),'records whose scripts name exactly one part follow it; the rest stay as answered (thin evidence)','data','R3']))
out.append('\t'.join(['doors/ladders_stairs locs in a family with >=15 records and 85% in one home','family home','-',str(tc.get('P4',0)),'P4 aspect folder loses to the family home','majority','P4']))
out.append('\t'.join(['locs in an area folder with own placements in 3+ areas, own share <50%, family share <60%','general','configs/<family>.loc',str(tc.get('P10',0)),'P10 shared scenery','majority','P10']))
out.append('\t'.join(['cert_*, placeholder_*, <base>_N / <base>s stack variants (link = used_by obj)','FINAL home and file of the base obj','same file as base',str(stats1_decided:=0),'R1 mechanical derivatives follow their base; stay if base is stay','data','R1']))
out[-1]=out[-1].replace('\t0\t','\t%d\t'%tc.get('R1',0),1)
out.append('\t'.join(['seq/spotanim/struct/enum/dbrow/param/varbit/varp/inv/mapelement/dbtable used_by records with one final home','that home; several homes: answer stands unless none of them (then 80%+ home or general)','owner file, type swapped',str(tc.get('R2',0)),'R2; quest list dbrows (quest_*, miniquest_*) excluded; owners that are stay are ignored','data','R2']))
out.append('\t'.join(['home_file guesses (skill_<x>.<type> where taxonomy uses <x>.<type>, generic cert/misc/items names)','configs/<folder short name>.<type>','-',str(tc.get('R6',0)),'R6','majority','R6']))
for p,h,e,c in [('lantern family: bullseye_lantern_* general, candle_lantern_* (was lost tribe) and oil_lantern_* now general/configs/lanterns','general','R3-candle/R3-oil above','data'),
 ('fai_falador / fai_barbarian / fai_wiztower locs','areas/area_falador | barbarian_village | wizard_tower','kept: 90% / 88% / 81% of known placements in the named area','majority'),
 ('burgh_*','area_burgh_de_rott | quest_inaidofthemyreque','kept split: town scenery vs quest-scripted locs (32% / 32% in two areas)','majority'),
 ('goat_pit_*, wilderness_cape*, lovaquest_*, set_*','as answered','kept: no data contradicts the agents','knowledge')]:
    out.append('\t'.join([p,h,'-','0',e,c,'no change']))
open('stem_rulings3.tsv','w',encoding='utf8').write('\n'.join(out)+'\n')
print('rulings',len(out)-1,collections.Counter(l.split('\t')[5] for l in out[1:]))
