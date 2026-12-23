# A Soul's Bane — RSProx index 4430

Recording: index 4430 (rev 241.1, w369, 2026-10-29, "A Soul's Bane"). The recorder farms
trees and banks first ([0]..[860]), then plays the quest from start to completion
([863]..[3625]). It is the only recording of the quest (`search varbit 2011`: 4430 alone).
Transcripts: default, `--raw` and `--bas` (`~/.rsprox-index-cache/home-*/…/idx4430.txt`).

The quest was built from the OSRS wiki and Quest Helper (2026-10-03, b54/b70) with the rooms
as the public map squares, a kill-counting rage room, no scenes and wiki moods. Everything
below is from the recording; lines no recording reaches are marked *unverified* in the
scripts.

Files: `quests/quest_soulsbane/osrs243/soulsbane.rs2` (Launa, rope, re-entry, journal),
`soulsbane_scenes.rs2` (copies, the frame, eight scenes), `soulsbane_anger.rs2`,
`_fear.rs2`, `_confu.rs2`, `_hope.rs2`, `_tolna.rs2`; hooks in
`skill_combat/combat_stats.rs2` (rage/confusion/hopelessness swing) and
`player/logout.rs2` (`~soulsbane_on_logout`). Test `test/quests/soulsbane.lua`.

## 1. Action inventory (`rsprox_actions.py`), a verdict per row

