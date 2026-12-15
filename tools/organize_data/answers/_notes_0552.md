# Notes, batches 0552-0555 (all map elements)

- Sea, strait, bay and island labels (about 175, ids 1057-1263): filed to `sailing` (medium). No area folder exists for open water; alternative was the square table's nearest land area, which is noisy.
- Brimhaven Dungeon monster labels (391-403): `areas/area_brimhaven` instead of the table's `area_karamja`/`kourend_underground`. Taverley/Edgeville dungeon labels kept on table areas.
- Stronghold of Security floors (War, Famine, Death...; 459-466) to `areas/area_stronghold`; Slayer Tower monsters (450-453) to `areas/area_slayer_tower` over the table's morytania_underground.
- "Lower/Middle/Upper level" (334-336) appear in many dungeons: put in `areas/dorgeshkaan` low; could be `general`.
- Kingdom and region labels (89, 122, 174, 296, 198) and multi-area labels (Market, Palace) to `areas/world`, low.
- Ver Sinhaza / Icyene Graveyard (575, 651) to `minigames/minigame_tob`; alternative `areas/area_darkmeyer`.
- Icons used by several folders go to `general` (map_icons.mapelement); quest start icons go to their quest.
- Kourend north labels (321, 322, 325, 326, 695) are guesses (Wintertodt/Hosidius), low.
- "The Pandemonium" (1084) to quest_pandemonium; alternative `sailing`.
