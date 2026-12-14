# Notes, batches 0371-0374

These batches hold only params (named param_N, no real data) and 126 seqs, so most evidence is the owner list.

Least sure:
- Params used only by structs (about 60 percent): stayed. Where they share structs with a script-hinted sibling (construction, interface_collection, cooking, toa, hunter_guild) I filed them with the sibling; alternative is stay.
- param_630 and 1751/1752 (script skill_prayer, owners cert_ca_teleport_anim_*): stayed because owners are combat achievement items, not prayer.
- Params owned by league/skillcape string families (2074-2187, skillcape_ad): stayed; only the skillcape_max_worn@player ones went to player.
- Spell-owned params (01_wind_strike etc.): skill_magic. param_608 (arceuus corpses) is low, alternative stay.
- param_1910 (dizana quiver; scripts interface_equipment and skill_combat): interface_equipment, file quiver.param; alternative skill_combat.
- Single-script general params 452-454, 1230: general (alternative stay).
- Seq 100_*/100guide_*: all quest_recipefordisaster by the ruling hint, including generic freeze/unfreeze names.
