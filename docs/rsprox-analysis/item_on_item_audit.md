# Item-on-item audit (2026-11-29)

Every inventory-on-inventory use in the 534 cached RSProx transcripts that have one
(965 distinct pairs, 58,757 recorded uses) was replayed by a fresh `::god 1` scriptrun
character on our server: both items given, the recorded item used on the recorded target,
our reply read back. A pair is listed when ours answers "Nothing interesting happens."
and Jagex answered something else. Leagues-only pairs (the banker's note) are left out.

A fresh character gets requirement lines ("You need a Firemaking level of 15..."):
those count as handled. Quest items can still read "Nothing interesting" at stage 0
where the recorder was mid-quest; check the quest's stage before porting.

## Fixed in this pass

- Chocolate dust: knife or pestle and mortar on a chocolate bar, no Herblore gate, every
  bar in the pack (skill_herblore/scripts/chocolate_dust.rs2, test/skills/chocolate_dust.lua).
- 19 `[opheldu]` handlers (11 unstrung bows, 8 javelin heads) did the work and then fell
  through to "Nothing interesting happens." as well: a missing `return`.
- 480 fallbacks in 140 files: an `[opheldu,X]` that did not know the other item said
  "Nothing interesting happens." itself. That counts as handled, so the engine never
  tried the OTHER item's binding (torirs_server_scripts.c: the clicked type, then the
  dragged type, then the categories). They now `trigger_decline`: the engine tries the
  next rung and says the line itself when nothing takes the pair. 12 recorded pairs
  started working (seeds into plant pots, bow string onto oak and magic bows, nettles
  into water, chisel on ruby, the Fremennik Trials firecracker and lyre);
  test/quests/viking.lua went from 32 failures to green and regicide.lua from 37 to 11.

## Fixed in batch 3 (content 885bf51824, test/skills/item_containers.lua 75/75; 6/75 on the old content)

