# Filing records into home folders: brief for a classifying agent

You are filing game-content records (npcs are done; now objs, locs, then the rest; batches 0500 on:
every kind of record still left in the raw dump, see BATCHES 0500 ON below) of an Old School RuneScape revision-243 content
repository into "home" folders, the way the LostCity project organizes its content: a record
lives where a person would look for it: the AREA it stands in, the QUEST or MINIGAME it belongs
to, the SKILL it serves. You produce a MAPPING only (one answer line per record). You never edit
content, never run git, never write outside the answers folder.

All paths below are under
C:\Users\mrobe\AppData\Local\Temp\claude\c8d9a7b9919f0bb8\b8178dfc-e47a-5920-be15-66c9b6d8e610\scratchpad\impl\organize\

Read first:
- `taxonomy.md` (written by `tools/organize_records.py`): every existing home folder, what
  belongs there, the file convention inside a folder, the rule for proposing a new folder, the duplicate folders (use the
  `areas/area_<name>` spelling), and PROPOSED AND ACCEPTED: folders already declared (also in
  `answers/_folders.tsv`). REUSE those names; propose a new one only if none fits.
- `ANSWER_FORMAT.txt`: the exact answer file format.
- `folder_map.tsv`: how LostCity's folder names map to ours (a LostCity area is our
  `areas/area_<name>`, never a shop/doors folder).
- `placed` entries carry the square table's area when it has a high or medium row:
  `44_52:1@areas/area_entrana(high)` = square x=44, z=52, placed once, in Entrana (high
  confidence). No `@` = the table does not know that square.

Each batch file `batches/NNNN.jsonl` has about 250 records, one JSON object per line: `t` type,
`id`, `n` internal name, `text` display name, `desc` examine text, a few keys that say what it is,
`models`, `placed` (squares with counts), and where present `refs` (scripts or records that name
it), `hints` (what the rules suggested: `lostcity_name`, `follows_owner`, `name_family`,
`single_script_folder`, `stem_table`, `placement_high`, `ruling`), `family_home` (the stem table's
home for the record's name prefix, `prefix*: folder (N npc, P%)`, given only for types where the
stem table files right; it WINS unless the record plainly belongs elsewhere), `real` (1 = the
record carries real authored data and should get a home if at all possible).
What the rules could already file is filed; what reaches you is where the evidence disagrees or
is thin. For objs and locs a `stem_table` hint is WEAK (an npc prefix names an obj's or loc's home
right in under one case in five): weigh it last.
- An OBJ's evidence: `used_by` (the npcs, shops, drop tables, enums and quests whose records name
  it, with their homes: `npc hans@areas/area_lumbridge`), `scripts` (folders whose scripts name
  it), `ops`/`wearpos`/`cost`/`members` (what it is: a tool, a weapon, a quest item), `lostcity`.
  A quest item goes to the quest; a skill product or tool to the skill; an item one area's shop or
  npc alone uses to that area; an item many features share (bones, coins, a rune, a common
  weapon) to folder `general`, file `<family>.obj`.
- A LOC's evidence: `placed` (where it stands, with the square table's area), `scripts`,
  `ops`/`shape`/`width`/`length` (a door, a ladder, a tree, a bank booth, plain scenery), `desc`
  (examine text), `lostcity`. A loc a quest's scripts operate goes to the quest; a skill resource
  (tree, rock, fishing spot, altar, range, anvil, patch) to the skill; a door/ladder/stair of an
  area to the area; scenery that stands in one area to that area; the same scenery standing in
  two or more areas to folder `general`, file `<family>.loc`; unnamed, unplaced scenery `stay`s (batches
  0500 on: its name family and `near` neighbours decide, confidence `low`).

