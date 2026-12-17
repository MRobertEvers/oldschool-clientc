# squares.tsv report

Rows: 2,963 (every `maps/osrs243/m*_*.jm2`). Confidence: high 111, medium 1,446, low 1,406. `none`: 1,803 (849 sea, the rest unidentified instance/unknown or unlabelled land). Areas used: 154, of which 66 new (new_areas.tsv; all named from our own world-map labels or worldmap map names; none came only from LostCity).

Evidence sources (all under osrs-content/):
- `worldmap/areas/osrs243/labels_10.wml`: 548 labels with tile coordinates. I mapped 380-odd land labels to areas by hand (labelmap.py); unmapped labels inside a square block it. Sea labels plus no underlay tiles in the jm2 give `sea`.
- `worldmap/areas/osrs243/details.wma`: which worldmap map (Godwars, Keldagrim, `*_underground`...) each square belongs to; used for dungeons.
- Area folders under `server/scripts/osrs243/areas/*`: npc/loc records joined to spawn files (`areas/world/configs/m*.spawn`, 1,039 spawn files) and jl2 locs, giving 225 seeded squares.
- LostCity `scripts/areas/*/configs` records joined to `maps/m*.jm2` (lostcity_squares.tsv, 135 squares). 98 squares have at least 3 records. It agreed with the final area on 97 and was cited in 97 rows. It disagrees with labels on 16 of 63 shared squares: Gu'Tanoth/Feldip is yanille in LC, Kalphite and Shantay are desert, Mort Myre also covers Canifis, Paterdomus, Ectofuntus and MTA squares, Hemenster is ardougne_east in LC. Where both exist I took the majority and noted `also`.
- Not usable: no mapelement placements in the loc lists; `all.mapelement` has no text. The folder votes outside areas/ are all `_explicit`. No area or music table by region was found. Named-thing rules cover only Ape Atoll, gorillas and a few others.

Hold-out check (seed removed, label/LostCity/worldmap/folders only): 225 seeded squares: 65 right, 105 wrong, 55 none. The seeds are noisy. 146 seeds say `lumbridge` because that folder holds generic records (goblin, cow, man...) placed everywhere. Those are wrong or none against labels (Kourend, Fossil, Ardougne, Varrock, Falador squares). I ignored `lumbridge` seeds that labels or LostCity contradict, and noted this in evidence. The 79 other seeds: 62 right, 17 wrong or none. These are desert squares at sea or islands (Wintumber, Uzer Channel), Mort Myre vs Canifis/Mort'ton, Varlamore vs Tlati, Burthorpe vs Trollheim, Godwars at a wildy dungeon square (47,158). The seeds are therefore not all `high`.

Unsure: low rows (1,406) are mostly labels 0-2 squares away or neighbours; generic `area_*_underground` names for dungeons; 954 `unknown` squares (most are instances with content but no evidence); twin folders (karamja/area_karamja, area_alkharid/alkharid...): I used the seed-used or larger one.
