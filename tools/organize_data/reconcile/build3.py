import sys
from final import *

F = pickle.load(open(B + '/reconcile/F0.pkl', 'rb'))
D = pickle.load(open(B + '/reconcile/Dc.pkl', 'rb'))
tax = open(B + '/taxonomy.md', encoding='utf8').read()
TROWS = {m.group(1): m.group(4) for m in re.finditer(r'^\| ([^ |]+) \| ([^|]*)\| ([^|]*)\| ([^|]*)\|', tax, re.M)}
name2key = {(k[0], v['name']): k for k, v in F.items()}

A = {k: v for k, v in F.items() if v['src'] == 'answer' and int(v['file']) >= 51}
CUR = {k: (v['home'], v['hfile']) for k, v in A.items()}
CHAIN = collections.defaultdict(list)       # key -> [labels]
BYRULE = collections.Counter()              # label prefix -> number of answers changed (first-time per key counted per rule)
RULEKEYS = collections.defaultdict(set)


def get(k):
    if k in CUR:
        return CUR[k]
    v = F.get(k)
    return (v['home'], v['hfile']) if v else (None, None)


def short(f):
    t = f.split('/')[-1]
    return re.sub(r'^(area_|areas_|minigame_|game_|quest_|boss_|miniquest_|skill_)', '', t)


# modal file per (home,type) from F (everything, pre-change)
modal = collections.defaultdict(collections.Counter)
for k, v in F.items():
    if v['home'] != 'stay' and v['hfile'] not in ('-', ''):
        modal[(v['home'], k[0])][v['hfile']] += 1


def file_for(home, typ, fam=None):
    if home == 'stay':
        return '-'
    if home == 'general':
        return 'configs/%s.%s' % (fam or 'general', typ)
    c = modal.get((home, typ))
    if c:
        return c.most_common(1)[0][0]
    for m in re.finditer(r'(configs/[^ ;()]+\.%s)' % typ, TROWS.get(home, '')):
        return m.group(1)
    return 'configs/%s.%s' % (short(home), typ)


def famof(name):
    t = name.split('_')[0]
    return re.sub(r'\d+$', '', t) or t


AREA_X = ['varrock', 'lumbridge', 'draynor', 'port_sarim', 'rimmington', 'barbarian_village', 'heroes_guild', 'edgeville', 'entrana', 'monastery',
          'karamja', 'alkharid', 'ardougne_east', 'wilderness', 'wizard_tower']
SPELL = {'areas/' + x: 'areas/area_' + x for x in AREA_X}
SPELL.update({'areas/taverly/dungeon': 'areas/area_dungeon', 'areas/area_taverly/dungeon': 'areas/area_dungeon', 'areas/area_dorgeshkaan': 'areas/dorgeshkaan',
              'trail': 'minigames/game_trail', 'areas/area_draynor': 'areas/area_draynor'})
MERGEALIAS = {'minigames/minigame_barbassault': 'minigames/minigame_barbarianassault',
              'quests/quest_dogq': 'quests/quest_ruffsituation', 'quests/quest_crab': 'quests/quest_crabquest',
              'quests/quest_impetuousimpulses': 'minigames/minigame_puropuro', 'bosses/boss_skotizo': 'minigames/minigame_skotizo',
              'quests/quest_piratetreasure': 'quests/quest_piratestreasure'}


def cn(h):
    return SPELL.get(h, h)


def setc(k, home, hfile, label):
    if k not in A:
        return False
    if cn(home) == cn(CUR[k][0]):
        home = CUR[k][0]
    if CUR[k] == (home, hfile):
        return False
    CUR[k] = (home, hfile)
    CHAIN[k].append(label)
    return True


