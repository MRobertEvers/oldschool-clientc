-- Druidic Ritual, played as RSProx index 4376 plays it (2026-10-25, rev 241):
-- a Falador tablet, the members' gate, Kaqemeex, Sanfew, the cauldron room and
-- its two suits of armour, cheese then the four meats in the cauldron, back.
-- docs/rsprox-analysis/quests/druidic_ritual.md has the sections behind each row.
-- The other branches are asked for on the way, each at the npc it belongs to:
-- the refusal and the lore, "Hello again, adventurer", Sanfew without the
-- meats, his talk after the quest (index 3232), Kaqemeex's after it and the
-- Herblore cape (index 3114). The pages no recording shows are the wiki's.
--
-- Fixture start: fresh_lumbridge.ini, 3206,3233,0 (Lumbridge). It stays at
-- combat 3 for the refusal, whose offer opens with the combat-level box, and is
-- raised before the real start (the recorder was combat 28, and got no box).
--
-- Door rule: every trip crosses closed doors by its own press. Every walk below
-- was measured by reach.py (docs/QUEST_ORCHESTRATOR.md).

local LORE = "npc:That used to be OUR stone circle. Unfortunately, many many years ago, dark wizards cast a wicked spell upon it so that they could corrupt its power for their own evil ends."
local PURIFY = "npc:When they cursed the rocks for their rituals they made them useless to us and our magics. We require a brave adventurer to go on a quest for us to help purify the circle of Varrock."
local OFFER = "npc:Hmm. I think I may have a worthwhile quest for you actually. I don't know if you are familiar with the stone circle south of Varrock or not, but..."
local LESSON = {
    "npc:Herblore is the skill of working with herbs and other ingredients, to make useful potions and poison.",
    "npc:First you will need a vial, which can be found or made with the crafting skill.",
    "npc:Then you must gather the herbs needed to make the potion you want.",
    "npc:You must fill your vial with water and add the ingredients you need. There are normally 2 ingredients to each type of potion.",
    "npc:Bear in mind, you must first clean each herb before you can use it.",
    "npc:You may also have to grind some ingredients before you can use them. You will need a pestle and mortar in order to do this.",
    "npc:Herbs can be found on the ground, and are also dropped by some monsters when you kill them.",
    "npc:Let's try an example Attack potion: The first ingredient is Guam leaf; the next is Eye of Newt.",
    "npc:Mix these in your water-filled vial, and you will produce an Attack potion. Drink this potion to increase your Attack level.",
    "npc:Different potions also require different Herblore levels before you can make them.",
}

