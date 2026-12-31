# Tribal Totem against RSProx

**Recording:** index 4458, recorded 2026-11-02, rev 241.1, world 495 (a normal world). The whole quest, from Kangai Mau [175] to the scroll [1483]. The recorder was combat 47, Thieving 37, Hitpoints 29, with Rune Mysteries and Plague City done. It is the only session on the index that writes varp 200 (`totemquest`) or clicks the quest's own locs. Other sessions used: 4573 [324] (Kangai Mau after the quest), 4423 (Cromperty), 28 / 23 / 36 sessions for where Horacio, Kangai Mau and the GPDT employees walk, 4375, 4489, 3253 (manholes), 4431, 4433, 4395, 4417, 3122, 3181 (`stairstop` landings).

**Our run:** `test/quests/totem.lua` follows the recorded flow; `test/quests/_totem_branches.lua` takes every other branch. Bracketed ticks are the recording's.

**Tools:** `rsprox_actions.py`, `rsprox_interact.py`, `rsprox_pages.py`, `npc_routes.py`, `npc_block_inventory.py --ours`, `rsprox_npc_types.py`, `content_asset_inventory.py`, `player_bas_spans.py`, `rsprox_player_hits.py`, `wirelog_tells.py`, `ticklog_tells.py`. The pages, journal rows and book rows were diffed as strings against our `TORIRS_SCRIPTRUN_WIRELOG`.

## Code

| file | what |
|---|---|
| `quest_totem/osrs243/totem_mansion.rs2` | crates and labels, the two mansion doors, the lock, the trapped stairs, the chest (rewritten) |
| `quest_totem/osrs243/totem_journal.rs2` | Jagex's rows as sent (rewritten) |
| `areas/area_brimhaven/osrs243/kangai_mau.rs2` | start, hand-in, completion (rewritten) |
| `areas/area_ardougne_east/osrs243/wizard_cromperty.rs2` | Cromperty's pages and his cast; the GPDT employees |
| `areas/area_ardougne_east/osrs243/ardougne_east_thin.rs2` | Horacio's moods and wraps |
| `areas/area_ardougne_east/osrs243/guide_book.rs2` | the guide book, three spreads as sent (was four, re-wrapped) |

## Stages and vars

| var | value | when | ours |
|---|---|---|---|
| `totemquest` (200) | 1 | with "Ok, I will get it back." after "Yes." [196], and the "You've started a new quest" line | was set with no line; now the same tick |
| | 2 | on the click of the label box [731], with the label's removal | was right; the removal now follows the stage |
| | 3 | on the click before "Well... I guess we could do it now..." [789] | matched |
| | 4 | on the teleport tick into the mansion [954] | matched |
| | 5 | on the click of "You hand over the Tribal Totem." [1483] | was a queue; now on the click |
| `totemquest_combodoor_code1..4` (14807..14810) | 1 on every open [1003], [1054]; one step a press; A left is 1 -> 0 then 0 -> 26 in two writes ([1059], [1063], [1069]) | | was one write; now two |
| `varp_torirs_handelmort_traps_disabled` | lock solved, trap found | never on the wire | server only, `perm` |

`totemquest` is `perm`, sent. The two spare varps `varp_199`/`varp_201` were never written in the recording.

## Sections

### Kangai Mau [175..211], [1471..1500]

| recorded | before | now |
|---|---|---|
| option 1, then "Tell me of this mission.", two pages, "Why does he have it?", his answer, `Start the Tribal Totem quest?` Yes/No | LostCity's three nested menus, no confirm | recorded order |
| after Yes: "Ok, I will get it back.", "Best of luck...", "How can I find Handelmort's house? Ardougne is a big place...", "I don't know Ardougne. You tell me." | the last two were a separate option ("Ardougne IS a big place") | copied |
| his long pages are `chatneu3` | happy, forced line breaks | copied |
| [1483] on the box's click: totem gone, stage, 1 quest point, 5 swordfish, scroll "1 Quest Point / 1,775 Thieving XP / 5 Swordfish", jingle 154 | a queue; fish listed first; jingle 153 | copied |

"I'm in search of adventure!", "Who are the Rantuki tribe?" and "No." are the wiki transcript's, moods unverified.

### The depot [280..345], [702..805]

