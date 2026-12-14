Batches 0099-0102 were about 98% `placeholder_*` objs (the used_by line only names the base obj). I sent all of them to `stay` because they carry no data and the base obj's home is not visible here. A later pass could instead file each placeholder with its base obj.

Least sure:
- brimhaven_slayer_dragon_tunnel and prif_agility_tree_ladder_long: I chose skill_agility (agility maplink owner, agility stem) over the area (areas/area_brimhaven, areas/area_prifddinas).
- myq3_ladder_down: I chose quests/quest_darknessofhallowvale (myq3 stem, Meiyerditch) over ladders_stairs or areas/area_meiyerditch.
- fai_varrock_stairs_taller: I chose areas/varrock, since areas/area_varrock is not in the taxonomy table. Alternative: ladders_stairs.
- mystic_boots_dark, hundred_skewer, broodoo_poisonshield_9: I chose skill_combat configs/combat.obj. Alternative: general/configs/<family>.obj, or the quest for the boots (shadowstorm script).
- harmless_spiral_steps_hole: I chose areas/area_mos_leharmless on the stem and the square. Alternative: stay.
- quetzal_colossalwyrm: I chose the skill_hunter quetzal_transport.npc family file. It may belong with agility.