| family | recordings (index) | ours now |
|---|---|---|
| Rune pouch, divine rune pouch | 4574 [354..420], 4498 [7811], 820 | a rune tops up its slot or takes the first empty one (type = enum982 index), 16,000 a slot, the rest stays; anything else declines (skill_magic/scripts/rune_pouch.rs2) |
| Dizana's quiver | 4120 [357] [1636] [1749] [2928], 4123 [60] [178] [187] [701] [1294] [1362], 3413 [1379] | ammo in ("You put the ammo...", synth equip_ranged), other ammo swapped back into the new ammo's slot ("You swap some ammo..."), not ammo declines; sunfire splinters: count prompt "(0 - N)", charges on the quiver (item var), objbox lines; varps 4141/4142 now `scope=perm` (interface_equipment/scripts/quiver.rs2) |
| Seed box | 3885 [1660], 4267 [5214] [20592], 4269 [14650] | a seed used on either box stores every seed of its kind, Fill's spam line (skill_farming/scripts/seed_box.rs2) |
| Evil Dave's spices | 3196, 3199, 3202, 4651 (65 stew adds, 1 spoil, 1 "different stew") | shakers of one colour fill the target to 4 ("into two/three/four doses"); a shaker on a stew: +1 on hundred_dave_red/yellow/brown/orange (max 3, then "...you'll spoil it."), a plain stew clears all four first and becomes Evil Dave's stew; varp 680 sent and saved (quest_recipefordisaster/scripts/recipefordisaster_spices.rs2) |
| Blessed bone shards | 1101 [29892..29901] (dagannoth 100, 35/35), 4031 [3462] (sun-kissed 45, 20/20) | chisel on the bones or Break-down: human_cutting_restart + synth chisel, a bone every 4 ticks as a weak queue, the first bone's slot takes the shards; the other 19 kinds from the wiki table, which matches both recorded values (skill_crafting/scripts/bone_shards/blessed_bone_shards.rs2) |
| Max cape | 821 [9477..9491], 1014 [4281..4297], 4240 [447..466], 3326 [6108..6124], 842 [259], 3430 [124] [289..297] | the hood check, the Blessed-quiver line, the lose / (l) menus, the slots (cape -> max cape's slot, hood -> item's slot, hood's slot emptied), the objbox; the knife on an (l) max cape: two mesboxes, the menu, the knife seq, the two-item box three ticks on (general_use/scripts/max_cape_combine.rs2) |
| Looting bag | 820 [15613..15637], [539663] and 68 quick deposits | outside the Wilderness refused; the warning objbox, "Do you still wish to store items in the bag?", "How many do you want to deposit?" One/Five/All/X; with Settings' "Store everything" (varbit 6068) the stack goes in at once; Open's line (areas/area_wilderness/scripts/looting_bag.rs2) |
| God book pages | 4517 [2928..2990] | a page into its unfinished book, "You add the page to the book.", the fourth completes it; pages kept in varbits 12..23 on varp 350, now perm (quest_horror/scripts/horror_godbook_pages.rs2) |
| Lanterns | 3290 [322] [325], 4647 [3155] | sapphire on the lens-less bullseye lantern; tinderbox on the empty sapphire lantern ("add some oil") and on the bullseye lantern (lit, synth skill_light_candle) |

### Still open from these families

- Looting bag: Check and Deposit (ifop2/3), withdrawing at a bank (bankside:lootingbag_items; the bank's files are in another session's hands), the contents lost on death, the open bag catching loot, the per-slot prices (clientscript 1235) and "Bag value" line after a deposit, untradeables and a full bag (no recording), whether the warning shows once per account.
- Rune pouch: every slot taken by another rune (no recording); the Thread of Elidinis augment.
- Dizana's quiver: charges are stored but nothing spends them yet; the prompt's bound under 20,000 (both recordings had more splinters than room).
- Bone shards: the superior dragon bones' Prayer 70 gate, the bone statuettes.
- Max cape: the unrecorded combinations use the item's own name in the lines (UNVERIFIED); the mythical, Ardougne, accumulator, Masori and quiver forms have no recording.
- God books: Saradomin's and Guthix's last lines (UNVERIFIED), the Bandos, Armadyl and Ancient books.

### Quest items: still open

Checked with a `::god 1` probe on the new pack: every quest pair in the list above still answers "Nothing interesting happens." at stage 0, as the audit expected. Those with a quest port in our tree are stage-gated and need the quest's stage set before judging them (Enlightened Journey's origami, The Golem's mushroom/pen/ink, Client of Kourend's quill, Troubled Tortugans' bandages, Sins of the Father's sickle steps). Those with no port: the Castle Drakan / Sangvesti / vampyrium items and myq6 stew (4262), vmq4 Janus (3111), the anchovy oil (467), the fossil notebook pages (3023: needs a server varp and no note has a source in our tree), the Drakan medallion (3371).

## Still missing (234 recorded pairs)

`selected + target | recorded uses [first session] | Jagex's first answer`

