-- Witch's House, what test/quests/ball.lua does not take: the witch's sight against
-- every place the recordings show her NOT catching a player, a catch, the Boy's
-- other pages, the locked garden door, the mouse with the wrong magnet and with a
-- door already open, cheese dropped, the shed without its key, the ball with no
-- experiment, the finished house, and the journal at each stage. Except where a
-- row cites an index session the text is the OSRS Wiki's (Transcript:Witch's House
-- and its /Journal); no recording shows it.

-- { player x, player z, witch x } at the end of every tick the recorded garden
-- walks came within five columns of her: RSProx index 4377 [424..1008], and
-- another player's in index 2947 [4090..4188].
local UNSEEN = {
    { 2901, 3461, 2904 }, { 2901, 3461, 2905 }, { 2901, 3461, 2906 }, { 2901, 3463, 2905 }, { 2901, 3465, 2906 }, { 2908, 3460, 2911 }, { 2908, 3460, 2912 }, { 2908, 3460, 2913 },
    { 2909, 3460, 2907 }, { 2909, 3460, 2908 }, { 2909, 3460, 2909 }, { 2909, 3460, 2910 }, { 2911, 3460, 2906 }, { 2912, 3466, 2910 }, { 2912, 3466, 2911 }, { 2912, 3466, 2912 },
    { 2912, 3466, 2913 }, { 2912, 3466, 2914 }, { 2912, 3466, 2915 }, { 2912, 3466, 2916 }, { 2912, 3466, 2917 }, { 2916, 3460, 2911 }, { 2916, 3460, 2912 }, { 2916, 3460, 2913 },
    { 2916, 3460, 2914 }, { 2916, 3460, 2915 }, { 2916, 3460, 2916 }, { 2916, 3460, 2917 }, { 2916, 3460, 2918 }, { 2916, 3460, 2919 }, { 2916, 3460, 2920 }, { 2918, 3466, 2923 },
    { 2919, 3466, 2924 }, { 2920, 3460, 2925 }, { 2920, 3466, 2919 }, { 2920, 3466, 2920 }, { 2920, 3466, 2921 }, { 2920, 3466, 2922 }, { 2920, 3466, 2923 }, { 2920, 3466, 2924 },
    { 2920, 3466, 2925 }, { 2922, 3460, 2926 }, { 2922, 3466, 2918 }, { 2924, 3460, 2924 }, { 2924, 3460, 2925 }, { 2924, 3460, 2926 }, { 2924, 3460, 2927 }, { 2924, 3460, 2928 },
    { 2924, 3460, 2929 }, { 2925, 3466, 2928 }, { 2926, 3460, 2923 }, { 2927, 3466, 2922 }, { 2927, 3466, 2923 }, { 2927, 3466, 2924 }, { 2927, 3466, 2925 }, { 2927, 3466, 2926 },
    { 2927, 3466, 2927 }, { 2930, 3460, 2925 }, { 2930, 3460, 2926 }, { 2930, 3460, 2927 }, { 2930, 3460, 2928 }, { 2930, 3460, 2929 }, { 2930, 3460, 2930 },
}

local KICKED = "A small boy has kicked his ball over the fence into the nearby garden, and I have agreed to retrieve it for him. "
local JOURNAL = {
    { 1, KICKED .. "I should find a way into the garden where the ball is." },
    { 2, KICKED .. "I should find a way into the garden where the ball is." },
    { 3, KICKED .. "I should avoid the witch to reach the shed with the ball." },
    { 5, KICKED .. "I should avoid the witch to reach the shed with the ball." },
    { 6, KICKED .. "Now the shapeshifter is dead I should return the boy's ball" },
    { 7, "A small boy kicked his ball over the fence into the nearby garden, and I agreed to retrieve it for him. After puzzling through the strangely elaborate security system, and defeating a very strange monster, I returned the child's ball to him, and he thanked me for my help. QUEST COMPLETE!" },
}