| first tick | action | verdict |
|---|---|---|
| [8] … [805] | Varrock / Falador / Lumbridge teleport tablets (op=2) | generic: `teleport_tablet.rs2`, not re-audited here |
| [17]..[19], [134] | drop grandtree items | generic drop (Grand Tree's own items; 3draster-3c's quest) |
| [28]..[87], [621]..[800] | bank booths, bank tabs, withdraw/deposit, GE clerk + offers | generic bank / GE (GE: 3draster-55's port) |
| [40]..[44] | stats → skill guide | generic interface |
| [109]..[567] | farming tree patches, gardeners, saplings, spirit tree | generic farming (4430's pre-quest half; Farming has its own recordings 4419/4422) |
| [140], [519], [800] | stamina potions | generic drink |
| [195], [273] | quest list → journal overview | generic journal |
| [863] | `fai_varrock_member_gater` | generic double gate |
| [876], [902], [926] | Launa op1 | **this content**, §3 |
| [919] | quest journal close | journal (§9) |
| [923] | rope on `soulbane_falloff1` | **this content**, §4 |
| [931] | `soulbane_falloff2_rope_multi` op1 | **this content**, §4 |
| [970]..[1286] | rack x4, sword/spear wield | **this content**, §5 |
| [978]..[1391] | Attack anger unicorn / bear; prayers; lobster | **this content** §5; prayers/eating generic |
| [1033] | wield rune scimitar | recorder's kit (and the "I can't deal any damage..." test) |
| [1302], [1621], [1708], [2609] | prayer restore doses | generic drink |
| [1439] | `soul_bane_awall_void_exit` | **this content**, §6 |
| [1486]..[1659] | fear holes 1..6 | **this content**, §6 |
| [1500] | Attack fear reaper x53 | **this content**, §6 (fight) |
| [1797], [2280] | kitten: use raw sardine, Interact | generic pet (3draster-55's port) |
| [1869], [1908] | `soulbane_fwall_exit_multi` | **this content**, §6/§7 |
| [1960]..[2288] | Attack confusion beasts (real, fake1..4) | **this content**, §7 |
| [1970] | wield Kharedst's memoirs | recorder's kit |
| [2292] | Smite (refused, level 52) | generic prayer |
| [2534], [2563] | `soulbane_door_multi6` | **this content**, §7/§8 |
| [2607]..[3270] | Attack hopeless creatures | **this content**, §8 |
| [3293] | `soul_bane_hwall_void_exit` | **this content**, §9 |
| [3360]..[3505] | Attack Tolna's heads; quick prayers | **this content**, §10; prayers generic |
| [3586] | Tolna (human) op1 | **this content**, §10 |
| [3609] | surface Tolna op1 | **this content**, §11 |
| [3625] | quest scroll close | §11 |
| [3636] | logout | — |

## 2. Teleports

| tick | from → to | cause | ours |
|---|---|---|---|
| [13]..[805] | tablets, spirit tree | generic | generic |
| [938] | rift → copy (3015,5244) | the rope, scene | `~sb_scene_rage` (lock T+3 after the fade) |
| [962] | scene copy → room copy (3015,5244) | last click of the scene | `~sb_scene_to_room` |
| [1416] | room → Varrock copy (3256,3399) | the rage page's click | `~sb_scene_memory` |
| [1432] | → new rage copy (3028,5230) | end of the memory | the same |
| [1448] / [1478] | → fear scene / fear room (3054,5244) | rage exit | `~sb_scene_fear` |
| [1873] / [1897] | → dig-site copy (3310,3430) / new fear copy (3050,5221) | fear page | `~sb_scene_hole` |
| [1913] / [1954] | → confusion scene / room (3060,5210) | fear exit | `~sb_scene_confusion` |
| [2539] / [2557] | → new confusion copy (3057,5199) twice | confusion page | `~sb_scene_scared` |
| [2570] / [2601] | → hopelessness scene / room (3085,5210) | real door | `~sb_scene_hopeless` |
| [3279] | → bridge room copy (3021,5210) | fifth creature, white fade | `[queue,soulsbane_hope_bridge]` |
| [3302] / [3352] | → Tolna scene / room (2971,5212,1) | bridge-room exit | `~sb_scene_tolna` |
| [3597] | → surface (3309,3452), "You've returned to the entrance." | the reunion's last click, no fade | `[opnpc1,soulbane_tolna]` |

Every room and scene is a NEW private copy (raw tiles 10k–13k; template squares 47_81, 48_81,
46_81 level 1, 50_53, 51_53). Ours: `~sb_copy_enter` / `~sb_t` (each copy one whole square:
a template tile's offset in its square is its offset in the copy).

## 3. Launa and the start ([876]..[907])

Every page verbatim with its mood (`rsprox_pages.py`): hap1, sad1, quiz1, sad4+sad1 split,
... The rev-241 start replaces the wiki's two-option menu: the last of her long page, then
`Start the A Soul's Bane quest?` Yes./No. ([892]); "Yes." → the player's "Would you like
me to go down…" (quiz2), Launa's "You would do that?…" (shock1), and the stage (1) with
"You've started a new quest: @q_mes@A Soul's Bane</col>" on the NEXT page ([896]). Stage 1
talk ([903]..[907]): quiz1/sad1/quiz1/**ang2**/neu1. Fixed: moods, the confirm, the stage
tick; deleted the wiki's "Surely by now they'd both be dead?" branch (not a rev-241 option).

## 4. The rope and the climb ([923]..[965])

| R | ours |
|---|---|
| rope on falloff: L+1 face, rope gone, `riftrope_pres`=1, synth `bane_attach_rope` (1774), **no line** | same; deleted "You tie the rope…" |
| climb: op at L+1, [933] face + `cam_moveto/lookat` rate 100, [934] `climb_down_soul` (3838), [935] fade, [938] lock + copy | `~sb_scene_rage` (was `human_reachforladder` + a plain teleport) |
| [938] song `wrath_and_ruin` (565) + unlock line; [939] silent track + jingle `angry_a_soul_s_bane` (180), camera jump 232 | same |
| [940] Tolna's voice in a mesbox with no continue, the same box with "Click here to continue" at [945]; [947] the second line + synth `bane_fire_loop` x2 | `~sb_mesbox_nocontinue` then `~mesbox`, every camera pan on its tick |
| [959] blank + fade; [962] the room's copy; [963] unlock, stage 2; [965] the anger bar overlay (315), all ten segments hidden | `~sb_scene_to_room` + `~soulsbane_anger_room_start` |

## 5. The room of rage ([962]..[1436])

| rule | R | ours |
|---|---|---|
| rack | op → weapon back (varbit 0) → menu "Which weapon would you like to take?" The Sword/The Spear/The Mace/The Battleaxe/**None** → item + varbit + synth `equip_sword` | same (was: "Nothing", weapon back after the choice) |
| the bar | `anger_damagedealt` += each counted hit ON THE SWING TICK; 10 `if_sethide` per swing, segment N at N×150 (136/184, 283/318, 435/456, 595/618, 720/758, 891/901 either side) | `~soulsbane_anger_add_damage` / `~soulsbane_anger_bar` (was: 8 KILLS) |
| damage | matching anger weapon: 1..49 at a max of 4-5 (49, 12, 43, 31, 1, 48, 16 — never ×10 multiples) | `dealt*10 - random(10)`: a roll over ten times the max |
| wrong weapon | rune scimitar on the bear: "I can't deal any damage..." + block 0 ([1034]) | same |
| XP | none from the hits; 40 Attack at the end ([1406] attack exp 0→40) | same |
| monsters | unicorn (3014,5228), bear (3025,5234), rat, goblin; wander; a death adds the OTHER kind on its own tick and nothing respawns (unicorn [1006]/[1208]/[1272] → bear at (3023,5244); bear [1068]/[1130]/[1346] → unicorn at (3014,5228)): the weapon has to change | `npc_add` in the copy; `~soulsbane_anger_death` adds the other kind (rat ↔ goblin unverified) (was `npc_setrespawn(60)`, the same kind back: the sword alone filled the bar) |
| the special ([1392]) | say "Arrrgghhh!", spotanim `anger_special_spotanim`, seq `anger_special_play`, bar closed, synth `bane_summon_dragon`; [1401] nine `anger_special_projectile` (6 at floor tiles, 3 at monsters; endtime 125..200 step 5, heights 172/124 raw = 43/31); each monster takes its hitpoints in one splat as it lands; [1406] stage 3 + flame + XP; [1411] page chatshock2 | `[queue,soulsbane_anger_special]` |
| memory ([1413]..[1436]) | Varrock copy, young Launa + boy, six pages each with the line overhead too (Tolna's overhead says "any longer", the page "any more"), boy walks off, "Tolna?", "TOLNA !!!", `watchedcutscene`=1, back in a new rage copy at (3028,5230) | `~sb_scene_memory` |

## 6. The room of fear ([1445]..[1913])

| rule | R | ours |
|---|---|---|
| entry | rage exit: fade [1445], lock [1448] (the anger weapon goes back to the rack), song `fear_and_loathing` (602), jingle `fear_a_soul_s_bane` (182), two timed boxes, [1478] room copy, [1479] stage 4 + page "Hmmm, no light sources…" (neu2, "This can't **be just** a simple dungeon") | `~sb_scene_fear` (the page's word order fixed) |
| holes | `enemydoor` 0..5 = `soul_bane_fwall_void`, `_void2`..`_void6` (0 at [1486], 2 at [1563], 5 at [1659], 1 at [1736], 3 at [1819]) | same |
| a look | L+1 face; L+2 minimap 2 + black `948(0,0,0,0,0)`; +2 song re-sent; +3 a cry; +6 the reaper (if that hole) + overlay `soulbane_waaa` + synth `grim_reaper_appear`; +8 back | `[label,soulsbane_fear_look]` (was: an anim and an immediate spawn) |
| reaper tile | fixed per hole: (3065,5243), (3067,5228), (3063,5221), (3052,5221), —, (3048,5239) | `~soulsbane_fear_reaper_tile` (hole 4 *unverified*) |
| next hole | never the current and never `enemydoor_old` (2027, written from the 2nd kill) | same |
| kill lines | "I don't like looking in these holes but I must!", "I don't feel quite so afraid now.", "These holes aren't that spooky.", "This isn't so scary after all!" on the death tick | same |
| fifth | stage 5, `exitlit` 1, `watchedcutscene` 0; page +3; the boy and the hole: dig-site copy, `soul_bane_hole` loc, the boy walks, `tolna_hole` + loc anim `hole_squeeze` + synth `bane_opening_close`; back at (3050,5221) | `[queue,soulsbane_fear_done]` + `~sb_scene_hole` |

## 7. The room of confusion ([1910]..[2561])

| rule | R | ours |
|---|---|---|
| entry | fear exit (exitlit → 0), song `method_of_madness` (600), jingle `confused_a_soul_s_bane` (181), the room's creepers in the scene copy, [1954] stage 6, no page | `~sb_scene_confusion` |
| illusion | every swing: its own `hitcountN` +1, a 0 block; 3rd "Does this creature really exist?" (once); 8th "That monster wasn't even real!", `confdeath`, gone 2 ticks later | `~soulsbane_confu_fake_hit` (was: the doubt line on every hit) |
| illusions attack | `confrange` + real damage and poison on the player while fighting a fake ([1980]..[1988]) | config (open: the ranged attack, §Open) |
| real death | a false door's `doorNpres`, every count 0, the illusions deleted, "Those other monsters were just hallucinations!", a new five at once on random tiles (x 3050..3065, z 5189..5205) | `~soulsbane_confu_real_dead` |
| fifth | door5 + door6open, `watchedcutscene` 0, stage 7, no line; page +4 "Aha! The exit is now clear!…" (neu2); the boy scared (`tolna_scared`, pages scared2 / shock1) in a new copy, back at (3057,5199) | `[queue,soulsbane_confu_done]` + `~sb_scene_scared` |
| the door | `human_dwarf_recieve`, `soul_bane_con_door6_open1` on its tile, synth `bane_door_open`, fade | `[oploc1,soulbane_door_multi6]` |

## 8. The room of hopelessness ([2567]..[3282])

| rule | R | ours |
|---|---|---|
| entry | song `no_way_out` (594), jingle `hopeless_a_soul_s_bane` (183), [2604] stage 8 + five `monst3` at (3077,5203), (3088,5201), (3076,5197), (3085,5199), (3096,5199), jingle 266 | `~sb_scene_hopeless` / `~soulsbane_hope_room_start` |
| forms | `transformation` monst3→monst2→monst1 of the SAME npc ([2636], [2674], [2737]) | `npc_changetype` + full heal in `[ai_queue3]` (was: death + a new npc) |
| lifeforce | `hope_monmes` counts the player's swings 0..8; "These monsters seem to draw my very lifeforce away!" as it leaves 0 | `~soulsbane_hope_player_hit` (combat_stats hook) |
| kill lines | "Is there any end to killing these monsters?", "This is hard work!", "I've almost killed them all now." (a full stop), "Maybe if I kill one more?" | same |
| fifth | stage 9 + bridge; white fade (16777215) + synth `whiteout`; [3279] a copy of the bridge room (3021,5210); [3280] the page as the white lifts | `[queue,soulsbane_hope_bridge]` |
| creatures' attack | magic: `sound_area hopeless_suck` at the npc, `soulbane_hope_travel` (634, heights 96/124 raw), impact spotanim 635 + the player's block seq on endtime (100 + 5×tiles) | config (open) |

## 9. Brana and Tolna ([3293]..[3356])

Bridge-room exit: fade, lock [3302] in a copy of 46_81 level 1 at (2971,5212,1); Brana and the
three heads; song 565 + jingle `a_monster_a_soul_s_bane` (184). Each Brana page is his
overhead line and the page (shock1 ×4, neu1 after), the next a tick after the click; Tolna's
voice in plain mesboxes; after "...tried so hard to find you!" the player walks to
(2979,5212) under "Lies!" / "Ah, we have a visitor!" (a tile a tick, [3338]..[3345]; ours ran it,
and "Lies!" came a tick early: fixed 2026-12-23 with `p_runblock`), says "Your father isn't lying." aloud and
on a page; "Hah!…" then the fight copy: stage 10, `final_seencut` 1, Brana behind at
(2969,5210), multiway on. Fixed: "Sorry **but** your mother and I..." (no comma), "...tried
so hard…" (the wiki dropped the dots), the pages' overheads, the walk, the room copy.

## 10. The heads, Tolna and the reunion ([3354]..[3597])

The fight is section 14. All three heads dead, stage 11 goes out on the last one's death
([3575]); four ticks later it is gone and Tolna (2984,5211) wakes (`wake_up`, [3579]). His talk
(moods: quiz1/neu1/quiz2/neu2, Brana's pages from afar) ends with stage 12, both pres varbits,
"You've returned to the entrance.", the player at (3309,3452) with no fade, multiway off
([3598]).

## 11. The hand-in ([3609]..[3625])

Moods all neu (neu4+neu1 splits); "At least **whatever** it is" (the wiki's "what ever"). On
the last click: stage 13, the room varbits cleared (`fear_enemydoor`, `confu_door1..5pres`,
both tallies, `tol1..3dead`), `warning_pres` 1, qp, the line, 500 coins, the scroll titled
"You have completed A Soul's Bane!" with the anger sword, "1 Quest Point / Access to Tolna's
Rift / 500 Defence XP / 500 Hitpoints XP / 500 Coins". Deleted the invented "Your backpack
is full…" refusal (coins drop on the floor instead, *unverified*).

## 12. The journal

Opened at stage 1 ([917]) and stage 12 ([3606]): copied row for row — current format, every
finished step a struck paragraph, the current one navy with maroon names. Stages 2..11 strike
the paragraphs stage 12 shows; their current lines and the completed journal are
*unverified*.

## 13. Npc config

Sounds from the wire (`attack_sound`/`defend_sound`/`death_sound`; the generated block's
`null`s deleted): unicorn 876/878/877, bear 297/299/298, rat –/705/704, goblin –/464/463,
reaper 1778/1780/1779, creepers 381/383/382, hopeless –/494/493, heads 1782 (south) and 790 (north, accurate swings)/1785/1783 (1773 for the
last to die). Heads: `defaultmode=none`, `wanderrange=0` (4430: never a step); the rest of their
records is in section 14.

## 14. The boss: Tolna's three heads ([3352]..[3579], audited 2026-12-23)

4430 is the only session on the index (4,757 indexed) with npcs 1075..1077, and none has the
Rag and Bone Man heads (16909..16911). Every count below is that one fight: Defence 1, Ranged 1,
amulet of glory, rune scimitar, Kharedst's memoirs; Protect from Missiles [3362]..[3366], from
Melee [3367]..[3582] except [3444], [3445], [3447]..[3450].

The wiki has two ids the wrong way round: 1075 stands EAST (2986,5211), 1076 SOUTH (2983,5209),
1077 NORTH (2983,5213). Its styles then agree with the cache's `param_26` (4 / 1 slash / 0 stab).

**"Swings every tick" is an attack.** The north head's 141 `neckattack`s ([3363]..[3503]) line up
with a splat on the player each, except the last (below). Splats expected from the swings and
the spit landings equal the splats sent on 225 of 226 ticks.

### Attacks

| attack | recorded | ours before | ours now | verdict |
|---|---|---|---|---|
| **East: spit** | 13, every 6 ticks, 15 tiles off or beside; **no sequence**; launch 639 h210; 640 from the centre, 51 to 95+5×tiles, angle 16, progress 64, 210/124 | the same, but playing `neckattack` | no sequence | fixed |
| spit landing | impact 641 + block seq on endtime; splat at +3 (105), +4 (145), +5 (150) = endtime / 30 | same | same | matched |
| spit thrown at [3354], before the scene lets go ([3356]) | shown, never splats | splatted | `$lands = false` | fixed (one sample) |
| `fireblast_hit` (156) at the player, delay endtime / 30 | with 7 of 14 spits, the only damaging one among them | every spit | on an accurate roll | fixed |
| spit damage | 11 landings not prayed against: one 1, ten 0; 2 under Protect from Missiles: 0 | Ranged 1: max 1 | unchanged | matched, small sample (below) |
| **North: swing** | 141, every tick; 1784 over it 141/141 | every tick | same | matched |
| `snail_spit` (790) | 127 of 141 (90%); the 14 without all drew 0 | every swing | accurate swings only | fixed |
| swing damage | not under Protect from Melee, n = 10: 0, 0, 0, 0, 2, 3, 3, 3, 3, 5; under it 130, all 0 | slash, max 5 | **stab**, max 5 | style fixed; max matched (n = 10) |
| **North: spit** | one, [3358], at 10 tiles; no other to [3362]; swung at [3363] | a spit, then 5 | same | matched; the 5 is now measured, not a guess: a shorter delay spits again by [3362], a longer one misses the swing at [3363] |
| **South: swing** | 27, every 8 ticks, synth 1782 27/27; 26 under Protect from Melee and 1 under Missiles, all 0 | every 8 | same | matched; **its damage is unrecorded** (max 5 is the wiki's and the formula's) |
| **South: spit** | never: it took its target at [3358] and did nothing to [3362], 10..2 tiles off | spat at once, then every 5 | held until 8 ticks without reaching the player, then every 8 | the opening fixed; the later spit is *unverified* (the wiki gives it Ranged) |

[3393]'s 1 was logged by `rsprox_player_hits.py` against the north head's swing. It is the spit of
[3390]: none of the 130 swings got through the prayer.

**Accuracy.** Read as accurate-hit sounds, the two sounds give both rates, and the formulas give
the same from Defence 1 and +3: north 90% recorded, 91% computed (Attack 42); spits 50% recorded,
53% computed for Ranged 1. The cache's `stat5` and the wiki say Ranged 20: that lands 84% (7 or
fewer of 14: 0.4%) for up to 3, so `ranged=1` stays. Ours at Defence 1, three scratch fights:
`snail_spit` 109 of 119 swings, `fireblast_hit` 15 of 37 spits, east max 1 (8 of 33), north 1..5.

### Poison

| R | ours before | ours now |
|---|---|---|
| "You have been poisoned!", varp 102 = 5 on the first swings ([3363]) | severity 5 on south and north | north only |
| each time it wears to 4 the next tick puts it back to 5 ([3394], [3424], [3454], [3484]), with every swing prayed to 0: an ACCURATE swing poisons, not a damaging one | same (`~npc_poison_player` follows the roll) | same |
| after the north head's death ([3504]) it only wears off, 4, 3, 2, through 8 south swings ([3515]..[3571]) | south re-poisoned | `poison_severity` off tolna2 |
| 1 every 30 ticks, 7 splats | same | same |

The east head's record never had a severity. Whether its spit poisons is not decidable: the
north head was alive for every one of them.

### Hunting, facing, npc info

| R | ours before | ours now |
|---|---|---|
| east faces and spits a tick after the room's copy ([3354]), 15 tiles off | same | same (`huntrange` 16; recorded only as 15 or more) |
| south and north first face him at [3358] (10 tiles; not at 12 the tick before), and in the scene at [3339] (11; not at 12 the tick before) | 16: all three attacked together | `huntrange` 11 |
| in the scene the heads hold that face to the end ([3303] east, [3339] the others) and never attack | east faced, then reset a tick later; the others never | `playerface` on those ticks |
| a face block again each tick the angle changes ([3359]..[3364]); the east head sends one only, the path being straight west of it | engine rule, same | same |
| never a step; `neckparry` on the player's swing, his splat on the tick after; the north head never shows one, its own swing takes the tick | same | same |

`npc_block_inventory.py --match soulbane_final_tolna`: kinds recorded and never sent 0.
`rsprox_hit_causes.py`: no splat on either side without a cause, no heals.

### Deaths

Recorded order: east ([3428]), north ([3504]), south ([3575]); any order is allowed.

| R | ours before | ours now |
|---|---|---|
| the tick after the killing splat: `neckdeath`, synth 1783, face reset, ops 0, **the dead bit** | the bit two ticks late, on the despawn | `death_delay=0`: the same tick |
| gone 2 ticks on | same | same |
| the last: `neckdeathfade` and synth 1773 only, with stage 11; no reset, no ops block; it goes on turning to the player ([3576]..[3578]) | `neckdeath` + 1783, then `neckdeathfade` + 1773 as it was deleted: the fade never showed | the fade and 1773 on the death tick |
| gone 4 ticks on, the tick Tolna is added | gone at +2, Tolna at +5 | +4 and +4 |

The engine's death step hides the menu and drops the face before the script runs, so for the last
head ours sends both back in the same tick's block (ops 31, face player), where Jagex sends none.

### Room, music, numbers

- Multiway goes on at [3356], as the scene lets go, and off at [3598]. Our heads carry
  `forcemulti`, so the fight is multi; the icon is in Open.
- Song 147 and jingle 266 at [3353], song 565 at [3354]: matched. 565 again at [3429], 75 ticks on;
  ours re-sends it after 77.
- The completion jingle is 152 (`quest_complete_1`, [3619]); ours played 153. Fixed with a row in
  `~quest_complete_jingle_recorded`.
- `constant_provenance.py soulsbane.constant`: nothing SEASONAL (4430 is a normal world). The boss
  has no constants there; its numbers are in soulsbane_tolna.rs2 with their ticks.

Test: `heads.*`, `leaveHopelessRoom.walks` and `reward.jingle` in `test/quests/soulsbane.lua`, read
from the tick log. Green under three names on private packs: qa 178/178, kx 175/175, zm 178/178.

## Verification

The first port's run (2026-10-29); section 14 has the current one.

Scriptrun (`torirsserver --scriptrun test/quests/soulsbane.lua --fixture fresh_lumbridge.ini`,
private script and server packs): **138 of 139 rows**, stage 0 → 13 through every scene; the
one FAIL is `quest.journal`, which fails on every quest under scriptrun (no clientscripts).

Wire audit, our tick log against `rsprox_tells.py 4430 --from 931 --to 3625` by kind and name:
- matched: every scene's jingle (180, 178, 182, 181, 182, 183, 184, 266) and song (565, 602,
  600, 594); `climb_down_soul`; the special's spotanim 630, seq 3804, synth 1781 and nine
  `anger_special_projectile`s (endtime 125..200); `soul_bane_hole` + `hole_squeeze` + synth
  1777; the door's `soul_bane_con_door6_open1` + synth 1775; synths 1774 (rope), 1776 (fire),
  2398 (reaper), 2425 (whiteout), 1773 (the last head); the hopeless creatures' 5 → 1 → 2 → 3
  transformations; the monsters' defend/death sounds; `hopeless_death` 5 times (was 15: the
  form changes played it, fixed); the illusions' `fake_creeper_death` (380, added).
- `varp_transmit_audit.py`: no recorded quest var we fail to send (2027, 2041, 2560 sit on
  the transmitted varp710/712).

## Open

- **The rooms' mobs** (a lighter audit, not the boss rule's Opus pass; `rsprox_player_hits.py`
  on 4430 and on our scriptrun log):

  | mob / attack | 4430 | ours now |
  |---|---|---|
  | confusion beasts + illusions: `confrange` swing, synth 381, poison 5 | n=30 unprayed, max 4; 110/110 zero under Protect from Melee; poison 5 at [1984] | attack anim `confrange` (was `confattack`), `poison_severity` 5; n=24, max 4 |
  | hopeless creatures: magic projectile, every form | 90 shots; unprayed 15/46 hit, prayed 9/41, max 1; endtime 105 beside | `[ai_applayer2]` in soulsbane_hope.rs2: those rates, max 1, endtime 100 + 5 × tiles from the nearest edge (36/36 at 105) |
  | hopeless forms 2-3: `lessattack` + 492 beside the player | 60 swings, max 5, prayed 50/50 zero | half the time beside the player [fitted], default melee |
  | anger monsters, fear reapers | melee, max 5 | config melee (unchanged; matched) |
  | hopeless form changes (monst3→2→1) | `[transformation]` a tick after the killing hit, no seq ([2635]→[2636]); `lessdeath` only at the 5 real deaths | `death_anim,null` + `death_delay=0` on monst3/monst2 (was: `lessdeath` at every change, its 20000-cycle last frame outliving the change: forms 2 and 1 drew sunk out of sight) |

- **The boss, what 4430 cannot decide** (a second recording of the fight would): the south head's
  damage unprayed, and whether it ever spits at a player who stays out of reach (ours: after 8
  ticks); whether the east head's spit poisons; the maxima beyond n = 10 swings and 11 spits; that
  whichever head dies last is the one that fades (recorded once, the south one).
- **Engine: a dying npc's last swing.** On the tick of its killing splat the north head still swung
  ([3503]: `neckattack`, 1784, the player's block) with no splat. Ours skips the turn of an npc at 0
  hitpoints. One sample; other npcs' deaths in other sessions would settle it.
- **Engine: area sounds out of range.** 4430 sends the first spit's `creeper_spit` (range 10) to a
  player 15 tiles off ([3354]); ours does not send it. The range says it is not heard either way.
- **The multiway icon in the copies.** 4605 is 0 in every copy from [938] to [3355]. Ours shows it in
  all of them: a copy is multiway unless its square is in `maps/instance_singleway.csv`. Listing
  47_81 and 48_81 would also make the rooms' fights single-way, which was not checked here; 46_81
  cannot be listed, since the zone sync would then switch the icon off during this fight.
- Engine: an inventory change made in the tick the inventory side panel is closed never
  reaches our client (the rage weapon at the fear lock); ours clears it three ticks early, on
  the fade.
- Rat and goblin attack sounds: none heard in 4430.
- Re-entry mid-quest (rope after stage 2), logout inside a copy, the false doors, the rope
  up, the small voids, Brana's own op, Launa at stages 2..11: *unverified* (no recording).
- Journal rows for stages 1 and 12 belong in `test/quests/_journals.lua` (another session was
  editing it during this port).
- No live-client run yet: the shared script pack's contract gate fails on other sessions'
  edits (The Grand Tree's `check-quest-combat-contract`, a sailing chain in
  `check-npc-script-player-suspend`), so `run.py` cannot rebuild it; the camera rows
  (`t.cutscene.await`) need the live client.