# ------------------------------------------------------------------ R4 folder merges
MERGE = {
    'minigames/minigame_adventurepath': ('minigames/minigame_adventurepaths', 'R4 merge adventurepath(s)'),
    'minigames/minigame_tithefarm': ('minigames/minigame_tithe_farm', 'R4 merge tithe farm'),
    'minigames/minigame_troublebrewing': ('minigames/minigame_trouble_brewing', 'R4 merge trouble brewing'),
    'quests/quest_taibwowannaicleanup': ('minigames/minigame_tai_bwo_wannai_cleanup', 'R4 merge tai bwo wannai cleanup (minigame)'),
    'minigames/minigame_leagues': ('seasonal', 'R4 merge leagues into existing seasonal'),
    'minigames/minigame_wildwars': ('minigames/game_wildyevents', 'R4 merge wildwars into LostCity game_wildyevents'),
    'quests/quest_snailquest': ('quests/quest_shellofafriend', 'R4 dbrow quest_shellofafriend names snailquest_snail'),
    'quests/quest_chickenquest': ('quests/quest_recipefordisaster', 'R4 round-2 ruling chickenquest -> Recipe for Disaster'),
    'quests/quest_observatory': ('quests/quest_itgronigen', 'R4 LostCity folder itgronigen is the Observatory quest'),
    'quests/quest_digsite': ('quests/quest_itexam', 'R4 LostCity folder itexam is the Dig Site quest'),
    'holidayevents/osb_birthday': ('seasonal', 'R4 fold osb birthday into seasonal'),
    'seasonal/seasonal_christmas': ('seasonal', 'R4 fold christmas into seasonal'),
    'bosses/boss_nex': ('areas/area_godwars', 'R4 nex scripts live in area_godwars (48 siblings)'),
    'quests/quest_rocko': ('general', 'R4 rocko: no quest named, one home with round-2 general'),
    'areas/area_scar_essence_mine': ('quests/quest_deserttreasureii', 'R4 round-2 ruling scar_ventriculus -> DT2'),
}
for _m, (_t, _l) in MERGE.items():
    MERGEALIAS[_m] = _t
SEASONAL_FILE = {'holidayevents/osb_birthday': 'osb_birthday', 'seasonal/seasonal_christmas': 'xmas', 'minigames/minigame_leagues': 'leagues'}
for k, v in A.items():
    h = CUR[k][0]
    if h in MERGE:
        t, lab = MERGE[h]
        if t == 'seasonal':
            f = 'configs/%s.%s' % (SEASONAL_FILE.get(h, 'seasonal'), k[0])
        elif t == 'general':
            f = 'configs/rocko.%s' % k[0]
        else:
            f = file_for(t, k[0])
        setc(k, t, f, lab)
        RULEKEYS['R4'].add(k)

# group ironman: proposed folder merges into player (56 vs 12)
for k, v in A.items():
    if CUR[k][0] == 'minigames/minigame_group_ironman':
        setc(k, 'player', 'configs/group_ironman.%s' % k[0], 'R4 merge group ironman into player')
        RULEKEYS['R4'].add(k)

# ------------------------------------------------------------------ R3 rulings
RUL = []


def ruling(rid, pat, home, types=None, keep=(), keepnames=None, only=None, fam=None, ev='', cert='data', file=None):
    RUL.append(dict(rid=rid, pat=pat, home=home, types=types, keep=set(keep), keepnames=keepnames, only=only, fam=fam, ev=ev, cert=cert, file=file))


