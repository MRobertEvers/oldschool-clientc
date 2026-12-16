# pl, plan 2: a well organized source repo (whole records, packsources, `_unpack`)

Numbers: content pin c026e9a4a7, `tools/revconfig_lists.py organize|inventory|overrides` (branch
claude/maped-redesign-pl 7f54374e8d); outputs in wp_pl/organize.txt, inventory.txt, overrides.txt.
LostCity read at C:\Users\mrobe\Documents\git_repos\LostCity_Server 0b6a0cb (read only).

## 0. What LostCity does (read, not assumed)
- `content/pack/<type>.pack`: `id=name`, one table per type for the whole world (npc 1,596 lines,
  loc 5,116, script 12,232). The packer loads it (PackFileBase.load), never renumbers a listed name.
- Records: `content/scripts/<area|quest|skill|...>/configs/<x>.<type>`, every block the WHOLE record
  (client and server keys together; one parse, then `pack()` writes client.dat and server.dat from
  the same lines). `scripts/` beside `configs/` in each feature folder; a config outside `configs/`
  or a script outside `scripts/` fails (`verifyFolder`), `_unpack` excepted.
- Finding records: `crawlConfigNames` / `readConfigs` walk `content/scripts` by extension (the part
  the owner rejects for us).
- Fail rules (PackFile.validateConfigPack, PackShared.readConfigs): a name stated in two blocks
  anywhere -> "Duplicate config found"; for client-transmitted types a record with no pack line ->
  "Missing npc pack ID" and a pack line with no record -> "was not found in any .npc files";
  server-only types get the next id appended and the pack saved. A whole-cache checksum check
  (BUILD_VERIFY) fails a client dat that differs from the expected one.
- `_unpack` (tools/unpack/config/Unpack.ts `<revision> <cache> [previous cache]`): registers a
  placeholder `type_id` name in the pack file for every id it has no name for, writes
  `scripts/_unpack/<revision>/all.<type>` with ONLY the records new in that cache (id past the
  previous cache's count), and `all.<type>.merge` with old/new pairs of records that CHANGED, for a
  person to merge by hand into their feature files. Developers then rename and move records out.
  On disk today: _unpack/225..289, e.g. 225/all.loc 2,200 records left of 5,116; 289/all.npc 54.

## 1. Readings (a)-(d) against our content

(a) HOLDS. configs/osrs243/all.<type> is `cachepack unpack`'s dump of cache.osrs243 (every record,
every key, `key=default` for each server key). It becomes `server/scripts/osrs243/_unpack/all.<type>`
and keeps only records nobody organized. configs/osrs243/ then holds only the pinned id tables
(all.<type>.compack -> pack/osrs243/<type>.pack, see (c)) and the undecoded groups
(config_<n>.bin/.memberpack, which 2_configs.pack names as files).

(b) HOLDS, with three content facts the owner should rule on (Q2-Q4). Per type, the export's records
by where their other statements live today (organize.txt):

| type | export | no other file | 1 feature file | 1 feature + generated | >1 feature file | generated only | feature-only records |
|---|---|---|---|---|---|---|---|
| loc | 63,926 (89 MB) | 1,787 | 10 | 4,604 | 6 | 57,519 | 0 |
| obj | 35,077 (46 MB) | 1,325 | 5 | 2,063 | 964 | 30,720 | 0 |
| npc | 17,004 (33 MB) | 661 | 59 | 1,576 | 70 | 14,638 | 0 |
| varp | 6,273 | 438 | 185 | 1,165 | 6 | 4,479 | 1,798 |
| inv | 1,037 | 11 | 87 | 188 | 0 | 751 | 80 |
| varc | 1,595 | 1,398 | 197 | 0 | 0 | 0 | 0 |
| param | 2,784 | 2,770 | 14 | 0 | 0 | 0 | 148 |
| varbit | 19,925 | 19,923 | 2 | 0 | 0 | 0 | 0 |
| dbrow / dbtable / enum / struct | 17,249 / 274 / 5,993 / 4,051 | all | 0 | 0 | 0 | 0 | 7,241 / 82 / 429 / 22 |
| seq, spotanim, idk, overlay, underlay, mapelement, hitsplat, healthbar | all | all | 0 | 0 | 0 | 0 | 0 |
| TOTAL | 197,622 | 78,314 | 559 | 9,596 | 1,046 | 108,107 | 9,800 |

