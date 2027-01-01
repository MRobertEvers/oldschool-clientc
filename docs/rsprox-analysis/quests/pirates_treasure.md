# Pirate's Treasure against RSProx

**Recording:** index 4378 (2026-10-25, rev 241.1, world 631, a normal world), the whole quest from Redbeard Frank [47] to the casket opened [537]. The recorder was combat 31 with an adamant scimitar.
**Other sessions used:** 4261 (rev 239: Luthas's every option, the crate's counts, tree regrowth), 1099 and 1694 (Luthas's job, Fill), 464 (rev 233: Wydin's door and crates), 4557 (Frank after the quest), 1037 (another player's gardener), 4573, 1637 and 213 (the rum broken by a teleport), 4367 (the journal's start page). `[wiki]` marks pages from the OSRS wiki's `Transcript:Pirate's Treasure`, `:Redbeard Frank`, `:Luthas`, `:Wydin` and `:Customs officer`; their moods are unverified.
**Our runs (scriptrun):** `test/quests/hunt.lua` 132/132 and `test/quests/_hunt_branches.lua` 143/143, each under three run names. Not run on the live client.

Before this pass the quest was the LostCity port: 2004 pages, no sounds, the wrong gardener, no message scroll. Bracketed ticks are index 4378 unless a session is named.

## Code

| file | what |
|---|---|
| `quest_hunt/osrs243/redbeard_frank.rs2`, `luthas.rs2`, `banana_crate.rs2`, `food_store.rs2`, `pirate_message.rs2`, `dig.rs2`, `hunt_journal.rs2` | rewritten |
| `quest_hunt/osrs243/gerrant_apron.rs2` | acts a tick after the face |
| `area_port_sarim/osrs243/wydin.rs2` | the job is a proc the back door shares; employed pages |
| `area_port_sarim/osrs243/port_sarim.npc` | Frank wanders, range 2 |
| `area_karamja/osrs243/banana_tree.rs2`, `customs_officer.rs2` | pick sound and spam lines; wiki text, ring of charos(a) answers |
| `npc/osrs243/pirate_irate_gardener.npc` | defend seq, three sounds, no wander |
| `skill_magic/osrs243/spells/teleport.rs2` | Karamjan rum breaks on the landing tick |
| `general_use/osrs243/spade.rs2`, `search_generated.rs2`; `bosses/boss_giantmole/osrs243/giantmole.rs2`; `quests/osrs243/questpoints.rs2` | the dig tile's constant; Wydin's three other crates; the mole hill's spade; jingle quest_complete_2 |
| `pack/{osrs243,torirs,torirs_extras}/varp.pack` | `varp_torirs_hunt_gardener` |

## Actions

| first | action | verdict |
|---|---|---|
| [47], [335] | Talk-to Redbeard Frank | this quest, below |
| [74] | quest list, Read journal | recorded rows, already ours (`_journals.lua`) |
| [90], [235] | Pay-fare: Seaman Lorris, the customs officer | already ported, `passenger_transports.md` |
| [120], [124] | Trade Zembo, Buy 1 rum (30 coins) | ours: same stock (3 beer, 3 rum, 1 wine) and price |
| [128..165] | pick bananas, a bare tree | below |
| [155..160] | drop five items | generic; not re-diffed |
| [177], [207], [216] | Talk-to Luthas | below |
| [193], [198], [203] | rum on the crate, Search, Fill | below; Fill was unbound |
| [225], [226], [227], [297] | Attack a Karamja man, a workbench, two Port Sarim crates | walked away from; no answer recorded |
| [226..228] | quick-prayer orb, none chosen | generic; not re-diffed |
| [250] | Take the hanging apron | below |
| [266] | Wear the apron | equips; synth `equip_fun` is not sent (Open 3) |
| [271..303] | Wydin's back door, both ways | below |
| [288] | Search the banana crate | below |
| [330] | drink a stamina dose | the recorder's kit |
| [355], [419] | Varrock and Falador tablets | already ported; the test uses both |
| [378] | the inn's stairs | same tick and tile; the landing face is missing (Open 4) |
| [386] | Hector's room door | generic door; `loc_del`, open leaf at rotation 3, `door_open`: same |
| [392..408] | Hector's chest, locked, then the key | below |
| [414], [530] | Read the message | below |
| [433] | the mole hill's spade, with none carried | was unbound; now the recorded box |
| [475], [481] | bank, withdraw a spade | generic; not re-diffed |
| [501], [521], [532] | Dig on the X | below |
| [503] | Attack the gardener | below |
| [528], [537] | close the scroll, open the casket | below |

## Teleports

| tick | move | verdict |
|---|---|---|
| [97], [242] | 3028,3223 -> 2956,3146; back to 3029,3217 | same tiles, `passenger_transports.md` |
| [359] | Varrock tablet -> 3214,3423 | in the fitted 3x3 |
| [383] | stairs 3226,3394,0 -> 3230,3394,1 | same |
| [423] | Falador tablet -> 2964,3379 | in the fitted 3x3 |

## Npc types, stances, scenes

`rsprox_npc_types.py` lists 162 types. Those of this quest: `redbeard_frank`, `luthas`, `wydin`, `zembo`, `gerrant`, the seamen, `customs_officer`, and **`pirate_irate_gardener` (3651), which nothing in our tree spawned**. `jail_pirate` and `macro_pirate` are Port Sarim jail's. The other unscripted types are passers-by of Port Sarim, Varrock and Falador (boats, event stalls, strays) and no part of the quest.
Stances: no span outside the normal one belongs to the quest. Scenes: none. No `cutscene_status`, camera line or copy; the only fades are the two crossings (row `hunt` in `CUTSCENES.tsv`).

## Stages and vars

| value | goes out with |
|---|---|
| `hunt` (71) 0 -> 1 | "Yes." to "Start the Pirate's Treasure quest?" [60], before "You've started a new quest" and the page |
| 1 -> 2 | the click that opens the key box [346], with the rum gone and the key held |
| 2 -> 3 | the message's Read [414], before the scroll |
| 3 -> 4 | four ticks into the second dig [525] |

`varp_hunt` is `perm`, transmitted. The jobs, the crate and "gardener beaten" are ours (`torirs_*`, saved, unsent): the recording sends no var for them. `current_hint_arrow` 0 -> 7 [501], and it is not cleared by his death.

## Sections

### Frank [47..66], [341..353]

All 49 pages and menus the test plays (every talk in the recording) equal the recorded text, mood and row count in order; the 50th, the mole box, is in the branches test.

| recorded | before |
|---|---|
| "Arr, Matey!" | "Arrrh Matey!" |
| "Start the Pirate's Treasure quest?", then seven pages about the Customs office | no question; the quest started on the rum page |
| the key box on the click after "...escaped with this." | same place, "... ... and hands you a key." |
| after the quest, "Arr!" returns to the menu (4557 [181..183]) | same |
| Frank walks x 3049..3053, z 3251..3254 (24 views, 101 steps) | stood still |

### Luthas and the crate [177..223]

| recorded | before |
|---|---|
| the page about Wydin's demand for bananas; two more pages on the customs officer (4261 [634..635]) | missing |
| paid: chat closed and "Luthas hands you 30 coins." on the click, the menu four ticks on (4378, 4261 twice, 1694) | same |
| Fill: `human_pickuptable`, `put_down`, the bananas and a box on one tick | unbound |
| more bananas than room: "You fill the crate with bananas." (12 for 8, 11 for 10); otherwise "You pack all your bananas into the crate." (10 for 10, 5 for 10 twice, 1) | - |
| Fill with no banana: nothing (4261 [172]) | - |
| one line: "There is some rum in here, although with no bananas to cover it. It is a little obvious." | two lines |
| one banana used: the box, then "Nothing interesting happens." on its click (4261 [1992]); the rum's box has none after | no line, no sound |

### Banana trees [128..165]

Spam line, next stage, banana and `pick` (2581) on the op tick; one a tick; a bare tree regrows full 500 ticks after its last pick (4261 [313] -> [813], [331] -> [831]). Ours lacked the sound and sent plain lines.

### The apron [250..269]

On its tile [257], face it [258], face the wall with the seq and `pick2` [259], the line and the apron [261]. Ours acted on the face's tick. It comes back 8 ticks on in the recording; ours at the engine's one respawn rate.

### Wydin's back room [276..306]

| recorded | before |
|---|---|
| refused, then "Well, can I get a job here?" / "Sorry, I didn't realise."; the job's last click walks the player in [285..286] | no menu, no job at the door |
| "Can you put your white apron on before going in there, please?" (464 twice) | "...put your apron on..." |
| the pass: `inviswall` in the slot, `wydindooropen` on 3011,3204 rotation 1, `door_open`, back in 2 ticks (2 of 2, and 464's 8); from 3012,3205 a side step first | a teleport, no locs or sound |
| the banana crate: line O, rum O+4 with the seq and `pick2`, the question O+8 (O+4 without rum, 464) | "...rum amongst the bananas.", no sound, the question at O+6 and "No" for "No." |
| potatoes, cabbages, raw chickens: the same question (464) | the first line only |

Wydin keeps walking through the talk and never turns to the player; the player faces him on his pages. Ours does the same.

### Chest and message [392..417]

Locked: the line and `locked` (2402). The key: "You unlock the chest.", "All that's in the chest is a message...", the open chest and `chest_open` on O; at O+4 the chest shut, the message in, the key gone. Ours had the open chest for 10 ticks, the message at O+10, no sound and no first line. Read fills `messagescroll_handwriting` (222), eleven rows, then script 2524 and the main modal; ours was a message box.

### The dig and the gardener [501..525]

| recorded | before |
|---|---|
| the first dig brings up `pirate_irate_gardener` beside the digger, facing him: "First moles, now this! Take this, vandal!", a hint arrow, his first strike on the same tick | if a park gardener was within 10 tiles, that one said "Hey, leave off my flowers!" |
| one tile off here, two in 1037 (he steps up first) | - |
| strikes every 4 ticks [501], [505], [509], [513]: `human_farmersfork_stab`, `farmersfork_stab`; 4 hits, all 0 | - |
| defends with `human_farmersfork_def`; `human_hit` as each hit lands; `human_death` and its sound; gone in 2 ticks, bones | punch block, silent |
| the second dig [521]: line, `human_dig`, `digspade`; O+4 "and find a little chest of treasure.", stage, points, casket, scroll, `quest_complete_2` | "and find a small casket.", quest_complete_1 |
| a later dig [532]: "It seems a shame..." with the seq and sound | the line only |
| the casket [537]: a line and `chest_open`; the ring in its slot | a message box |

His levels are the cache's (hitpoints 7, defence 7, attack and strength 1). `npc_block_inventory.py`: no kind recorded and never sent.

### Rum and teleports

"Your Karamjan rum gets broken and spilled." with the bottle gone on the landing tick (4573 [922] a tablet, 1637 [598] a spell, 213 [1100] a relic); 4573 kept the banana-stuffed bottle. Ours let it through.

### Journal

Not started (4367 [771]) and stage 1 without rum [74] are recorded. Every other state is LostCity's, which its authors copied from videos of the real journal; unverified.

## Open

1. **Scroll at rev 243.** The recorded scroll has two lines. The 800 Cooking xp came on 3 November 2026 (wiki; the rev 243 dbrow has it), so "800 Cooking XP" and its place are unverified. A rev 243 completion settles it.
2. **Music at the Musa Point quay.** Jagex plays Sea Shanty (92) at 2956,3146 [98]; ours plays Jungle Island (172). Square 46_49 has both in other sessions, so the boundary is finer than our per-square music. Shared, not changed. **Fixed 2027-01-01:** the square table was corrected from 1,550 sessions (docs/audio/music_regions.tsv).
3. **Equip sounds.** Wearing the apron sends `equip_fun` (2238) [266]; ours sends nothing, for any item checked here.
4. **Landing face on stairs.** [383] faces 3234,3394; `maplink` rows have no facing.
5. **Karamja diary.** [133..147] and [237] tick `atjun_easy_banana` and `atjun_easy_boat_sarim` with their lines. This tree has no Karamja diary.
6. **Port Sarim jail's snore** (`troll_snore` at 3019,3185, range 5, every 5 to 7 ticks) is not sent.
7. **The chest key after the message is read.** The wiki says it snaps; no source gives the line. Ours still opens the chest.
8. **The gardener left behind.** He goes when the player "runs away" (wiki); 15 tiles is a guess. Whether a beaten gardener stays beaten over a logout is unknown (ours: yes).
9. **Dig area.** The recorder dug only on 2999,3383; ours accepts one tile round it (LostCity).
10. **Unrecorded pages** ([wiki]): Frank's "No.", no rum, banana rum, lost key, casket; all of the customs officer; Wydin's counter and no-apron pages; the full crate's boxes. "I see no reason to do that." and the rum already at Wydin's are LostCity's. The door's refusal without the quest is a guess. Karamja gloves' half fare is not built.