ruling('R3-mah3', r'^mah3_', 'quests/quest_curseofarrav', keep=['general_use'], ev='coa_ seqs used by mah3_ locs; mah3_fort_tapestry1 script folder CoA; round 2', cert='data')
ruling('R3-mom2', r'^mom2_', 'quests/quest_curseofarrav', keep=['general_use'], ev='coa_ seqs used by mom2_ locs; npc coa_scarab uses mom2 seq', cert='data')
ruling('R3-luc2', r'^luc2_', 'quests/quest_whileguthixsleeps', keep=['bosses/boss_tormented_demons', 'areas/area_guthixian_archive', 'general_use'], ev='73+ luc2_ siblings script folder WGS; round 2', cert='data')
ruling('R3-100', r'^(100_|100guide_|hundred_)', 'quests/quest_recipefordisaster', keepnames=r'^hundred_gauntlets', ev='subquest_rfd dbrows; 815 of 830 already there; round 1', cert='majority')
ruling('R3-ga', r'^ga_', 'quests/quest_gettingahead', types=['loc', 'obj', 'npc'], ev='dbrow quest_gettingahead names ga_gordon; 21 script refs', cert='data')
ruling('R3-bas', r'^bas_', 'sailing', types=['loc', 'obj', 'npc'], ev='round-1 bas_ npcs are in sailing (7); dbrow quest_burialatsea', cert='knowledge')
ruling('R3-brut', r'^brut_', 'quests/quest_barbariantraining', types=['obj'], ev='dbrow miniquest_barbariantraining names brut_otto', cert='data')
ruling('R3-arena', r'^arena_hospital', 'minigames/game_duelarena', types=['loc'], ev='placed 52_50/52_51 Duel Arena (hospital, kiosk); not Fight Arena', cert='majority')
ruling('R3-rocko', r'^rocko_', 'general', fam='rocko', ev='no quest named in the data; round 2 put 8 in general', cert='knowledge')
ruling('R3-surok', r'^surok_', 'quests/quest_whatliesbelow', types=['loc', 'obj'], ev='32+ surok_ siblings script folder quest_whatliesbelow; dbrow quest_whatliesbelow', cert='data')
ruling('R3-lotr', r'^lotr_', 'areas/area_tarn_razorlor', types=['loc'], only=['ladders_stairs', 'doors'], ev='P4: area beats ladders_stairs; 86% of placements Tarn Razorlor', cert='majority')
ruling('R3-brim', r'^brimstone_', 'minigames/minigame_brimstone', types=['loc'], only=['interface_bank', 'minigames/minigame_karuulm', 'quests/quest_ascentofarceuus'], ev='stem brimstone; 96% placed Kebos; P1', cert='majority')
ruling('R3-favour', r'^favour_', 'quests/quest_onesmallfavour', types=['loc', 'obj'], ev='18 favour_ siblings script folder quest_onesmallfavour (not Tai Bwo Wannai)', cert='data')
ruling('R3-brew', r'^brew_', 'minigames/minigame_trouble_brewing', types=['loc', 'obj'], ev='brew_ red/blue team trees, hoppers and uniforms are Trouble Brewing; 228 proposals', cert='knowledge')
ruling('R3-scar', r'^scar_', 'quests/quest_deserttreasureii', types=['loc', 'obj'], ev='round-2: dt2_scar_maze used_by scar_ventriculus, same squares 31_100', cert='data')
ruling('R3-nex', r'^nex_', 'areas/area_godwars', types=['loc', 'obj'], ev='48 nex_ siblings script folder area_godwars', cert='data')
ruling('R3-skillcape', r'^skillcapes?_', 'general', types=['obj'], fam='skillcape', keep=[], ev='one family (54 of 86 general); P11 not applied: capes are cosmetic', cert='majority')
ruling('R3-candle', r'^candle_lantern_', 'general', types=['obj'], fam='lanterns', ev='candle lanterns shared by lost tribe, haunted mine, giant mole, glassblowing; like bullseye', cert='data')
ruling('R3-oil', r'^oil_lantern_', 'general', types=['obj'], fam='lanterns', ev='one lantern file in general', cert='majority')
ruling('R3-gim', r'^(gim_|group_ironman_|hardcore_group_ironman)', 'player', fam='group_ironman', types=['obj', 'loc'], only=['stay', 'minigames/minigame_group_ironman'], ev='56 of 68 in player', cert='majority')

n_by = collections.Counter()
for R in RUL:
    pat = re.compile(R['pat']); kn = re.compile(R['keepnames']) if R['keepnames'] else None
    for k, v in A.items():
        n = v['name']
        if not pat.search(n):
            continue
        if R['types'] and k[0] not in R['types']:
            continue
        h = CUR[k][0]
        if h in R['keep'] or (kn and kn.search(n)):
            continue
        if R['only'] and h not in R['only']:
            continue
        home = R['home']
        f = file_for(home, k[0], R['fam'] or famof(n))
        if setc(k, home, f, R['rid']):
            n_by[R['rid']] += 1
            RULEKEYS[R['rid']].add(k)

# mourning_: per-record by script evidence (part I vs part II)
for k, v in A.items():
    if v['name'].startswith('mourning_') and k[0] in ('loc', 'obj', 'npc'):
        d = D.get(k)
        sc = collections.Counter(s.rsplit(':', 1)[0] for s in (d[2] if d else []))
        a1 = sc.get('quests/quest_mourningsendparti', 0); a2 = sc.get('quests/quest_mourningsendpartii', 0)
        tgt = None
        if a1 and not a2:
            tgt = 'quests/quest_mourningsendparti'
        elif a2 and not a1:
            tgt = 'quests/quest_mourningsendpartii'
        if tgt and CUR[k][0] in ('quests/quest_mourningsendparti', 'quests/quest_mourningsendpartii', 'stay', 'general') and CUR[k][0] != tgt:
            if setc(k, tgt, file_for(tgt, k[0]), 'R3-mourning script evidence'):
                n_by['R3-mourning'] += 1; RULEKEYS['R3-mourning'].add(k)

# P4 aspect: doors/ladders_stairs in a family whose records are overwhelmingly one quest/minigame
fam_homes = collections.defaultdict(collections.Counter)
for k, v in F.items():
    h = (CUR.get(k) or (v['home'], ''))[0]
    if h not in ('stay', 'doors', 'ladders_stairs', 'general', 'general_use'):
        fam_homes[v['name'].split('_')[0]][h] += 1
