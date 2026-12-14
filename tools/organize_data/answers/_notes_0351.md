# Notes, batches 0351-0354 (all dbrows)

1. synth (about 560 rows here, 0352-0354): I kept the whole sound-synth tree together in general/configs/synth.dbrow (medium). Alternative: split quest-named children (synth_belowicemountain, synth_cox...) into their quest/minigame folders, skill children into skill folders, sailing children into sailing. I judged one cohesive tree more findable.
2. slayer_unlock rows: interface_slayer (follows the enum owner slayer_unlock_cost) rather than skill_slayer; slayer_task and slayer_area rows went to skill_slayer. Alternative: all slayer rows in skill_slayer.
3. Zulrah slayer rows (slayer_boss_task_zulrah, slayer_task_zulrah) went to minigame_zulrah (script evidence), splitting from the other boss tasks in skill_slayer.
4. puppy_colours (dog breeds, enum use only) to quest_ruffsituation: weak evidence, name-based. Alternative: stay.
5. Both arrow_fletching rows to skill_fletching, though steel_arrows follows an obj in skill_combat. Speedrun rows to their quests (ernestthechicken to quest_haunted, knightssword to quest_squire, via LostCity names); alternative: one shared speedrun home. Hair/sleeve/shoe styles to player/player_design.
