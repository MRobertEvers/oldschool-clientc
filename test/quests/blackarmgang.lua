-- Shield of Arrav, the Black Arm Gang's side, as RSProx index 4384 plays it
-- (2026-10-25, rev 241): Reldo, the bookcase and the book; Charlie; Katrine,
-- once for "What sort of business?" and once for the job; the weapon store by
-- the Phoenix Gang's key, the Weaponsmaster, the two crossbows; Katrine again;
-- her door, the stairs, the cupboard; the curator; the halves; the king.
-- Reldo's first talk and the start are 4385's ([284..314]): 4384 opens after it.
--
-- The quest is two players'. Here the other one is ::blackarmgang_partner,
-- which drops what they would drop, where they would drop it; taking it is the
-- test's own. Two real players: test/quests/_blackarmgang_party.lua. The other
-- side: blackarmgang_phoenix.lua. Pages no recording has:
-- _blackarmgang_branches.lua. The audit: docs/rsprox-analysis/quests/shield_of_arrav.md.
--
-- `setup` gives what the recorder brought: a sword, food, middling levels.

return {
    id = "blackarmgang",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give adamant_sword 1",
        "::give lobster 8",
        "::setlevel hitpoints 40",
        "::setlevel attack 40",
        "::setlevel strength 40",
        "::setlevel defence 20",
    },

    run = function(t)
        t.ticklog.start()
        local bind_result, bind_detail = t.quest.bind({
            varp = "varp_blackarmgang",
            constants = { not_started = 0, started = 1, spoken_katrine = 2, joined = 3, complete = 4 },
            row = "quest_shieldofarrav",
            display = "Shield of Arrav",
            points = 1,
        })
        t.step("quest.bind", bind_result == "ok" and "PASS" or "FAIL", bind_detail)
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        -- ---- Reading the world ----
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function var(name)
            local r, v = t.var.server(name)
            return r == "ok" and v or nil
        end
        local function vars(name, want)
            local got, ok = {}, true
            for sym, v in pairs(want) do
                local have = var(sym)
                got[#got + 1] = sym .. " " .. tostring(have) .. " (want " .. v .. ")"
                ok = ok and have == v
            end
            table.sort(got)
            t.check(name, ok, table.concat(got, ", "))
        end
        local function has(name, item, want)
            t.ticks(1)
            t.check(name, count(item) == want, item .. " " .. tostring(count(item)) .. " (want " .. want .. ")")
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end

        -- ---- Doors that swing: opened, left open, walked through ----
        local CASTLE = { "fai_varrock_castle_door", "fai_varrock_castle_door_open" }
        local POOR = { "fai_varrock_poor_door", "fai_varrock_poor_door_open" }
        local function door(name, leaf, x, z, nx, nz, fx, fz)
            t.exec(name, t.player.pass_door, { closed = leaf[1], open = leaf[2], at = { x, z, 0 },
                near = { nx, nz }, far = { fx, fz } })
        end
        -- ---- The gangs' own doors: walked through, never left open ----
        local function gate(name, loc, x, z, nx, nz, far_ok, far_desc)
            t.exec(name, t.player.cross_gate, { loc = loc, at = { x, z, 0 }, near = { nx, nz },
                far_ok = far_ok, far_desc = far_desc })
        end

        local function library_in(p)
            t.exec(p .. ".goto-palace", t.player.goto_tile, 3212, 3466, 0)
            door(p .. ".hallDoor", CASTLE, 3215, 3477, 3215, 3476, 3215, 3478)
            door(p .. ".corridorDoor", CASTLE, 3214, 3486, 3214, 3486, 3214, 3488)
            door(p .. ".libraryDoor", CASTLE, 3210, 3490, 3210, 3489, 3210, 3491)
        end
        local function library_out(p)
            door(p .. ".libraryDoor", CASTLE, 3210, 3490, 3210, 3490, 3210, 3488)
            door(p .. ".corridorDoor", CASTLE, 3214, 3486, 3214, 3487, 3214, 3485)
            door(p .. ".hallDoor", CASTLE, 3215, 3477, 3215, 3477, 3215, 3475)
            t.exec(p .. ".courtyard", t.player.walk_to, 3212, 3466, 40)
        end

        -- ---- Reldo and the book ----
        local function reldo_and_the_book()
            library_in("startQuest")
            -- [297..299]: before the quest it is a bookcase like the others.
            t.exec("bookcaseBefore", t.player.click_loc, "questbookcase", 1)
            t.ticks(2)
            local searched = false
            for _, line in ipairs({ "None of them look very interesting.", "You find nothing to interest you.",
                "You don't find anything that you'd ever want to read." }) do
                searched = searched or t.msg.expect(line) == "ok"
            end
            t.check("bookcaseBefore.line", searched, "one of the bookcases' three lines")
            has("bookcaseBefore.noBook", "the_shield_of_arrav", 0)
            -- [284..289], then the menu of [305..314].
            talk("startQuest", "reldo", {
                "npc:Hello, stranger.",
                "player:Hello there! The name's ",
                "npc:My name is Reldo. I'm the palace librarian.",
                "player:Ah, that explains why you're in the library then.",
                "npc:Well, truth be told, I would probably be here even if it wasn't where I worked. I very much like reading, not to mention sharing what I learn with all who are interested.",
                "player:Sounds like a very noble goal!",
                "choose:I'm in search of a quest.",
                "player:I'm in search of a quest.",
                "npc:Hmm... I don't believe there are any here.",
                "npc:Let me think actually...",
                "npc:Ah, yes. I think I have something, if you're definitely interested?",
                "choose:Yes.",
                "player:Of course.",
                "npc:Well, if you look around for book called The Shield of Arrav, you'll find a quest in there.",
                "npc:I'm not sure where the book is mind you... but I'm sure it's around here somewhere.",
                "player:Great! Thank you.",
            })
            t.exec("startQuest.line", t.msg.expect, "You've started a new quest: ")
            vars("startQuest.vars", { varp_phoenixgang = 1, varp_blackarmgang = 0, varbit_shieldofarrav = 1, varbit_reldo_met = 1 })
            t.exec("bookcase.press", t.player.click_loc, "questbookcase", 1)
            t.exec("bookcase", t.chat.play, {
                "objbox:You search the bookcase and find a book titled The Shield of Arrav.",
                "player:Aha! Exactly what I was looking for.",
                "end",
            })
            has("bookcase.book", "the_shield_of_arrav", 1)
            t.exec("readBook", t.player.inv_op, "the_shield_of_arrav", 1)
            t.exec("readBook.spreads", t.ui.read_book, 5)
            t.ticks(2)
            vars("readBook.vars", { varp_phoenixgang = 2, varp_blackarmgang = 0 })
            talk("reldoAgain", "reldo", {
                "npc:Hello there, ",
                "choose:Okay, I've read that book about the Shield of Arrav.",
                "player:Okay, I've read that book about the Shield of Arrav.",
                "npc:Then perhaps you now have your quest?",
                "player:I think I do. Do you know where I can find the Phoenix Gang or the Black Arm Gang?",
                "npc:No, I don't. However, I hear Baraek, the fur trader in the market, has had connections with the Phoenix Gang.",
                "player:And the Black Arm Gang?",
                "npc:There are rumours that they are based in the south west corner of the city. Charlie the Tramp might be able to tell you more. He knows that part of Varrock well.",
                "player:Thanks! I'll get to it!",
                "npc:Good luck.",
            })
            -- Both gangs' varps on one page.
            vars("reldoAgain.vars", { varp_phoenixgang = 3, varp_blackarmgang = 1 })
            library_out("leavePalace")
        end

        -- ---- The other player's half of the bargain (::blackarmgang_partner) ----
        local function partner(name, item)
            local r, d = t.cheat("::blackarmgang_partner")
            t.check(name .. ".partner", r == "ok", tostring(r) .. " " .. tostring(d))
            t.exec(name .. ".line", t.msg.expect, "has dropped something for you to take.")
            local before = count(item)
            t.exec(name .. ".take", t.player.click_obj, item, 3)
            has(name .. ".taken", item, (before or 0) + 1)
        end

        -- ---- The curator, the two halves, the king ----
        local function curator_to_king(half, mine, theirs, my_gang, other_gang, given)
            t.exec("goto-curator", t.player.goto_tile, 3257, 3447, 0)
            talk("curator", "curator", {
                "npc:Welcome to the museum of Varrock.",
                "player:Hello there. I'm here about the Shield of Arrav.",
                "npc:The Shield of Arrav? The Museum has been searching for that for years! The late King Roald II offered a generous reward for its return!",
                "player:Well, I'm here to claim it.",
                "npc:You've found the shield? Let's have a look!",
                "objbox:You show the shield half to the curator.",
                "npc:This is incredible! But where's the other half?",
                "player:I obtained this half from the " .. my_gang .. ". I wonder if the " .. other_gang .. " might have the other half.",
                "npc:That does sound plausible. We will have to hope that another adventurer can recover that half.",
                "player:So will I be rewarded for recovering half of the shield?",
                "npc:I'm afraid the reward is for the recovery of the full shield.",
                "npc:The two of you can then swap one of the half-",
                "objbox:You give the shield half to the curator and he gives you two half-certificates.",
            })
            has("curator.half", half, 0)
            has("curator.certificates", mine, 2)
            vars("curator.vars", { varbit_soa_shield_given = given })
            t.exec("inspectHalf", t.player.inv_op, mine, 1)
            t.exec("inspectHalf.box", t.chat.play, {
                "objbox:It's half of a certificate for claiming a reward from King Roald. If you're working with a player who's restricted from trading, you can still give them this item by ",
                "end",
            })
            t.exec("goto-museumStreet", t.player.goto_tile, 3252, 3449, 0)
            partner("otherHalf", theirs)
            t.exec("combine", t.player.inv_op, mine, 1)
            t.exec("combine.box", t.chat.play, {
                "choose:Yes.",
                "objbox:You combine the two halves to make a complete certificate.",
                "end",
            })
            t.check("combine.items", count("arravcertificate") == 1 and count(mine) == 1 and count(theirs) == 0,
                "certificate " .. tostring(count("arravcertificate")) .. ", " .. mine .. " " .. tostring(count(mine)) .. ", " .. theirs .. " " .. tostring(count(theirs)))

            local coins = count("coins") or 0
            t.exec("goto-king", t.player.goto_tile, 3212, 3466, 0)
            door("throneDoor", CASTLE, 3218, 3472, 3218, 3472, 3220, 3472)
            talk("king", "king_roald", {
                "player:Greetings, your majesty.",
                "npc:Yes, citizen. Do you need something?",
                "choose:I'm here about the Shield of Arrav.",
                "player:I'm here about the Shield of Arrav.",
                "objbox:You show the certificate to the king.",
                "npc:My goodness! This is for the reward offered by my father many years ago! I never thought I would live to see the day when someone came forward to claim it!",
                "player:It was quite the undertaking. I wouldn't have been able to do it without help from a fellow adventurer.",
                "npc:Well, in that case, it's only right that you both be rewarded. I will grant half of the reward to you and half to your companion. That means 600 coins for you. Enjoy it! You've very much earned it!",
            })
            t.ticks(2)
            t.exec("king.line", t.msg.expect, "Congratulations, you've completed a quest: ")
            vars("king.vars", { varbit_shieldofarrav = 2 })
            t.check("reward.items", count("coins") == coins + 600 and count("arravcertificate") == 0 and count("soa_lamp") == 1,
                "coins " .. coins .. " -> " .. tostring(count("coins")) .. ", certificate " .. tostring(count("arravcertificate")) .. ", lamp " .. tostring(count("soa_lamp")))
        end
        local function katrine_in(p)
            t.exec(p .. ".goto-alley", t.player.goto_tile, 3198, 3384, 0)
            door(p .. ".alleyDoor", POOR, 3196, 3384, 3196, 3384, 3194, 3384)
            door(p .. ".houseDoor", POOR, 3190, 3384, 3190, 3384, 3188, 3384)
        end
        local function katrine_out(p)
            door(p .. ".houseDoor", POOR, 3190, 3384, 3189, 3384, 3191, 3384)
            door(p .. ".alleyDoor", POOR, 3196, 3384, 3195, 3384, 3197, 3384)
        end

        reldo_and_the_book()

        -- ---- Charlie [323..332] ----
        t.exec("goto-charlie", t.player.goto_tile, 3208, 3391, 0)
        talk("charlie", "tramppg", {
            "npc:Spare some change, guv?",
            "choose:I'm looking for the Black Arm Gang.",
            "player:I'm looking for the Black Arm Gang.",
            "npc:Funny you should mention that... Rumour has it that they have their headquarters right down this alleyway. Though if I were you, I'd be careful about messing with them...",
            "player:Do you think they would let me join?",
            "npc:You never know. You'll find a lady down there called Katrine. Speak to her. But whatever you do, don't upset her.",
        })
        vars("charlie.vars", { varbit_soa_charlie_met = 1, varp_blackarmgang = 1 })

        -- ---- Katrine [369..377], [380..411] ----
        katrine_in("katrine")
        talk("katrine.business", "katrine", {
            "player:What is this place?",
            "npc:It's a private business. Can I help you at all?",
            "choose:What sort of business?",
            "player:What sort of business?",
            "npc:A small, family business. We give financial advice to other companies. Now, if you'll excuse me.",
        })
        talk("katrine.job", "katrine", {
            "player:What is this place?",
            "npc:It's a private business. Can I help you at all?",
            "choose:I've heard you're the Black Arm Gang.",
            "player:I've heard you're the Black Arm Gang.",
            "npc:Who told you that?",
            "choose:It was Charlie, the tramp outside.",
            "player:It was Charlie, the tramp outside.",
            "npc:Is that guy still out there? He's getting to be a nuisance. Might be time for him to have a little accident...",
            "npc:Anyway, say we were the Black Arm Gang, what would you want with us?",
            "choose:I want some hints on becoming a thief.",
            "player:I want some hints on becoming a thief.",
            "npc:Do you now? And what makes you think I'll provide anything like that?",
            "player:Well, how about I become a member of your gang in return?",
            "npc:How unusual... Okay, let's say we are who you believe we are. Do you think we'd be recruiting people who just waltz in here saying 'hello, I'd like to play'?",
            "player:I don't know. What would be the alternative?",
            "npc:Watching local thugs and thieves in action, perhaps? How do I know I can just trust someone who's wandered in here.",
            "choose:Well, you can give me a try can't you?",
            "player:Well, you can give me a try can't you?",
            "npc:I'm not so sure...",
            "npc:Thinking about it... I may have a solution actually. You may have heard of the Phoenix Gang. I hear they have a very nice weapons stash not too far from here.",
            "npc:We're fresh out of crossbows, but apparently they have plenty. If someone were to acquire a couple for us, it would be very much appreciated.",
            "player:Sounds simple enough. Any particular reason you need them?",
            "npc:Let's just say there's a local merchant who is refusing to pay some very reasonable 'keep-your-life-pleasant' insurance rates.",
            "player:So you're planning to murder him?",
            "npc:Him? No. However, I hear that the local law might soon be finding a crossbow belonging to the Phoenix Gang in his home...",
            "npc:I also hear that a similar type of crossbow might soon be used in a murder on the other side of the city...",
            "npc:Now, are you going to keep asking questions, or are you going to go get those crossbows?",
            "choose:Okay, no problem.",
            "player:Okay, no problem.",
            "npc:Great! Apparently the Phoenix Gang's weapons stash is somewhere to the east. Ask that tramp outside. I'm sure he'll know more.",
        })
        t.expect("quest.stage.spoken_katrine", t.quest.expect_stage("spoken_katrine"))
        katrine_out("katrineOut")

        -- ---- The key from the other player [634..636] ----
        t.exec("goto-key", t.player.goto_tile, 3213, 3392, 0)
        partner("key", "phoenixkey2")

        -- ---- The weapon store [658..751] ----
        t.exec("goto-store", t.player.goto_tile, 3251, 3389, 0)
        gate("storeDoor", "phoenixdoor2", 3251, 3386, 3251, 3386,
            function(tile) return tile.z <= 3385 end, "in the store, z <= 3385")
        t.exec("storeDoor.line", t.msg.expect, "You unlock the door using the key you're carrying.")
        t.exec("storeLadder", t.player.climb, { loc = "fai_varrock_ladder", at = { 3252, 3384, 0 },
            src = { 3252, 3385 }, dest = { 3252, 3385, 1 } })
        t.exec("sword.wield", t.player.equip, "adamant_sword")
        t.ticklog.mark("weaponsmaster")
        t.exec("weaponsmaster.attack", t.player.attack, "weaponsmaster")
        t.expect("weaponsmaster.dead", t.npc.await_dead("weaponsmaster", 200, 10, 20, { eat = { item = "lobster", below = 20 } }))
        t.ticks(4)
        vars("weaponsmaster.vars", { varbit_soa_weaponmaster_dead = 1 })
        for i, at in ipairs({ { 3245, 3384 }, { 3243, 3383 } }) do
            t.exec("crossbow" .. i .. ".walk", t.player.walk_to, at[1], at[2], 20)
            t.exec("crossbow" .. i .. ".take", t.player.click_obj, "phoenix_crossbow", 3)
            has("crossbow" .. i, "phoenix_crossbow", i)
        end
        t.exec("storeLadderDown", t.player.climb, { loc = "fai_varrock_ladder_taller_top", at = { 3252, 3384, 1 },
            src = { 3252, 3385 }, dest = { 3252, 3385, 0 } })
        gate("storeDoorOut", "phoenixdoor2", 3251, 3386, 3251, 3385,
            function(tile) return tile.z >= 3386 end, "on the street, z >= 3386")
        has("storeDoorOut.keyKept", "phoenixkey2", 1)

        -- ---- Katrine again [781..785] ----
        katrine_in("handIn")
        talk("handIn", "katrine", {
            "npc:Have you got those crossbows for me yet?",
            "player:Yes, I have.",
            "objbox:You give the crossbows to Katrine.",
            "npc:It seems you're more skilled than I originally gave you credit for. Well done. Consider yourself a member of the Black Arm Gang. I'd suggest you now go and familiarise yourself with the rest of the ganghouse.",
            "player:Will do! Thanks!",
        })
        t.expect("quest.stage.joined", t.quest.expect_stage("joined"))
        vars("handIn.vars", { varbit_soa_weaponmaster_dead = 0 })
        has("handIn.crossbows", "phoenix_crossbow", 0)

        -- ---- The cupboard [788..838] ----
        gate("gangDoor", "blackarmdoor", 3185, 3388, 3185, 3387,
            function(tile) return tile.z >= 3388 end, "at the stairs, z >= 3388")
        t.exec("gangStairs", t.player.climb, { loc = "fai_varrock_stairs", at = { 3188, 3389, 0 },
            src = { 3188, 3388 }, dest = { 3188, 3392, 1 } })
        t.exec("cupboard.press", t.player.click_loc, "blackarmcupboardshut", 1)
        t.exec("cupboard", t.chat.play, {
            "objbox:You open the cupboard and find half of a shield inside.",
            "player:This must be the Shield of Arrav! Well... half of it at least. I wonder where the other half is...",
            "end",
        })
        has("cupboard.half", "arravshield2", 1)
        t.ticks(3)
        t.exec("cupboardAgain.press", t.player.click_loc, "blackarmcupboardshut", 1)
        t.exec("cupboardAgain", t.chat.play, { "mesbox:You open the cupboard, but don't find anything of interest inside.", "end" })
        t.exec("gangStairsDown", t.player.climb, { loc = "fai_varrock_stairs_top", at = { 3188, 3390, 1 },
            src = { 3188, 3392 }, dest = { 3188, 3388, 0 } })
        gate("gangDoorOut", "blackarmdoor", 3185, 3388, 3185, 3388,
            function(tile) return tile.z <= 3387 end, "in Katrine's room, z <= 3387")
        katrine_out("leaveGang")

        curator_to_king("arravshield2", "arravcertificate_rht", "arravcertificate_lft", "Black Arm Gang", "Phoenix Gang", 2)
        t.expect("quest.stage.complete", t.quest.expect_stage("complete"))
        t.quest.expect_complete()
        t.finish(0)
    end,
}
