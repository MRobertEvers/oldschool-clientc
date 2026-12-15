All 854 records in 0596-0599 are structs. Least sure decisions:

- Settings entries (param_1077/1078/1086 shape, ~230): chose interface_settings_side. Their `near` and names_records_of point to minigame_colosseum, which looks spurious (values misread as record ids).
- Zone boxes (param_1134, coords 2_30_97_..): interface_settings_side, low, only by id adjacency to the teleport-warning settings.
- League families (first-completion lists, relics, perks, unlock pages, ornament kits): seasonal. Alternative: separate league folders per season.
- Status timer icons (spell cooldowns, teleport block; param_1276 without struct users): interface_chrome, low. Alternative: general.
- Clan settings, broadcasts and rank colours: interface_friends, low (no clan folder). Clan hall settings/piano: areas/area_clan_hall.
- Getting-started path tasks (param_806/828): tutorial, low. World switcher filters (param_1787): interface_logout, low.
- Dynamic builders demo parts: general, low. Ironman group tasks: player, low.
- Group Boss Bash (4288), Kovac's grog (4336), Giant Stopwatch (4384): weak, low.
- Empty structs 1219, 4377: near ids only.