| recorded | before | now |
|---|---|---|
| "Welcome to GPDT!", "...in ALL of Gielinor!" | RPDT, RuneScape | copied |
| horn crate [326], [720], [756]: the label in the pack with the box ("It says:" + blue address), nothing after the click | label after the click, then "This crate is securely fastened shut." | copied |
| a second label comes off at stage 2 [756] | given | same |
| teleport crate: two boxes; after the swap the second is the mansion's address ([749..750], also in the mansion [961..963]) | three boxes after the swap | copied |
| label on it [728..731]: "...the delivery address label over..." | "delivery label" | copied |
| a second label on it [765]; a label on the horn crate [335] "Nothing interesting happens." | same | same |

With a label in hand the crate gives the wiki's "gluey outline" box; a full pack drops the label (wiki). Before the quest it gives LostCity's line (unverified).

### Cromperty [589..699], [909..954], [1145..1162], [1275..1291]

Pages: "GPDT", "The Gielinor Parcel Delivery Team", three moods and one forced break corrected. The teleport, 4 of 4 casts, from the last page's click C:

| | recorded | before | now |
|---|---|---|---|
| C | say, `curse_casting` h92, projectile `curse_travel` 61/100/16/128 h124, `curse_impact` h124 delay 100, no sound | no projectile, delay 70, synth `curse_all` | copied; 0 mismatched lines |
| C+4 | the move: 2649,3271 before the delivery, 2638,3321 after | C+5 | C+4 |

One of the four casts [695] has synth 3424 on its tick; the same synth goes out alone at [10], [490], [1024], [1325], so it is not the cast's. After the quest he has no signal (wiki, with "Oh well, never mind.").

### Horacio [376..421]

Same pages; two moods, forced breaks removed. He walks: never more than 2 tiles from 2635,3311 in 28 sessions. Ours stood still; now `wander`, 2.

### Doors

| recorded | before | now |
|---|---|---|
| combination door in [1077], [1167], [1296], out [1080]: `inviswall` in its slot, `inactiveposhdoor` on 2633,3323 rotation 1, both for 2 ticks, `door_open`, the player stepped across | a bare teleport, no locs, no sound; from the far side only onto the door tile | copied, same locs and ticks |
| front door from the hall [1083]: the same at 2635,3321 | same defect | copied |
| front door from the street [477], [1087]: the line, no sound | same | same |

### The lock [1001..1074]

Opens on arrival; Enter sends the line and closes ("This combination is incorrect." [1045], [1049], [1053]; "The combination seems correct!" [1074]). Ours closed first; now the recorded order.

### The stairs [1190..1199], [1301..1309], [1364..1367]

| recorded | before | now |
|---|---|---|
| trap: L+1 face; L+2 the line, `locked`, fade out; +3 "You have fallen through a trap!", 2640,9719,0, fade in; +6 the hit, overlay closed | the player first walked up 3 tiles; no fade | same ticks and packets |
| damage 5 from 29 hitpoints | a fifth + 1 (6) | a fifth, rounded down (5 from 28 or 29) |
| investigate: the box on L+1 | walked up first | on L+1 |
| up: line and move on the op tick, to 2632,3321,1 | 2631,3321 | copied |
| down: L+2, to 2631,3325,0 | 2632,3321,0 (the tile below) | two `maplink_landings.dbrow` rows |

The way down is recorded once, from 2632,3321. That the other tile at the head (2631,3321) lands there too is assumed: in 4458, 3122 and 3181 a `stairstop` landing does not keep the player's offset, but no session shows one staircase left from two tiles.

### The chest [1343..1351]

Open: spam line on the op tick, `human_openchest` + `chest_open` a tick on, the open chest a tick after. Search: `human_closechest` + `chest_close` + the totem on the op tick, the shut chest and the item box a tick on. Ours sent the line after the lid had moved, played neither the search's animation nor its sound, and used a plain message box. Now 0 mismatched lines on both.

### Journal

20 of 20 distinct recorded rows match with their tags: stages 1 ([214], [355], [631]), 2 [736], 3 [796], 4 with the totem [1353], complete [1502]. The overview's start text [74] was already recorded.

### Pages

70 distinct pages recorded. The main test sends 65 of them with the same text, breaks and mood; one of those wraps a word earlier because the test account's name is longer. The other 5 (Garv x3, the silk merchant, Barnaby) are in the branch test, which compares their text.

## Actions

