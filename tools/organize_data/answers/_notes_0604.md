# Notes, batches 0604-0607 (all varbits)

- `option_*` / `settings_*` families: filed in interface_settings_side even where the base varp sits in an odd folder (skill_farming, quest_barcrawl, sailing, player). Alternatives: loottools, sailing, interface_chrome. Sailing-flavoured settings_* (cargo, charting, wind) went to `sailing` at low.
- `hc_*` (hardcore death screen/tracking) went to `player`; `area_deaths_office` appears in near hints but is not a declared folder.
- `gim_*`, `gravestone_*`, `hnt_hint_*`: `player`/`general` at low; no folder exists.
- `misc_*` (Miscellania points, rarewood): quest_misc by base varp; alternative minigames/game_managing_miscellania.
- `rat_boss_*` is Scurrius; areas/varrock at low (base varp pointed at hueycoatl, plainly wrong).
- `hfs`, `hopespear`, `ic`: only quest_progress users; `quests` at low.
- `fsw_*` (fresh start worlds): seasonal, low.
- `rune_pouch_loadout_*` to interface_bank (bank cs2 users); `rune_pouch_type/quantity` to skill_magic (family).
- `sliding_cipher`, `snow_loc_shape`: near ids only, low.
- `secret_ghost*`: curse of the empty lord, not the viking base varp.
