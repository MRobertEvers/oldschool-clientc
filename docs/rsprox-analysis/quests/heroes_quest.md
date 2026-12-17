# Heroes' Quest from RSProx

> **2026-12-17:** the per-npc ledgers this page names (`npc_stats/`, `npc_combat/`,
> `npc_movement/`: the `.stats`, `.combat` and `.move` files) were deleted; an npc's
> stats, anims, sounds and movement are its record's block (the file
> `pack/<world>/npc.packsources` names). Read a ledger below as that record.

Rebuilt 2026-12-02 from two rev 243 sessions recorded the same afternoon:

| index | what | ticks |
|---|---|---|
| 4731 "Heroes Quest" | the whole quest on the **Black Arm** side (Katrine), start to scroll | 5625 |
| 4732 "Heroes Quest Helper" | the **Phoenix** partner (had finished the quest; heroquest 15, phoenixgang 10) inside Brimhaven: the misc key, the kitchen, the panel, the side door, the kill on Grip | 1082 |

4732 runs 4550 ticks behind 4731: Grip's line is 4732 [579] = 4731 [5129].

Both were `failed` on the index (`no prot table for revision 243`). They were transcribed with the
rsprox-c 1.0.6 jars (a classpath copy with `-1.0.5.jar` -> `-1.0.6.jar`) and a rev 242 master index
spliced into the `.bin` (`tools/rsprox/splice_master_index.py`, originals kept as
`idx<N>.rev243mi.bin`). Search still cannot see them.

The Phoenix side's own talk (Straven, Alfonse's gherkin, Charlie, the hand-in) is in neither session.
It is the wiki's (Transcript:Heroes' Quest), and every such page says UNVERIFIED for its mood.

## Stages (varp 188 `heroquest`, `scope=perm transmit=yes`, quest_hero.varp)

| value | constant | written on | recorded |
|---|---|---|---|
| 1 | started | the continue of the second item page, with "You've started a new quest" and the hints menu | 4731 [497] |
| 7 | blackarm_gangmember_spoken | Katrine's last page's continue | [3136] |
| 8 | blackarm_hq_door_unlocked | the continue of "You hear the door being unbarred from inside." | [3519] |
| 9 | blackarm_id_papers_obtained | the continue of "I volunteer...", with the papers | [3615] |
| 10 | blackarm_mansion_unlocked | Garv's last page's continue | [4320] |
| 11 | blackarm_id_papers_given | the continue of "You hand the ID papers over to Grip.", with the menu | [4766] |
| 12 | blackarm_looted_chest | the chest box's continue, with the candlesticks and the chest shut | [5354] |
| 13 | blackarm_obtained_armband | the continue of "Katrine gives you a master thief armband." | [5463] |
| 15 | complete | Achietties' last page's continue, with the three items and the scroll | [5588] |
| 2..6 | phoenix_* | LostCity's values (unrecorded); the Black Arm ones match the recording | - |

`last_quest_*` / `last_started_*` / `last_completed_*` go out with each write (recent_quests.rs2, engine).

## Action inventory (rsprox_actions.py), with a verdict per row

**This content** (each has a section below): Achietties Talk-to and the door herodoor_l / herodoor_r;
Gerrant; harralander + vial; slime + Harralander potion (unf); drink blamish oil; rod on oil;
fire_bird Attack; hot_feather Take (x4); Telekinetic Grab on hot_feather; bucket of water on
hot_feather (default "Nothing interesting happens."); herorockslide op1 / op2; ice_queen Attack;
ice_gloves Take; high_priest_of_entrana; entrana_monk op2 (Attack: a misclick, generic combat);
lavafish, the lava eel on 100_dave_stove (generic fishing and cooking, rows exist); Katrine; Alfonse
op1 and op3 (Trade); herokitchendoor; grubordoor; Grubor; Trobert; id_papers dropped and taken back;
garvdoor; Garv; pirate_guard and pirate2 Talk-to; poshdoor, chestopen, cupboardhigh, drawers2,
woodenstairs, chestclosed, crates, sacks, poordoor (generic doors and searches, each answered with
the generic line); pete_treasuredoor op1 and keys; gripcbshut / gripcbopen; Grip Talk-to and Attack;
misc_key on a player (the give, below); grip_keys Take; shutcandlechest / opencandlechest;
petecandlestick Inspect, Drop, Take, Use on Katrine; quest_rating; achietties use of the oily rod
("Nothing interesting happens.", default). 4732: misc_key Take and Inspect; herokitchendoor;
herokitchenpanel; boxes2 ("There is nothing interesting in these boxes."); pete_sidedoor op1 and
misc_key; Grip Attack.

