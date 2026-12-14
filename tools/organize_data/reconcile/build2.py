import sys
from common import *

rows, R2 = pickle.load(open(B + '/reconcile/r2.pkl', 'rb'))
allr = pickle.load(open(B + '/reconcile/all51.pkl', 'rb'))
v, props = valid_folders()
tax = open(B + '/taxonomy.md', encoding='utf8').read()
TROWS = {m.group(1): m.group(4) for m in re.finditer(r'^\| ([^ |]+) \| ([^|]*)\| ([^|]*)\| ([^|]*)\|', tax, re.M)}

# modal file per (home,type) over all answers 0000-0050
modal = collections.defaultdict(collections.Counter)
for r in allr:
    if r['home'] != 'stay':
        modal[(r['home'], r['type'])][r['hfile']] += 1


def short(f):
    t = f.split('/')[-1]
    return re.sub(r'^(area_|areas_|minigame_|game_|quest_|boss_|miniquest_|skill_)', '', t)


def file_for(home, typ):
    c = modal.get((home, typ))
    if c:
        f, n = c.most_common(1)[0]
        if n / sum(c.values()) >= 0.5:
            return f
    for m in re.finditer(r'(configs/[^ ;()]+\.%s)' % typ, TROWS.get(home, '')):
        return m.group(1)
    return 'configs/%s.%s' % (short(home), typ)


rec = {(r['type'], r['id']): r for r in rows}
OV = {}
routes = collections.Counter()
ROUTE = {}


def setov(r, home, f, why, route=None):
    k = (r['type'], r['id'])
    if k in OV:
        return
    if home == r['home'] and f == r['hfile']:
        return
    OV[k] = (home, f, why)
    if route:
        ROUTE[k] = route


def gen(r, fam):
    return 'general', 'configs/%s.%s' % (fam, r['type'])