return {
    id = "ball_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varp_ballquest",
            constants = { complete = 7, defeated_experiment = 6, found_magnet = 2, not_started = 0, questpoints = 4,
                read_diary_after_door = 5, started = 1, unlocked_mousedoor = 3 },
            row = "quest_witchshouse",
            display = "Witch's House",
            points = 4,
        })
        t.ticklog.start()
        t.ticks(3)

        local function stage(n)
            t.cheat("setvar varp_ballquest " .. n)
            t.ticks(2)
        end
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function give(item, n)
            t.cheat("give " .. item .. " " .. (n or 1))
            t.ticks(2)
        end
        local function tile()
            local r, at = t.world.tile()
            return r == "ok" and at or { x = -1, z = -1, level = -1 }
        end
        local function talk(name, pages)
            t.exec(name .. ".talk", t.player.talk_to, "ballboy", 1)
            t.exec(name, t.chat.play, pages)
        end
        local function press(name, loc, op, line)
            t.exec(name .. ".press", t.player.click_loc, loc, op)
            t.exec(name, t.msg.expect, line)
        end

        -- ---- Her sight ----
        t.exec("goto-boy", t.player.goto_tile, 2928, 3456, 0)
        local unseen, caught = 0, {}
        for _, p in ipairs(UNSEEN) do
            local key = p[1] .. "," .. p[2] .. " witch " .. p[3]
            t.cheat("ballsight " .. p[1] .. " " .. p[2] .. " " .. p[3])
            t.ticks(1)
            if t.msg.expect("BALLSIGHT " .. key .. ": unseen") == "ok" then
                unseen = unseen + 1
            else
                caught[#caught + 1] = key
            end
        end
        t.check("sight.recorded", unseen == #UNSEEN,
            unseen .. " of " .. #UNSEEN .. " recorded places unseen " .. table.concat(caught, "; "))
        -- The controls: in the open beside her, on her row, and through a gap.
        for _, p in ipairs({ { 2920, 3462, 2920 }, { 2922, 3463, 2920 }, { 2920, 3460, 2920 } }) do
            t.cheat("ballsight " .. p[1] .. " " .. p[2] .. " " .. p[3])
            t.ticks(1)
            t.exec("sight.control." .. p[1] .. "_" .. p[2], t.msg.expect,
                "BALLSIGHT " .. p[1] .. "," .. p[2] .. " witch " .. p[3] .. ": caught")
        end

        -- ---- The Boy ----
        talk("boy.no", { "player:Hello young man.", "mesbox:The boy sobs.", "choose:What's the matter?",
            "player:What's the matter?", "npc:I've kicked my ball over that hedge",
            "mesbox:Before starting this quest", "choose:No.", "player:Get it back yourself.",
            "npc:You're a meany!", "mesbox:The boy starts crying again.", "end" })
        t.expect("boy.no.stage", t.quest.expect_stage("not_started"))
        stage(1)
        talk("boy.waiting", { "npc:Have you got my ball back yet?", "player:Not yet.",
            "npc:Well, it's in the shed in that garden.", "end" })

        -- ---- The journal ----
        for _, state in ipairs(JOURNAL) do
            stage(state[1])
            local r, j = t.ui.journal_open("Witch's House")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " "):gsub("%s+$", "")
            t.check("journal.stage" .. state[1], r == "ok" and got == state[2], tostring(r) .. " " .. got)
        end

        -- ---- The finished quest [3229 [347], [5480]] ----
        talk("boy.done", { "npc:Thank you for getting my ball back!", "end" }) -- index 3229 [347]
        give("witches_doorkey")
        t.exec("goto-front", t.player.goto_tile, 2899, 3473, 0)
        t.exec("front.rude.press", t.player.click_loc, "witchhousedoor", 1)
        t.exec("front.rude", t.chat.play, { "player:It would be rude to break into this house.", "end" })
        stage(0)
        t.exec("front.rudeBefore.press", t.player.click_loc, "witchhousedoor", 1)
        t.exec("front.rudeBefore", t.chat.play, { "player:It would be rude to break into this house.", "end" })

        -- ---- The porch ----
        stage(1)
        t.exec("goto-porch", t.player.goto_tile, 2901, 3466, 0)
        t.exec("backDoor.locked.press", t.player.click_loc, "witchbackdoor", 1)
        t.exec("backDoor.locked", t.chat.play, { "mesbox:This door is locked.",
            "player:Strange... I can't see any kind of lock or handle to open this door...", "end" })
        give("cheese", 3)
        give("magnet")
        -- Dropped on the mouse's own tile: [389..391], the player is put one west.
        t.exec("dropCheese.stand", t.player.walk_to, 2903, 3466)
        t.player.drop("cheese") -- (the driver looks for it on the floor; the lure takes it)
        t.exec("dropCheese.box", t.chat.play, { "mesbox:A mouse runs out of the hole.", "end" })
        t.check("dropCheese.moved", tile().x == 2902 and tile().z == 3466, "at " .. tile().x .. "," .. tile().z)
        t.check("dropCheese.gone", count("cheese") == 2, "cheese 3 -> " .. tostring(count("cheese")))
        t.exec("mouse.wrongMagnet.use", t.player.use_on, "magnet", t.player.by_symbol("npc", "witchrat"))
        t.exec("mouse.wrongMagnet", t.chat.play, { "mesbox:This doesn't seem to be the right magnet to open this door...", "end" })
        stage(5)
        t.exec("mouse.alreadyOpen.use", t.player.use_on, "magnet", t.player.by_symbol("npc", "witchrat"))
        t.exec("mouse.alreadyOpen", t.msg.expect, "You have already unlocked this door.")
        t.check("mouse.magnetKept", count("magnet") == 1, "magnet " .. tostring(count("magnet")))
        stage(7)
        press("backDoor.finished", "witchbackdoor", 1, "You have already returned the boy's ball.") -- index 3229 [5480]

        -- ---- The shed ----
        stage(5)
        t.exec("goto-shed", t.player.goto_tile, 2933, 3463, 0)
        press("shed.locked", "witchsheddoor", 1, "The shed door is locked.")
        t.exec("goto-inShed", t.player.goto_tile, 2936, 3460, 0)
        t.note("click_obj ball -> " .. tostring(t.player.click_obj("ball", 3)))
        t.exec("ball.knockedBack", t.msg.expect, "A shapeshifter appears, and knocks you back from the ball!")
        t.check("ball.knockedBack.npc", t.npc.await_present("shapeshifterglob", 6, 6) == "ok" and count("ball") == 0,
            "the experiment is there and the ball is not taken")

        -- ---- Caught ----
        give("witches_shedkey")
        t.exec("goto-garden", t.player.goto_tile, 2917, 3462, 0)
        local home = false
        stage(3)
        for _ = 1, 70 do
            t.ticks(1)
            if tile().z <= 3457 then
                home = true
                break
            end
        end
        t.check("caught", home and count("witches_shedkey") == 0,
            "at " .. tile().x .. "," .. tile().z .. ", shed key " .. tostring(count("witches_shedkey")))
        t.expect("caught.stage", t.quest.expect_stage("started"))

        t.finish(0)
    end,
}