- MOVE to a feature file (its block becomes the whole record): 559 + 9,596 + 1,046 = 11,201.
- STAY in `_unpack/all.<type>`: 78,314 untouched + 108,107 whose only server keys are in generated
  files = 186,421 (94%). So `_unpack` stays large (loc ~95 MB once its server keys are folded in);
  that is LostCity's meaning of it (the records nobody organized), not a size problem we create.
- Records that exist only in feature files (server-only, 9,800) are already whole: unchanged.
- "One record, two sections" (docs/PACK_REVCONFIG.md) is RETIRED: one block per record, client
  and server keys together. Its job (a labelled revision's client half equals Jagex's cache) moves
  to a per-group check of the built client cache against the base cache (LostCity's checksum
  check), which the identity test already is.
- Generated files (15 files, ~48 MB): server_fields.generated.{loc,obj,npc,varp,inv} (_explicit,
  "generated ONCE ... authored data now": 62,129 / 33,747 / 16,278 / 5,649 / 939 blocks),
  npc_anims 7,383, npc_movement 2,143, combat_stats 1,277, npc_immunity 1,064, npc_demon 203,
  npc_aggression 41, examine.npc 3,103, examine.loc 3,437, and small dbrow/enum ones. Whole records
  have nowhere to put a second file's keys: each is folded into the record's home block (Q4).
- The 13,964 duplicate keys (2,757 disagreeing + 11,207 equal; Q4 of plan 1) disappear in the
  fold: one block per record keeps the merge's winner (the dedup list goes to wp_pl\dedup.txt as
  main asked). 470,195 `key=default` lines of the export are dropped where a key is stated.

(c) "Each pack file" in our tree today:
- Asset indexes: pack/<world>/<n>_<kind>.pack (models 61k lines, maps, sprites, ...): ALREADY one
  line per group naming its file (`id = name file("...")`). They are their own sources: no change.