# --------------------------------------------------------------- P8 (stay -> home)
P8 = [
    # pattern, home, route, evidence
    (r'^pottery_', 'minigames/minigame_toa', 'data', 'seq pottery_tomb_bobbing01 is used_by loc toa_zebak_pottery08_sunken01'),
    (r'^mah3_', 'quests/quest_curseofarrav', 'data', 'seqs coa_* used_by mah3_* locs; mah3_fort_tapestry1 script folder quest_curseofarrav'),
    (r'^luc2_', 'quests/quest_whileguthixsleeps', 'data', '73 luc2_ siblings carry script folder quest_whileguthixsleeps'),
    (r'^chickenquest_', 'quests/quest_recipefordisaster', 'data', 'npc chickenquest_evil_chicken and obj brulee_mixture_supreme script folder RFD'),
    (r'^cowboss_', 'quests/quest_idesofmilk', 'data', 'dbrow quest_idesofmilk names cowboss_farmer; cowboss npcs in that quest'),
    (r'^bim_', 'quests/quest_belowicemountain', 'data', '58 bim_ siblings script folder quest_belowicemountain'),
    (r'^arcquest_', 'quests/quest_ascentofarceuus', 'data', '24 arcquest_ siblings script folder quest_ascentofarceuus'),
    (r'^dov_', 'quests/quest_defenderofvarrock', 'data', '28 dov_ siblings script folder quest_defenderofvarrock; 59 dov npcs there'),
    (r'^crown_jewel_', 'sailing', 'data', 'dbrow sailing_dock_the_crown_jewel script folder sailing; crown jewel is a sailing dock'),
    (r'^island_of_stone_', 'quests/quest_fremennikexiles', 'data', 'sibling island_of_stone_cave script folder quest_fremennikexiles'),
    (r'^(qip_obs_tele|observatory_telescope)', 'quests/quest_itgronigen', 'data', '31 qip_obs siblings script folder quest_itgronigen; dbrow quest_observatory'),
    (r'^ga_cave_out_instance$', 'quests/quest_gettingahead', 'data', 'siblings ga_cave, ga_cave_out script folder quest_gettingahead'),
    (r'^nex_scoreboard_noop$', 'areas/area_godwars', 'data', 'sibling nex_scoreboard script folder and placement area_godwars'),
    (r'^peng_jump_', 'skill_agility', 'data', '8 peng_jump_stone siblings script folder skill_agility (P11)'),
    (r'^plague_grill_vis$', 'quests/quest_elena', 'data', 'sibling plague_grill script folder quest_elena'),
    (r'^soc_log_noop$', 'quests/quest_shadowsofcustodia', 'data', 'siblings soc_log, soc_log_op script folder quest_shadowsofcustodia'),
    (r'^toms_fever_', 'quests/quest_cabinfever', 'data', 'fever_* cannon/ship siblings and dbrow quest_cabinfever (fever_teach); toms_fever_ is the same ship'),
    (r'^anatracks2$', 'quests/quest_desertrescue', 'data', 'sibling anatracks1 script folder quest_desertrescue'),
    (r'^barrack_', 'macro_drill_demon', 'data', 'barrack_ siblings script folder macro_drill_demon'),
    (r'^ntk_obelisk$', 'minigames/minigame_pyramidplunder', 'data', '75 ntk_ siblings script folder minigame_pyramidplunder'),
    (r'^surok_tunnel_small_table$', 'quests/quest_whatliesbelow', 'data', '32 surok_ siblings script folder quest_whatliesbelow'),
    (r'^magictraining_telescope', 'minigames/minigame_mta', 'data', '4 magictraining npcs in minigame_mta; sibling telescope placed there'),
    (r'^whippingplant$', 'areas/draynor', 'data', 'seq/spotanim whippingplant_attack script folder areas/draynor'),
    (r'^crystalball_table$', 'skill_construction', 'data', 'dbrow crystalball_hotspot script folder skill_construction'),
    (r'^(bigweb_|sliced_web)', 'general_use', 'data', 'sibling bigweb scripts general_use; web scenery shared'),
    (r'^mourning_stocks$', 'quests/quest_mourningsendpartii', 'data', 'mourning_ siblings: 87 script refs part II vs 49 part I (majority only)'),
    (r'^scar_ventriculus_', 'quests/quest_deserttreasureii', 'data', 'dt2_scar_maze_closed used_by scar_ventriculus; same squares 31_100'),
    # area fallback
    (r'^tk1_fairyhouse$', 'areas/area_gnome', 'area', 'tk1_/tk_ siblings placed in area_gnome'),
    (r'^goblin_cavewall_stalagmite$', 'areas/area_lostcity', 'area', 'placed 50_149:5 area_lostcity (medium)'),
    (r'^max_rockslide$', 'minigames/minigame_warriorsguild', 'area', 'placed 44_55 minigame_warriorsguild (medium)'),
    (r'^favour_standing_torch$', 'areas/area_misthalin_underground', 'area', 'placed 49_150:9 area_misthalin_underground (medium)'),
]
GENFAM = [
    (r'^4d_', 'standing_torch'), (r'^rocko_', 'rocko'), (r'^greybox_', 'greybox'), (r'^crystal_cluster', 'crystal_cluster'),
    (r'^(light|dark)brick_', 'brick'), (r'^max_', 'max_log'), (r'^bh_', 'bh_harbour'), (r'^broken_timber', 'broken_timber'),
    (r'^cave_bolder1$', 'boulder'), (r'^bakerymarket$', 'bakerymarket'), (r'^(big|tomb)gravestone$', 'gravestone'),
    (r'^brittle_isle_cave$', 'brittle_isle_cave'), (r'^damagedarmour1', 'damagedarmour'), (r'^dungeondoor$', 'dungeondoor'),
    (r'^goblin_cavewall', 'goblin_cavewall'), (r'^hole_in_wall$', 'hole_in_wall'), (r'^kourend_portcullis$', 'portcullis'),
    (r'^(long)?stern', 'figurehead'), (r'^loosepanel$', 'loosepanel'), (r'^madmachine', 'madmachine'), (r'^mossbranch', 'mossbranch'),
    (r'^mudpatch$', 'mudpatch'), (r'^overhang3rock$', 'overhang3rock'), (r'^pirate_leaning_anchor$', 'anchor'),
    (r'^spookypicture$', 'spookypicture'), (r'^spotlight_museum', 'spotlight'), (r'^statue_saradomin', 'statue_saradomin'),
    (r'^wallkit_jovkai', 'wallkit_jovkai'), (r'^23_', '23'), (r'^crystal_wall', 'crystal_wall'), (r'^ablenkian_escape$', 'ablenkian_escape'),
]
for r in rows:
    if r['home'] != 'stay':
        continue
    done = False
    for pat, home, route, ev in P8:
        if re.search(pat, r['name']):
            f = file_for(home, r['type'])
            setov(r, home, f, 'P8 %s: %s' % ('data' if route == 'data' else 'area fallback', ev), route)
            done = True
            break
    if done:
        continue
    for pat, fam in GENFAM:
        if re.search(pat, r['name']):
            h, f = gen(r, fam)
            setov(r, h, f, 'P8 general fallback: no reference or area evidence for %s; shared scenery/item' % fam, 'general')
            done = True
            break
    if not done:
        print('UNHANDLED STAY', r['name'])

