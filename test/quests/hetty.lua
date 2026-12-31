-- Witch's Potion as RSProx index 4365 plays it (rev 241.1, world 631):
-- docs/rsprox-analysis/quests/witchs_potion.md. Bracketed ticks are the recording's.
--   [200..206] cooked meat used on the Lumbridge castle range: burnt meat
--   [239..241] Hetty's door
--   [245..261] the witch question first, then the quest, accepted
--   [271..278] a rat in Brian's archery shop, and its tail
--   [288..295] the four ingredients handed over
--   [301..304] the cauldron and the completion
-- Every other branch is test/quests/_hetty_branches.lua.

return {
    id = "hetty",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- The recorder bought these three on the Grand Exchange [112..174].
        "::give onion 1",
        "::give cooked_meat 1",
        "::give eye_of_newt 1",
        -- [25]: the recorder had finished Cook's Assistant, so the castle range is theirs to use.
        "::setvar varp_cookquest 2",
        -- The rat fight's margin (a rat hits at most 1): the trout is never eaten.
        "::setlevel hitpoints 30",
        "::give trout 2",
    },

    run = function(t)
        t.quest.bind({
            varp = "varp_hetty",
            constants = { complete = 3, not_started = 0, objects_given = 2, questpoints = 1, started = 1 },
            row = "quest_witchspotion",
            display = "Witch's Potion",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("hetty.reset", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function take(name, item, before, want)
            local after = count(item)
            t.check(name, before ~= nil and after ~= nil and after - before == want,
                item .. " " .. tostring(before) .. " -> " .. tostring(after) .. " (want " .. want .. ")")
        end
        local function door(name, near_x, far_x)
            t.exec(name, t.player.pass_door, { closed = "poordoor", open = "poordooropen",
                at = { 2964, 3206, 0 }, near = { near_x, 3206 }, far = { far_x, 3206 } })
        end

        -- [200..206] the only cooked meat, burnt on the use's own tick.
        t.ticklog.mark("leg.burn")
        t.exec("goto-castleRange", t.player.goto_tile, 3211, 3213, 0)
        local cooked, burnt = count("cooked_meat"), count("burnt_meat")
        t.exec("burnMeat", t.player.use_on, "cooked_meat", t.player.by_symbol("loc", "cooksquestrange"))
        t.inv.await("burnt_meat", 1, 10)
        take("burnMeat.cooked_meat", "cooked_meat", cooked, -1)
        take("burnMeat.burnt_meat", "burnt_meat", burnt, 1)
        t.expect("burnMeat.line", t.msg.expect("You deliberately burn the nicely cooked meat."))

        -- [239..241] Hetty's door, from the street.
        t.ticklog.mark("leg.start")
        t.exec("goto-hettyStreet", t.player.goto_tile, 2962, 3206, 0)
        door("hetty.enterHouse", 2964, 2966)

        -- [245..256] "I've heard that you are a witch.", then the quest and "Yes."
        t.exec("talkToWitch", t.player.talk_to, "hetty", 1)
        t.check("hetty.expect_head", t.chat.expect_head("hetty"))
        t.exec("talkToWitch.dialogue", t.chat.play, {
            "npc:What could you want with an old woman like me?",
            "options", "choose:I've heard that you are a witch.",
            "player:I've heard that you are a witch.",
            "npc:Yes it does seem to be getting fairly common knowledge.",
            "npc:I fear I may get a visit from the witch hunters of Falador before long.",
            "options", "choose:I am in search of a quest.",
            "player:I am in search of a quest.",
            "npc:Hmmm... Maybe I can think of something for you.",
            "npc:Would you like to become more proficient in the dark arts?",
            "options", "choose:Yes.",
            "player:Yes, help me become one with my darker side.",
            "npc:Okay, I'm going to make a potion to help bring out your darker self.",
            "npc:You will need certain ingredients.",
        })
        -- [258] nothing is started until "What do I need?" is answered.
        t.expect("hetty.not_started_yet", t.quest.expect_stage("not_started"))
        t.exec("talkToWitch.need", t.chat.play, { "player:What do I need?" })
        -- [259] the stage and the line with the page.
        t.exec("talkToWitch.list", t.chat.expect_text,
            "You need an eye of newt, a rat's tail, an onion... Oh and a piece of burnt meat.")
        t.expect("hetty.started", t.quest.expect_stage("started"))
        t.expect("hetty.started_line", t.msg.expect("You've started a new quest: "))
        t.exec("talkToWitch.end", t.chat.play, {
            "npc:You need an eye of newt, a rat's tail, an onion... Oh and a piece of burnt meat.",
            "player:Great, I'll go and get them.",
            "end",
        })

        -- [264..278] Brian's shop: its doorway (2956,3205) always stands open.
        t.ticklog.mark("leg.rat")
        door("hetty.leaveHouse", 2965, 2963)
        t.player.walk_to(2956, 3206, 30)
        t.player.walk_to(2956, 3204, 10)
        local r, d = t.player.attack("rat_indoors", 2, 20)
        t.check("attackRat", r == "ok", tostring(r) .. " " .. tostring(d))
        local _, kill = t.exec("killRat", t.npc.await_dead_engaged, 40, 40, { eat = { item = "trout", below = 20 } })
        t.expect("player.aliveAfterRat", t.player.alive())
        local low = tonumber(tostring(kill):match("lowest hp (%d+)/"))
        t.check("killRat.margin", low ~= nil and low >= 25 and count("trout") == 2,
            "lowest hp " .. tostring(low) .. "/30, trout left " .. tostring(count("trout")) .. " of 2")
        local seen = t.await({
            level = function() return t.world.obj_near("rats_tail", 10) == "ok" end,
            note = "the rat's tail on the floor",
        }, 10)
        t.check("ratTail.visible", seen == "ok", tostring(seen))
        -- [276] the tail is all it leaves: no bones.
        local bones = t.world.obj_near("bones", 10)
        t.check("ratTail.no_bones", bones ~= "ok", "obj_near(bones, 10) -> " .. tostring(bones))
        local tails = count("rats_tail")
        t.exec("pickUpRatTail", t.player.click_obj, "rats_tail")
        t.inv.await("rats_tail", 1, 10)
        take("ratTail.held", "rats_tail", tails, 1)

        -- [288..295] everything handed over.
        t.ticklog.mark("leg.handin")
        t.player.walk_to(2956, 3207, 20)
        door("hetty.reenterHouse", 2964, 2966)
        local eye, onion, meat, tail = count("eye_of_newt"), count("onion"), count("burnt_meat"), count("rats_tail")
        t.exec("returnToWitch", t.player.talk_to, "hetty", 1)
        t.exec("returnToWitch.dialogue", t.chat.play, {
            "player:I've been looking for those ingredients.",
            "npc:So what have you found so far?",
            "player:In fact I have everything!",
            "npc:Excellent, can I have them then?",
            "mesbox:You pass the ingredients to Hetty and she puts them all into her cauldron. Hetty closes her eyes and begins to chant. The cauldron bubbles mysteriously.",
        })
        t.exec("returnToWitch.ready", t.chat.expect_text, "Well, is it ready?")
        -- Nothing is taken until "Well, is it ready?" is answered [294].
        t.expect("hetty.still_started", t.quest.expect_stage("started"))
        take("handin.held", "rats_tail", tail, 0)
        t.exec("returnToWitch.answered", t.chat.play, { "player:Well, is it ready?" })
        t.exec("returnToWitch.drink", t.chat.expect_text, "Ok, now drink from the cauldron.")
        t.expect("hetty.objects_given", t.quest.expect_stage("objects_given"))
        t.exec("returnToWitch.end", t.chat.play, { "npc:Ok, now drink from the cauldron.", "end" })
        take("handin.eye_of_newt", "eye_of_newt", eye, -1)
        take("handin.onion", "onion", onion, -1)
        take("handin.burnt_meat", "burnt_meat", meat, -1)
        take("handin.rats_tail", "rats_tail", tail, -1)

        -- [301] the box; [304] its click completes the quest.
        t.ticklog.mark("leg.drink")
        local _, xp = t.skill.snapshot()
        t.exec("drinkPotion", t.player.click_loc, "hettycauldron", 1)
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "the cauldron's box" }, 10)
        t.exec("drinkPotion.box", t.chat.expect_text,
            "You drink from the cauldron. It tastes horrible! You feel yourself imbued with power.")
        t.expect("hetty.not_complete_yet", t.quest.expect_stage("objects_given"))
        t.exec("drinkPotion.click", t.chat.play, { "mesbox:You drink from the cauldron. It tastes horrible!" })
        t.ticks(2)
        local rows = {}
        for i = 1, 5 do
            local rr, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = rr == "ok" and text or ("<" .. tostring(rr) .. ">")
        end
        local got = table.concat(rows, "|")
        t.check("reward.scroll_rows", got == "1 Quest Point|325 Magic XP|||", got)
        t.quest.expect_complete()
        t.expect("reward.magic", t.skill.expect_gain("magic", 325, xp))

        t.finish(0)
    end,
}
