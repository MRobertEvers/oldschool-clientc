-- Doric's Quest, as RSProx index 4368 [193..229] plays it
-- (docs/rsprox-analysis/quests/dorics_quest.md): the materials already in the
-- backpack, the door, "I wanted to use your anvils." refused once and then
-- accepted, the hand-over on the spot, the scroll, the level-up after it.
-- The branches no recording shows (no materials yet, the other menu options,
-- the anvil, the journal) are test/quests/_doric_branches.lua.
--
-- The recorder bought the materials on the Grand Exchange [71..117]; `setup`
-- gives the same 6 clay, 4 copper ore and 2 iron ore. Every page and every
-- menu is matched on its whole text.

local HELLO = "npc:Hello traveller, what brings you to my humble smithy?"
local ANVILS = "npc:My anvils get enough work with my own use. I make pickaxes, and it takes a lot of hard work. If you could get me some more materials, then I could let you use them."

return {
    id = "doric",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel mining 15", -- the recorder's level [2]
        "::give clay 6",
        "::give copper_ore 4",
        "::give iron_ore 2",
    },

    run = function(t)
        t.quest.bind({
            varp = "varp_doricquest",
            constants = { complete = 100, not_started = 0, started = 10 },
            row = "quest_doricsquest",
            display = "Doric's Quest",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("doric.reset", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function take(name, item, before, want)
            local after = count(item)
            t.check(name, before ~= nil and after ~= nil and after - before == want,
                item .. " " .. tostring(before) .. " -> " .. tostring(after) .. " (want " .. want .. ")")
        end

        -- [193..194] his front door, from the west.
        t.exec("goto-doric", t.player.goto_tile, 2946, 3450, 0)
        t.exec("doric.doorIn", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 2949, 3450, 0 }, near = { 2949, 3450 }, far = { 2950, 3450 } })

        -- [197..206] refused.
        t.ticklog.mark("leg.refuse")
        t.exec("doric.refuse", t.player.talk_to, "doric")
        t.check("doric.expect_head", t.chat.expect_head("doric"))
        t.exec("doric.refuse.dialogue", t.chat.play, {
            HELLO,
            "options", "choose:I wanted to use your anvils.",
            "player:I wanted to use your anvils.",
            ANVILS,
            "options", "choose:No.",
            "player:No, hitting rocks is for the boring people, sorry.",
            "npc:That is your choice. Nice to meet you anyway.",
            "end",
        })
        t.expect("doric.refused", t.quest.expect_stage("not_started"))

        -- [206..213] accepted: the stage, the line and the pickaxe with the page.
        t.ticklog.mark("leg.accept")
        local pickaxe = count("bronze_pickaxe")
        t.exec("doric.accept", t.player.talk_to, "doric")
        t.exec("doric.accept.dialogue", t.chat.play, {
            HELLO,
            "options", "choose:I wanted to use your anvils.",
            "player:I wanted to use your anvils.",
            ANVILS,
            "options", "choose:Yes.",
            "player:Yes, I will get you the materials.",
        })
        t.exec("doric.accept.page", t.chat.expect_text,
            "Clay is what I use more than anything, to make casts. Could you get me 6 clay, 4 copper ore, and 2 iron ore, please? I could pay a little, and let you use my anvils. Take this pickaxe with you just in case you need it.")
        t.expect("doric.started", t.quest.expect_stage("started"))
        t.expect("doric.started_line", t.msg.expect("You've started a new quest: "))
        take("doric.pickaxe_given", "bronze_pickaxe", pickaxe, 1)

        -- [213..220] the materials are in the backpack already.
        local coins, clay, copper, iron = count("coins"), count("clay"), count("copper_ore"), count("iron_ore")
        local _, xp = t.skill.snapshot()
        t.exec("doric.ready.dialogue", t.chat.play, {
            "npc:Clay is what I use more than anything",
            "player:You know, it's funny you should require those exact things!",
            "npc:What do you mean?",
            "player:I can usually fit 28 things in my backpack and in a world full of quite literally limitless possibilities, a complete coincidence has occurred!",
            "npc:I don't quite understand what you're saying?",
            "player:Well, out of pure coincidence, despite definitely not knowing what you were about to request, I just so happened to have carried those exact items!",
            "player:In fact, in the exact quantities too!",
            "npc:Oh my, that is a coincidence! Pass them here, please. I can spare you some coins for your trouble, and please use my anvils any time you want.",
        })
        t.exec("doric.handin.box", t.chat.expect_text, "You hand the clay, copper, and iron to Doric.")
        t.shot("doric-handin-box")
        -- Nothing is taken until the box is answered.
        t.expect("doric.handin.still_started", t.quest.expect_stage("started"))
        take("doric.handin.clay_held", "clay", clay, 0)

        -- [221] the box's click: everything at once.
        t.exec("doric.handin.click", t.chat.play, { "objbox:You hand the clay, copper, and iron to Doric." })
        t.ticks(2)
        local rows = {}
        for i = 1, 5 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = r == "ok" and text or ("<" .. tostring(r) .. ">")
        end
        local got = table.concat(rows, "|")
        t.check("reward.scroll_rows",
            got == "1 Quest Point|1,300 Mining XP|180 Coins|Use of Doric's Anvils|", got)
        t.quest.expect_complete()
        t.expect("reward.mining_xp", t.skill.expect_gain("mining", 1300, xp))
        take("reward.coins", "coins", coins, 180)
        take("handin.clay", "clay", clay, -6)
        take("handin.copper_ore", "copper_ore", copper, -4)
        take("handin.iron_ore", "iron_ore", iron, -2)

        t.finish(0)
    end,
}