# --------------------------------------------------------------- P11 / P1 consistency
for r in rows:
    n = r['name']
    k = (r['type'], r['id'])
    if k in OV:
        continue
    if n == 'raids_vial_elder_3':
        setov(r, 'minigames/minigame_cox', file_for('minigames/minigame_cox', 'obj'), 'P1/P11 R23 raids_vial_* family one home (6 of 8 already in CoX)')
    elif n == 'biohazardlooserailing':
        setov(r, 'areas/area_combat_training', file_for('areas/area_combat_training', 'loc'), 'P11 placement_high area_combat_training and sibling biohazarddummy script folder beat a display-name-only LostCity match')
    elif n == 'fortis_door_l_reverse_open':
        setov(r, 'areas/area_varlamore', file_for('areas/area_varlamore', 'loc'), 'P4 follows round-1 R26: fortis_ stem 15/18 in area_varlamore; twin only left it in doors')

# --------------------------------------------------------------- folder rename (piratetreasure)
for r in rows:
    if r['home'] == 'quests/quest_piratetreasure':
        setov(r, 'quests/quest_piratestreasure', file_for('quests/quest_piratestreasure', r['type']) if modal.get(('quests/quest_piratestreasure', r['type'])) else 'configs/piratestreasure.%s' % r['type'],
              'P1 twin folder: dbrow quest_piratestreasure (redbeard_frank) names the quest; proposal 0047 spelling quest_piratetreasure')

# --------------------------------------------------------------- P10 shared scenery
P10 = [
    (r'^runetemple', 'skill_runecraft', 'runetemple', 'runetemple ruins: 22 locs, 11 areas, top area_yanille 14 of 66 known'),
    (r'^sarim', None, 'sarim', 'sarim: 7 areas, area_port_sarim 18 of 42 known'),
    (r'^shayzien[a-z]*_', None, 'shayzien', 'shayzien: 3 areas, area_shayzien 7 of 14 known'),
    (r'^piscarilius', None, 'piscarilius', 'piscarilius: 3 areas, area_piscarilius 2 of 7 known'),
    (r'^hos_', None, 'hos', 'hos_: 3 areas, area_hosidius 2 of 4 known'),
    (r'^canafis', None, 'canafis', 'canafis: 3 areas, area_canifis 8 of 16 known'),
    (r'^dorgesh', None, 'dorgesh', 'dorgesh_: 3 areas, area_dorgeshkaan 51 of 219 known'),
    (r'^fai_varrock', 'areas/varrock', 'fai_varrock', 'fai_varrock: 15 areas, area_varrock 221 of 1109 known'),
]
for r in rows:
    if r['type'] != 'loc':
        continue
    k = (r['type'], r['id'])
    for pat, only, fam, ev in P10:
        if re.search(pat, r['name']) and (only is None or r['home'] == only) and r['home'] not in ('general', 'stay', 'seasonal') and not r['home'].startswith('quests/'):
            own = set()
            for x in R2[k].get('placed', []):
                m = re.match(r'(\d+_\d+):(\d+)(?:@([^(]*))?', x)
                if m and m.group(3):
                    own.add(m.group(3))
            hc = re.sub(r'^areas/(area_)?', '', r['home'])
            if own and all(re.sub(r'^areas/(area_)?', '', a) == hc or hc in a for a in own):
                continue   # this record's own known placements are all in its named area
            if r['name'].startswith('shayzienquest'):
                continue
            if fam not in ('runetemple', 'fai_varrock') and len(own) < 2:
                continue
            h, f = gen(r, fam)
            setov(r, h, f, 'P10 shared scenery (%s)' % ev, 'p10')
            break

# --------------------------------------------------------------- write
def write(path, text):
    open(B + '/reconcile/' + path, 'w', encoding='utf8', newline='\n').write(text)


lines = ['type\tid\tname\told_home_folder\tnew_home_folder\tnew_home_file\twhy']
for k, (h, f, why) in sorted(OV.items(), key=lambda x: (x[1][2], x[0][0], int(x[0][1]))):
    r = rec[k]
    lines.append('\t'.join([r['type'], r['id'], r['name'], r['home'], h, f, why]))
write('overrides2.tsv', '\n'.join(lines) + '\n')
pickle.dump((OV, ROUTE), open(B + '/reconcile/state2.pkl', 'wb'))
print(len(OV), collections.Counter(w.split(' ')[0] + ' ' + w.split(' ')[1] for _, _, w in OV.values()))
print(collections.Counter(ROUTE.values()))
