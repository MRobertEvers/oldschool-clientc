import sys
from common import *

a = load_answers()
Bt = pickle.load(open(B + '/reconcile/Bt.pkl', 'rb'))
v, props = valid_folders()
fm = fmap()
tax = open(B + '/taxonomy.md', encoding='utf8').read()
TROWS = {}
for m in re.finditer(r'^\| ([^ |]+) \| ([^|]*)\| ([^|]*)\| ([^|]*)\|', tax, re.M):
    TROWS[m.group(1)] = m.group(4)


def short(f):
    t = f.split('/')[-1]
    return re.sub(r'^(area_|areas_|minigame_|game_|quest_|boss_|miniquest_|skill_)', '', t)


# ------------------------------------------------------------------ folder aliases (twin merges)
ALIAS = {
    'minigames/game_trail': 'trail',
    'areas/area_dungeon': 'areas/taverly/dungeon',
    'areas/karamja': 'areas/area_karamja',
    'quests/quest_dogq': 'quests/quest_ruffsituation',
    'quests/quest_crab': 'quests/quest_crabquest',
    'quests/quest_impetuousimpulses': 'minigames/minigame_puropuro',
    'bosses/boss_skotizo': 'minigames/minigame_skotizo',
    'areas/area_heroes_guild': 'areas/heroes_guild',
}
ALIAS_WHY = {
    'minigames/game_trail': ('P1 twin folders', 'trail', 'twin: `trail` already exists in taxonomy.md with 100+ records; game_trail only declared from folder_map'),
    'quests/quest_dogq': ('P1 twin folders', 'quest_ruffsituation', 'dbrow quest_ruffsituation names dogq_talia'),
    'quests/quest_crab': ('P1 twin folders', 'quest_crabquest', 'dbrow quest_crabquest names crab_bottle_multi'),
    'quests/quest_impetuousimpulses': ('P1 misnamed folder', 'minigame_puropuro', 'scripts minigames/minigame_puropuro reference the ii_ records; no quest dbrow'),
    'bosses/boss_skotizo': ('P1 twin folders', 'minigame_skotizo', 'cata_boss scripts name both; minigame_skotizo already holds the 12 cata_ records'),
    'areas/karamja': ('P1 spelling', 'area_karamja', 'taxonomy: areas/karamja = areas/area_karamja; use area_ form'),
}


def canon(f):
    f = ALIAS.get(f, f)
    return re.sub(r'^areas/area_', 'areas/', f)


def cf(f):
    return ALIAS.get(f, f)


# ------------------------------------------------------------------ file choice
modal = collections.defaultdict(collections.Counter)
for r in a:
    if r['home'] != 'stay':
        modal[(r['home'], r['type'])][r['hfile']] += 1


def file_for(home, typ):
    home = cf(home)
    c = modal.get((home, typ))
    if c:
        f, n = c.most_common(1)[0]
        if n / sum(c.values()) >= 0.5:
            return f
    # taxonomy listing
    for m in re.finditer(r'(configs/[^ ;()]+\.%s)' % typ, TROWS.get(home, '')):
        return m.group(1)
    return 'configs/%s.%s' % (short(home), typ)


def pretty(f):
    return f


# ------------------------------------------------------------------ state
cur = {}  # key -> dict(home,hfile)
rec = {}
for r in a:
    k = (r['type'], r['id'])
    rec[k] = r
OV = {}      # key -> (new_home,new_file,why)
RULES = []   # (rid,pattern,new_home,evidence,certainty,policy)
stats = collections.Counter()
rule_moves = collections.Counter()
p0log = collections.Counter()


def setov(k, home, hfile, why, rid=None):
    if k in OV:
        return False
    r = rec[k]
    home = cf(home)
    if home == r['home'] and hfile == r['hfile']:
        return False
    if r['home'] == 'stay':
        why += ' [stay->home: ruling requires, P7]'
    OV[k] = (home, hfile, why)
    return True


