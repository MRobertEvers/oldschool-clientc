# Notes for batches 0455-0458 (all varbits)

Least sure decisions:
- `varbit_sailing_sidepanel_player_at_helm`: kept in `sailing` (sidepanel family); only the pandemonium script reads it. Alternative: `quest_pandemonium`.
- `varbit_sailing_crew_ghost_jenkins_visibility_control`: put in `quest_dragon` (its only script); siblings stay in `sailing`.
- `soa_*` (lamp_used, weaponmaster_dead), `shieldofarrav`: read soa as Shield of Arrav and filed in `quest_blackarmgang`. Alternative: stay.
- `this_is_a_*_world` flags (5): `general/configs/world_type.varbit`, since pvp, tournament and beta locs and npcs share them. Alternative: stay.
- `started_*_diary` (4): `interface_diaries`, keeping the family together, though scripts name agility and general. `slayer_killerwatt_portal_check` went to `quest_haunted` (its script); alternative `skill_slayer`.
- `shiprail_port/starboard` to `sailing` from the name alone; `sangvesti_clothes_shop_door` to `doors` by following its owner loc; the other three sangvesti varbits stay.
- Stayed: `spirit_tree_previous`, `super_antifire_potion` (scripts split), `sw_*_built`, `snailquest`, `sleve_mcdichael_met`.
- `varbit_sote_*` (about 400) all filed in `quest_songoftheelves`; `sote_` read as Song of the Elves.
