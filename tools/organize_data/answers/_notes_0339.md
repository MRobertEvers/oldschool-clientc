Batches 0339-0342 hold only dbrows, no real data.

1. cluehelper_* (about 900 rows, tables target_coord/loc/npc/kill/key): all to `trail`, configs/trail_cluehelper.dbrow. Alternative: split by area from the coordinates in the names, or by quest (sote_, cluequest_). I kept the feature whole because every row is used only by other cluehelper rows.
2. combination_lock_values/dataset (alphabetic, numeric, symbolic): `macro_combilock_pirate`, low confidence. Alternative: stay or general. The vmq4_janus_lock rows went to quests/quest_finaldawn (vmq4 = The Final Dawn, from my own knowledge).
3. puppy_colours (collie, corgi): quests/quest_ruffsituation (low), since the declared folder covers adoptable dogs. Alternative: stay.
4. hair_styles/facial_hair_styles: `player`, configs/player_design.dbrow. Odd names (curtains, earmuffs, elven) are also used by POH and slayer rows.
5. omnishop currency_coins/currency_free: `shop`, configs/omnishop.dbrow (many shops use them). Wyrm agility currency: area_wyrmscraig. teleport_generic: skill_magic.
Stay: cr_module_quests, bingo_grids event1_grid1, empty_reward_selection (no folder fits).