for k, v in A.items():
    if CUR[k][0] in ('doors', 'ladders_stairs') and k[0] == 'loc':
        fh = fam_homes.get(v['name'].split('_')[0])
        if fh:
            top, n = fh.most_common(1)[0]
            if n >= 15 and n / sum(fh.values()) >= 0.85 and (top.startswith(('quests/', 'minigames/', 'bosses/')) or top.startswith('areas/')):
                if setc(k, top, file_for(top, 'loc'), 'P4 aspect folder loses to family home (%d of %d)' % (n, sum(fh.values()))):
                    n_by['P4-aspect'] += 1; RULEKEYS['P4-aspect'].add(k)

# P10 shared scenery: locs in an area folder whose own placements span >=3 areas, family-wide top share <60%
def areas_of(k):
    c = collections.Counter()
    for x in (D[k][3] if k in D else []):
        m = re.match(r'(\d+_\d+):(\d+)(?:@([^(]*))?', x)
        if m and m.group(3):
            c[m.group(3)] += int(m.group(2))
    return c


def canon(h):
    return re.sub(r'^areas/(area_)?', '', h)


famtot = collections.defaultdict(collections.Counter)
for k, v in F.items():
    if k[0] == 'loc':
        famtot[famof(v['name'])] += areas_of(k)
for k, v in A.items():
    if k[0] != 'loc':
        continue
    h = CUR[k][0]
    if not h.startswith('areas/'):
        continue
    c = areas_of(k)
    if len(c) < 3:
        continue
    tot = sum(c.values()); own = sum(x for a, x in c.items() if canon(a) == canon(h)) / tot
    ft = famtot[famof(v['name'])]; fs = sum(ft.values())
    fshare = sum(x for a, x in ft.items() if canon(a) == canon(h)) / fs if fs else 0
    if own < 0.5 and fshare < 0.6:
        fam = famof(v['name'])
        if setc(k, 'general', 'configs/%s.loc' % fam, 'P10 shared scenery (own %d areas, %d%% in %s; family %d%%)' % (len(c), 100 * own, canon(h), 100 * fshare)):
            n_by['P10'] += 1; RULEKEYS['P10'].add(k)

# ------------------------------------------------------------------ R1 derived records
DER = re.compile(r'^(cert_|placeholder_)')


def parse_ub(u):
    m = re.match(r'(\w+) ([^@ ]+)(?:@(\S+))?$', u)
    return (m.group(1), m.group(2), m.group(3)) if m else None


stats1 = collections.Counter()
decided1 = set()
for k, v in F.items():
    if k[0] != 'obj':
        continue
    d = D.get(k)
    if not d:
        continue
    n = v['name']
    objs = [(x[1], x[2]) for x in (parse_ub(u) for u in d[1]) if x and x[0] == 'obj']
    kind = None
    if n.startswith('cert_'):
        kind = 'cert'
    elif n.startswith('placeholder_'):
        kind = 'placeholder'
    elif len(d[1]) == 1 and len(objs) == 1 and not d[4]:
        b = objs[0][0]
        if re.match(r'^%s_?\d+$' % re.escape(b), n) or n == b + 's':
            kind = 'stack'
    if not kind:
        continue
    cands = [o for o in objs if not DER.match(o[0])]
    if not cands:
        stats1['nobase'] += 1
        continue
    if len(set(c[0] for c in cands)) > 1:
        want = n.split('_', 1)[1] if kind != 'stack' else None
        m = [c for c in cands if c[0] == want]
        if not m:
            stats1['ambiguous'] += 1
            continue
        cands = m
    b, tag = cands[0]
    bk = name2key.get(('obj', b))
    if bk:
        bh, bf = get(bk)
    elif tag:
        bh, bf = tag, None
    else:
        stats1['unresolved'] += 1
        continue
    stats1['decided_' + kind] += 1
    decided1.add(k)
    if k not in A:
        continue
    if bh == 'stay':
        nh, nf = 'stay', '-'
    else:
        nh = bh
        nf = bf if bf else file_for(bh, 'obj')
    if setc(k, nh, nf, 'R1 %s follows base %s' % (kind, b)):
        stats1['changed_' + kind] += 1; RULEKEYS['R1'].add(k)

