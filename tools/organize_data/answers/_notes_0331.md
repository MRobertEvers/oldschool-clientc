These four batches are all dbrows, not objs or locs.

1. **teleport_generic league rows** (agility_shortcut_*, bank_*, clue_*, boss_*, globetrotter; about 440): no leagues folder exists. I chose `seasonal/osrs243/leagues.dbrow`. The alternative was `stay`, or splitting by area, boss or skill.
2. **Action and bingo rows** (action_*, bingo_rs_*): `general/osrs243/actions.dbrow` and `bingo.dbrow`. They are referenced by event1_grid1 and unnamed enums. The alternative was a `seasonal` bingo home or `stay`.
3. **brew_shop_* omnishop rows** (30): proposed `minigames/minigame_trouble_brewing`. The stock is rum, tricorns and navy slacks, but refs only name brew_shop_data. The alternative was `shop` or `stay`.
4. **charges_***: `skill_combat/osrs243/player/gear`. Several items are not combat items (bonecrusher, horn of plenty). The alternative was `general`.
5. **puppy_colours chihuahua** (1): `quests/quest_ruffsituation` at low confidence, from the dog-pet ruling. The alternative was `stay`.

Also: `arrow_fletching` went to skill_fletching, though the hints pointed to skill_combat. The hair_styles rows went to `player`.