local function pages(...)
    local out = {}
    for _, part in ipairs({ ... }) do
        if type(part) == "table" then
            for _, page in ipairs(part) do out[#out + 1] = page end
        else
            out[#out + 1] = part
        end
    end
    return out
end

return {
    id = "druid",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv", -- the fixture's fourteen tutorial slots, so a requirement fits
        "::give poh_tablet_faladorteleport 1",
        "::give raw_beef 1",
        "::give raw_rat_meat 1",
        "::give raw_bear_meat 1",
        "::give raw_chicken 1",
        "::give cheese 1",
        "::give trout 3", -- food for the skeletons' and suits' blows (heals 7)
    },

    run = function(t)
        t.ticklog.start()
        local bind_result, bind_detail = t.quest.bind({
            varp = "varp_druidquest",
            constants = {
                complete = 4,
                given_ingredients = 3,
                not_started = 0,
                spoken_sanfew = 2,
                started = 1,
            },
            row = "quest_druidicritual",
            display = "Druidic Ritual",
            points = 4,
        })
        t.step("quest.bind", bind_result == "ok" and "PASS" or "FAIL", bind_detail)

        local function tile_text()
            local tr, tt = t.world.tile()
            if tr == "ok" and type(tt) == "table" then
                return tt.x .. "," .. tt.z .. "," .. tt.level
            end
            return tostring(tr) .. " " .. tostring(tt)
        end

        local function set(cmd)
            t.cheat(cmd, false)
            t.ticks(2)
        end
        local function talk(name, npc, list)
            t.exec(name, t.player.talk_to, npc, 1)
            t.exec(name .. "-dialog", t.chat.play, list)
        end
        -- The journal at a stage: its rows as plain text (the wiki's transcript).
        local function journal(name, want)
            local r, j = t.ui.journal_open("Druidic Ritual")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local diff = nil
            for i = 1, math.max(#want, #lines) do
                if lines[i] ~= want[i] then
                    diff = "row " .. i .. ": want '" .. tostring(want[i]) .. "' read '" .. tostring(lines[i]) .. "'"
                    break
                end
            end
            t.check(name, r == "ok" and diff == nil, tostring(r) .. " " .. #lines .. " rows; " .. (diff or "every row matches"))
        end

        -- ---- The Falador tablet [35..39] and the members' gate [167..172] ----
        t.ticks(3)
        t.exec("talkToKaqemeex.tablet", t.player.inv_op, "poh_tablet_faladorteleport", 1)
        t.ticks(6)
        local lr, lt = t.world.tile()
        t.check("talkToKaqemeex.tablet.landing",
            lr == "ok" and lt.level == 0 and math.abs(lt.x - 2965) <= 1 and math.abs(lt.z - 3378) <= 1,
            "landed " .. tile_text() .. " (want 3x3 round 2965,3378)")
        t.exec("goto-talkToKaqemeex.memberGate", t.player.goto_tile, 2938, 3450, 0)
        t.exec("talkToKaqemeex.memberGate", t.player.cross_gate, { loc = "membergatel", at = { 2935, 3451, 0 },
            near = { 2936, 3451 }, far_ok = function(tile) return tile.x <= 2935 end,
            far_desc = "inside Taverley, x <= 2935" })
        t.exec("goto-talkToKaqemeex", t.player.goto_tile, 2925, 3486, 0)

        -- ---- Kaqemeex: the wiki's branches, at combat 3 ----
        talk("kaqemeex.whoAreYou", "kaqemeex", {
            "player:Hello there.",
            "npc:What brings you to our holy monument?",
            "choose:Who are you?",
            "player:Who are you?",
            "npc:We are the druids of Guthix. We worship our god at our famous stone circles. You will find them located throughout these lands.",
            "choose:So what's so good about Guthix?",
            "player:So what's so good about Guthix?",
            "npc:Guthix is the oldest and most powerful god in Gielinor. His existence is vital to this world. He is the god of balance, and nature; he is also a very part of this world.",
            "npc:He exists in the trees, and the flowers, the water and the rocks. He is everywhere. His purpose is to ensure balance in everything in this world, and as such we worship him.",
            "player:He sounds kind of boring...",
            "npc:Some day when your mind achieves enlightenment you will see the true beauty of his power.",
            "end",
        })
        talk("kaqemeex.didYouBuild", "kaqemeex", {
            "player:Hello there.",
            "npc:What brings you to our holy monument?",
            "choose:Did you build this?",
            "player:Did you build this?",
            "npc:What, personally? No, of course I didn't.",
            "npc:Unfortunately we only know of two remaining, and of those only one is usable by us anymore.",
            "choose:Well, I'll be on my way now.",
            "player:Well, I'll be on my way now.",
            "npc:Goodbye adventurer. I feel we shall meet again.",
            "end",
        })
        talk("kaqemeex.refuse", "kaqemeex", {
            "player:Hello there.",
            "npc:What brings you to our holy monument?",
            "choose:Who are you?",
            "player:Who are you?",
            "npc:We are the druids of Guthix.",
            "choose:What about the stone circle full of dark wizards?",
            "player:What about the stone circle full of dark wizards?",
            LORE,
            PURIFY,
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 10.",
            "choose:No.",
            "player:No, that doesn't sound very interesting.",
            "npc:I will not try and change your mind adventurer. Some day when you have matured you may reconsider your position. We will wait until then.",
            "end",
        })
        t.expect("kaqemeex.refuse.stage", t.quest.expect_stage("not_started"))
        for _, stat in ipairs({ "attack 20", "strength 20", "defence 20", "hitpoints 30" }) do
            set("::setlevel " .. stat)
        end

        -- ---- Kaqemeex: the start [190..205] ----
        t.ticklog.mark("start")
        t.exec("talkToKaqemeex", t.player.talk_to, "kaqemeex", 1)
        t.exec("talkToKaqemeex-dialog-1", t.chat.play, {
            "player:Hello there.",
            "npc:What brings you to our holy monument?",
            "choose:I'm in search of a quest.",
            "player:I'm in search of a quest.",
            OFFER,
            LORE,
            PURIFY,
            "options",
        })
        local tr, title = t.chat.options_title()
        t.check("talkToKaqemeex.confirm", tr == "ok" and title == "Start the Druidic Ritual quest?",
            tostring(tr) .. " '" .. tostring(title) .. "' (want \"Start the Druidic Ritual quest?\")")
        t.expect("talkToKaqemeex.confirm.stage", t.quest.expect_stage("not_started"))
        t.exec("talkToKaqemeex-dialog-2", t.chat.play, {
            "choose:Yes.",
            "player:Okay, I will try and help.",
            "npc:Excellent. Go to the village south of this place and speak to my fellow druid, Sanfew, who is working on the purification ritual. He knows what is required to complete it.",
            "player:Will do.",
            "end",
        })
        t.expect("expect_stage-after-kaqemeex", t.quest.expect_stage("started"))
        t.expect("talkToKaqemeex.startLine", t.msg.expect("You've started a new quest: "))
        journal("journal.1", {
            "I told Kaqemeex I would help them prepare their ceremony.",
            "I should speak to Sanfew in the village to the South",
        })
        talk("kaqemeex.again", "kaqemeex", {
            "player:Hello there.",
            "npc:Hello again, adventurer. You will need to speak to my fellow druid Sanfew in the village south of here to continue in your quest.",
            "player:Okay, thanks.",
            "end",
        })

        -- The herblore store: in by its east door, up its spiral stairs. The door
        -- (poordooropen 2901,3428 rot 1) is placed OPEN by the map, so pass_door reads the
        -- open leaf on its tile and walks through it, never pressing it shut. The stairs
        -- (spiralstairs 2898,3428, a 2x2) take the player to 1_45_53_18_35 = 2898,3427,1
        -- from every approach tile (maplink.dbrow 0_45_53_20_36_up and its siblings).
        local function store_in_and_up(prefix)
            t.exec(prefix .. ".storeDoorIn", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
                at = { 2901, 3428, 0 }, near = { 2902, 3428 }, far = { 2900, 3428 } })
            t.exec(prefix, t.player.climb, { loc = "spiralstairs", op = 1, op_name = "Climb-up",
                at = { 2898, 3428, 0 }, src = { 2900, 3428 }, dest = { 2898, 3427, 1 } })
        end
        -- Down the stairs (maplink 1_45_53_18_35_down -> 2897,3428,0) and out by the east door.
        local function down_and_out(prefix)
            t.exec(prefix, t.player.climb, { loc = "spiralstairstop", op = 1, op_name = "Climb-down",
                at = { 2898, 3428, 1 }, src = { 2898, 3427 }, dest = { 2897, 3428, 0 } })
            t.exec(prefix .. ".storeDoorOut", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
                at = { 2901, 3428, 0 }, near = { 2900, 3428 }, far = { 2902, 3428 } })
        end

        -- ---- Sanfew: the assignment [253..269] ----
        t.exec("goto-goUpToSanfew", t.player.goto_tile, 2903, 3428, 0)
        store_in_and_up("goUpToSanfew")
        talk("sanfew.dontNeed", "sanfew", {
            "npc:What can I do for you young 'un?",
            "choose:Actually, I don't need to speak to you.",
            "player:Actually, I don't need to speak to you.",
            "npc:Well, we all make mistakes sometimes.",
            "end",
        })
        t.expect("sanfew.dontNeed.line", t.msg.expect("Sanfew grunts."))
        t.ticklog.mark("sanfew")
        t.exec("talkToSanfew", t.player.talk_to, "sanfew", 1)
        t.exec("talkToSanfew-dialog-1", t.chat.play, {
            "npc:What can I do for you young 'un?",
            "choose:I've been sent to help purify the Varrock stone circle.",
            "player:I've been sent to assist you with the ritual to purify the Varrockian stone circle.",
            "npc:Well, what I'm struggling with right now is the meats needed for the potion to honour Guthix. I need the raw meat of four different animals for it, but not just any old meats will do.",
            "npc:Each meat has to be dipped individually into the Cauldron of Thunder for it to work correctly.",
            "options",
        })
        t.expect("expect_stage-after-sanfew", t.quest.expect_stage("spoken_sanfew"))
        t.exec("talkToSanfew-dialog-2", t.chat.play, {
            "choose:Where can I find this cauldron?",
            "player:Where can I find this cauldron?",
            "npc:It is located somewhere in the mysterious underground halls which are located somewhere in the woods just South of here. They are too dangerous for me to go myself however.",
            "end",
        })
        journal("journal.2", {
            "I told Kaqemeex I would help them prepare their ceremony.",
            "",
            "Sanfew told me for the ritual they would need me to place raw",
            "bear meat, raw chicken, raw rat meat and raw beef in the",
            "Cauldron of Thunder in the dungeon South of Taverley",
        })
        talk("sanfew.notYet", "sanfew", {
            "npc:Did you bring me the required ingredients for the potion?",
            "player:No, not yet...",
            "npc:Well, let me know when you do young 'un.",
            "choose:What was I meant to be doing again?",
            "player:What was I meant to be doing again?",
            "npc:Trouble with your memory eh young 'un? I need the raw meats of four different animals that have been dipped into the Cauldron of Thunder so I can make my potion to honour Guthix.",
            "player:Ooooh yeah, I remember.",
            "choose:Ok, I'll do that then.",
            "player:Ok, I'll do that then.",
            "npc:Well thank you very much!",
            "end",
        })

        -- ---- Down to the cauldron room [271..322] ----
        down_and_out("climbDownToEnterDungeon")
        t.exec("goto-enterDungeon", t.player.goto_tile, 2884, 3398, 0)
        t.exec("enterDungeon", t.player.climb, { loc = "ladder_outside_to_underground", op = 1, op_name = "Climb-down",
            at = { 2884, 3397, 0 }, src = { 2884, 3398 }, dest = { 2884, 9798, 0 } })

        local EAT_BELOW = 12
        local hp_low, hp_max, eaten = nil, nil, 0
        local function vitals()
            local hr, hp = t.skill.read("hitpoints")
            if hr == "ok" and type(hp) == "table" and hp.level then
                if hp_low == nil or hp.level < hp_low then
                    hp_low = hp.level
                end
                if hp.base_level and (hp_max == nil or hp.base_level > hp_max) then
                    hp_max = hp.base_level
                end
                if hp.level < EAT_BELOW and t.player.inv_op("trout", 1) == "ok" then
                    eaten = eaten + 1
                end
            end
        end
        local function margin_row(name, what)
            vitals()
            local fr, food = t.inv.count("trout")
            local quarter = hp_max and math.ceil(hp_max / 4) or nil
            t.check(name, hp_low ~= nil and quarter ~= nil and hp_low >= quarter and fr == "ok" and food > 0,
                what .. ": lowest hitpoints " .. tostring(hp_low) .. " of " .. tostring(hp_max)
                    .. " (want >= " .. tostring(quarter) .. ", a quarter), trout eaten " .. eaten
                    .. ", trout left " .. tostring(food) .. " (want > 0)")
        end
        vitals()
        t.exec("enterCauldronRoom.toDoor", t.player.walk_route, { { 2884, 9798 }, { 2884, 9818 }, { 2888, 9830 } },
            { max_hop = 20, ticks = 40, vitals = vitals })

        -- cauldrondoor_l from the west: the first press wakes the south suit with
        -- the line, the second the north one with none, the third walks through
        -- ([317], [319], [320]). Each suit's stand is empty while it is awake.
        local STANDS = { { 2887, 9829 }, { 2887, 9832 } }
        local function awake()
            local r, _, rows = t.npc.tiles("suit_of_armour", 10)
            return r == "ok" and type(rows) == "table" and #rows or 0
        end
        local function stand_full(i)
            local r = t.world.loc_near("suitofarmour_darkknight", 12, { at = { STANDS[i][1], STANDS[i][2], 0 } })
            return r == "ok"
        end
        t.check("enterCauldronRoom.stands", stand_full(1) and stand_full(2) and awake() == 0,
            "both suits stand before the first press")
        t.ticklog.mark("door")
        for press = 1, 2 do
            local pr, pd = t.player.click_loc("cauldrondoor_l", 1, { at = { 2889, 9830 },
                settle_edge = function() if awake() == press then return "a suit woke" end end })
            vitals()
            t.check("enterCauldronRoom.press" .. press,
                awake() == press and not stand_full(1) and stand_full(2) == (press == 1),
                "click_loc -> " .. tostring(pr) .. " (" .. tostring(pd) .. "); awake " .. awake()
                    .. ", south stand " .. tostring(stand_full(1)) .. ", north stand " .. tostring(stand_full(2))
                    .. "; player " .. tile_text())
        end
        t.expect("enterCauldronRoom.line", t.msg.expect("Suddenly the suit of armour comes to life!"))
        t.exec("enterCauldronRoom", t.player.cross_gate, { loc = "cauldrondoor_l", at = { 2889, 9830, 0 },
            near = { 2888, 9830 }, far_ok = function(tile) return tile.x >= 2889 end,
            far_desc = "inside the cauldron room, x >= 2889" })
        t.exec("enterCauldronRoom.toCauldron", t.player.walk_to, 2894, 9830, 10)
        vitals()

        -- ---- The cauldron [330..349]: cheese, rat, bear, beef, chicken ----
        t.ticklog.mark("cauldron")
        local cauldron = t.player.by_symbol("loc", "cauldron_of_thunder")
        t.exec("useCheeseOnCauldron", t.player.use_on, "cheese", cauldron)
        t.ticks(1)
        t.expect("useCheeseOnCauldron.line", t.msg.expect("Nothing interesting happens."))
        t.expect("useCheeseOnCauldron.kept", t.inv.expect_has("cheese", 1))
        local function slot_of(name)
            for i = 0, 27 do
                local r, s = t.inv.slot(i)
                if r == "ok" and s.name == name then return i end
            end
            return -1
        end
        for _, meat in ipairs({ { "useRatOnCauldron", "raw_rat_meat", "enchanted_rat_meat", "raw rat meat" },
                { "useBearOnCauldron", "raw_bear_meat", "enchanted_bear_meat", "raw bear meat" },
                { "useBeefOnCauldron", "raw_beef", "enchanted_beef", "raw beef" },
                { "useChickenOnCauldron", "raw_chicken", "enchanted_chicken", "raw chicken" } }) do
            local before = slot_of(meat[2])
            t.exec(meat[1], t.player.use_on, meat[2], cauldron)
            t.ticks(1)
            local after = slot_of(meat[3])
            t.check(meat[1] .. ".effect", before >= 0 and after == before and slot_of(meat[2]) == -1,
                meat[2] .. " slot " .. before .. " -> " .. meat[3] .. " slot " .. after .. " (want the same slot)")
            t.expect(meat[1] .. ".line", t.msg.expect("You dip the " .. meat[4] .. " in the cauldron."))
        end
        margin_row("enterCauldronRoom.margin", "the skeletons' corridor and the suits")

        -- ---- Out [352..356], up and back to Sanfew [369..409] ----
        hp_low, eaten = nil, 0
        vitals()
        t.exec("goUpToSanfewWithMeat.leaveCauldronRoom", t.player.cross_gate, { loc = "cauldrondoor_l",
            at = { 2889, 9830, 0 }, near = { 2890, 9830 }, far_ok = function(tile) return tile.x <= 2888 end,
            far_desc = "out of the cauldron room, x <= 2888" })
        vitals()
        t.exec("goUpToSanfewWithMeat.toLadder", t.player.walk_route, { { 2888, 9830 }, { 2884, 9818 }, { 2884, 9798 } },
            { max_hop = 20, ticks = 40, vitals = vitals })
        margin_row("goUpToSanfewWithMeat.margin", "past the two awake suits on the way out")
        t.exec("goUpToSanfewWithMeat.ladderUp", t.player.climb, { loc = "ladder_from_cellar", op = 1, op_name = "Climb-up",
            at = { 2884, 9797, 0 }, src = { 2884, 9798 }, dest = { 2884, 3398, 0 } })
        t.exec("goto-goUpToSanfewWithMeat", t.player.goto_tile, 2903, 3428, 0)
        store_in_and_up("goUpToSanfewWithMeat")
        t.ticklog.mark("handin")
        t.exec("talkToSanfewWithMeat", t.player.talk_to, "sanfew", 1)
        t.exec("talkToSanfewWithMeat-dialog", t.chat.play, {
            "npc:Did you bring me the required ingredients for the potion?",
            "player:Yes, I have all four now!",
            "npc:Thank you so much adventurer! These meats will allow our potion to honour Guthix to be completed, and bring one step closer to reclaiming our stone circle!",
            "npc:Now go and talk to Kaqemeex and he will introduce you to the wonderful world of herblore and potion making!",
            "end",
        })
        t.expect("expect_stage-given_ingredients", t.quest.expect_stage("given_ingredients"))
        for _, meat in ipairs({ "enchanted_beef", "enchanted_rat_meat", "enchanted_bear_meat", "enchanted_chicken" }) do
            t.expect("talkToSanfewWithMeat.took." .. meat, t.inv.expect_absent(meat))
        end
        journal("journal.3", {
            "I told Kaqemeex I would help them prepare their ceremony.",
            "The ceremony required various meats being placed in the",
            "Cauldron of Thunder. I did this and gave them to Sanfew.",
            "I should speak to Kaqemeex again and claim my reward",
        })

        -- Sanfew's later talk (index 3232 [2421..3074]): Zogre Flesh Eaters begun
        -- and Eadgar's Ruse done, set for the talk and put back.
        talk("sanfew.moreWork", "sanfew", {
            "npc:What can I do for you young 'un?",
            "choose:Have you any more work for me, to help reclaim the circle?",
            "player:Have you any more work for me to help reclaim the stone circle?",
            "npc:Well, not right now I don't think young 'un. In fact, I need to make some more preparations myself for the ritual. Rest assured, if I need any more help I will ask you again.",
            "end",
        })
        set("::setvar varbit_zogre 9")
        set("::setvar varp_eadgar_quest 110")
        talk("sanfew.serum", "sanfew", {
            "npc:What can I do for you young 'un?",
            "choose:Ask about Sanfew Serum.",
            "player:Hey there, can you tell me something about this Sanfew Serum, like how do I make it, and what does it do?",
            "npc:Certainly. It was after all, my creation, and mine alone. If anyone should know how to make it, it should be me!",
            "player:Can't fault that logic!",
            "npc:Ok, essentially this potion is a mixture of a cure poison, cure disease and restore stats all rolled into one! Very handy for the adventurers with an eye on conserving inventory space.",
            "player:Ok, I'm sold... How do you make it?",
            "npc:Well, it's very easy really. You take a standard super stat restore potion. Add some ground unicorn horn. Then, add some snake weed from the island of Karamja. Finally, add some nail beast nails. You can",
            "npc:only get these from the area of Morytania, specifically, if you go deep in the Mort Myre swamp.",
            "player:How do you mean, deep into the Mort Myre swamp?",
            "npc:Well, most adventurers avoid the deep Mort Myre swamp, whereas the Paterdomus trek and the Burgh de Rott trek take you through the most interesting areas. These area's often allow the quickest, but potentially",
            "npc:more dangerous routes through Mort Myre. This is where you're likely to encounter a Nail beast.",
            "player:Are they very dangerous?",
            "npc:They can be pretty dangerous. They'll defend for a long time, then attack suddenly and seemingly without warning, landing three viscious attacks at once. This can be pretty lethal. However, the nail beasts themselves",
            "npc:are curiously wounded from the Sanfew Serum itself...very bizzare, that a potion made from their claws should have such a pronounced effect on them.",
            "player:Ok, that's very helpful. Many thanks for your assistance.",
            "end",
        })
        talk("sanfew.goutweed", "sanfew", {
            "npc:What can I do for you young 'un?",
            "choose:Ask general questions.",
            "choose:Did you say you needed more goutweed?",
            "player:Did you say you needed more goutweed?",
            "npc:I don't need any more goutweed for the ritual, but it's still quite difficult for me to get. If you ever come across some, bring it to me; I'll exchange it for some other herbs.",
            "end",
        })
        set("::setvar varbit_zogre 0")
        set("::setvar varp_eadgar_quest 0")

        -- ---- Kaqemeex: the lesson and the reward [450..457] ----
        down_and_out("talkToKaqemeexToFinish.storeExit")
        t.exec("goto-talkToKaqemeexToFinish", t.player.goto_tile, 2925, 3486, 0)
        local reward_snapshot_result, reward_before = t.skill.snapshot()
        t.step("reward.snapshot", reward_snapshot_result == "ok" and "PASS" or "FAIL", "skill.snapshot before the hand-in -> " .. tostring(reward_snapshot_result))
        t.ticklog.mark("finish")
        t.exec("talkToKaqemeexToFinish", t.player.talk_to, "kaqemeex", 1)
        t.exec("talkToKaqemeexToFinish-dialog", t.chat.play, pages(
            "player:Hello there.",
            "npc:I have word from Sanfew that you have been very helpful in assisting him with his preparations for the purification ritual. As promised I will now teach you the ancient arts of Herblore.",
            LESSON))
        t.ticks(1)
        for i, line in ipairs({ "4 Quest Points", "Access to the Herblore Skill", "250 Herblore XP" }) do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            t.check("reward.scroll." .. i, r == "ok" and text == line,
                tostring(r) .. " '" .. tostring(text) .. "' (want '" .. line .. "')")
        end
        t.quest.expect_complete()
        t.check("reward.herblore", t.skill.expect_gain("herblore", 250, reward_before))
        t.ticks(4)
        t.chat.drain()
        journal("journal.4", {
            "I told Kaqemeex I would help them prepare their ceremony.",
            "The ceremony required various meats being placed in the",
            "Cauldron of Thunder. I did this and gave them to Sanfew.",
            "Kaqemeex then taught me the basics of the skill Herblore.",
            "",
            "",
            "QUEST COMPLETE!",
        })

        -- ---- Kaqemeex after the quest: below 99 (the wiki's menu), then the
        -- Herblore cape (index 3114 [11680..12123]) ----
        talk("kaqemeex.after.practice", "kaqemeex", {
            "player:Hello there.",
            "npc:Hello again. How is the Herblore going?",
            "choose:I need more practice at it...",
            "player:I need more practice at it...",
            "npc:Persistence is key to success.",
            "end",
        })
        talk("kaqemeex.after.lesson", "kaqemeex", pages(
            "player:Hello there.",
            "npc:Hello again. How is the Herblore going?",
            "choose:Can you explain the fundamentals again?",
            "player:Can you explain the fundamentals again?",
            "npc:Indeed I will...",
            LESSON,
            "npc:Good luck with your Herblore practices, and a good day to you.",
            "player:Thanks for your help.",
            "end"))
        set("::setlevel herblore 99")
        t.ticks(4)
        t.chat.drain()
        local ASK = {
            "player:Hello there.",
            "npc:Hello again. How is the Herblore going?",
            "choose:May I buy a Herblore skillcape, please?",
            "player:May I buy a Herblore skillcape, please?",
        }
        local PITCH = {
            "npc:Most certainly; the Nardah Herbalist will recognize this cape and create unfinished potions for you and it may be searched for a pestle and mortar.",
            "npc:It has been a pleasure to watch you grow as a herbalist. I am privileged to have been instrumental in your learning, but I must ask for a donation of 99,000 coins to cover the expense of the cape.",
        }
        talk("kaqemeex.cape.noCoins", "kaqemeex", pages(ASK,
            "npc:Most certainly, but I must ask for a donation of 99,000 coins to cover the expense of the cape.", "end"))
        set("::give coins 100000")
        set("::give trout 28")
        talk("kaqemeex.cape.noRoom", "kaqemeex", pages(ASK,
            "npc:Unfortunately all Skillcapes are only available with a free hood; it's part of a skill promotion deal - buy one get one free, you know. So you'll need to free up some inventory space before I can sell you one.", "end"))
        set("::clearinv")
        set("::give coins 100000")
        talk("kaqemeex.cape.refuse", "kaqemeex", pages(ASK, PITCH,
            "choose:I'm afraid that's too much money for me.",
            "player:I'm afraid that's too much money for me.",
            "npc:Not at all; there are many other adventurers who would love the opportunity to purchase such a prestigious item. You can find me here if you change your mind.", "end"))
        talk("kaqemeex.cape.buy", "kaqemeex", pages(ASK, PITCH,
            "choose:Okay, here's 99,000 coins.",
            "player:Okay, here's 99,000 coins.",
            "npc:Good luck to you, ", "end"))
        t.expect("kaqemeex.cape.has", t.inv.expect_has("skillcape_herblore", 1))
        t.expect("kaqemeex.cape.hood", t.inv.expect_has("skillcape_herblore_hood", 1))
        local cr, coins = t.inv.count("coins")
        t.check("kaqemeex.cape.paid", cr == "ok" and coins == 1000, "coins " .. tostring(coins) .. " (want 1000)")

        t.finish(0)
    end,
}
