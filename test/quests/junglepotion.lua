-- Jungle Potion, the recorded flow: RSProx index 4443 (rev 241), start to
-- completion. Pages are Jagex's words in full; the journal is opened at every
-- stage the recorder opened it (1, 2, 3, 5, 7, 9, 11). The branches the
-- recording does not take are test/quests/_junglepotion_branches.lua.
-- docs/rsprox-analysis/quests/jungle_potion.md.
--
-- Travel (owner rule 2026-10-03; first goto included, owner 2026-10-05):
-- every goto departs from and lands on an open outdoor tile, and everything
-- closed is crossed by its own click:
--   * Karamja is an island: seaman_lorris's paid crossing at Port Sarim
--     (sailors.rs2 karamja_sailor_talk -> karamja_sailor_pay: 30 coins,
--     ~quick_sail_musa_point, RSProx index 4378 [92..100]: the fade crossing
--     onto the Musa Point quay 2956,3146,0, no deck, no arrival mesbox),
--     then the Karamja members' gate (membergatel 2816,3182,
--     gates.rs2 walk-through): reach.py Musa Point -> Tai Bwo Wannai reads
--     NEEDS-DOOR via membergatel at margins 80/160, so it is the only way.
--     Tai Bwo Wannai and every herb site are then REACH closed-doors on foot.
--   * The herb searches land BESIDE their loc, never on it.
--   * The cave: pothole_cave_entrance 2824,3118 (op2 Search -> 2830,9520,0)
--     and jp_caverocksout 2830,9522 (op1 -> 2823,3120,0), both by
--     t.player.climb graded on the landing.
-- Herblore 99: a vine or wall roll wins 86% of the time there and 13% at the
-- recorder's 11, where one herb can take minutes. Nothing else reads it.
local TITLE = "Jungle Potion"
local HI = "npc:Greetings Bwana! I am Trufitus Shakaya of the Tai Bwo Wannai village."
local WELCOME = "npc:Welcome to our humble village."
local SPOKE = { "I spoke to Trufitus, he needs to commune with the",
    "gods, he's asked me to help him by collecting herbs." }
