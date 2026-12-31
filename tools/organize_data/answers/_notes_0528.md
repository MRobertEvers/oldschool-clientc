# Notes, batches 0528-0531 (all unnamed enums)

- Adventure Paths: enums/structs 1514-1523, 1682, 2515-2622, 2760, 2820-2838, 2949-3039 are voucher data read by adventurepath_* clientscripts. I proposed minigames/minigame_adventurepaths (other records already name it). Medium.
- set_* armour set enums (read by enums 1033/1034, user homes unknown) all went to general/osrs243/item_sets.enum; league/relic sets could instead go to seasonal.
- Leagues content (clientscripts league_*, relic hunter, leaderboard name lists 1399/1820/3352...) went to seasonal/osrs243/league.enum; low for the anonymous 100-row lists.
- pvp_icons enum 3908 and its 30 structs went to interface_chrome (pvp_icons), low; alternatives areas/area_wilderness or game_pvparena.
- br_ (loadout/reward shop) enums went to areas/area_last_man_standing, low; alternative game_bountyhunter.
- Clan and group ironman clientscripts went to interface_friends (clan.enum); alternative areas/area_clan_hall.
- Unnamed struct-only readers (1266, 3891-3894, 4024-4032 ...) went to general/osrs243/misc.enum, low.
- Quest item enums 2027, 2033, 2035, 2049, 2062, 2069, 2091 are low: item names split between two homes.
- worldmap enums went to interface_orbs, low-medium; no worldmap folder exists.
