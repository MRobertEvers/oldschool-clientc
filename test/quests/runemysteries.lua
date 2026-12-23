-- Rune Mysteries as it was recorded (docs/rsprox-analysis/quests/rune_mysteries.md):
-- RSProx index 4340 [13..335] (the Duke, Sedridor, the Varrock tablet) and 4341
-- [36..135] (Aubury, the necklace of passage, Sedridor, the scroll and the menu
-- under it). Every page is graded on its text. What the recorder did not choose is
-- test/quests/_runemysteries_branches.lua.
--
-- Doors (docs/QUEST_ORCHESTRATOR.md): every closed space is entered and left by its
-- own door, stair or ladder. The hop from the castle to the tower island is overland.
return {
    id = "runemysteries",
    fixture = "fresh_lumbridge.ini",
    -- the recorder's own ways round: a Varrock tablet and a necklace of passage(4)
    setup = { "::clearinv", "::give poh_tablet_varrockteleport 1", "::give necklace_of_passage_4 1" },

    run = function(t)
        t.quest.bind({
            varp = "varp_runemysteries",
            constants = {
                complete = 6,
                given_package = 4,
                given_talisman = 2,
                not_started = 0,
                questpoints = 1,
                received_notes = 5,
                received_package = 3,
                started = 1,
            },
            row = "quest_runemysteries",
            display = "Rune Mysteries",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function bit(name, sym, want)
            t.expect(name, t.var.expect("varbit_runemysteries_" .. sym, want))
        end
        local function held(name, item, want)
            t.check(name, count(item) == want, item .. " " .. tostring(count(item)) .. " (want " .. want .. ")")
        end

        -- ---------------------------------------------------------- crossings
        local function walk(name, points, level)
            t.exec(name, t.player.walk_route, points, { level = level or 0 })
        end
        local function door(name, closed_sym, open_sym, door_x, door_z, door_level, near_x, near_z, far_x, far_z, far_ok, far_desc)
            t.exec(name, t.player.pass_door, { closed = closed_sym, open = open_sym, at = { door_x, door_z, door_level },
                near = { near_x, near_z }, far = { far_x, far_z }, far_ok = far_ok, far_desc = far_desc })
        end

        -- Lumbridge castle: the south stairs the recorder took ([13..58]) <-> the Duke's room.
        local function up_to_duke(tag)
            t.exec(tag .. ".stairsUp", t.player.climb, { loc = "spiralstairsbottom_3", op = 1, op_name = "Climb-up",
                at = { 3204, 3207, 0 }, src = { 3205, 3209 }, dest = { 3205, 3209, 1 }, slack = 0 })
            walk(tag .. ".toDukeDoor", { { 3206, 3216 }, { 3207, 3221 } }, 1)
            door(tag .. ".dukeDoorIn", "elfdoor", "elfdooropen", 3207, 3222, 1, 3207, 3222, 3209, 3221,
                function(tt) return tt.x >= 3208 and tt.level == 1 end, "in the Duke's room, x >= 3208")
        end
        local function down_from_duke(tag)
            door(tag .. ".dukeDoorOut", "elfdoor", "elfdooropen", 3207, 3222, 1, 3208, 3222, 3206, 3224,
                function(tt) return tt.x <= 3207 and tt.level == 1 end, "out of the Duke's room, x <= 3207")
            walk(tag .. ".toStairsTop", { { 3206, 3216 }, { 3205, 3209 } }, 1)
            t.exec(tag .. ".stairsDown", t.player.climb, { loc = "spiralstairsmiddle", op = 3, op_name = "Climb-down",
                at = { 3204, 3207, 1 }, dest = { 3206, 3208, 0 }, slack = 0 })
        end

        -- Wizards' Tower: the open island outside the north door (3109,3169) <-> Sedridor's room.
        local function down_to_sedridor(tag)
            door(tag .. ".towerIn", "fai_wiztower_poor_door", "fai_wiztower_poor_door_open", 3109, 3167, 0, 3109, 3168, 3109, 3164,
                function(tt) return tt.z <= 3166 and tt.level == 0 end, "inside the tower's hall, z <= 3166")
            door(tag .. ".ladderRoomIn", "fai_wiztower_poor_door", "fai_wiztower_poor_door_open", 3107, 3162, 0, 3108, 3163, 3105, 3162,
                function(tt) return tt.x <= 3106 and tt.level == 0 end, "inside the ladder room, x <= 3106")
            t.exec(tag .. ".ladderDown", t.player.climb, { loc = "wizards_tower_laddertop", op = 1, op_name = "Climb-down",
                at = { 3104, 3162, 0 }, src = { 3105, 3162 }, dest = { 3104, 9576, 0 } })
            door(tag .. ".sedridorDoorIn", "poordoor", "poordooropen", 3108, 9570, 0, 3109, 9570, 3106, 9570,
                function(tt) return tt.x <= 3107 and tt.z >= 9566 and tt.z <= 9574 end, "inside Sedridor's room, x <= 3107")
        end
        local function up_from_sedridor(tag)
            door(tag .. ".sedridorDoorOut", "poordoor", "poordooropen", 3108, 9570, 0, 3107, 9570, 3109, 9570,
                function(tt) return tt.x >= 3108 end, "in the corridor east of Sedridor's door, x >= 3108")
            t.exec(tag .. ".ladderUp", t.player.climb, { loc = "wizards_tower_ladder", op = 1, op_name = "Climb-up",
                at = { 3103, 9576, 0 }, src = { 3104, 9576 }, dest = { 3105, 3162, 0 } })
            door(tag .. ".ladderRoomOut", "fai_wiztower_poor_door", "fai_wiztower_poor_door_open", 3107, 3162, 0, 3105, 3162, 3108, 3163,
                function(tt) return tt.x >= 3107 and tt.level == 0 end, "back in the tower's hall, x >= 3107")
            door(tag .. ".towerOut", "fai_wiztower_poor_door", "fai_wiztower_poor_door_open", 3109, 3167, 0, 3109, 3165, 3109, 3169,
                function(tt) return tt.z >= 3167 and tt.level == 0 end, "outside the tower's north door, z >= 3167")
        end

        -- Aubury's shop: the street south of it (3253,3396) <-> inside (z >= 3399).
        local function into_aubury(tag)
            door(tag .. ".shopDoorIn", "fai_varrock_poor_door", "fai_varrock_poor_door_open", 3253, 3398, 0, 3253, 3397, 3253, 3400,
                function(tt) return tt.z >= 3399 and tt.level == 0 end, "inside Aubury's shop, z >= 3399")
        end
        -- ---------------------------------------------------------- Duke Horacio [13..58]
        t.ticklog.mark("leg.duke")
        t.exec("goto-hall", t.player.goto_tile, 3215, 3214, 0)
        walk("toDuke.toStairs", { { 3208, 3211 }, { 3205, 3209 } })
        up_to_duke("toDuke")
        t.exec("talk-duke", t.player.talk_to, "duke_of_lumbridge")
        t.check("duke.head", t.chat.expect_head("duke_of_lumbridge"))
        t.exec("duke.offer", t.chat.play, {
            "npc:Greetings. Welcome to my castle.",
            "options", "choose:Have you any quests for me?",
            "player:Have you any quests for me?",
            "npc:Well, I wouldn't describe it as a quest, but there is something I could use some help with.",
            "player:What is it?",
            "npc:We were recently sorting through some of the things stored down in the cellar, and we found this old talisman.",
            "objbox:The Duke shows you a talisman.",
            "npc:The Order of Wizards over at the Wizards' Tower have been on the hunt for magical artefacts recently. I wonder if this might be just the kind of thing they're after.",
            "npc:Would you be willing to take it to them for me?",
        })
        t.check("duke.confirm", select(2, t.chat.options_title()) == "Start the Rune Mysteries quest?",
            tostring(select(2, t.chat.options_title())))
        t.exec("duke.yes", t.chat.play, { "options", "choose:Yes.", "player:Sure, no problem." })
        t.expect("duke.started_line", t.msg.expect("You've started a new quest: "))
        t.exec("quest.stage.started", t.quest.expect_stage, "started")
        bit("duke.talisman_owed", "talisman", 0)
        t.exec("duke.accept", t.chat.play, {
            "npc:Thank you very much. You'll find the Wizards' Tower south west of here, across the bridge from Draynor Village. When you arrive, look for Sedridor. He is the Archmage of the wizards there.",
            "objbox:The Duke hands you the talisman.", "end" })
        bit("duke.talisman", "talisman", 1)
        held("duke.held", "air_talisman", 1)
        down_from_duke("toSedridor")

        -- ---------------------------------------------------------- Sedridor, the talisman [167..297]
        t.ticklog.mark("leg.tower")
        t.exec("goto-wizard-tower", t.player.goto_tile, 3109, 3169, 0)
        down_to_sedridor("toSedridor")
        t.ticklog.mark("leg.talisman")
        t.exec("talk-sedridor", t.player.talk_to, "head_wizard")
        t.exec("sedridor.greeting", t.chat.play, {
            "npc:Welcome adventurer, to the world renowned Wizards' Tower, home to the Order of Wizards. We are the oldest and most prestigious group of wizards around. Now, how may I help you?",
            "player:Are you Sedridor?",
            "npc:Sedridor? What is it you want with him?",
            "player:The Duke of Lumbridge sent me to find him. I have this talisman he found. He said Sedridor would be interested in it.",
            "npc:Did he now? Well hand it over then, and we'll see what all the hubbub is about.",
            "options", "choose:Okay, here you are.", "player:Okay, here you are.",
        })
        bit("sedridor.talisman_give", "talisman_give", 1)
        t.exec("quest.stage.given-talisman", t.quest.expect_stage, "given_talisman")
        held("sedridor.talisman_gone", "air_talisman", 0)
        t.exec("sedridor.study", t.chat.play, {
            "objbox:You hand the talisman to Sedridor.",
            "npc:Hmm... Doesn't seem to be anything too special. Just a normal air talisman by the looks of things. Still, looks can be deceiving. Let me take a closer look...",
            "objbox:Sedridor murmurs some sort of incantation and the talisman glows slightly.",
            "npc:How interesting... It would appear I spoke too soon. There's more to this talisman than meets the eye. In fact, it may well be the last piece of the puzzle.",
            "player:Puzzle?",
            "npc:Indeed! The lost legacy of the first tower. This talisman may in fact be key to finding the forgotten essence mine!",
            "player:First tower? Forgotten essence mine? What are you on about?",
            "npc:Ah, my apologies, adventurer. Allow me to fill you in.",
            "options", "choose:Actually, I'm not interested.", "player:Actually, I'm not interested.",
            "npc:Oh... Well I guess the short of it is that this talisman could be key to helping us rediscover an important teleportation incantation.",
            "npc:With it, we'll be able to access a hidden essence mine, our lost source of rune essence.",
        })
        bit("sedridor.backstory_before", "backstory", 0)
        t.exec("sedridor.visit", t.chat.play, {
            "npc:It is critical I share this discovery with my associate, Aubury, as soon as possible. He's not much of a wizard, but he's an expert on runecrafting, and his insight will be essential.",
            "npc:Would you be willing to visit him for me? I would go myself, but I wish to study this talisman some more.",
            "options", "choose:Yes, certainly.",
        })
        bit("sedridor.backstory", "backstory", 1)
        t.exec("sedridor.yes", t.chat.play, { "player:Yes, certainly." })
        t.exec("quest.stage.received-package", t.quest.expect_stage, "received_package")
        bit("sedridor.package_before", "package", 0)
        t.exec("sedridor.package", t.chat.play, {
            "npc:He runs a rune shop in the south east of Varrock. Please, take this package of research notes to him. If all goes well, the secrets of the essence mine may soon be ours once more!",
            "objbox:Sedridor hands you a package.",
            "npc:Best of luck, ",
            "player:I don't remember telling you my name... How do you know it?",
            "npc:Really now? I am the Archmage you know.", "end" })
        bit("sedridor.package_bit", "package", 1)
        bit("sedridor.knowname", "knowname", 1)
        held("sedridor.package_held", "research_package", 1)

        -- ---------------------------------------------------------- Aubury [331], 4341 [36..61]
        t.ticklog.mark("leg.varrock")
        t.exec("tablet.break", t.player.inv_op, "poh_tablet_varrockteleport", 2)
        t.ticks(8)
        local _, landed = t.world.tile()
        t.check("tablet.landed", landed.z > 3415 and landed.z < 3435 and landed.x > 3205 and landed.x < 3220,
            landed.x .. "," .. landed.z)
        t.exec("goto-aubury", t.player.goto_tile, 3253, 3396, 0)
        into_aubury("toAubury")
        t.ticklog.mark("leg.aubury")
        t.exec("talk-aubury", t.player.talk_to, "aubury")
        t.exec("aubury.package", t.chat.play, {
            "npc:Do you want to buy some runes?",
            "options", "choose:I've been sent here with a package for you.", "player:I've been sent here with a package for you.",
            "npc:A package? From who?",
            "player:From Sedridor at the Wizards' Tower.",
            "npc:From Sedridor? But... surely, he can't have? Please, let me have it. It must be extremely important for him to have sent a stranger.",
        })
        t.exec("quest.stage.given-package", t.quest.expect_stage, "given_package")
        held("aubury.package_gone", "research_package", 0)
        t.exec("aubury.read", t.chat.play, {
            "objbox:You hand the package to Aubury.",
            "npc:Now, let's have a look...",
            "objbox:Aubury goes through the package of research notes.",
            "npc:This... this is incredible.",
            "npc:My gratitude to you adventurer for bringing me these research notes. Thanks to you, I think we finally have it.",
            "player:You mean the incantation?",
            "npc:Well when we combine my own research with this latest discovery, I think we might just...",
            "npc:No, no, I'm getting ahead of myself. The signs are promising, but let's not jump to any conclusions just yet.",
        })
        t.exec("quest.stage.received-notes", t.quest.expect_stage, "received_notes")
        bit("aubury.notes_before", "notes", 0)
        t.exec("aubury.notes", t.chat.play, {
            "npc:Here, take these notes back to Sedridor. They should hopefully give him everything he needs.",
            "objbox:Aubury hands you some research notes.",
            "npc:Before you leave, why not have a cup of tea?",
            "options", "choose:I'd love a cup of tea.", "player:I'd love a cup of tea.", "end" })
        t.expect("aubury.tea", t.msg.expect("Aubury hands you a cup of tea."))
        bit("aubury.notes_bit", "notes", 1)
        held("aubury.notes_held", "research_notes", 1)

        -- ---------------------------------------------------------- the notes, 4341 [90..135]
        t.ticklog.mark("leg.passage")
        t.exec("passage.rub", t.player.inv_op, "necklace_of_passage_4", 4, { subop = 1 })
        t.expect("passage.line", t.msg.await("Your necklace of passage has three uses left.", 10))
        t.ticks(2)
        walk("toSedridorFinal.island", { { 3113, 3172 }, { 3109, 3169 } })
        down_to_sedridor("toSedridorFinal")
        held("reward.air_talisman.before", "air_talisman", 0)
        local _, xp = t.skill.snapshot()
        t.ticklog.mark("leg.notes")
        t.exec("talk-sedridor-final", t.player.talk_to, "head_wizard")
        t.exec("notes.hand", t.chat.play, {
            "npc:How goes your quest? Have you delivered my research to Aubury yet?",
            "player:Yes, I have. He gave me some notes to give to you.",
            "npc:Wonderful! Let's have a look then.",
        })
        bit("notes.given", "notes_given", 1)
        held("notes.gone", "research_notes", 0)
        t.exec("notes.read", t.chat.play, {
            "objbox:You hand the notes to Sedridor.",
            "npc:Alright, let's see what Aubury has for us...",
            "npc:Yes, this is it! The lost incantation!",
            "player:So you'll be able to access that essence mine now?",
            "npc:That's right! Because of you, our order finally has a proper source of rune essence again! Thank you, friend.",
            "npc:If you ever want to access the essence mine yourself, just let me know. It's the least I can do.",
            "npc:I will also share the incantation with others, including Aubury. When I do, I'll let them know that you are to be given unlimited access to the mine.",
            "npc:Oh, and you can have this air talisman back as well. I have no further need of it, and I'm sure you will find it useful.",
            "npc:In case you didn't know, the talisman can be used to craft air runes. Just take it to the Air Altar south of Falador along with some rune essence.",
            "npc:Don't worry if you can't find the altar. The talisman can guide you there. You may find talismans for other altars as well while adventuring. They'll let you craft other types of rune.",
            "player:Great! Thanks!",
        })
        t.exec("quest.stage.not_yet", t.quest.expect_stage, "received_notes")
        t.exec("notes.pleasure", t.chat.play, { "npc:My pleasure!" })
        t.expect("complete.line", t.msg.expect("Congratulations, you've completed a quest: "))
        t.ticks(3)

        -- The recorded scroll ([130]) with the later game's xp line under the point.
        local rr, rd = t.scroll.rewards()
        local lines = (rr == "ok" and type(rd) == "table" and type(rd.lines) == "table")
            and table.concat(rd.lines, "|") or tostring(rd)
        t.check("reward.scroll_lines",
            lines:find("1 Quest Point|500 Runecraft XP|An Air Talisman|Rune Essence Mine Access", 1, true) ~= nil,
            tostring(rr) .. " " .. lines)
        t.quest.expect_complete()

        -- [132]: the talk goes on as the scroll closes.
        t.ticks(2)
        t.exec("afterScroll", t.chat.play, {
            "options", "choose:I'd better get going.", "player:I'd better get going.", "end" })
        t.exec("reward.air_talisman", t.inv.expect_has, "air_talisman", 1)
        t.expect("reward.runecraft_xp", t.skill.expect_gain("runecraft", 500, xp))

        t.finish(0)
    end,
}