# ------------------------------------------------------------------ P0 LostCity
p0 = collections.Counter()
for r in a:
    k = (r['type'], r['id'])
    j = Bt[k]
    lc = j.get('lostcity', '')
    h = [x.split('=', 1)[1] for x in j.get('hints', []) if x.startswith('lostcity_home')]
    if not lc:
        p0['no_counterpart'] += 1
        continue
    if r['name'].startswith('poh_'):
        p0['skipped_poh'] += 1
        continue
    kind, rest = lc.split(':', 1)
    n = len(rest.split(','))
    if not h:
        p0['exc_b_ambiguous(%d folders)' % n if False else 'exc_b_ambiguous'] += 1
        continue
    if kind != 'name':
        o, kk = to_ours(h[0], fm, v)
        o = cf(o) if o else o
        agree = o and canon(o) == canon(r['home'])
        p0['exc_b_display_only_agree' if agree else 'exc_b_display_only_differ'] += 1
        continue
    o, kk = to_ours(h[0], fm, v)
    if kk == 'aspect':
        p0['exc_a_aspect_folder'] += 1
        r['_aspect'] = h[0]
        continue
    if kk == 'none':
        p0['exc_c_no_equivalent'] += 1
        p0log[h[0]] += 1
        continue
    o = cf(o)
    if canon(o) == canon(r['home']):
        p0['agree_name_match'] += 1
        continue
    # change
    f = file_for(o, r['type'])
    if setov(k, o, f, 'P0 LostCity name match %s' % h[0]):
        p0['changed'] += 1

# ------------------------------------------------------------------ rulings
def ruling(rid, pattern, home, evidence, cert, policy, types=None, exclude=None, only_from=None, file=None, home_file_note=None):
    RULES.append(dict(rid=rid, pattern=pattern, home=home, evidence=evidence, cert=cert, policy=policy, types=types,
                      exclude=exclude, only_from=only_from, file=file))