**Generic content the session exercises**, checked in passing: banks, the GE (black armour bought),
Harry's shop, Motherlode Mine (the session's first 240 ticks), the games necklace, ring of dueling,
glory, burning amulet (with the level 41 Wilderness confirm), the Varrock / Camelot / Falador /
Ardougne teleports, Captain Barnaby and the Ardougne gangplank, the Entrana monks' boat (its Talk-to
page "All is satisfactory..." is in monk_of_entrana.rs2; the old test still expected the 2004 flow,
fixed), the Taverley Dungeon ladders and webs, the Lava Maze, prayers, stamina potions, burying bones,
eating, the world map, the stats skill guide, the friends list. **The recorder's own kit**: magic
shortbow (i), rune arrows, the special attack, the boat spell refusal.

**Teleports**: every row is a spell, a jewellery rub or a boat (generic, above). Two are the quest's
own: the White Wolf Mountain ladders (maplink rows, walked by test/quests/hero.lua) and the
woodenstairs in the mansion (generic stairs).

## Npc types (rsprox_npc_types.py, both sessions, quest regex)

343 types, 0 quest-named and not scripted. The quest's cast: achietties, gerrant, harry, fire_bird,
ice_queen, high_priest_of_entrana, entrana_monk, katrine, alfonse_the_waiter, grubor, trobert, garv,
grip, pirate_guard, pirate2, charlie_the_cook (4732 only passes him). The rest are world npcs, pets
and other players' followers.

Stances (`--bas`, player_bas_spans.py): 119 `[bas]` blocks, all the normal human set: nothing to port.
Cutscenes: none (the `cam_reset` / `minimap_toggle 0` lines are logins and boats).

## Sections

### Achietties (areas/area_heroes_guild/osrs243/achietties.rs2)

| R (4731) | ours before | now |
|---|---|---|
| "Start the Heroes' Quest?" Yes./No. after the second page [491] | a 2004 two-row menu | recorded |
| "Well, you seem to meet our initial requirements..." [495], "The three items required..." [496], chatneu3 each | 2004 text ("you have a lot of quest points") | recorded |
| stage 1 + start line with the hints menu [497] | no start line | recorded |
| hint page then the talk ends ([540] -> [543]) | same | same |
| "I'm sure you have relevant contacts..." (no "the") [540] | "the relevant" | recorded |
| in progress: "How goes thy quest adventurer?" chatneu1, "It's tough..." chatcon1 [520] | quiz mood | recorded |
| the hand-in [5578..5588]: pages, then on the last continue stage 15, the items, the scroll | a queued completion, "Hero's Guild" typos | recorded |
| scroll: 1 Quest Point / Access to the Heroes' Guild / " A total of 29,232 XP spread" / over twelve skills, dragon battleaxe 78,128 [5588] | "3075 Attack XP|..." rows | recorded |
| the door before the quest: Achietties' talk ([523] -> [526]) | same | same |
| the door after: both leaves inviswalls, inaccastledoubledoorr/l inside, nicedoor_open, the step across, back 2 ticks on [5609..5611] | a one-tile teleport | recorded |

Wiki only: the skill-level warning box, the "requirements not met" pages, "No." and "I'll start
looking...", the raw-eel answer.

