# Shield of Arrav against RSProx

**Recordings (rev 241.1, world 433, a free world, 2026-10-25), one playthrough by two players:**

- **index 4384**, the Black Arm Gang's side: from the bookcase [212] to the scroll [1017]. The recorder was combat 32. Reldo's first talk and the start are before it opens (phoenixgang 1 at login).
- **index 4385**, the Phoenix Gang's side: the quest overview [37], Reldo's first talk [284], the start [314], to the scroll [1171]. Combat 45.
- The two are the same minutes on the same world: 4385's tick is 4384's plus 168 (the key dropped at 4385 [802], landed at 4384 [634]; Jonny's death seen by both, 4385 [655], 4384 [487]).

**Other sessions:** 1689 [2819..3099] (rev 227: the start to Katrine, by other answers), 1694 [213..428] (rev 227: Katrine to the king), 3201 (rev 232: a finished Black Arm member at Straven's and at the store's door), 3202 (rev 232: the empty cupboard), 1647 (rev 226: Baraek's furs, Charlie before the November 2024 rewrite), 4731 (rev 243: Katrine's member talk, `heroes_quest.md`), 4635 [7510] (the king's lamp).

**The quest needs a second player, and both recorders were each other's.** Nothing went through the trade window. Each used the item on the other player, was asked "Drop your key for X to take?", and the item landed on the other's tile, theirs alone (below, "What changes hands").

**Our runs** (scriptrun, names `qa`, `kx`, `zm`, all green under each):

| test | what | rows |
|---|---|---|
| `test/quests/blackarmgang.lua` | 4384's route, end to end | 109/109 |
| `test/quests/blackarmgang_phoenix.lua` | 4385's route, end to end | 98/98 |
| `test/quests/_blackarmgang_party.lua` (`--bots 2`) | the hand-overs between two real players | 50/50 |
| `test/quests/_blackarmgang_branches.lua` | every page, refusal and journal state neither route shows | 162/162 |

In the two route tests the other player is `::blackarmgang_partner`: it drops what they would drop, on this player's tile. `hero.lua` (287/287) and `hero_blackarm.lua` (83/83) stay green.

## Code

| file | what |
|---|---|
| `quests/quest_blackarmgang/osrs243/quest_blackarmgang.rs2` | bookcase, the three gang doors, chest, cupboard, crossbows, Inspect, use-on-player, certificate, completion, the save migration |
| `.../arrav_book.rs2`, `.../blackarmgang_journal.rs2`, `.../quest_blackarmgang.npc`, `.constant` | the book, the journal, the Weaponsmaster, the stages |
| `areas/area_varrock/osrs243/{reldo,tramp,katrine,baraek,straven,weaponsmaster,curator,king_roald}.rs2` | the talks |
| `drop_tables/osrs243/jonny_the_beard.rs2` | his talk and drops |

## Stages and vars

| var | value | goes out with | recorded |
|---|---|---|---|
| `reldo_met` (varbit 11509) | 1 | "Sounds like a very noble goal!" | 4385 [289] |
| `phoenixgang` (varp 145), `shieldofarrav` (varbit 13716), the start line | 1, 1 | "I'm not sure where the book is mind you..." | 4385 [314] |
| `phoenixgang` | 2 | the book's Read, on the op tick | 4384 [220], 4385 [326] |
| `blackarmgang` (varp 146) then `phoenixgang` | 1, 3 | "There are rumours that they are based..." | 4384 [237], 4385 [353] |
| `soa_charlie_met` (11510) | 1 | "You never know. You'll find a lady..." | 4384 [332] |
| `blackarmgang` | 2 | Katrine's "Great! Apparently..." | 4384 [411] |
| `soa_weaponmaster_dead` (11513) | 1 / 0 | his bones / the crossbows' box | 4384 [730] / [783] |
| `blackarmgang` | 3 | "You give the crossbows to Katrine." | 4384 [783] |
| `phoenixgang` | 4 | "You give 20 coins to Baraek." | 4385 [467] |
| `phoenixgang` | 8 | Straven's page naming Jonny | 4385 [605] |
| `phoenixgang` | 9 | "Straven hands you a key." | 4385 [705] |
| `soa_shield_given` (11514) | 1 Phoenix, 2 Black Arm | the certificates' box | 4385 [865], 4384 [920] |
| `phoenixgang` 10 or `blackarmgang` 4, `shieldofarrav` 2 | | the king's last page's click | 4385 [1171], 4384 [1017] |

Both varps are `perm`, sent. The varbits sit on `scorpcatcher_secondary` (perm, sent). Ours writes all of these on the same page; checked in the tests' `*.vars` rows and on the wire.

**The Knight's Sword's open row is settled:** Charlie does not start the quest. Reldo is the only start (varbit 13716 = 1 for either gang), and Charlie writes only `soa_charlie_met`. Before, our Charlie started a Black Arm route of his own on `blackarmgang` with the varbit left at 0. A save in that state, or one from before both varps went out together, is put right at login (`~soa_login_migrate`).

## Actions (rsprox_actions.py), every row

| action | session | verdict |
|---|---|---|
| questbookcase, the book's Read and close | both | this quest: "The book" |
| fai_varrock_posh_bookcase_short, questbookcase before the start | 4385 [289..299] | generic bookcase (`general_use/bookcases.rs2`): face, both lines a tick on. Ours the same; the quest's case used to answer "A large collection of books." |
| reldo, tramppg, katrine, baraek, straven, curator, king_roald op 1 | both | this quest: "Pages" |
| weaponsmaster, jonny_the_beard op 2 | 4384 [675], 4385 [642] | this quest: "Fights" |
| phoenixdoor, phoenixdoor2, blackarmdoor op 1 | both | this quest: "Doors" |
| phoenixshutchest, blackarmcupboardshut | 4385 [738], 4384 [800] | this quest: "Chest and cupboard" |
| phoenixkey2, crossbows, half-certificates, report, bones taken | both | generic pickup (`pick2`, seq -1), matches |
| opplayert with the key and the halves | both | this quest: "What changes hands" |
| arravcertificate_rht op 2 (Inspect) | both | this quest: "What changes hands" |
| fai_varrock_poor_door (synth 62), fai_varrock_castle_door (synth 44) | both | generic swinging doors, sounds and leaves match |
| fai_varrock_ladder(_deep, _taller_top), phoenixladder, fai_varrock_stairs(_top) | both | "Moves" |
| bones op 2 (Bury) | 4385 [666] | generic. Same ticks; the two lines are spam, ours were plain: fixed |
| lobster, Protect from Melee, the sword and fists, run button, side tabs | both | the recorder's kit |
| Varrock teleport, bank booths, bank pin, quest list, questscroll close, logout | both | generic, each audited in other sessions' docs |
| the quest list's op on the quest, not started [37] | 4385 | `questjournal_overview` with "talking to Reldo in the Varrock Palace Library."; ours already sent that text |
| tablet used on blackarmdoor [829] | 4384 | a misclick on a free world ("You need to be on a members' world") |
| vm_basement_wall_stairs_down [906], vm_digsite_finds_coin_senntisten [908] | 4384 | walked-over misclicks; no answer |

## Moves

| recorded | ours before | now |
|---|---|---|
| fai_varrock_ladder_deep 3243,3383 -> 3243,9783 (4385 [534], [696]) | same | same |
| phoenixladder 3243,9783 -> 3243,3383 (4385 [612], [768]; 3201 [528]) | 3244,3382 | 3243,3383 (`maplink.dbrow`; `hero.lua` expected the old tile) |
| fai_varrock_ladder 3252,3385 up and down (4384 [668], [746]) | same | same |
| fai_varrock_stairs 3188,3388,0 -> 3188,3392,1 and back (4384 [795], [814]) | the tile kept, one floor up | the recorded tiles (`maplink_landings.dbrow`; the 3189 column is assumed the same) |

Face, seq (828 up, 827 down) and teleport on L+1, L+2, L+3; the stairs without a seq on L+2: all ours.

## Doors

Three walk-throughs. O is the op tick; from a tile beside the near tile the player is stepped onto it on O and crosses on O+1 (the line, when there is one, stays on O).

| door | recorded | before | now |
|---|---|---|---|
| all three | an `inviswall` in the door's slot and the leaf on the far tile turned one step, for two ticks, the player stepped across | a teleport, no locs, no sound | recorded frame |
| phoenixdoor (4385 [721], [762]) | leaf `fai_varrock_poor_door_inactive`, synth 62, no line | "The door automatically opens for you." | recorded |
| phoenixdoor2 in (4384 [660..663]) | "You unlock the door using the key you're carrying.", synth 81; the press alone, the key in the pack | "You unlock the door.", only by using the key on it | recorded |
| phoenixdoor2 out (4384 [749]) | no line | "You slip out through the door." | recorded |
| phoenixdoor2 without the key (3201 [1367]) | synth 2402 and the box "The door is securely locked." | a chat line | recorded |
| blackarmdoor (4384 [791], [836]) | leaf `blackarmdoor_open`, synth 81, no line | "You hear heavy bolts..." | recorded |
| phoenixdoor pressed by a Black Arm member (3201 [332]) | "Stay away from here! Black Arm dog!" | LostCity's line, within one tile only | recorded |

## The book

4385 [326..331], 4384 [220..225]: two spreads of interface 392, `human_readbook`, the turn's seq and spotanim, `pagepos` 2, seq -1 on the close. Before: three message boxes. Now every row as sent, through `~book_read_spread`. The wire of the opening spread differs only by the shared proc's `pagepos 0` and its arrow `if_setevents`.

## Chest and cupboard

| recorded (4385 [740..744], 4384 [803..807], 3202 [3753..3757]) | before | now |
|---|---|---|
| O the face; O+1 `human_openchest` delay 10 with synth 52 (cupboard 58) delay 10 | seq, no delay, no sound | recorded |
| O+2 the open form for 2 ticks, synth 51 (cupboard 57) delay 45, the half and its box | open for 300 ticks, "You search the chest." first | recorded |
| "This must be the Shield of Arrav! Well... half of it at least..." after the cupboard, not the chest | missing | recorded |
| empty: "You open the cupboard, but don't find anything of interest inside." | "The cupboard is bare." | recorded; the chest's twin is the wiki's |

## What changes hands

| recorded | before | now |
|---|---|---|
| "Use" on the other player: "Drop your key for X to take?" Yes/No (4385 [799]); "certificate" for a half (4384 [933], 4385 [1112]) | nothing | recorded; "crossbow" is the wiki's |
| Yes: one leaves the stack, put_down (2739), "X can now take the item from the ground."; on the other's tile, theirs alone (reveal 100, despawn 200), put_down and the red line for them | nothing | recorded, checked with two players |
| Inspect a half: the box about players restricted from trading (4384 [927]) | nothing | recorded |
| Inspect with both halves: "Combine the two half-certificates?", then paper_turn (1413), the certificate in the first free slot, the box (4384 [955..957], 4385 [1116..1119]) | only by use-on, a plain box, no question or sound | recorded; use-on asks the same (unverified) |

## Fights

One recorded kill each, both short; no special mechanics.

| | recorded | before | now |
|---|---|---|---|
| Weaponsmaster (4384 [675..730]) | swing every 5 ticks (10 swings), `human_sword_slash`, synth 2548; hit: `human_sword_def`, synth 23 a tick later; seq 836 + synth 512, bones and gone 2 ticks on | defend seq `human_dspear_block`, synths 2500 and 15, no bones, back in 25 ticks | recorded; respawn 350 (wiki, unverified) |
| his damage | unprayed 3, 0, 3, 2, 1, 0, 1, 1; 0, 0 under Protect from Melee | max 3 | max 3 (the wiki's too), 0 to 3 in our runs |
| after his death | he is gone for that player until Katrine has the crossbows (his multinpc on `soa_weaponmaster_dead`) | alive again and blocking the crossbows | recorded |
| Jonny (4385 [642..655]) | swing every 4 ticks, 422 + synth 2566; hit: `human_unarmed_def` (425), synth 513; 0 and 0 on the recorder; 836 + 512 | defend seq 424, silent | recorded |
| his drops [655] | bones (public at 100) and the report (never public), 200 ticks | both public | recorded |
| his respawn | gone 4384 [487], back at his spawn tile [536]: 49 ticks | 25 | 49, checked |

A prayed or seasonal question does not arise: a normal world, two level-1 to level-23 melee npcs.

## Pages

Checked mechanically (every recorded page, box and menu row of 4384, 4385, and 1689's and 1694's for this quest: 258): the text is in our scripts word for word with its mood. The exceptions are the pages that carry the player's name (ours `<displayname>`), two cat-stroking lines and a rev 227 typo ("aquire", corrected by 241). Before, only Reldo's first talk and start (from 4370) and most of the curator's matched; Charlie, Katrine, Baraek, Straven and the king were 2004's.

Menus as recorded: Baraek's order (furs, Phoenix Gang, quest), Charlie's five rows, Reldo's quest row first, the king's "I'm here about the Shield of Arrav." The free world's king offers no Priest in Peril row even to a player who finished it (4385); a members' world here shows it under the quest's.

Not recorded, from the wiki's transcripts, moods unverified: Reldo before the book is read and with a half; Charlie on the Phoenix Gang's base (ten coins) and to a Phoenix member; Katrine's "fame and riches", "Everyone knows", "door out", honest face, "easier?", no or one crossbow, Phoenix member; Straven's "Fair enough", "I want nothing", no report, lost key, member's menu; Baraek's refusals; the Weaponsmaster's talk and "Stop! Thief!"; Jonny's line; the curator again; the king with half a certificate, half a shield or somebody else's certificate.

## The end

4384 [1017], 4385 [1171]: jingle 154 (ours played by difficulty), the scroll's item `qip_soa_phoenix_crossbow_1` at 78,124 (ours half a shield), the certificate for 600 coins, all on the last page's click (ours queued it after an extra box). The recorded scroll has two rows, "1 Quest Point" and "600 Coins"; ours adds "An Antique Lamp", from the 3 November 2026 update (`quest_xp_update_2026_11.md`), after these recordings.

Wire check (`wirelog_tells.py`, 4385 against ours): the bookcase, chest, combine, Baraek, key and king ticks are identical; the curator, Straven, start ticks differ only where the recorder clicked two pages in one tick; the completion only by his totals, the lamp row and rev 243's quest rating box.

## Npc types

Everything the two sessions add in Varrock is a scripted or generic resident (`rsprox_npc_types.py`; the unscripted ones are the 25th anniversary's cat and host, the seasonal dog, the speedrunning shop, the banker tutor). No cache symbol of the quest is unused.

| npc | recorded, farthest from its spawn row | was | now |
|---|---|---|---|
| tramppg 2, katrine 4, straven 1, baraek 2, curator 3, king_roald 2, jonny 4, newspaperseller 1 | over 13 cached sessions | 5 each | set |
| reldo | 5 | 5 | - |
| weaponsmaster | seen for 60 ticks, 4 tiles off | 5 | - |
| qip_soa_thief_male02 at 3230,3391 | 159 sightings in 4384 and 4385, no male01 (revs 231-232 had male01) | male01 | male02 |
| qip_soa_newspaperseller | shouts every 20 ticks, six lines about equally often | silent | recorded |

Block kinds (`npc_block_inventory.py`) for all nine quest npcs: none recorded that ours never sends. Facing: each npc turns to the player on the first page and resets when they leave, by the engine, on both sides.

**Stances:** none but the normal one in either session (`player_bas_spans.py`). **Scenes:** none; no `cutscene_status`, camera line, copy or fade (`CUTSCENES.tsv`).

## Journal

Not started is recorded (4385 [37]). No recording opens it later: every paragraph is the wiki's `Transcript:Shield of Arrav/Journal`, keyed to the stages above, in the current layout. **Unverified.** Twelve states are checked in the branches test.

## Open

| what | what would settle it |
|---|---|
| `soa_charlie_paid`, `soa_charlie_hint`: written with the ten coins and with what they buy, from their names | a recording that asks Charlie where the Phoenix Gang are |
| `soa_straven_tramp_chat`, `soa_straven_shield_chat`, `soa_phoenix_source`: not written | a Phoenix member's talk with Straven, then Charlie |
| The wiki's journal says paying Charlie locks out the Phoenix Gang; ours does not | the same recording, then Straven |
| Whether Katrine's first row needs Charlie, Straven's first row needs Baraek, and Baraek's row outlasts his answer | a recording that skips or repeats one of them |
| Whether the Weaponsmaster vanishes for a killer who is not on Katrine's job (ours: no, nothing would bring him back) | a kill at any other stage |
| His respawn (350, wiki); the crossbows' respawn | somebody waiting in the store |
| Every page and mood listed as the wiki's; the journal once started | a recording of that branch |
| The king's menu with both rows on a members' world | a hand-in there |
| The driver cannot press "Use" on a player, so the two-player test starts the same script by `::soagive`; the click's own packet is untested | a driver verb that sends OPPLAYERT/OPPLAYERU |
| The client was not run: the multinpcs (Jonny, Weaponsmaster) hiding for one player are checked by varp and tick log, not by a photograph | a live client run |