- Config types: the pack is the id table -- today layered: configs/osrs243/all.<type>.compack
  (pinned), configs/<world>/<type>.names, pack/<world>/tables/*.server.names (generated), joined on
  a 2_configs.*.pack line with except(). The records are found by walking `[sources] configs`.
- Scripts: ids are sscompile's (its scripts.pack is build output); sources = scripts.sources.
- Spawns: index 34 has fixed groups; sources = `[sources] spawns` folders.
PROPOSAL (one mechanism; scripts.sources/spawns.sources become two of these):
```
pack/<world>/<type>.pack         id table, every name the world builds, `id=name` (pinned) or
                                 `name` (unpinned: id assigned by the build, kept in its state)
pack/<world>/<type>.packsources  every file the type's records are read from, one per line
pack/<world>/script.packsources  every .rs2 and .constant (was scripts.sources)
pack/<world>/spawn.packsources   every .spawn, load order = line order (was spawns.sources)
```
Line syntax of every .packsources: a path from the content root; `//`, `;`, `#` comment lines;
sorted; each once. `2_configs.client.pack`/`.server.pack` lines name `@ <type>.pack` only.
The packer per type: read `<type>.packsources`, parse every listed file, ingest every block, check,
then encode. It FAILS, naming file:line:
  1. a pack line whose name no ingested block states (`pack/torirs/npc.pack:812: hans: no record in
     any file npc.packsources names`);
  2. an ingested block whose name has no pack line;
  3. a name stated by two blocks (either file:line);
  4. a non-list key stated twice in one block;
  5. a listed file missing, listed twice, of another type's extension, a folder line, an arrow line.
No folder scan, no extension scan, anywhere in a build. The checker (tools/check_world_files.py
via revconfig_lists.check) reports a file under a world's own folders that no packsources names
("in no revconfig").

(d) Worlds: with whole records in small files, a world that changes a base record names its own
file in place of the base's. A record still in `_unpack/all.<type>` (a 6,000-record file) is first
ORGANIZED in the revision (moved to a small feature file of the revision: a no-op for every build),
then the world names its own copy of that small file. Today:
- torirs: enum_3504 (in _unpack/all.enum; torirs's whole record is already configs/torirs/
  torirslive.enum) and varp_hw26, varp_hw26_2 (server keys only, in server/scripts/torirs/
  halloween2026/halloween2026.varp): 3 records organized in osrs243 first, then torirs names its
  files; except() gone. Its 41 new records (40 stated in two of its files: client section in
  configs/torirs/, server section in server/scripts/torirs/) fold into one block each.
- torirs_extras: 8 enums (enum_108, 1497, 1505, 255, 3504, 5917, 680, 681) and 4 varps the same
  way; 2,488 new records, 113 of them in two files, folded. It names torirs's files it keeps.
- New records stay in the world's own feature files, listed in its packsources, named in its pack.

## 2. (e) The `_unpack` process for a new Jagex cache
LostCity's steps, ours mapped:
1. unpack the new cache AGAINST the previous revision's: names for new ids into the pack files (our
   names come from the cache's gamevals where it has them -- tools/name_ids.py, gamevals/<rev>/ --
   else a `type_id` placeholder); `_unpack/<rev>/all.<type>` = records NEW in that cache; a
   `.merge` file = records that CHANGED, old and new block side by side.
2. a person (or a tool) merges the changed records into their homes and moves new ones out of
   `_unpack` as they get organized.
We have: `cachepack unpack` (a FULL dump per type: configs/<rev>/all.<type> + .compack + .order),
tools/content_assets.py (first-seen asset unpack, one subfolder per revision), cache_upgrade.py,
new_revision_scripts.py (an official script's copy per revision), name_ids.py, gamevals.
Missing: the compare mode (new / changed against the previous revision), the `.merge` output, the
placeholder-name rule, and writing into `server/scripts/<rev>/_unpack/`. Our revisions are not
incremental the way LostCity's are (osrs1 and osrs243 are separate labelled revisions, each its
cache byte for byte): Q7.

## 3. (f) Migration, identity at every step
Baseline: ident/before/{osrs1,osrs243,torirs,torirs_extras}.{client,server}.tsv (every group's
sha1, code 4e73fa45b9 + content c026e9a4a7). Each step: build each world's exact pair from
nothing, hash, compare: client identical; server identical except index 32 group `inputs` (it
names the files the build read, and the inputs change at each step) -- I will show its bytes.
1. script/spawn packsources: rename my lists (content 4ac5bdaa9f: 4,038-4,168 and 1,034-1,038
   lines), readers in sscompile (ssc_service.c SSC_BuildConfigParse, load_symbols) and
   torirspack (policy.c read_sources, mapspawns.c, submit.c submit_world_layout).
2. `<type>.packsources` listing today's files exactly (osrs243 1,350, torirs 1,366, extras 1,807);
   the packer reads them instead of walking (cp_revconfig.c cp_rev_open, cp_walk.c, cp_pack.c
   cp_walk_content, cp_db.c, cp_incremental.c, cp_records.c own_file). Rank merge still on.
3. ORGANIZE (the big content step): a cachepack subcommand that loads a world exactly as the build
   does and writes every record's MERGED lines (cp_merge's own result, so identity is by
   construction) to its home: 11,201 export blocks to feature files, 186,421 to
   server/scripts/osrs243/_unpack/all.<type>, 15 generated files folded and deleted, the 1,046
   multi-file records to one home each (Q3), world records folded (41 + 2,488). ~250 MB of text
   moves; packsources shrink to the homes. Identity.
4. Delete the rank merge, except(), cp_merge_rank_for, the `.revision`-rank rule and
   `names = revision`'s section policing; the packer applies fail rules 1-5. Identity.
5. Per-world `<type>.pack` id tables (restating every name; pinned ids kept exactly, today's
   unpinned names stay unpinned in the same order so assigned ids do not move); world overrides by
   "organize then name own file". Identity.
6. Writers: editor save makes/moves a record into its home and adds packsources/pack lines;
   New from copies packs and packsources; Import adds files and names; the `_unpack` tool.
Safety: the converter is idempotent and refuses a tree it does not recognize; the checker runs in
every world build; the identity diff per step; every content step its own commit.
Parallel packages (disjoint files): A organize/convert + content (tools/revconfig_lists.py, a
cachepack `organize` command, content) -- me; B packer + compiler readers (3rd/rscache/tools/
cachepack/*, rscache_packrevconfig.c, src/torirspack/*, ssc_service.c, pack_revconfig_init.py);
C editor server + editor writers (torirs_maped_catalog.c record locations, Copy to new,
editor_alloc.c, editor_host_local.c record save, torirs_maped_import.c, edpanel_* record panels);
D unpack tool (cachepack unpack compare mode, content_assets.py, name_ids.py). B follows A's
step 2 format; C and D can start from the formats alone.
What survives of plan-1 work: the list format, revconfig_lists convert/check (generalized to
packsources), the editor save writer (Editor_HostListFor maps to the packsources file), the
list readers in links / import / LSP / websession / revconfig_new / game-server constants (rename
only), the identity scaffolding and baseline. scripts.sources/spawns.sources names go.

## 4. (g) QUESTIONS for the owner
Q1 Layout: records under server/scripts/<rev>/<area|feature>/configs/ (as today's server sections),
   `_unpack` at server/scripts/<rev>/_unpack/all.<type>, configs/<rev>/ dissolved into
   pack/<rev>/<type>.pack + the undecoded group files. Recommend yes.
Q2 `_unpack` keeps every unorganized record WHOLE: 186,421 records, of which 108,107 carry server
   keys folded from the generated `_explicit` files (loc 57.5k, obj 30.7k, npc 14.6k). Recommend
   yes (LostCity's meaning); the alternative, moving them to feature files, needs a home for each.
Q3 1,046 records have server keys in more than one feature file, mostly per-aspect files (obj:
   attack_anims.obj + attack_sounds.obj 276, + equipment.obj 27; npc: godwars.npc + tolerance.npc
   59; 6 doors). One home each: recommend the area/quest/minigame file over the aspect file, and the
   aspect files (attack_anims, attack_sounds, tolerance, equipment) become homes only for records
   with no area file. Or should aspect files stay as homes?
Q4 Generators that write keys for many records (npc_anims 7,383, combat_stats 1,277,
   npc_movement 2,143, npc_immunity 1,064, examine.npc/loc 6,540, levelup_unlocks, spellbooks):
   with whole records they must edit keys inside each record's home block. Recommend: fold their
   output now; retire the one-shot ones (_explicit, examine: their headers say nothing re-runs
   them); turn the data-driven ones into in-place updaters that own a declared key list. OK?
Q5 Name tables restated per world (pack/<world>/<type>.pack, all names: npc 17k, loc 64k, obj 35k
   lines, ~5 MB per world) vs the revision's table named by the world. The earlier ruling says
   restate; confirm the size. Unpinned server-only names: keep build-assigned (recommend) or pin all
   (LostCity pins all; a pin collides across worlds made with New from).
Q6 Fail rule 1 refuses a pack name with no record: today 23 names in Jagex's tables have no record
   (the build leaves them out). Delete them from the tables, or let the unpack write records?
Q7 `_unpack` per revision: our labelled revisions are separate caches (osrs1, osrs243), not steps of
   one world. Recommend: `_unpack` of a new revision diffs against the revision it is introduced
   over (osrs244 against osrs243), LostCity-style, and records unchanged since keep their homes.

## 5. Two measurements (main's request; wp_pl/gendefaults.txt, areacost.txt)

(1) Can `_unpack/all.<type>` stay a pure dump? Of the records that would stay in `_unpack`, the
ones carrying `_explicit` generated server keys, and how many have at least one key that differs
from that key's most common value in the file (the engine's own default, which the generator wrote
for "the rest is what the engine already did"): loc 1 of 57,519 (param rune_type); obj 362 of
30,720 (levelrequire1 361, levelrequire2 148); npc 5,110 of 14,638 (hitpoints 3,256, defence 2,878,
attack 2,744, strength 2,688, death_delay 1,137, magic 1,079, defaultmode 945, ranged 752,
healthbar 436, death_drop 225); varp 152 of 4,479 (transmit 146, scope 32); inv 0 of 751. The
other generated files carry real (non-null) data on records that would stay in `_unpack`:
npc_anims 5,662, npc_movement 1,109, combat_stats 1,102, npc_immunity 692, npc_demon 170,
npc_aggression 37, examine.npc 2,730, examine.loc 3,109. So nearly every loc, obj, varp and inv
record of `_unpack` has only default server data, and about 6-8 thousand npc records (plus ~3,100
locs with examine text) carry real data and need a home. CAUTION for "byte-identical": dropping a
stated band field does NOT leave the server cache identical even when its value is the default --
the band encodes a stated field and the engine's C seed answers an absent one (cp_pack.c defaults
tally; `--defaults=error` refuses absence today). A pure-dump `_unpack` therefore needs the packer
to fill an unstated band field from a per-type default table (fields/<type>.ini, which today has no
values) and encode it as stated; then the identity holds and the 186k unorganized records carry no
authored line. Recommendation for Q2: yes to a pure dump, with that default table, and the
~8k npc (and the 3,109 examine-text loc) records with real data moved to homes.

(2) Automatic first organization by area. No square-to-area table exists (editor/areas.txt has one
entry; worldmap has labels only). Seeding one from where today's 60 area folders' own npc/loc
records and spawn rows are placed gives 225 seeded squares (of 1,040 squares with npc spawns and
2,536 with locs). Unorganized npcs 15,299: 9,764 are placed in no spawn file (spawned by scripts,
transforms, instances); exact square match: one area 1,881, several 75, placed but no seeded area
3,579; within 3 squares: one area 4,526, several 316, none 693. Unorganized locs 59,306: 18,764
placed in no square of osrs243's maps; exact: one area 9,215, several 1,556, none 29,771; within 3
squares: one area 21,800, several 4,913, none 13,829. So placement can give a first home to about
a third of locs and npcs at best; most npcs need another key (the quest/feature that spawns them,
the script that names them) or stay in `_unpack`.

## 6. DECIDED (owner, 2026-12-14)
Q1 yes: records under server/scripts/<rev>/<area|feature>/configs/; `_unpack` at
   server/scripts/<rev>/_unpack/all.<type>; configs/<rev>/ dissolved into pack/<rev>/<type>.pack and
   the undecoded group files.
Q2 "_unpack is just the raw dump": nothing authored or generated is folded into it; records with
   real data get homes; the packer gets a per-type default table so unstated band fields encode as
   stated and identity holds (reader change waits for main's go).
Q3 yes: the area/quest/minigame file is the home; aspect files are homes only for records with no
   area file.
Q4 yes: generator output folded now; one-shot generators retired; data-driven ones become in-place
   updaters of a declared key list.
Q5 yes: per-world id tables restating every name; unpinned server-only names stay build-assigned.
Q6 yes: the 23 table names with no record are deleted.
Q7 yes: `_unpack` of a new revision diffs against the revision it is introduced over.
And: "Use sonnet sub agents to organize and place less-obvious" -- obvious records by rule,
less-obvious by agents main runs, in the pipeline of tools/organize_records.py; LostCity's
organization is a source of homes ("LostCity content should also have some of those placed").
