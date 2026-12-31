# Notes, batches 0363-0366 (enums, inv, healthbar, hitsplat, idk, mapelement)

- 0363 enums: nearly all unnamed and used only by unfiled enums/structs, so `stay`. Filed only those with a single script folder or boss-pet obj users (araxxorpet, muspahpet, callisto/venenatis pets, wardenpet). Alternative: leave pet-id enums in stay.
- gryphonbosspet and borkpet/dagonhaipet enums left `stay` (mixed owners).
- 0364 hitsplats/healthbars: generic combat family (`*_me`, `*_other`, standard_N) left `stay`; only single-owner ones filed. Alternative: file whole family to `player` or `skill_combat`.
- deadmanprotect: filed to minigame_deadman by name (low); only script is boss_giantmole.
- cam_torum_shop_*: followed ruling (area_cam_torum) over perilousmoons scripts.
- fd_bandit_bar: area_prifddinas (low) instead of shop/prifddinas.
- 0365 pub_*: no-area pubs put in shop/<town> (low); pub_default_*, nemus, quetzacalli stay. Alternative: one `general` pub file.
- `inv`, `worn`, `looting_bag`: engine invs used everywhere, stay (alternative: player).
- 0366 mapelement: only labels whose text names an existing area/quest/minigame folder were filed; the rest stay. Alternative: all labels to one worldmap home.
