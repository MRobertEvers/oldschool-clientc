# Notes, batches 0608-0611 (least sure)

- varbit_talent_* (about 90) and tracking_highest_hit: filed to `seasonal` (low) because the clientscript is a league effect plugin; alternative `player` or `interface_combat`.
- varc_helper_generic_* (45), mouseover/interact/inv_highlight/dodger/hpbar overlays: `interface_chrome` (low); no helper or overlay folder exists; alternative `player`.
- varc_lockpicking_* (22): `skill_thieving` (low), guessed from the name; alternative `minigames/game_trail` or a quest.
- varc_buff_*: split per feature (potions to `player`, spells to `skill_magic`, ToA to toa, league to `seasonal`); alternative all in `interface_chrome` with the buff bar.
- varbit_worldswitcher_*: `interface_logout` over the varp base (friends, keldagrim, royaltrouble nonsense).
- Proposed `macro_beekeeper` (12) and `minigames/minigame_bingo` (10, bingo event; could be a ToriRS-only feature, so a reviewer may prefer interface_chrome).
- varbit_surge_potion_timer: `player`, not its base area_yamas_lair.
- Speedrun trophy varbits: generic `quests`; alternative `areas/varrock` (base of the intro varbits).
