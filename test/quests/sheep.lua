-- Sheep Shearer, as RSProx index 4362 [5..38] plays it
-- (docs/rsprox-analysis/quests/sheep_shearer.md): the twenty balls of wool
-- already in the backpack, Fred's door, "I'm looking for something to kill."
-- once, then the quest accepted, the wool handed over on the spot, the scroll.
-- Everything no recording of the quest shows (Fred without the wool, part
-- deliveries, the menus afterwards), the shearing (index 1603..1605), The Thing
-- (1604) and the spinning are test/quests/_sheep_branches.lua.
--
-- `setup` gives the recorder's twenty balls and Crafting 6 [2]. Every page and
-- every menu is matched on its whole text.

local HELLO = "npc:What are you doing on my land? You're not the one who keeps leaving all my gates open and letting out all my sheep, are you?"

return {
    id = "sheep",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::sheep",
        "::setlevel crafting 6",
        "::give ball_of_wool 20",
    },

    run = function(t)
        t.quest.bind({
            varp = "varp_sheep",
            constants = { not_started = 0, started = 1, last_wool = 20, complete = 21, questpoints = 1 },
            row = "quest_sheepshearer",
            display = "Sheep Shearer",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("sheep.reset", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function delta(name, item, before, want)
            local after = count(item)
            t.check(name, before ~= nil and after ~= nil and after - before == want,
                item .. " " .. tostring(before) .. " -> " .. tostring(after) .. " (want " .. want .. ")")
        end

        -- [3..7] The recorder logged in at 3189,3280 with the yard's gate open; here it is shut.
        t.exec("goto-fred", t.player.goto_tile, 3188, 3280, 0)
        t.exec("fred.yardGate", t.player.pass_door, {
            closed = "qip_sheep_shearer_fencegate_l", open = "qip_sheep_shearer_openfencegate_l",
            at = { 3188, 3279, 0 }, near = { 3188, 3280 }, far = { 3188, 3277 } })
        t.exec("fred.houseDoor", t.player.pass_door, {
            closed = "qip_sheep_shearer_poordoor", open = "qip_sheep_shearer_poordooropen",
            at = { 3189, 3275, 0 }, near = { 3189, 3276 }, far = { 3189, 3273 } })

        -- [8..14]
        t.ticklog.mark("leg.kill")
        t.exec("fred.kill", t.player.talk_to, "fred_the_farmer")
        t.check("fred.expect_head", t.chat.expect_head("fred_the_farmer"))
        t.exec("fred.kill.dialogue", t.chat.play, {
            HELLO, "options", "choose:I'm looking for something to kill.",
            "player:I'm looking for something to kill.",
            "npc:What, on my land? Leave my livestock alone you scoundrel!", "end" })
        t.expect("fred.kill.not_started", t.quest.expect_stage("not_started"))

        -- [15..26]
        t.ticklog.mark("leg.accept")
        t.exec("fred.accept", t.player.talk_to, "fred_the_farmer")
        t.exec("fred.accept.dialogue", t.chat.play, {
            HELLO, "options", "choose:I'm looking for a quest.",
            "player:I'm looking for a quest.",
            "npc:You're after a quest, you say? Actually, I could do with a bit of help.",
            "npc:My sheep are getting mighty woolly. I'd be much obliged if you could shear them. And while you're at it, spin the wool for me too.",
            "npc:Yes, that's it. Bring me 20 balls of wool. And I'm sure I could sort out some sort of payment. Of course, there's the small matter of The Thing.",
            "player:What do you mean, The Thing?",
            "npc:Well now, no one has ever seen The Thing. That's why we call it The Thing, 'cos we don't know what it is.",
            "npc:Some say it's a black hearted shapeshifter, hungering for the souls of hard working decent folk like me. Others say it's just a sheep.",
            "npc:Well I don't have all day to stand around and gossip. Are you going to shear my sheep or what!",
            "options",
        })
        local tr, title = t.chat.options_title()
        t.check("fred.accept.title", tr == "ok" and title == "Start the Sheep Shearer quest?", tostring(tr) .. " " .. tostring(title))
        t.exec("fred.accept.yes", t.chat.play, { "choose:Yes.", "player:Yes, okay. I can do that." })

        -- [27] The stage and the line, with the next page.
        t.exec("fred.started.page", t.chat.expect_text,
            "In fact Fred, funnily enough, I actually have 20 balls of wool already on me.")
        t.expect("quest.started", t.quest.expect_stage("started"))
        t.expect("quest.started_line", t.msg.expect("You've started a new quest: "))

        -- [27..35]
        local wool, coins = count("ball_of_wool"), count("coins")
        local _, xp = t.skill.snapshot()
        t.exec("fred.handin.dialogue", t.chat.play, {
            "player:In fact Fred, funnily enough, I actually have 20 balls of wool already on me.",
            "npc:Have you been shearing my sheep without permission!?",
            "player:No! Well, maybe... They just looked a little woolly! Surely you like a shave once in a while, too?",
            "npc:It's rude to shave another person without permission - don't be coming at me with them shears!",
            "player:I'm sorry, I'll ask permission next time.",
            "npc:I guess no real 'arm was done. Hand the balls over and we can put this whole thing behind us.",
            "mesbox:You give Fred 20 balls of wool.",
            "player:That's the last of them.",
        })
        t.exec("fred.handin.last_page", t.chat.expect_text, "I guess I'd better pay you then.")
        -- Nothing is taken until the last page is answered ([33..36]).
        t.expect("fred.handin.still_started", t.quest.expect_stage("started"))
        delta("fred.handin.wool_held", "ball_of_wool", wool, 0)

        -- [36] That page's click: everything at once.
        t.ticklog.mark("leg.complete")
        t.exec("fred.handin.click", t.chat.play, { "npc:I guess I'd better pay you then." })
        t.ticks(2)
        local rows = {}
        for i = 1, 4 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = r == "ok" and text or ("<" .. tostring(r) .. ">")
        end
        local got = table.concat(rows, "|")
        t.check("reward.scroll_rows", got == "1 Quest Point|150 Crafting XP|60 Coins|", got)
        t.quest.expect_complete()
        t.expect("reward.crafting", t.skill.expect_gain("crafting", 150, xp))
        delta("reward.coins", "coins", coins, 60)
        delta("handin.wool", "ball_of_wool", wool, -20)

        -- [38..39] The scroll closed, the level it earned.
        t.ticks(4)
        t.expect("levelup.line", t.msg.expect("Congratulations, you've just advanced your Crafting level. You are now level 7."))
        local lr, level_text = t.ui.text("levelup_display:text2")
        t.check("levelup.box", lr == "ok" and level_text == "Your Crafting level is now 7.", tostring(lr) .. " " .. tostring(level_text))
        t.finish(0)
    end,
}