| action | verdict |
|---|---|
| Kangai Mau, GPDT employee, both crates, label use/drop/examine, Horacio, both quest doors, the lock's buttons, the stairs, the chest, Cromperty | this quest, above |
| journal, quest list, overview x6 other quests | the journal above; the rest is the shared list |
| Ardougne tablet x2 [89], [220] | recorded break already ported; driven in the test |
| Captain Barnaby op3 x2 [117], [1416] | already ported; driven |
| Captain Barnaby Talk-to [253] | was LostCity's; now the three-port talk, Rimmington first |
| gangplank `ardougneshipplank_off` | same landing 2772,3234; driven |
| Garv [159] | matched (branch test) |
| silk merchant [230] | our type `silk_merchant_ardougne` had no Talk-to binding; bound |
| boxes, boxes3, crate3 | matched in script |
| drawers1/drawers3 open and search | matched in script (seq, `drawer_open`, the change a tick on) |
| poordoor, poshdoor, castledoubledoorr | matched: 62, 81, 62 |
| yard gate `metalgateclosedl` x6 | sound was `door_open`; now `grate_open` (69). The 3-tick inactive leaves are open, below |
| guard dog [429], [433] | bite sound was `wolf_attack`; now `dog_attack` (3 of 3). The recorder never landed a hit |
| guide book [849..879] | rewritten: 3 spreads, every row as sent |
| Cromperty Teleport [562], the mine's portal [574] | ported before from 4423; the portal's line is now spam [578] |
| locked sewer door picklock3_r [1208] | bound; the line was not driven |
| sewer ladder [1228], [1242]; manhole [1235..1240] | ladder same; manhole: no climb seq, spam lines, `coffin_open`, the move on the op tick; Varrock's lands on 3237,9858 |
| bank booth, stamina potions, run button | generic, not diffed |
| port task board [259], port task master [1429] | no answer recorded before the recorder moved on |
| walk back at [339..342] | the recorder walked off; no answer |

## Teleports

Every row of the inventory is above: tablet x2, Barnaby x2, gangplank x2, Cromperty's quest cast x4, his mine cast and the portal, the trap, the ladder x2, the manhole, the stairs up and down.

## Npc types, stances, scenes

102 types were added; none of the quest's is unscripted. The 20 with no script are pets, fishing spots, bankers, contract clients and boat crew. No quest-named cache asset is unused. The one player stance [0..end] is the recorder's staff. No cutscene: no `cutscene_status`, camera line or copy; the six fades are Barnaby's two crossings and the trap, two each.

| block | recorded | ours |
|---|---|---|
| facing | the player for the talk, reset on leaving, for all five | same source (the talk); the counts follow how often each is talked to |
| say | Cromperty x5 (4 quest, 1 mine) | 4 of 4 quest casts |
| spotanim | Cromperty 108 x5 | 4 of 4 |

## Open

1. **The sewers' music.** The square 41,151 plays Crystal Sword (169) every time: [1199], [1241], and 4 of 4 in index 1609. `torirs_server_music_regions.gen.h:509` has it, but `music_area_pick` (`torirs_server_world.c`) picks any track of the song's area, which is the Wilderness: ours played Inspiration (96) and unlocked over 30 Wilderness tracks. Engine; not changed.
2. **Double metal gates** swap to `inacmetalgateopenl/r` for 3 ticks, then to `metalgateopenl/r` (20 of 20 gates in the 43xx-46xx sessions, [370] -> [373]). Ours goes straight to the open leaves. Shared door code (`doubledoors.rs2`).
3. **Climbing the disarmed stairs** [1309] sends no facing reset; ours sends one with the move. Engine.
4. **The trap's damage** is fitted to one fall (5 from 29). A fall at other hitpoints would settle the rounding.
5. **Unrecorded, from the wiki or LostCity:** Kangai Mau's other options and "No.", Horacio's "Do you need any help?", Cromperty's leaving line and lost signal, investigating below Thieving 21, the empty chest, closing the chest, the horn crate before the quest, with a label held and with a full pack, the journal at stage 4 without the totem, the wheels' Z -> A step, a full pack at the hand-in. A second playthrough that takes them would settle each.
6. The guide book's four headings with text straight under them carry a `</col>` Jagex does not send; our row split would otherwise colour the text.
7. The client was not run: the lock's letters are drawn by its script, and the tests read the server's wheels instead.