ruling('R01', r'^myq6_', 'quests/quest_bloodmoonrises', 'dbrow quest_bloodmoonrises names npc myq6_sarius_guile_graveyard; dbrow vampyrium sfx used by it', 'data', 'P1')
ruling('R02', r'^vmq3_', 'quests/quest_heartofdarkness', 'vmq1,vmq2 tied by dbrows to Children of the Sun, Twilights Promise; vmq3 is next; 35 of 41 agree', 'majority', 'P1')
ruling('R03', r'^vmq4_', 'quests/quest_finaldawn', '169 of 170 agree; Metzli sun/moon and Zema Taht dbrows are vmq4_', 'majority', 'P1/P4')
ruling('R04', r'^(vmq1_)', 'quests/quest_childrenofthesun', 'dbrow quest_childrenofthesun names vmq1_alina, vmq1_noah', 'data', 'P1')
ruling('R05', r'^(vmq2_)', 'quests/quest_twilightspromise', 'dbrow quest_twilightspromise names vmq2_furia_outer_palace', 'data', 'P1')
ruling('R06', r'^(dogq_|corgi_|greyhound_|labrador_|dog_stray)', 'quests/quest_ruffsituation', 'dbrow quest_ruffsituation names dogq_talia; folder twin merged', 'data', 'P1', only_from=['quests/quest_dogq', 'quests/quest_ruffsituation'])
ruling('R07', r'^(graveyard_|raeun)', 'quests/quest_graveyard', 'raeun npcs use graveyard_echo_guard models; dbrow music_graveyard_raeun_boss; quest_graveyard dbrow', 'data', 'P1/P7')
ruling('R08', r'^(100_|100guide_|hundred_)', 'quests/quest_recipefordisaster', 'subquest_rfd_* dbrows; 114 of 129 already there; 15 stays carry the stem', 'majority', 'P1/P7')
ruling('R09', r'^slepe_', 'areas/area_slepe', 'town residents placed 57_51/58_51; 37 of 55 agree; P2 residents go with area', 'majority', 'P1/P2')
ruling('R10', r'^cam_torum_', 'areas/area_cam_torum', 'stem names the Cam Torum area folder; 42 of 63 agree', 'majority', 'P1')
ruling('R11', r'^my2arm_', 'quests/quest_makingfriendswithmyarm', 'scripts folder quest_makingfriendswithmyarm on my2arm_coffin, snowflake, varbit_my2arm_status', 'data', 'P1')
ruling('R12', r'^mm2_', 'quests/quest_monkeymadnessii', 'stem carries the quest; 38 of 46 agree', 'majority', 'P1/P2')
ruling('R13', r'^(mourning_arianwyn|mourning_deathalter_dwarf_vis|mourner_slave_|mourner_hideout_)', 'quests/quest_mourningsendpartii', 'dbrow quest_mourningsendpart2 names mourning_arianwyn; slaves share square 31_72 with hideout head mourner', 'data', 'P1')
ruling('R14', r'^(skotizo_|cata_boss|cata_wanderer)', 'minigames/minigame_skotizo', 'cata_boss scripts name boss_skotizo and minigame_skotizo; 12 of 13 agree', 'majority', 'P1')
ruling('R15', r'^hosidius_', 'areas/area_hosidius', 'stem hosidius; 26 of 38 agree; kitchen squares x 1600 are Hosidius not Piscarilius', 'majority', 'P1', exclude=r'^hosidius_allotment_gardener$')
ruling('R16', r'^trr_', 'quests/quest_redreef', 'trr_pirate_1 scripts folder quest_redreef (only direct data); trr = The Red Reef', 'data', 'P1/P7')
ruling('R17', r'^varlamore_thieving_', 'skill_thieving', '10 of 11 agree; thieving house activity', 'majority', 'P1/P5')
ruling('R18', r'^skillpet_runecrafting_gotr$', 'skill_runecraft', 'all other skillpet_runecrafting_* in skill_runecraft', 'majority', 'P1/P5')
ruling('R19', r'^tempoross_', 'minigames/minigame_tempoross', 'Tempoross has no LostCity counterpart; 43 of 44 agree', 'majority', 'P1', types=['npc'])
ruling('R20', r'^(nzone_crystal_halberd_400)$', 'minigames/minigame_nightmarezone', 'reward item of the minigame; 133 nzone_ records there', 'majority', 'P4')
ruling('R21', r'^(castlewars_shield_3)$', 'minigames/minigame_castlewars', 'minigame item; 16 castlewars_ records there', 'majority', 'P4')
ruling('R22', r'^(barrows_torag_weapon_25)$', 'minigames/minigame_barrows', 'minigame item; 31 barrows_ records there', 'majority', 'P4')
ruling('R23', r'^raids_vial_', 'minigames/minigame_cox', '6 of 8 raids_vial_ already in CoX; scripts minigame_cox', 'majority', 'P1')
ruling('R24', r'^(swan_opendoor_r)$', 'quests/quest_swansong', 'twin swan_door_r only left in doors; 20 swan_ records in quest', 'majority', 'P4')
ruling('R25', r'^(vmq4_janus_house_front_door_right)$', 'quests/quest_finaldawn', 'janus house family in quest_finaldawn', 'majority', 'P4')
ruling('R26', r'^(fortis_door_double_l_open|fortis_shop_silk)$', 'areas/area_varlamore', 'fortis_ stem: 15 of 18 in area_varlamore', 'majority', 'P4/P1')
ruling('R27', r'^(wild_doubledoor_open_l)$', 'areas/area_wilderness', 'wild_ door with no area; stem is the Wilderness', 'knowledge', 'P4')
ruling('R28', r'^(keldagrim_warhammer_shop)$', 'areas/area_keldagrim', 'stem keldagrim; 53 records in area', 'majority', 'P4')
ruling('R29', r'^(myths_guild_cape_seller)$', 'areas/area_myths_guild', 'stem myths_guild: 6 of 8 in the area', 'majority', 'P4/P1')
ruling('R30', r'^(sailing_shipyard_worker_|sailing_transport_tyras_guard)', 'sailing', 'sailing_ stem; only LostCity display-name match (weak) put 3 elsewhere', 'majority', 'P1', exclude=r'^sailing_transport_tyras_guard$')
ruling('R31', r'^sailing_transport_tyras_guard$', 'transport_charter', 'sailing_transport_ stem: 163 in transport_charter', 'majority', 'P1')
ruling('R32', r'^(br_(host|reward_shopkeeper|wizard_|dragon_claws|xbows_|morrigans_))', 'areas/area_last_man_standing', 'br_host_main/br_host_tutorial are placed in LMS; loadout items', 'knowledge', 'P1/P7')
ruling('R34', r'^poh_', 'skill_construction', 'P3: all poh_ records stay together', 'data', 'P3')