```
chisel + blessed_dagannoth_bones | n=101 [1101] | (no message)
chisel + sun_kissed_bone | n=63 [4031] | (no message)
sunfiresplinter + jug_wine | n=21 [4031] | You need two sunfire splinters, a jug of wine, and a pestle and mortar to create sunf
unicorn_horn_dust + 4dose2restore | n=20 [1138] | You mix the unicorn horn dust into your potion. / You mix the unicorn horn dust into 
snake_weed + sanfew_salve_step_1_4_dose | n=20 [1138] | You mix the snake weed into your potion. / You mix the snake weed into your potion.
nail_beast_nail + sanfew_salve_step_2_4_dose | n=20 [1138] | You mix the nail beast nail into your potion and make a 4-dose Sanfew Serum. / You mi
crushed_bird_nest + toadflaxvial | n=18 [1104] | You mix the crushed bird nest into your potion.
torstol + 4dose2attack | n=17 [1105] | You carefully mix the potions and torstol together. / You carefully mix the potions a
torstol + 4dose2defense | n=12 [1105] | You carefully mix the potions and torstol together. / You carefully mix the potions a
pestle_and_mortar + duke_sucellus_mushroom_3 | n=10 [3268] | You grind the mushroom into dust. / You grind the mushroom into dust.
pestle_and_mortar + moonlight_grub | n=9 [1101] | Your herblore knowledge allows you to crush an extra grub.
moonlight_grub_paste + vial_water | n=9 [1101] | Your potion making knowledge allows you to squeeze out two extra doses!
tinderbox + unlit_candle | n=8 [2861] | (no message)
hundred_dave_spice_red_3 + hundred_dave_stew | n=8 [3199] | You add some red spice to the stew.
pestle_and_mortar + duke_sucellus_mushroom_1 | n=8 [3268] | You grind the mushroom into dust. / You grind the mushroom into dust.
knife + blisterwood_logs | n=8 [4262] | (no message)
hw26_molten_sugar + hw26_onion | n=7 [4584] | You dip the onion in the molten sugar and it quickly forms a hardened shell. / You di
hundred_dave_spice_brown_2 + hundred_dave_stew | n=6 [3199] | You add some brown spice to the stew.
hundred_dave_spice_yellow_2 + hundred_dave_stew | n=6 [3199] | You add some yellow spice to the stew.
holy_elixir + spirit_shield | n=6 [3341] | The spirit shield glows an eerie holy glow.
eye_of_newt + mm_secondary_pouch | n=6 [4194] | You add the Eye of newt to your sack.
hundred_dave_spice_brown_1 + hundred_dave_stew | n=5 [3199] | You add some brown spice to the stew.
hundred_dave_spice_red_2 + hundred_dave_stew | n=5 [3199] | You add some red spice to the stew.
sunfiresplinter + dizanas_quiver_uncharged | n=5 [4123] | (no message)
hosidius_saltpetre + bucket_compost | n=5 [4197] | (no message)
hundred_dave_spice_orange_1 + hundred_dave_stew | n=5 [4651] | You add some orange spice to the stew.
cert_uncut_diamond + looting_bag | n=5 [820] | (no message)
cert_uncut_ruby + looting_bag | n=5 [820] | (no message)
hundred_dave_spice_orange_3 + hundred_dave_stew | n=4 [3199] | You add some orange spice to the stew.
hundred_dave_spice_yellow_3 + hundred_dave_stew | n=4 [3199] | You add some yellow spice to the stew. / You add some yellow spice to the stew.
hundred_dave_spice_red_2 + stew | n=4 [3199] | You add some red spice to the stew.
blood_shard + blood_amulet | n=4 [3256] | You have successfully added 10,000 hits to your Amulet of blood fury. It will now wor
toadflaxvial + crushed_bird_nest | n=4 [4031] | You mix the crushed bird nest into your potion.
sunfiresplinter + dizanas_quiver_charged | n=4 [4123] | Dizana's quiver is already fully charged.
hundred_dave_spice_brown_3 + hundred_dave_stew | n=4 [4651] | You add some brown spice to the stew. / You add some brown spice to the stew.
ground_guam + swamp_tar | n=4 [4658] | (no message)
fossil_puffer_fish + merfolk_trident | n=4 [714] | Your trident is full.
dt2_sanguine_torva_kit + torva_chest | n=4 [819] | You'll need 20,000 blood runes to create a Sanguine torva platebody.
cert_gold_ore + looting_bag | n=4 [820] | (no message)
dragon_arrowheads + looting_bag | n=4 [820] | (no message)
hammer + calcified_deposit | n=3 [1102] | You need to use an anvil to smash open this deposit.
hundred_dave_spice_red_4 + hundred_dave_stew | n=3 [3199] | You add some red spice to the stew.
hundred_dave_spice_red_1 + hundred_dave_stew | n=3 [3199] | If you add any more red spice to the stew you'll spoil it.
hundred_dave_spice_orange_4 + hundred_dave_stew | n=3 [3199] | You add some orange spice to the stew. / You add some orange spice to the stew.
hundred_dave_spice_orange_2 + hundred_dave_stew | n=3 [3199] | You add some orange spice to the stew.
hundred_dave_spice_yellow_1 + hundred_dave_stew | n=3 [3199] | You add some yellow spice to the stew.
hundred_dave_spice_red_4 + stew | n=3 [3199] | You add some red spice to the stew.
mokhaiotl_cloth + zenyte_bracelet_enchanted | n=3 [3324] | Creating a pair of confliction gauntlets requires you to be in a bank.
nihil_horn + acb | n=3 [3410] | To create a Zaryte crossbow, you need a Nihil horn, an Armadyl crossbow and 250 Nihil
golem_mushroom + pestle_and_mortar | n=3 [4473] | You crush the mushroom and create some black dye.
golem_mushroom + silverlight | n=3 [4475] | You slice the mushroom with Silverlight, and it stains the blade black.
hundred_dave_spice_yellow_1 + stew | n=3 [4651] | You add some yellow spice to the stew.
dragonfruit_tree_seed + looting_bag | n=3 [820] | Items can be withdrawn from the bag <col=7f0000>only at a bank</col>. The bag and its
coins + looting_bag | n=3 [820] | Items can be withdrawn from the bag <col=7f0000>only at a bank</col>. The bag and its
cert_rune_full_helm + looting_bag | n=3 [820] | (no message)
cert_coal + looting_bag | n=3 [820] | (no message)
infernal_cape_trouver + skillcape_max | n=2 [1014] | You need your max cape hood to be able to combine those.
tinderbox + torch_unlit | n=2 [1095] | You light your torch. / Congratulations, you've completed an easy task: <col=FE206A>L
moonlight_grub_paste + 4dosemoonlightpotion | n=2 [1101] | Nothing interesting happens. / Your potion making knowledge allows you to squeeze out
moonlight_grub + pestle_and_mortar | n=2 [1101] | Your herblore knowledge allows you to crush an extra grub.
pestle_and_mortar + moonlight_grub_paste | n=2 [1101] | Your potion making knowledge allows you to squeeze out two extra doses!
chain + silver_sickle_blessed | n=2 [1104] | Nothing interesting happens. / The chest is empty.
mm_lab_special_herb + mm_potion_lll_finished | n=2 [1104] | You mix the digweed into the <col=a53fff>Liplack liquor</col>, drastically improving 
amylase + 4dose2energy | n=2 [1105] | You mix 4 crystals of amylase into your potion. / You mix 4 crystals of amylase into 
ball_of_wool + unstrung_onyx_amulet | n=2 [1131] | You put some string on your amulet. / Congratulations, you've completed an elite task
hundred_dave_spice_orange_1 + hundred_dave_spice_orange_2 | n=2 [3196] | You have combined the orange spice into three doses.
hundred_dave_spice_yellow_1 + hundred_dave_spice_yellow_3 | n=2 [3196] | You have combined the yellow spice into four doses.
hundred_dave_spice_brown_1 + hundred_dave_spice_brown_3 | n=2 [3199] | You have combined the brown spice into four doses.
hundred_dave_spice_orange_1 + hundred_dave_spice_orange_3 | n=2 [3199] | You have combined the orange spice into four doses.
hundred_dave_spice_brown_1 + hundred_dave_spice_brown_2 | n=2 [3199] | You have combined the brown spice into three doses.
hundred_dave_spice_brown_3 + stew | n=2 [3199] | You add some brown spice to the stew.
crushed_dragon_bones + 4dose1antidragon | n=2 [3262] | You don't know how to make super antifire potions yet. Maybe someone can teach you.
deathrune + eye_of_ayak | n=2 [3324] | The Eye of Ayak is charged with demon tears, and thus can only be charged with more d
noxious_halberd_part_2 + noxious_halberd_part_3 | n=2 [3329] | Creating a noxious halberd requires at least one noxious point
twinflame_piece_2 + twinflame_piece_1 | n=2 [3380] | You need an Ice element staff crown, Fire element staff crown and Battlestaff to crea
dragon_arrow + dizanas_quiver_charged | n=2 [3413] | You put the ammo into Dizana's Quiver.
snapdragon_seed + seed_box_open | n=2 [3885] | Stored 1 x Snapdragon seed in your seed box.
rune_arrow + dizanas_quiver_uncharged | n=2 [4120] | You put the ammo into Dizana's Quiver.
dragon_arrow + dizanas_quiver_uncharged | n=2 [4120] | You swap some ammo into Dizana's Quiver.
mm_lab_special_herb + mm_potion_mmm_finished | n=2 [4177] | You mix the digweed into the <col=a53fff>Mammoth-might mix</col>, drastically improvi
eye_of_newt + mm_secondary_pouch_open | n=2 [4200] | You add the Eye of newt to your sack.
avas_assembler_trouver + skillcape_max | n=2 [4240] | You need your max cape hood to be able to combine those.
myq6_leaves + stew1 | n=2 [4262] | You need to finish the stew first.
raw_impaler_meat + stew1 | n=2 [4262] | You need to precook the meat.
newbielogs + tinderbox | n=2 [4289] | (no message)
vial_empty + golem_mushroom | n=2 [4475] | You will need a pestle and mortar to crush the mushroom.
golem_ink + desert_boots | n=2 [4475] | The shoes are too thick to dye.
xbows_bolt_tips_ruby + dragon_bolts | n=2 [4571] | You fletch 10 bolts.
xbows_bolt_tips_diamond + dragon_bolts | n=2 [4571] | You fletch 10 bolts.
steamrune + bh_rune_pouch | n=2 [4574] | (no message)
lawrune + bh_rune_pouch | n=2 [4574] | Your legs have a mind of their own.
mackerel + burgh_generalstore_crate | n=2 [4634] | You add 9 mackerel to the crate.
hundred_dave_spice_brown_1 + stew | n=2 [4651] | You add some brown spice to the stew.
hundred_dave_spice_orange_2 + stew | n=2 [4651] | You add some orange spice to the stew. / You add some orange spice to the stew.
hundred_dave_spice_orange_4 + stew | n=2 [4651] | You add some orange spice to the stew.
purifying_sigil_top + purifying_sigil_left | n=2 [798] | You require all five fragments of the purifying sigil to combine them.
cert_runite_ore + looting_bag | n=2 [820] | (no message)
cert_steel_bar + looting_bag | n=2 [820] | (no message)
cert_iron_ore + looting_bag | n=2 [820] | (no message)
torstol_seed + looting_bag | n=2 [820] | (no message)
dagonhai_robe_bottom + looting_bag | n=2 [820] | (no message)
dt2_sanguine_torva_kit + torva_legs | n=2 [821] | You'll need 20,000 blood runes to create a Sanguine torva platelegs.
infernal_cape + skillcape_max | n=2 [821] | (no message)
potato_baked + pot_of_butter | n=1 [1102] | You add the butter to the potato. / Congratulations, you've completed a medium task: 
mm_lab_special_herb + mm_potion_lla_finished | n=1 [1104] | You mix the digweed into the <col=a53fff>Anti-leech lotion</col>, drastically improvi
blankobject + deathrune | n=1 [1105] | (no message)
needle + hunting_fennecfox_meat | n=1 [1105] | You need to combine this with a filled butterfly jar using a pestle and mortar.
hunting_fennecfox_meat + hg_meatpouch_small | n=1 [1105] | Your meat pouch is currently holding 4 meat.
torch_unlit + huntsmans_kit | n=1 [1105] | (no message)
shortbow + logs | n=1 [1139] | You attempt to light the logs.
shortbow + oak_logs | n=1 [1139] | You attempt to light the logs.
noxious_halberd_part_1 + noxious_halberd_part_2 | n=1 [1144] | Do you wish to combine all three pieces to create a noxious halberd? This process is 
prif_clan_crystal_iorwerth + blade_of_saeldor_infinite | n=1 [1145] | (no message)
prif_clan_crystal_iorwerth + bow_of_faerdhinen_infinite | n=1 [1145] | (no message)
nzone_redirection + poh_tablet_teleporttohouse | n=1 [2903] | (no message)
fishbowl_empty + big_net | n=1 [3017] | You wrap the net around the empty bowl.
fossil_note1 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note2 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note3 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note4 + fossil_note_book | n=1 [3023] | You add the page to your notebook. / New item added to your collection log: <col=ff00
fossil_note5 + fossil_note_book | n=1 [3023] | You add the page to your notebook. / The numulites seem to clunk hollowly and nothing
fossil_note6 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note7 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note8 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note9 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
fossil_note10 + fossil_note_book | n=1 [3023] | You add the page to your notebook.
demon_tear + eye_of_ayak_uncharged | n=1 [3063] | (no message)
vmq4_janus_reed + vmq4_janus_purse_sand | n=1 [3111] | You bind the sand-filled purse to the end of the springy branch, creating a makeshift
unidentified_marentill + vial_water | n=1 [3123] | (no message)
hunting_stripy_bird_feather + arrow_shaft | n=1 [317] | (no message)
hundred_dave_spice_red_2 + hundred_dave_spice_red_3 | n=1 [3199] | You have combined the red spice into four doses. / You have combined the red spice in
hundred_dave_spice_red_1 + hundred_dave_spice_red_3 | n=1 [3199] | You have combined the red spice into four doses.
hundred_dave_spice_yellow_2 + hundred_dave_spice_yellow_3 | n=1 [3202] | You have combined the yellow spice into four doses.
blood_shard + enchanted_onyx_amulet | n=1 [3256] | <col=7f0000>Warning!</col> The Amulet of fury will consume your Blood shard to make t
torstol + 4dose2strength | n=1 [3262] | You carefully mix the potions and torstol together.
lava_shard + 4dose3antidragon | n=1 [3262] | You mix 4 lava scale shards into your potion. / <col=229628>You make an extra 1 x Sup
watering_can_7 + plantpot_mahogany_seed_watered | n=1 [3265] | You can't water that.
infernal_defender_hilt + dragon_parryingdagger | n=1 [3268] | WARNING: You will not be able to re-obtain the Avernic hilt after combining it with a
sapphire + bullseye_lantern_nolens | n=1 [3290] | You put a sapphire into the lantern in place of a lens.
tinderbox + tog_sapphire_lantern_empty | n=1 [3290] | You'll need to add some oil before you can light it.
onyx + zenyte_shard | n=1 [3324] | Only the intense heat of the flame pits beneath Ape Atoll can fuse the zenyte and ony
demon_tear + zenyte_bracelet_enchanted | n=1 [3324] | Creating a pair of confliction gauntlets requires some mokhaiotl cloth, a tormented b
demon_tear + eye_of_ayak | n=1 [3324] | The Eye of Ayak is charged with runes, and thus can only be charged with more runes. 
skillcape_max + ma2_zamorak_cape | n=1 [3326] | You need your max cape hood to be able to combine those.
ma2_zamorak_cape + skillcape_max | n=1 [3326] | You combine your Imbued god cape and max cape as one.
purifying_sigil + oathplate_helm | n=1 [3329] | You require 2500 aether runes to create the Radiant oathplate helm.
noxious_halberd_part_2 + noxious_halberd_part_1 | n=1 [3329] | Do you wish to combine all three pieces to create a noxious halberd? This process is 
slepe_teleport_consumable + drakans_medallion | n=1 [3371] | As the medallion and tablet are held together, a surge of power connects the two. Aft
knife + skillcape_max_infernalcape_trouver | n=1 [3430] | Are you sure you wish to disassemble your Infernal max cape (l)? You'll receive <col=
knife + skillcape_max_assembler_trouver | n=1 [3430] | Are you sure you wish to disassemble your Assembler max cape (l)? You'll receive <col
seaweed + palm_leaf | n=1 [3438] | You craft some makeshift bandages out of seaweed and a palm leaf.
hunting_teasing_stick + huntsmans_kit | n=1 [4028] | (no message)
hunting_box_trap + huntsmans_kit | n=1 [4031] | (no message)
poh_araxyte_head + slayer_helm_i | n=1 [4075] | (no message)
yellow_fin + 2dose2energy | n=1 [4079] | You mix the yellow fin into your potion.
yellow_fin + 4dose2energy | n=1 [4079] | (no message)
marlin_scales + 4dosestamina | n=1 [4079] | (no message)
cert_ring_of_recoil + nzone_zenyte_ring_enchanted | n=1 [4095] | You load your ring with 104 rings of recoil. It now has 4,160 recoil charges.
rune_arrow + dizanas_quiver_charged | n=1 [4123] | You put the ammo into Dizana's Quiver.
mm_lab_special_herb + mm_potion_lla_unfinished | n=1 [4178] | You mix the digweed into the <col=a53fff>Anti-leech lotion</col>, drastically improvi
mm_lab_special_herb + mm_potion_mal_finished | n=1 [4183] | You mix the digweed into the <col=6800bf>Mixalot</col>, drastically improving its qua
ball_of_wool + unstrung_jade_amulet | n=1 [4185] | (no message)
cert_eye_of_newt + mm_secondary_pouch | n=1 [4194] | You can't possibly put that in there. It would spoil your pouch.
uncut_sapphire + mm_secondary_pouch | n=1 [4194] | You can't possibly put that in there. It would spoil your pouch.
bucket_compost + hosidius_saltpetre | n=1 [4197] | (no message)
castle_drakan_syringe_needle + castle_drakan_syringe_barrel | n=1 [4262] | You combine the components to make a syringe.
castle_drakan_empty_syringe + castle_drakan_venator_stomach | n=1 [4262] | You fill the syringe with acid from the venator stomach.
castle_drakan_right_crest_half + castle_drakan_left_crest_half | n=1 [4262] | The crest halves perfectly join together to make a full crest.
vampyrium_chunky_potion_1 + vampyrium_chunky_potion_2 | n=1 [4262] | You combine the potion into three doses.
vampyrium_chunky_potion_1 + vampyrium_chunky_potion_3 | n=1 [4262] | You combine the potion into four doses. / You drink the foul chunky potion. You feel 
castle_drakan_ancient_symbol + castle_drakan_ancient_shield | n=1 [4262] | The symbol perfectly attaches to the shield.
sangvesti_myrmel_key_loop + sangvesti_myrmel_key_tooth | n=1 [4262] | You join the two halves of the key together.
bowl_empty + raw_impaler_meat | n=1 [4262] | You need to precook the meat.
bowl_water + raw_impaler_meat | n=1 [4262] | You need to precook the meat. / You cut up the potato and put it into the bowl.
myq6_leaves + uncooked_stew | n=1 [4262] | You need to cook the stew first.
myq6_leaves + stew | n=1 [4262] | You mix the leaves into the stew.
diamond + silver_sickle_blessed | n=1 [4262] | You embed the diamond into the sickle.
poh_tablet_enchantdiamond + silver_sickle_diamond | n=1 [4262] | You enchant the diamond sickle.
blisterwood_logs + silver_sickle_diamond_enchanted | n=1 [4262] | You enhance the diamond sickle with blisterwood, making an enhanced blisterwood sickl
brut_fish_cuts + slayer_herb_sack_open | n=1 [4267] | You can't possibly put that in there, it would spoil your sack. / You search your inv
avantoe_seed + seed_box_open | n=1 [4267] | Stored 1 x Avantoe seed in your seed box.
kwuarm_seed + seed_box_open | n=1 [4269] | Stored 1 x Kwuarm seed in your seed box.
unidentified_avantoe + slayer_herb_sack_open | n=1 [4272] | You don't have enough space for the herbs.
bucket_water + jug_empty | n=1 [4393] | (no message)
veos_scroll + feather | n=1 [4415] | You attune the feather to the enchanted scroll, creating an enchanted quill.
cert_bucket_ultracompost + bottomless_compost_bucket | n=1 [4419] | Filling the bucket with compost will make the bucket untradeable. If emptied, it will
unidentified_powder + nitroglycerin | n=1 [4446] | (no message)
golem_pen + papyrus | n=1 [4473] | You write on the papyrus: YOUR TASK IS DONE
soulrune + divine_rune_pouch | n=1 [4498] | (no message)
holy_book_z_page1 + unfinished_zamorakbook | n=1 [4517] | You add the page to the book.
holy_book_z_page2 + unfinished_zamorakbook | n=1 [4517] | You add the page to the book. / You add the page to the book.
holy_book_z_page3 + unfinished_zamorakbook | n=1 [4517] | You add the page to the book. / You add the page to the book.
holy_book_z_page4 + unfinished_zamorakbook | n=1 [4517] | You add the page to the book. / The book is now complete! You can now use it to bless
ground_bat_bones + guamvial | n=1 [4527] | You mix the ground bones into the liquid. / You mixed the ingredients incorrectly and
ground_bat_bones + vial_water | n=1 [4527] | You mix the ground bones into the water. / LoveTori|Oh dear, the mixture has evaporat
chronicle_tele_card + chronicle | n=1 [4555] | You add 16 charges to your book. It now has 16 charges.
dustrune + bh_rune_pouch | n=1 [4574] | (no message)
hw26_sugar + hw26_onion | n=1 [4584] | I should melt it first.
bh_imbue_magicshortbow + magic_shortbow | n=1 [4627] | You have imbued your Magic Shortbow.
hammer + blankrune_high | n=1 [4635] | You break up the rune essence into shards.
papyrus + ball_of_wool | n=1 [4637] | You create the origami balloon structure.
tinderbox + bullseye_lantern_unlit | n=1 [4647] | You light the lantern.
hundred_dave_spice_brown_2 + hundred_dave_spice_brown_3 | n=1 [4651] | You have combined the brown spice into four doses.
hundred_dave_spice_orange_2 + hundred_dave_spice_orange_3 | n=1 [4651] | You have combined the orange spice into four doses.
hundred_dave_spice_brown_4 + hundred_dave_stew | n=1 [4651] | You add some brown spice to the stew.
hundred_dave_spice_yellow_1 + hundred_dave_spice_yellow_2 | n=1 [4651] | You have combined the yellow spice into three doses.
hundred_dave_spice_yellow_4 + hundred_dave_stew | n=1 [4651] | You add some yellow spice to the stew.
hundred_dave_spice_yellow_4 + hundred_dave_spice_yellow_3 | n=1 [4651] | You add some yellow spice to the stew.
hundred_dave_spice_red_1 + stew | n=1 [4651] | You add some red spice to the stew.
hundred_dave_spice_yellow_4 + stew | n=1 [4651] | You add some yellow spice to the stew.
hundred_dave_spice_orange_3 + stew | n=1 [4651] | You add some orange spice to the stew. / You add some orange spice to the stew.
hundred_dave_stew + hundred_dave_spice_red_1 | n=1 [4651] | If you add any more red spice to the stew you'll spoil it.
pestle_and_mortar + guam_leaf | n=1 [4658] | You grind down the guam leaf.
ii_anchovy_paste + mourning_sieve | n=1 [467] | (no message)
mourning_sieve + ii_anchovy_paste | n=1 [467] | You need 8 lots of anchovy paste to make anchovy oil.
flowers_waterfall_quest_orange + ii_anchovy_oil | n=1 [467] | You mix the flower petals with the anchovy oil to make a very strange-smelling concoc
cadantine + vial_blood | n=1 [798] | You put the Cadantine into the vial of blood.
nihil_horn + nihil_shard | n=1 [805] | To create a Zaryte crossbow, you need a Nihil horn, an Armadyl crossbow and 250 Nihil
watering_can_5 + watering_can_4 | n=1 [818] | You water the crystal acorn.
dragon_dart_tip + looting_bag | n=1 [820] | (no message)
cert_raw_monkfish + looting_bag | n=1 [820] | (no message)
cert_rune_platebody + looting_bag | n=1 [820] | (no message)
redwood_tree_seed + looting_bag | n=1 [820] | (no message)
cert_raw_shark + looting_bag | n=1 [820] | (no message)
celastrus_tree_seed + looting_bag | n=1 [820] | (no message)
cert_rune_platelegs + looting_bag | n=1 [820] | (no message)
snapdragon_seed + looting_bag | n=1 [820] | (no message)
cert_magic_logs + looting_bag | n=1 [820] | You can't put items in the looting bag unless you're in the Wilderness.
thread_of_elidinis + bh_rune_pouch | n=1 [820] | You are attempting to use the <col=000080>Thread of Elidinis<col=000080> to <col=0000
airrune + divine_rune_pouch | n=1 [820] | (no message)
firerune + divine_rune_pouch | n=1 [820] | (no message)
waterrune + divine_rune_pouch | n=1 [820] | (no message)
earthrune + divine_rune_pouch | n=1 [820] | (no message)
dizanas_quiver_charged + skillcape_max | n=1 [842] | You can only combine a Blessed dizana's quiver with a max cape.
```