How to decide, in this order of weight:
0. FOLLOW LOSTCITY WHEN ABLE (the owner's rule). If the record has an unambiguous LostCity
   counterpart whose home is an area, quest, skill, minigame or interface folder, that home
   (translated through folder_map.tsv) is the answer, whether it is the town a quest character
   stands in or the quest. Not a home to follow: LostCity's own `_unpack`, `doors`,
   `ladders+stairs`, `shop`, `npc` folders, or a weak/ambiguous match.
1. Belonging beats location: a quest's character, a minigame's monster or a skill's object goes
   to that quest/minigame/skill folder even if it stands in a town. Skill things (fishing spots,
   trees, rocks, altars, ranges, anvils, farming patches) go to the skill folder wherever placed.
   A quest/area/minigame home beats a per-aspect folder (skill_combat, shop/*, doors,
   ladders_stairs): those are homes only for a record with no area, quest or minigame. Internal names often carry
   the quest or feature as a prefix or stem (`100_...` is a quest numbered 100's cast; `tfa_`,
   `dt2_`, `toa_` and the like are content codes): use the taxonomy's folders and their existing
   file names to learn which code is which, and keep a whole name family together.
2. Otherwise the area: where it is placed (via squares.tsv), what its neighbours in the batch
   with the same stem were given, what scripts reference it.
3. A LostCity counterpart's home (in `hints`) is good evidence for the old (2004-era) world;
   translate the folder through folder_map.tsv.
4. Your own knowledge of the game may be used ONLY to choose among homes the evidence allows, or
   to name a new area or quest folder correctly. Never assign from the display name alone when
   the same name exists in many places (Guard, Man, Goblin, Rat): look at stem, placement, refs.
5. Generic creatures and people (one definition standing in many areas: cow, man, goblin, guard,
   hill giant, hellhound): with `real: 1` they go to folder `npc`, file `<family>.npc` (the npc
   folder keeps one file per family); without real data, `stay`. Generic objs (used by two or
   more features) go to folder `general`, file `<family>.obj`, and generic scenery locs (placed
   in two or more areas) to folder `general`, file `<family>.loc` (accepted by the owner); with no name and no
   real data they `stay`.
6. `stay` (leave it in the raw dump) is a correct answer when the evidence does not point
   anywhere: unnamed or test records, things with no placement, refs or recognizable stem.
   For a `real: 1` record try harder, but still do not guess.
   BATCHES 0500 ON: `stay` is NOT an answer (the owner, 2026-12-15: "All files should have a
   home in the core folders"). A record you cannot place gets its best folder with confidence
   `low` and the reason; where items 5 and 6 say `stay`, give the family file of the shared
   folder (`general`, `<family>.<type>`; `npc`, `<family>.npc`) or the folder its
   `near` neighbours share.

File within the home: `<folder's short name>.<type>` (e.g. `varlamore.npc`), unless
an existing file of the folder is plainly for the same family or topic as the record (taxonomy.md
lists the files); never a file named for an unrelated family just because it is the biggest.
New folders: only by the taxonomy's rule (at least five records share it, named for the in-game
area/quest/minigame), declared in `answers/NNNN.proposals.tsv` (folder<TAB>one sentence why).
Confidence: high = two independent kinds of evidence agree; medium = one clear kind; low = best
available reading (prefer `stay` over low unless `real` is 1; from batch 0500: never `stay`, low is
the answer). A `stay` you are sure of (test record, unnamed variant, nothing points anywhere) is
confidence `high`.
Reason: at most eight words naming the evidence (`stem tfa_; placed area_guthixian_archive`).

Method: for each batch, read it fully, group the records by name stem, decide per group, then
write `answers/NNNN.tsv` with EVERY record of the batch exactly once (type, id and name copied
exactly). Use a small Python script to check your file: same record count as the batch, no
duplicates, every home_folder either in taxonomy.md, in your proposals file, or `stay` (not from
0500 on). Do one
batch completely before starting the next.

When your batches are done, reply with: per batch, how many records went to an existing folder,
to a proposed folder, and `stay`, at each confidence; the proposed folders; and the five decisions
you were least sure of, with why.

## BATCHES 0500 ON: every record still in the raw dump

What the rules could file is filed (a cert/placeholder form with its item, a varbit with no user of
its own with its varp, a record every user of which lives in one folder, a name family that lives
>= 95% in one folder, a seq whose rig's other seqs live in one folder, a struct whose values all
name one folder's records, ...). What reaches you points several ways, or has only a name. `n`
like `enum_1143`, `varbit_6992`, `struct_714` is no name at all (type and id). The lines carry,
where present:
- `used_by`: who names the record (up to six): a record with its home (`npc hans@areas/area_lumbridge`),
  a server script (`rs2 quests/quest_cook/cook.rs2`), a clientscript or an interface with
  the folders ITS users reach (`cs2 bank_init>interface_bank`; `>many`: more than eight; no `>`:
  none). `users`: how many; `user_folders`: the folders they all reach, with counts (`*many*` is a
  user reaching more than eight); `users_unplaced`: users that reach no folder.
- `names_records_of`: the folders of the homed records the record's OWN values name (a struct's
  objs, an enum's npcs, a dbrow's columns). Weaker than `used_by`: what a thing lists is not
  always where it belongs.
- `near`: the nearest records of the same type BY ID that have a home (`-1 varbit_x@quests/...`):
  Jagex allocates ids in content order, so neighbours often belong together; strongest for
  unnamed records, never alone for a high confidence.
- `family` (homes of records sharing the name stem), `lostcity`, `placed`/`placed_areas`/`squares`,
  `spawn_files`; `base` (varbit: its varp), `stands_for` (obj: the item a cert/placeholder/bought
  form is of), `of_table` (dbrow: its table and the table's home); what it is: `inputtype`/
  `outputtype`/`vals`/`sample` (enum), `params` (struct), `type`/`default` (param), `data` (dbrow
  columns), `frames`/`framegroup` (seq), `anim`/`model` (spotanim), `scope` (varp).
How to file each kind (answer with a folder of taxonomy.md; the file as the rules above):
- VARBIT, VARP, VARC: with the feature that reads it: `user_folders` of its scripts, interfaces and
  clientscripts. A varp read only through its varbits goes where they point. A varc is a
  clientscript variable: the interface folder of the clientscripts that use it (their names say
  which: `chatbox_*`, `bank_*`, `collection_*`), `interface_chrome` for the client's frame.
- ENUM, STRUCT, PARAM: with what reads them (`user_folders`); else with what they list
  (`names_records_of`: a struct of one quest's items goes to the quest; an enum of skill products
  to the skill); else `near`.
- DBROW: with the topic of the row: its columns (`names_records_of`), its siblings in `family`,
  then its table (`of_table`). A row of a table that spans many features (skill_features, music,
  action) goes to the feature the row is about (the skill, the area of the track, the quest).
- SEQ, SPOTANIM: with the npc, loc or obj that plays it (`used_by`), else its name family (an
  npc's anims share its stem: `abyssal_spawn_*`), else `near`; an emote to `interface_emote`, a
  player skilling anim to the skill.
- LOC, OBJ, NPC with no user: as the rules above (placement, name, family), never `stay`.
- MAPELEMENT: the area of `placed_areas` (the world map icon and the locs that show it).
- HITSPLAT, HEALTHBAR: with what uses them; one shared by everything to `general`.
- A record with nothing but its type and id and a weak `near`: its `near` folder, confidence
  `low`, reason `near ids only`.


## BATCHES 0700 ON: osrs1 (the 2013 cache)

These are records of the OTHER revision, osrs1. Every one of its records whose internal name
osrs243 also has already takes osrs243's home (same folder, same file name, under osrs1's own
tree): what reaches you is what osrs1 knows only by type and id (`loc_6512`, `npc_2960`): the
osrs1 cache has no internal names, and osrs1's ids are NOT osrs243's (osrs1 npc 6 is a Woman,
osrs243 npc 6 an aberrant spectre), so never read an osrs243 record's home from the id.
Answer with the folders of taxonomy.md exactly as for osrs243 (the home will be made under
`scripts/<folder>/osrs1/`). Your evidence is what the record SHOWS and where it STANDS:
`text`/`desc`/`ops` (its display name, examine text and options), `placed`/`placed_areas` (the
squares of osrs1's own maps, same world coordinates as osrs243, the square table's area),
`used_by` (osrs1 records and scripts naming it), `names_records_of`, and `near` (osrs1 records
by id that already have a home through their osrs243 namesake). A generic thing (a door, a
crate, a tree, a man) standing in many areas goes to folder `general`, file `<family>.<type>`
(npcs: folder `npc`, file `<family>.npc`); one placed in one area to that area; a skill resource to the skill.
`stay` is no answer; unsure is confidence `low` with the reason.