# apply rulings
RULEHITS = {}
for R in RULES:
    pat = re.compile(R['pattern'])
    ex = re.compile(R['exclude']) if R['exclude'] else None
    hit = 0
    members = 0
    for r in a:
        if not pat.search(r['name']):
            continue
        if ex and ex.search(r['name']):
            continue
        if R['types'] and r['type'] not in R['types']:
            continue
        if R['only_from'] and r['home'] not in R['only_from']:
            continue
        members += 1
        k = (r['type'], r['id'])
        home = R['home']
        if R['rid'] == 'R34':
            if r['home'] == 'skill_construction' and 'pet' not in r['name'] and 'skillpet' not in r['name']:
                continue
            if 'pet' in r['name']:
                f = 'configs/poh_pets.npc'
            else:
                f = file_for(home, r['type'])
            if r['home'] == 'skill_construction' and r['hfile'] == f:
                continue
        else:
            f = file_for(home, r['type'])
            if r['home'] == cf(home) and r['hfile'] == f:
                continue
            if r['home'] == cf(home):
                continue   # already home: keep agent's file
        if setov(k, home, f, '%s %s %s' % (R['policy'], R['rid'], R['pattern'][:40])):
            hit += 1
    RULEHITS[R['rid']] = (members, hit)

# ------------------------------------------------------------------ P4 shop/<town> npcs -> area
SHOPAREA = {
    'shop/port_sarim': 'areas/port_sarim', 'shop/catherby': 'areas/area_catherby', 'shop/falador': 'areas/area_falador',
    'shop/entrana': 'areas/entrana', 'shop/dwarven_mine': 'areas/area_dwarven_mines',
}
p4shop = 0
for r in a:
    k = (r['type'], r['id'])
    if r['type'] == 'npc' and r['home'] in SHOPAREA and k not in OV:
        t = SHOPAREA[r['home']]
        assert t in v or t in ('areas/area_catherby',), t
        if setov(k, t, file_for(t, 'npc'), 'P4 shop/<town> npc goes to town area (%s)' % r['home']):
            p4shop += 1
RULEHITS['P4shop'] = (p4shop, p4shop)

# ------------------------------------------------------------------ folder aliases applied to all remaining
alias_moves = collections.Counter()
for r in a:
    k = (r['type'], r['id'])
    if r['home'] in ALIAS and k not in OV:
        tgt = ALIAS[r['home']]
        f = file_for(tgt, r['type'])
        pol, nm, ev = ALIAS_WHY[r['home']]
        if setov(k, tgt, f, '%s: %s -> %s' % (pol, r['home'], tgt)):
            alias_moves[r['home']] += 1

# ------------------------------------------------------------------ P6 file fixes (same folder)
p6 = 0
for r in a:
    k = (r['type'], r['id'])
    if k in OV:
        continue
    fix = None
    if r['home'] == 'areas/area_varlamore' and r['hfile'] == 'configs/gemstone_crab.npc' and not r['name'].startswith('gemstone_crab'):
        fix = 'configs/varlamore.npc'
    elif r['home'] == 'transport_charter' and r['hfile'] == 'configs/trader_stan.npc' and not r['name'].startswith('sailing_transport_trader_stan'):
        fix = 'configs/transport_charter.npc'
    elif r['home'] == 'areas/area_ardougne_west' and r['hfile'] == 'configs/mourner.npc' and not r['name'].startswith('mourner'):
        fix = 'configs/ardougne_west.npc'
    elif r['home'] == 'skill_hunter' and r['hfile'] == 'configs/quetzal_transport.npc' and r['name'] == 'hg_bank_buffalo':
        fix = file_for('skill_hunter', 'npc')
    if fix and fix != r['hfile']:
        OV[k] = (r['home'], fix, 'P6 file named for unrelated family (%s)' % r['hfile'])
        p6 += 1
RULEHITS['P6'] = (p6, p6)

# file fix for records moved INTO varlamore etc. handled by file_for

# ------------------------------------------------------------------ write
import io


def write(path, text):
    open(B + '/reconcile/' + path, 'w', encoding='utf8', newline='\n').write(text)


lines = ['type\tid\tname\told_home_folder\tnew_home_folder\tnew_home_file\twhy']
for k, (h, f, why) in sorted(OV.items(), key=lambda x: (x[1][2], x[0][0], int(x[0][1]))):
    r = rec[k]
    lines.append('\t'.join([r['type'], r['id'], r['name'], r['home'], h, f, why]))
write('overrides.tsv', '\n'.join(lines) + '\n')

pickle.dump(dict(OV=OV, RULES=RULES, RULEHITS=RULEHITS, p0=p0, p0log=p0log, alias_moves=alias_moves), open(B + '/reconcile/state.pkl', 'wb'))
print('overrides', len(OV))
print(dict(p0))
print(dict(p0log))
for k, v_ in RULEHITS.items():
    print(k, v_)
print(dict(alias_moves))
by = collections.Counter(w.split(' ')[0] if not w.startswith('P0') else 'P0' for _, _, w in OV.values())
print(by)
