-- Shield of Arrav, the Phoenix Gang's side, as RSProx index 4385 plays it
-- (2026-10-25, rev 241): Reldo's first talk, the bookcase before and after the
-- start, the book; Baraek for 20 coins; Straven, once for "a job" and once for
-- the job; Jonny the Beard and his report; Straven's key; the hideout's door and
-- chest; the key handed over; the curator; the halves; the king.
--
-- The other player is ::blackarmgang_partner here (see blackarmgang.lua, the
-- other side, and _blackarmgang_party.lua, two real players).
-- docs/rsprox-analysis/quests/shield_of_arrav.md has the audit.

return {
    id = "blackarmgang_phoenix",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give coins 100",
        "::setlevel hitpoints 30",
        "::setlevel attack 40",
        "::setlevel strength 10",
        "::setlevel defence 20",
    },

    run = function(t)
        t.ticklog.start()
        local bind_result, bind_detail = t.quest.bind({
            varp = "varp_phoenixgang",
            constants = { not_started = 0, started = 1, read_book = 2, spoken_reldo = 3, spoken_baraek = 4,
                spoken_straven = 8, joined = 9, complete = 10 },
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
        local function hideout_in(p)
            t.exec(p .. ".goto-alley", t.player.goto_tile, 3246, 3388, 0)
            door(p .. ".yardDoor", POOR, 3246, 3386, 3246, 3386, 3246, 3384)
            door(p .. ".shedDoor", POOR, 3241, 3382, 3241, 3382, 3243, 3382)
            t.exec(p .. ".ladder", t.player.climb, { loc = "fai_varrock_ladder_deep", at = { 3244, 3383, 0 },
                src = { 3243, 3383 }, dest = { 3243, 9783, 0 } })
        end
        local function hideout_out(p)
            t.exec(p .. ".ladder", t.player.climb, { loc = "phoenixladder", at = { 3244, 9783, 0 },
                src = { 3243, 9783 }, dest = { 3243, 3383, 0 } })
            door(p .. ".shedDoor", POOR, 3241, 3382, 3242, 3382, 3240, 3382)
            door(p .. ".yardDoor", POOR, 3246, 3386, 3246, 3385, 3246, 3387)
        end

        reldo_and_the_book()

        -- ---- Baraek [453..477] ----
        t.exec("goto-baraek", t.player.goto_tile, 3214, 3431, 0)
        talk("baraek", "baraek", {
            "choose:Can you tell me where I can find the Phoenix Gang?",
            "player:Can you tell me where I can find the Phoenix Gang?",
            "npc:Shh, shh, shh! Not so loud! You don't want to get me in trouble, do you?",
            "player:So I take it that you do know where they are.",
            "npc:I may do... but I don't want to get into trouble for revealing their hideout.",
            "choose:Okay, here's 20 coins.",
            "player:Okay, here's 20 coins.",
            "objbox:You give 20 coins to Baraek.",
            "npc:Okay, to get to the gang hideout, head to the southern gates of the city and then head down the alleyway past the Blue Moon Inn.",
            "npc:Down there you'll find a building owned by the VTAM corporation. That's where you'll find the Phoenix Gang. Just be careful. They ain't the types to be messed about.",
            "player:Thanks!",
        })
        t.expect("quest.stage.spoken_baraek", t.quest.expect_stage("spoken_baraek"))
        has("baraek.coins", "coins", 80)

        -- ---- Straven [543..606] ----
        hideout_in("straven")
        talk("straven.vtam", "straven", {
            "player:What's through that door?",
            "npc:You can't go in there. Only authorised personnel of the VTAM Corporation are allowed beyond this point.",
            "choose:How do I get a job with the VTAM corporation?",
            "player:How do I get a job with the VTAM corporation?",
            "npc:Get a copy of the Varrock Herald. If we have any positions right now, they'll be advertised in there.",
        })
        talk("straven.job", "straven", {
            "player:What's through that door?",
            "npc:You can't go in there.",
            "choose:I know who you are!",
            "player:I know who you are!",
            "npc:Really? Well? Who are we then?",
            "player:This is the headquarters of one of the most dangerous crime syndicates this city has ever seen! The Phoenix Gang!",
            "npc:No, this is a legitimate business run by legitimate individuals. However... supposing we were this crime gang, what would you want with us?",
            "choose:I'd like to offer you my services.",
            "player:I'd like to offer you my services.",
            "npc:You mean you'd like to join the Phoenix Gang?",
            "player:How would I go about doing that?",
            "npc:Obviously, I would have no idea. Although, having said that, a rival gang of ours, er, theirs, called the Black Arm Gang is supposedly meeting a contact from Port Sarim today.",
            "npc:Apparently the meeting is going to take place in the Blue Moon Inn, and supposedly the contact is none other than the notorious mass murderer turned pirate captain, Jonny the Beard.",
            "npc:Now, obviously I know nothing about the dealings of the Phoenix Gang",
            "player:I see... I'm sure I can help sort something out for them. I'll get right on it.",
        })
        t.expect("quest.stage.spoken_straven", t.quest.expect_stage("spoken_straven"))
        hideout_out("stravenOut")

        -- ---- Jonny the Beard [642..660] ----
        t.exec("goto-jonny", t.player.goto_tile, 3220, 3393, 0)
        t.ticklog.mark("jonny")
        t.exec("jonny.attack", t.player.attack, "jonny_the_beard")
        t.expect("jonny.dead", t.npc.await_dead("jonny_the_beard", 100, 10, 20))
        t.ticks(4)
        t.exec("report.take", t.player.click_obj, "intelligence_report", 3)
        has("report", "intelligence_report", 1)

        -- ---- Straven's key [698..706] ----
        hideout_in("report")
        talk("straven.report", "straven", {
            "npc:How's your little mission going?",
            "player:I have the intelligence report!",
            "npc:Let's see it then.",
            "objbox:You show the report to Straven.",
            "npc:Very good... Very good... Okay, I'm satisfied. Welcome to the Phoenix Gang! I'm Straven, one of the gang leaders.",
            "player:Nice to meet you. I'm ",
            "npc:As a member of our gang, you now have access to our hideout and our weapons supply depot. The hideout is just through this door and the depot is two doors down from here. You'll need this key to get in.",
            "objbox:Straven hands you a key.",
            "npc:Once again, welcome to the Phoenix Gang!",
        })
        t.expect("quest.stage.joined", t.quest.expect_stage("joined"))
        t.check("straven.items", count("intelligence_report") == 0 and count("phoenixkey2") == 1,
            "report " .. tostring(count("intelligence_report")) .. ", key " .. tostring(count("phoenixkey2")))

        -- ---- The chest [719..762] ----
        gate("gangDoor", "phoenixdoor", 3247, 9779, 3247, 9780,
            function(tile) return tile.z <= 9779 end, "in the hideout, z <= 9779")
        door("hideoutDoor1", POOR, 3249, 9774, 3248, 9774, 3249, 9772)
        door("hideoutDoor2", POOR, 3238, 9767, 3238, 9768, 3238, 9766)
        t.exec("chest.press", t.player.click_loc, "phoenixshutchest", 1)
        t.exec("chest", t.chat.play, { "objbox:You open the chest and find half of a shield inside.", "end" })
        has("chest.half", "arravshield1", 1)
        t.ticks(3)
        t.exec("chestAgain.press", t.player.click_loc, "phoenixshutchest", 1)
        t.exec("chestAgain", t.chat.play, { "mesbox:You open the chest, but don't find anything of interest inside.", "end" })
        door("hideoutDoor2Out", POOR, 3238, 9767, 3238, 9767, 3238, 9769)
        door("hideoutDoor1Out", POOR, 3249, 9774, 3249, 9773, 3248, 9775)
        gate("gangDoorOut", "phoenixdoor", 3247, 9779, 3247, 9779,
            function(tile) return tile.z >= 9780 end, "in Straven's room, z >= 9780")
        hideout_out("leaveGang")

        curator_to_king("arravshield1", "arravcertificate_lft", "arravcertificate_rht", "Phoenix Gang", "Black Arm Gang", 1)
        t.expect("quest.stage.complete", t.quest.expect_stage("complete"))
        t.quest.expect_complete()
        t.finish(0)
    end,
}