# ------------------------------------------------------------------ R2 follows owner
T2 = {'seq', 'spotanim', 'struct', 'enum', 'dbrow', 'param', 'varbit', 'varp', 'inv', 'mapelement', 'dbtable'}
stats2 = collections.Counter()
for rnd in range(3):
    ch = 0
    for k, v in A.items():
        if k[0] not in T2:
            continue
        if k[0] == 'dbrow' and re.match(r'^(mini|sub)?quest_', v['name']):
            continue
        d = D.get(k)
        if not d or not d[1]:
            continue
        oh = collections.Counter(); ofile = {}
        for u in d[1]:
            p = parse_ub(u)
            if not p:
                continue
            ok = name2key.get((p[0], p[1]))
            if ok:
                h, f = get(ok)
            elif p[2]:
                h, f = p[2], None
            else:
                continue
            if h in (None, 'stay'):
                continue
            oh[h] += 1
            ofile.setdefault(h, f)
        if not oh:
            continue
        cur = CUR[k][0]
        tot = sum(oh.values())
        top, tn = oh.most_common(1)[0]
        tgt = None
        if len(oh) == 1:
            tgt = top
        elif cur in oh:
            tgt = None
        elif tn / tot >= 0.8:
            tgt = top
        else:
            tgt = 'general'
        if tgt and tgt != cur:
            of = ofile.get(tgt)
            if of and of != '-':
                base = of.rsplit('.', 1)[0]
                nf = base + '.' + k[0]
            else:
                nf = file_for(tgt, k[0], famof(v['name']))
            lab = 'R2 follows owner (%s)' % ('all' if len(oh) == 1 else ('80%' if tgt != 'general' else 'none-of-them'))
            if setc(k, tgt, nf, lab):
                ch += 1; stats2[k[0]] += 1; RULEKEYS['R2'].add(k)
    if not ch:
        break

# ------------------------------------------------------------------ R6 file normalisation
KNOWN = collections.defaultdict(set)
for fo, files in TROWS.items():
    for m in re.finditer(r'(configs/[^ ;()]+\.\w+)', files):
        KNOWN[fo].add(m.group(1))
for k, v in F.items():
    if v['src'] == 'rule':
        KNOWN[v['home']].add(v['hfile'])
fm = {}
for i, l in enumerate(open(B + '/folder_map.tsv', encoding='utf8')):
    p = l.rstrip('\n').split('\t')
    if i:
        fm[p[0]] = p[1]
for k, (h, f) in list(CUR.items()):
    d = D.get(k)
    lc = d[5] if d else ''
    for part in re.split(r',\s*', lc.split(':', 1)[1] if ':' in lc else ''):
        m = re.match(r'(.*?)/configs/(.*)$', part.strip())
        if m:
            KNOWN[fm.get(m.group(1), m.group(1))].add('configs/' + m.group(2))
n6 = 0
for k, (h, f) in list(CUR.items()):
    if h in ('stay', 'general') or f in ('-', ''):
        continue
    exp = 'configs/%s.%s' % (short(h), k[0])
    bn = f.split('/')[-1].rsplit('.', 1)[0]
    if f != exp and f not in KNOWN.get(h, set()) and (bn == h.split('/')[-1] and h.startswith('skill_') or bn in (
            'combat', 'farming', 'herblore', 'cooking', 'mining', 'fishing', 'hunter', 'magic', 'prayer', 'smithing', 'crafting', 'fletching',
            'woodcutting', 'runecraft', 'agility', 'thieving', 'slayer', 'firemaking', 'construction', 'cert', 'misc', 'items', 'general')):
        if setc(k, h, exp, 'R6 guessed home_file normalised (%s)' % f):
            n6 += 1; RULEKEYS['R6'].add(k)

# ------------------------------------------------------------------ write overrides3
rows = []
for k, (h, f) in CUR.items():
    o = A[k]
    if (h, f) != (o['home'], o['hfile']):
        rows.append((k, o, h, f, ' > '.join(CHAIN[k])))
rows.sort(key=lambda r: (r[4].split(' ')[0], r[0][0], int(r[0][1])))
out = ['type\tid\tname\told_home_folder\tnew_home_folder\tnew_home_file\twhy']
for k, o, h, f, why in rows:
    out.append('\t'.join([k[0], k[1], o['name'], o['home'], h, f, why]))
open(B + '/reconcile/overrides3.tsv', 'w', encoding='utf8', newline='\n').write('\n'.join(out) + '\n')
pickle.dump(dict(CUR=CUR, CHAIN=dict(CHAIN), RULEKEYS={a: list(b) for a, b in RULEKEYS.items()}, RUL=RUL, n_by=n_by, stats1=stats1, stats2=stats2, n6=n6, A=A), open(B + '/reconcile/state3.pkl', 'wb'))
print('overrides', len(rows))
print('n_by', dict(n_by)); print('stats1', dict(stats1)); print('stats2', dict(stats2)); print('R6', n6)
print(collections.Counter(w.split(' ')[0] for *_, w in rows))