### The lava eel (gerrant.rs2, oily_fishing_rod.rs2, brew_potion.rs2)

| R | ours before | now |
|---|---|---|
| Gerrant's greeting chatneu2 [922]; "Lava eels eh?" chatquiz4 [935] | happy, neutral | recorded |
| the slime on the box's continue [953] | before the box | before the next page, as recorded |
| slime + potion (unf): the tick after the use, the line, human_herbing_vial, grind, oil in the slime's slot, **a sample bottle (empty_dye_bottle)** in the potion's, 80 Herblore XP, no make-menu [1031] | the make-menu brew, nothing left in the vial's slot | recorded (~hero_mix_blamish_oil) |
| drink: player chatcon1 "You know... I'd really rather not." [1033] | ~chatplayer (neutral) | recorded |
| rod on oil: the tick after, the oily rod in the rod's slot, an empty vial in the oil's, the objbox [1052] | a game message | recorded |
| a full pack at Gerrant | an invented line | the slime on the floor (UNVERIFIED) |

### Entrana and the firebird

| R | ours before | now |
|---|---|---|
| High Priest: "Ask about the Heroes Quest." / "Make polite conversation." after the greeting, pages [2469..2495], with the ice gloves already held | none ("deferred") | recorded |
| monk's firebird pages | none | wiki (UNVERIFIED moods) |
| firebird: 5 hp, firebird_update_attack/defend/death, terrorbird sounds 832/834/833 [1570..1572], [2545..2551] | same (generated) | same |
| drop on the del tick, 5 after the death seq: bones (despawn 200, the killer's), hot_feather (despawn 100, private, never public), "Untradeable drop: Fire feather" [1577], [2556] | obj_add (owned, public after) and no line | recorded |
| respawn at 2847,3386 [1611] | **two firebirds**: m44_52 2847,3386 and a generated rsprox_world row 2837,3385 (its wander median) | the generated row removed; rsprox_spawns.py HAND_PLACED keeps a re-run from adding it |
| no gloves: "Ouch!" on the op tick, two ticks on the hit (current hp/8 + 1: 9, 8, 7) and the line [1581..1583], [1602..1604], [2563..2565] | the hit first, the line, then "Ouch!" | recorded |
| Telekinetic Grab on the feather: "I can't use Telekinetic Grab on this object." [1619] | the grab worked | recorded |

### White Wolf Mountain and the Ice Queen

| R | ours before | now |
|---|---|---|
| rockslide Investigate: the line [2025] | same | same |
| rockslide Mine from the west [2032..2041]: swing O, O+2, O+4; rockslide2 O+1, rockslide4 O+3, invis2x2 O+5; walked across O+6..O+8; the slide back O+9 | swing once; changes on O, O+2, O+4; inviswall_no_blockrange | recorded |
| Ice Queen: human_unarmedpunch with unarmed_punch (2566), human_unarmed_def, human_death, ice_warrior_hit 530, female_death 505 [2225..2294] | attack sound null, defend human_unarmedblock | recorded (quest_hero.npc) |
| drop two ticks after the death seq: ice_gloves despawn 200, private, "Untradeable drop: Ice gloves" [2294] | obj_add, no line | recorded |

### Katrine (areas/area_varrock/osrs243/katrine.rs2)

| R | ours before | now |
|---|---|---|
| on the quest before her word: Hey./Hey., two rows "Who are all the other people here?" / "Is there any way I can get the rank of master thief?" [3104..3111] | a 2004 three-row menu | recorded |
| the master-thief pages, stage on the last continue [3115..3136] | 2 invented pages | recorded |
| a member after it: "So I'm part of the gang now?" / "Who are all the other people here?" / "Teach me to be a top class criminal!" [3316..3346] | the 2004 menu | recorded |
| with the candlestick: no greeting, "Who are all those people in there?" / "I have a candlestick now." [5425], [5451] | the member menu with a row added | recorded |
| the hand-in [5453..5463] | an invented line | recorded |
| too early | none | wiki (UNVERIFIED) |
| the candlestick used on her: "Nothing interesting happens." [5448] | same (default) | same |

### Brimhaven: Grubor, Trobert, Garv (quest_hero/scripts)

| R | ours before | now |
|---|---|---|
| Grubor through the door: "Yes? What do you want?" chatneu1, the four words, "Eh? ..." chatcon1, the right one, the box, stage on its continue [3479..3519] | the stage before the box | recorded |
| the door after: inviswall + inactiveposhdoor on the far tile turned one step, door_open, the step, back 2 ticks on [3522..3524] | a teleport, no locs or sound | recorded (~hero_door_pass) |
| "The door won't open." once, two ticks after a wrong word [3495] | - | not modelled: nothing in the recording says what decides it |
| Trobert [3559..3615]: every page; the stage and papers on "I volunteer"'s continue | 2004 text ("desserting the Black Knight Foretress") | recorded |
| Trobert with the papers: "How are you getting on with those ID papers?" / "Fine thanks." [3634] | "How's it going?" | recorded |
| lost papers: player chatsad1, the spare on that page's continue, Trobert chatneu3 [3663..3665] | 2004 text | recorded |
| Garv by the door and by Talk-to [3855..3874], [4301..4320]; the stage on the last page; the door a walk-through after [4322..4325] | Talk-to offered a menu first; "Hertigen" | recorded |
| Alfonse: "Yes please." opens the shop [3460]; the Karambwan answer and its menu [3917..3924] | no Karambwan branch | recorded; the Lubufu answers are the wiki's |
| the kitchen door to a Black Arm player: "This door seems to be locked..." [3912] | same | same |
| pirate guard: "Hello!" chathap1 [4605], [5223], [5303] | neutral | recorded |

### Scarface Pete's mansion (brimhaven_scarface_mansion.rs2, grip.rs2)

| R | ours before | now |
|---|---|---|
| Grip reporting in [4615..4766]; papers, stage and menu on the box's continue | the stage before the menu | recorded |
| Talk-to at 11+ opens the menu with no greeting [4850] | same | same |
| "So what do my duties involve?" has no player line [4863]...; then treasure / sort / anything; after treasure, duties / sort; "sort my room out" ends it [4846], [4852] | a player line, and the menu after "sort" | recorded |
| Black Arm Attack: page + box [5169..5179] | none (deferred) | recorded |
| cabinet: open on the op tick for 500 ticks (4732 [1057] shut) [5108]; the guard's page chatcon2 | "drinking cabinet", confused | recorded text |
| "He won't notice me...": Grip says his line and walks on the continue, to 2777,3198, turns back 8..15 ticks after the line, back to 2774,3191 [5129..5277], 4732 [579..734] | npc_walk with the player held 6 ticks | npc queues: walk, hold 15, walk home, wander |
| the box and the whisky when Grip is on the lure tile [5143] or dead [5311] | never | recorded (one instance each) |
| Grip's wander: inside 2773..2775 x 3191..3193 | wanderrange 5, moverestrict indoors (stopped him in the doorway) | wanderrange 1, moverestrict normal (quest_hero.npc, npc_movement/g/grip.move authored) |
| a pirate guard in the doorway column stops him short [5231] | - | the same in ours (npcs block npcs) |
| treasure door: "The door is locked." [4571]; keys: the line and the walk-through on the op tick [5339] | a teleport; the keys gated on stage | recorded |
| the chest: "You open the chest." and the open chest on the op tick [5347]; the box; on its continue one candlestick in the pack, one on the floor (private, despawn 200), stage 12, the chest shut [5349..5354] | two into the pack, the chest open 500 ticks | recorded |
| Inspect on the key and the candlestick: an objbox [5430], 4732 [511] | none | recorded |
| 4732: the side door "This door is locked." [527]; the key: the walk-through [532] | a teleport | recorded; the in-quest Phoenix player's line after the box is the wiki's |
| 4732: the kitchen door [483] and panel (inactivesecretdoor) [499] walk-throughs | teleports | recorded |
| Grip's death: human_death, the keyring two ticks on [5291..5293] | same | same; the keyring's owner is OPEN |
| the key used on the partner: the giver walks up; "Drop your key for <name> to take?" Yes/No; on Yes the key leaves the slot with put_down and "<name> can now take the item from the ground."; it lands on the PARTNER's tile, theirs only (despawn 200, not never-public), with "<col=ef1020><giver> has dropped something for you to take.</col>" to them [5006..5011], 4732 [461..466] | the packet had no handler (rev 243 sends OPPLAYERT with the item; the adapter names it OPPLAYERU) | recorded: the engine routes OPPLAYERU to `[opplayeru,<obj>]` with the partner as the secondary player; ~hero_give_to_player for the key and the candlestick (its question by analogy). Selftest `TORIRSSERVER_SELFTEST_OPPLAYERU_ONLY=1`: 9/9, and 4 failures on a build without the route |

### The journal (hero_journal.rs2)

18 opens in 4731: stage 1 [504] (and [1200] oily rod, [2882] raw eel), 7 [3236], 9 [3621], 10 [4326],
11 [5319]. Rows sent verbatim as rows. The recording colours them with `@qj_highlight@` /
`@qj_normal@`, client translation keys that no earlier rev 243 session uses (Family Crest's 4680
journal is `<col>` tags) and that this cache's clientscripts do not define, so each key is written
as `<col=800000>` / `<col=000080>`. The item rows read the backpack only ([3236]: the cooked eel and
the feather banked, both unstruck).

UNVERIFIED: stages 8, 12, 13, the Phoenix stages (struck rows are the wiki's, current rows
LostCity's), the feather / cooked eel rows with the item in the pack, the completed journal.

## Wire audit (test tick logs against 4731/4732)

Black Arm run (test/quests/hero_blackarm.lua, 83/83): each walk-through puts inviswall in the door's
slot and inactiveposhdoor on the far tile turned one step, with door_open (62), and both back two
ticks on: Grubor in and out, Garv in, the treasure door (4/4). The cabinet goes to gripcbopen on the
op tick. The candle chest opens on the op and shuts on the box's continue. Grip says his line on the
continue and walks the doorway column. Phoenix run (test/quests/hero.lua, 287/287): the kitchen door,
panel and side door the same way.

Not matched: Grip's first steps. Ours go diagonal 2776,3193 -> 2777,3194; Jagex's go 2776,3193 ->
2776,3194 -> 2777,3194 ([5131..5132]). Our npc_walk takes the diagonal that Jagex's route avoided.

## Tests

- test/quests/hero.lua: the Phoenix route, updated to the new pages (start confirm, Straven, the oil
  mix's sample bottle and the rod's objbox, Straven's hand-in), plus two generic drifts it had
  (Velrak's objbox, the Entrana monk's "All is satisfactory." page). 287/287.
- test/quests/hero_blackarm.lua (new): the recorded route. ::hero_partner_kill stands in for the
  Phoenix partner's kill (owner ruling 2026-09-23 on partner affordances). 83/83.

## Open

- **Grip's keyring owner**: Jagex's has none (4731 [5293]); ours is the killer's until it turns
  public. DEFECTS.tsv CONTENT-GRIP-KEYRING-OWNED.
- The Phoenix side's own talk (Straven, Alfonse's gherkin, Charlie, the hand-in) and its journal:
  only a Phoenix player's in-quest recording would settle the moods and the menu positions.
- "The door won't open." at Grubor's door (4731 [3495]): one instance; what decides it is unknown.
- The firebird's feather drop after the quest: kept off after completion (the earlier audit);
  unrecorded either way.