return {
    id = "junglepotion",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::complete quest_druidicritual",
        "::setlevel herblore 99",
        "::passive jogre",
        -- The palm's peninsula is full of aggressive harpie bug swarms and the
        -- recorder crossed it under Protect from Melee (4443 [777..809]); this
        -- account has 10 hitpoints and no prayer. Never fought.
        "::passive slayer_harpiebugswarm",
        "::give coins 30", -- seaman_lorris's fare to Musa Point (sailors.rs2 karamja_sailor_pay)
    },
    run = function(t)
        t.ticklog.start()
        t.quest.bind({
            varp = "varp_junglepotion",
            constants = { not_started = 0, get_snake_weed = 1, found_snake_weed = 2, get_ardrigal = 3,
                found_ardrigal = 4, get_sito_foil = 5, found_sito_foil = 6, get_volencia_moss = 7,
                found_volencia_moss = 8, get_rogues_purse = 9, found_rogues_purse = 10,
                found_all_herbs = 11, complete = 12, complete_after_spoken = 13 },
            display = TITLE,
            points = 1,
        })
        t.ticks(3)
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        local function tile_text(r, tt)
            if r ~= "ok" or type(tt) ~= "table" then
                return tostring(r) .. " " .. tostring(tt)
            end
            return tostring(tt.x) .. "," .. tostring(tt.z) .. "," .. tostring(tt.level)
        end
        -- The journal's rows as plain text, after the two every stage opens with.
        local function journal(name, rest)
            local want = { SPOKE[1], SPOKE[2] }
            for _, l in ipairs(rest) do want[#want + 1] = l end
            local r, j = t.ui.journal_open(TITLE)
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local diff
            for k = 1, math.max(#want, #lines) do
                if (want[k] or "") ~= (lines[k] or "") then
                    diff = "row " .. k .. ": want '" .. tostring(want[k]) .. "' read '" .. tostring(lines[k]) .. "'"
                    break
                end
            end
            t.check(name, r == "ok" and diff == nil, tostring(r) .. " " .. #lines .. " rows; " .. (diff or "every row matches"))
        end
        local function talk(name, pages)
            t.exec(name, t.player.talk_to, "trufitus", 1)
            t.exec(name .. "-dialog", t.chat.play, pages)
        end
        local function chat_kind() return t.chat.kind() end
        -- Search a copy of a source once (op2) and wait for the find's box. The
        -- palm, earth and rock answer on the op; the vine and the wall repeat
        -- by themselves until a roll wins.
        local function search_herb(step, loc, at, unid, empty, stage, line)
            t.exec(step .. ".press", t.player.click_loc, loc, 2, { at = { at[1], at[2] } })
            local r, d = t.await({ level = function() return chat_kind() == "objbox" end,
                note = step .. ": the find's box" }, 300)
            t.check(step .. ".search", r == "ok", "one Search of " .. loc .. " at " .. at[1] .. "," .. at[2]
                .. ",0 -> " .. tostring(r) .. " " .. tostring(d))
            t.expect(step .. ".line", t.msg.expect(line))
            t.exec(step .. "-item", t.chat.expect_item, unid)
            t.exec(step .. "-text", t.chat.expect_text, "You find a herb.")
            if stage then t.exec(step, t.quest.expect_stage, stage) end
            t.exec(step .. "-held", t.inv.expect_has, unid, 1)
            local er, ed = t.world.loc_near(empty, 3, { at = { at[1], at[2], 0 }, slack = 1 })
            t.check(step .. ".emptied", er == "ok" and type(ed) == "table",
                "loc_near(" .. empty .. ") -> " .. tostring(er) .. " (the searched copy turned into its empty loc)")
            t.chat.continue_()
            t.ticks(2)
        end
        local function clean(step, unid, herb, line)
            t.exec(step, t.player.inv_op, unid, 1)
            t.ticks(2)
            t.expect(step .. ".line", t.msg.expect(line))
            t.exec(step .. "-held", t.inv.expect_has, herb, 1)
        end
        -- He asks, "Of course!", the herb and the stage go with the box.
        local function hand_in(step, ask, herb, box, stage, pages)
            t.exec("goto-" .. step, t.player.goto_tile, 2809, 3085, 0)
            talk(step, { ask, "choose:Of course!", "player:Of course!" })
            t.exec(step .. "-item", t.chat.expect_item, herb)
            t.exec(step .. "-text", t.chat.expect_text, box)
            t.exec(step .. "-stage", t.quest.expect_stage, stage)
            t.exec(step .. "-consumed", t.inv.expect_absent, herb)
            table.insert(pages, 1, "*")
            t.exec(step .. "-tail", t.chat.play, pages)
        end

        -- Not started: the list opens the overview ([67]), never the journal.
        local api_drive = t.drive.api()
        local jr = t.ui.journal_open(TITLE)
        local title = t.ui._journal_text("questjournal_overview:title")
        t.check("overview.not_started", jr ~= "ok" and title ~= nil and title:find(TITLE, 1, true) ~= nil,
            "journal_open=" .. tostring(jr) .. " overview title=" .. tostring(title))
        local close_ok, close_id = api_drive.component("questjournal_overview:close", -1)
        if close_ok == "ok" then api_drive.if_click(close_id, 1) end
        t.ticks(2)

        local function enter_cave(name)
            t.exec("goto-" .. name, t.player.goto_tile, 2823, 3120, 0)
            t.exec(name, t.player.climb, { loc = "pothole_cave_entrance", op = 2, op_name = "Search",
                at = { 2824, 3118, 0 }, dest = { 2830, 9520, 0 }, slack = 0,
                chat = {
                    "mesbox:You search the rocks... You find an entrance into some caves.",
                    "choose:Yes, I'll enter the cave.",
                    "mesbox:You decide to enter the caves. You climb down several steep rock faces into the cavern below.",
                } })
            t.ticks(2)
        end
        local function leave_cave(name)
            t.exec(name, t.player.climb, { loc = "jp_caverocksout", op = 1, op_name = "Climb",
                at = { 2830, 9522, 0 }, dest = { 2823, 3120, 0 }, slack = 0,
                chat = { "mesbox:You attempt to climb the rocks back out." } })
            t.ticks(2)
        end

        -- ---------------------------------------------------------------
        -- To Tai Bwo Wannai: Port Sarim, the ship onto the quay, the gate.
        -- ---------------------------------------------------------------
        t.exec("goto-seaman", t.player.goto_tile, 3028, 3221, 0)
        local coins0_r, coins0 = t.inv.count("coins")
        t.exec("talkToSeaman", t.player.talk_to, "seaman_lorris", 1)
        t.exec("talkToSeaman-dialog", t.chat.play, {
            "npc:Do you want to go on a trip to Karamja?",
            "npc:The trip will cost you 30 coins.",
            "options",
            "choose:Yes please.",
            "player:Yes please.",
        })
        t.expect("seaman.paidMessage", t.msg.expect("You pay the boarding charge of 30 coins."))
        t.expect("seaman.boardsMessage", t.msg.expect("You board the ship and sail to Musa Point."))
        local sail_r, sail_d = t.await({
            level = function()
                local tr, tt = t.world.tile()
                return tr == "ok" and tt.x == 2956 and tt.z == 3146
            end,
            note = "seaman: the teleport onto the Musa Point quay after the fade",
        }, 12)
        t.step("seaman.sail", sail_r == "ok" and "PASS" or "FAIL",
            "await(on the quay) -> " .. tostring(sail_r) .. " " .. tostring(sail_d))
        local quay_r, quay = t.world.tile()
        local coins1_r, coins1 = t.inv.count("coins")
        t.check("seaman.onQuayAtMusaPoint", quay_r == "ok" and quay.level == 0
                and quay.x == 2956 and quay.z == 3146
                and coins0_r == "ok" and coins1_r == "ok" and coins0 - coins1 == 30,
            "tile " .. tile_text(quay_r, quay) .. " (want the quay 2956,3146,0), coins " .. tostring(coins0)
                .. " -> " .. tostring(coins1) .. " (want -30)")
        t.exec("goto-karamjaGate", t.player.goto_tile, 2818, 3182, 0)
        t.exec("karamjaGate", t.player.cross_gate, { loc = "membergatel", at = { 2816, 3182, 0 },
            near = { 2817, 3182 }, far_ok = function(tile) return tile.x <= 2815 end,
            far_desc = "west of the gate on the Brimhaven side, x <= 2815" })
        t.exec("goto-trufitus", t.player.goto_tile, 2809, 3085, 0)

        -- [453..467]: the first talk turned him down.
        t.ticklog.mark("refuse")
        talk("firstTalk", { HI, WELCOME,
            "choose:Tai Bwo Wannai? What does that mean?",
            "player:Tai Bwo Wannai? What does that mean?",
            "npc:It means 'small clearing in the jungle' but it is now the name of our village.",
            "choose:I am sorry, but I am very busy.",
            "player:I am sorry, but I am very busy.",
            "npc:Very well then, may your journeys bring you much joy.",
            "npc:Maybe you will pass this way again and you then take up my proposal?",
            "npc:But for now, fare thee well.", "end" })
        t.exec("firstTalk-stage", t.quest.expect_stage, "not_started")

        -- [468..488]
        t.ticklog.mark("start")
        talk("startQuest", { HI, WELCOME,
            "choose:It's a nice village, where is everyone?",
            "player:It's a nice village, where is everyone?",
            "npc:My people are afraid to stay in the village. They have returned to the jungle. I need to commune with the gods to see what fate befalls us.",
            "npc:You may be able to help with this.",
            "choose:Me? How can I help?",
            "player:Me? How can I help?",
            "npc:I need to make a special brew! A potion that helps me to commune with the gods. For this potion, I need very special herbs, that are only found in the deep jungle.",
            "npc:I can only guide you so far as the herbs are not easy to find. With some luck, you will find each herb in turn and bring it to me. I will then give you details of where to find the next herb.",
            "npc:In return for this great favour I will give you training in Herblore.",
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 20.",
            "choose:Yes.",
            "player:It sounds like just the challenge for me. And it would make a nice break from killing things!",
            "npc:That is excellent Bwana! The first herb that you need to gather is called",
            "npc:Snake Weed.",
            "npc:It grows near vines in an area to the south west where",
            "npc:the ground turns soft and the water kisses your feet.", "end" })
        t.expect("startQuest.line", t.msg.expect("You've started a new quest: "))
        t.expect("quest.stage.get_snake_weed", t.quest.expect_stage("get_snake_weed"))
        journal("journal.1", { "", "I need to pick some fresh Snakeweed for Trufitus." })

        -- [532..668]: the vines. A search stops when the player steps away.
        t.exec("goto-getSnakeWeed", t.player.goto_tile, 2764, 3044, 0)
        t.ticklog.mark("vine_interrupt")
        t.exec("vine.interrupted.press", t.player.click_loc, "snake_vine_full", 2, { at = { 2763, 3044 } })
        t.ticks(3)
        t.player.walk_to(2765, 3046, 0)
        t.ticks(24)
        local ir, it = t.world.tile()
        local _, held = t.inv.count("unidentified_snake_weed")
        t.check("vine.interrupted", (held or 0) == 0 and chat_kind() == "none" and ir == "ok" and it.z == 3046,
            "24 ticks after stepping away to " .. tile_text(ir, it) .. ": " .. tostring(held or 0) .. " herbs, page " .. tostring(chat_kind()))
        t.ticklog.mark("vine")
        search_herb("getSnakeWeed", "snake_vine_full", { 2763, 3044 }, "unidentified_snake_weed",
            "snake_vine_empty", "found_snake_weed", "You search the vine...")
        search_herb("getSnakeWeed2", "snake_vine_full", { 2765, 3043 }, "unidentified_snake_weed",
            "snake_vine_empty", nil, "You search the vine...")
        journal("journal.2-grimy", {})
        clean("cleanSnakeWeed", "unidentified_snake_weed", "snake_weed", "You clean the Grimy snake weed.")

        -- [707..714]: the clue again, then the hand-in.
        t.exec("goto-trufitus2", t.player.goto_tile, 2809, 3085, 0)
        talk("clueAgain", { "npc:Hello Bwana, do you have the Snake Weed?",
            "choose:Not yet, sorry, what's the clue again?",
            "player:Not yet, sorry, what's the clue again?",
            "npc:It grows near vines in an area to the south west where the ground turns soft and the water kisses your feet.",
            "npc:I really need that Snake Weed if I am to make this potion.", "end" })
        t.ticklog.mark("handin1")
        hand_in("returnSnakeWeed", "npc:Hello Bwana, do you have the Snake Weed?", "snake_weed",
            "You give the Snake Weed to Trufitus.", "get_ardrigal", {
            "npc:Great, you have the Snake Weed! Many thanks. Ok, the next herb is called Ardrigal. It is related to the palm and grows to the east in its brother's shady profusion.",
            "npc:To the east you will find a small peninsula, it is just after the cliffs come down to meet the sands, here is where you should search for it.", "end" })
        journal("journal.3", { "", "I've given Snakeweed to Trufitus.", "",
            "I need to pick some fresh Ardrigal for Trufitus." })

        -- [779..794]
        t.exec("goto-getArdrigal", t.player.goto_tile, 2872, 3116, 0)
        t.ticklog.mark("palm")
        search_herb("getArdrigal", "ardrigal_palm_full", { 2870, 3115 }, "unidentified_ardrigal",
            "ardrigal_palm_empty", "found_ardrigal", "You search the palm...")
        clean("cleanArdrigal", "unidentified_ardrigal", "ardrigal", "You clean the Grimy ardrigal.")
        hand_in("returnArdrigal", "npc:Hello Bwana, have you been able to get the Ardrigal?", "ardrigal",
            "You give the Ardrigal to Trufitus.", "get_sito_foil", {
            "npc:Great, you have the Ardrigal! Many thanks.",
            "npc:You are doing well Bwana. The next herb is called Sito Foil, and it grows best where the ground has been blackened by the living flame.", "end" })
        journal("journal.5", { "", "I've given Snakeweed and Ardrigal to Trufitus.", "",
            "I need to pick some fresh Sito Foil for Trufitus." })

        -- [904..912]
        t.exec("goto-getSitoFoil", t.player.goto_tile, 2791, 3046, 0)
        t.ticklog.mark("soil")
        search_herb("getSitoFoil", "sito_soil_full", { 2791, 3047 }, "unidentified_sito_foil",
            "sito_soil_empty", "found_sito_foil", "You search the scorched earth...")
        clean("cleanSitoFoil", "unidentified_sito_foil", "sito_foil", "You clean the Grimy sito foil.")
        hand_in("returnSitoFoil", "npc:Greetings Bwana, have you been successful in getting the Sito Foil?", "sito_foil",
            "You give the Sito Foil to Trufitus.", "get_volencia_moss", {
            "npc:Well done Bwana, just two more herbs to collect.",
            "npc:The next herb is called Volencia Moss. It clings to rocks for its existence. It is difficult to see, so you must search for it well.",
            "npc:It prefers rocks of high metal content and a frequently disturbed environment. There is some, I believe to the south east of this village.", "end" })
        journal("journal.7", { "", "I've given Snakeweed, Ardrigal and Sito Foil", "to Trufitus.", "",
            "I need to pick some fresh Volencia Moss for Trufitus." })

        -- [1001..1008]
        t.exec("goto-getVolenciaMoss", t.player.goto_tile, 2851, 3037, 0)
        t.ticklog.mark("rock")
        search_herb("getVolenciaMoss", "volencia_moss_rock_full", { 2851, 3036 }, "unidentified_volencia_moss",
            "volencia_moss_rock_empty", "found_volencia_moss", "You search the rock...")
        clean("cleanVolenciaMoss", "unidentified_volencia_moss", "volencia_moss", "You clean the Grimy volencia moss.")
        hand_in("returnVolenciaMoss", "npc:Greetings Bwana, have you been successful in getting the Volencia Moss?", "volencia_moss",
            "You give the Volencia Moss to Trufitus.", "get_rogues_purse", {
            "npc:Ah Volencia Moss, beautiful. One final herb and the potion will be complete. This is the most difficult to find as it inhabits the darkness of the underground. It is called Rogue's Purse, and is only to be found in",
            "npc:caverns in the northern part of this island. A secret entrance to the caverns is set into the northern cliffs of this land. Take care Bwana as it may be dangerous.", "end" })
        journal("journal.9", { "", "I've given Snakeweed, Ardrigal, Sito Foil", "and Volencia Moss to Trufitus.", "",
            "I need to pick some fresh Rogues Purse for Trufitus." })

        -- [1133..1270]: the cave and its wall.
        t.ticklog.mark("cave_in")
        enter_cave("enterCave")
        t.exec("goto-getRoguePurseHerb", t.player.goto_tile, 2832, 9500, 0)
        t.ticklog.mark("wall")
        search_herb("getRoguePurseHerb", "rogues_purse_cave_full", { 2831, 9500 }, "unidentified_rogues_purse",
            "rogues_purse_cave_empty", "found_rogues_purse", "You search the wall...")
        t.exec("goto-secondWall", t.player.goto_tile, 2829, 9494, 0)
        search_herb("getRoguePurseHerb2", "rogues_purse_cave_full", { 2829, 9493 }, "unidentified_rogues_purse",
            "rogues_purse_cave_empty", nil, "You search the wall...")
        clean("cleanRoguePurse", "unidentified_rogues_purse", "rogues_purse", "You clean the Grimy rogue's purse.")
        t.exec("goto-caveExit", t.player.goto_tile, 2830, 9520, 0)
        t.ticklog.mark("cave_out")
        leave_cave("climbOut")

        -- [1332..1353]: the last hand-in. The recorder opened the journal over
        -- the second page and came back; so does this.
        local _, before = t.skill.snapshot()
        t.ticklog.mark("finish")
        hand_in("returnRoguePurse", "npc:Greetings Bwana, have you been successful in getting the Rogue's Purse?", "rogues_purse",
            "You give the Rogue's Pursee to Trufitus.", "found_all_herbs", {
            "npc:Most excellent Bwana! You have returned all the herbs to me and, I can finish the preparations for the potion, and at last divine with the gods." })
        t.exec("lastPage", t.chat.expect_text, "Many blessings on you! I must now prepare, please excuse me while I make the arrangements.")
        journal("journal.11", { "", "I have given Trufitus Snakeweed, Ardrigal,", "Sito Foil,Volencia moss and Rogues purse.", "",
            "Trufitus needs to commune with the gods.", "", "I should speak to Trufitus." })
        local vr, hidden = t.var.varbit("varbit_chat_murc")
        t.check("villagers.away", vr == "ok" and hidden == 0, "varbit_chat_murc " .. tostring(vr) .. " " .. tostring(hidden) .. " (want 0)")
        t.exec("finish", t.player.talk_to, "trufitus", 1)
        t.exec("finish-box", t.chat.play, { "mesbox:Trufitus shows you some techniques in Herblore. You gain some experience in Herblore." })
        t.ticks(2)
        local rows = {}
        for i = 1, 3 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = r == "ok" and tostring(text) or ("<" .. tostring(r) .. ">")
        end
        t.check("scroll.rewards", rows[1] == "1 Quest Point" and rows[2] == "775 Herblore XP" and rows[3] == "",
            "scroll reads '" .. table.concat(rows, "' / '") .. "'")
        t.exec("scroll-dismiss", t.chat.drain, { max_pages = 3 })
        t.quest.expect_complete()
        t.check("reward.herblore", t.skill.expect_gain("herblore", 775, before))
        -- [1348]: the ten villagers come back with the completion.
        local away = {}
        for _, v in ipairs({ "chat_sharimika", "chat_mamma", "chat_layleen", "chat_karaday", "chat_safta",
            "chat_gabooty", "chat_fanellaman", "chat_jag", "chat_murc", "chat_rion", "villagers_visible" }) do
            local r, n = t.var.varbit("varbit_" .. v)
            if r ~= "ok" or n ~= 1 then away[#away + 1] = v .. "=" .. tostring(n) end
        end
        t.check("villagers.back", #away == 0, #away == 0 and "all eleven varbits read 1 on the client" or table.concat(away, " "))

        -- index 4504 [463..470]
        talk("talkAfter", {
            "npc:My greatest respects Bwana, I have communed with my gods and the future",
            "npc:looks good for my people. We are happy now that the gods are not angry with us.",
            "npc:With some blessings we will be safe here.",
            "npc:You should deliver the good news to Bwana Timfraku, Chief of Tai Bwo Wannai. He lives in a raised hut not far from here.", "end" })
        t.ticks(2)
        t.exec("quest.stage.complete_after_spoken", t.quest.expect_stage, "complete_after_spoken")
        t.finish(0)
    end,
}
