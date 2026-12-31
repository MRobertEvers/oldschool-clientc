-- Tribal Totem, every branch test/quests/totem.lua does not take: Kangai Mau's
-- other options and "No.", the crates before the quest, with a label in hand
-- and with a full pack, Horacio's other option, Cromperty's leaving line and
-- his lost signal, the stairs below Thieving 21, the empty chest, and the
-- journal's two unrecorded states. Pages: OSRS wiki Transcript:Tribal_Totem
-- and Transcript:Wizard_Cromperty, except those marked with a tick of RSProx
-- index 4458 (Garv, the silk merchant, Barnaby's Talk-to, the manhole).
return {
    id = "totem_branches",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel thieving 20",
        -- A guard dog in Handelmort's garden bites anyone up to combat 88 ([433]), which shuts Horacio's chat.
        "::setlevel attack 99",
        "::setlevel strength 99",
        "::setlevel defence 99",
        "::give coins 60",
        "::setvar varp_runemysteries 6",
        "::setvar varp_elenaquest 29",
    },

    run = function(t)
        local function stage(want, name)
            local r, v = t.var.server("varp_totemquest")
            t.check(name, r == "ok" and v == want, "varp_totemquest = " .. tostring(v) .. ", want " .. want)
        end
        local function held(name, item, want)
            local r, n = t.inv.count(item)
            n = r == "ok" and n or 0
            t.check(name, n == want, item .. " = " .. n .. ", want " .. want)
        end
        local function line(name, text)
            local r, d
            for _ = 1, 8 do
                r, d = t.msg.expect(text)
                if r == "ok" then break end
                t.ticks(1)
            end
            t.check(name, r == "ok", text .. " -> " .. tostring(r) .. " " .. tostring(d))
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function tile(name, x, z, level)
            local r, tt = t.world.tile()
            t.check(name, r == "ok" and tt.x == x and tt.z == z and tt.level == level,
                "at " .. tostring(tt and tt.x) .. "," .. tostring(tt and tt.z) .. "," .. tostring(tt and tt.level)
                    .. ", want " .. x .. "," .. z .. "," .. level)
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Tribal Totem")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got == table.concat(want, "/"), tostring(r) .. " " .. got)
        end
        local function go(where)
            t.cheat("::tele " .. where)
            t.ticks(6)
        end

        t.quest.bind({
            varp = "varp_totemquest",
            constants = { not_started = 0, started = 1, crate_marked = 2, crate_delivered = 3, teleported = 4, complete = 5 },
            row = "quest_tribaltotem",
            display = "Tribal Totem",
            points = 1,
        })
        t.ticks(3)

        -- Ardougne before the quest
        go("0_41_51_32_37") -- 2656,3301
        t.exec("silk.goto", t.player.goto_tile, 2657, 3301, 0)
        talk("silk", "silk_merchant_ardougne", { "npc:I buy silk. If you ever want to sell any silk, bring it here.", "end" }) -- [231]
        t.exec("depot.goto", t.player.goto_tile, 2649, 3271, 0)
        t.exec("horncrate.before", t.player.click_loc, "horncrate", 2)
        line("horncrate.before.line", "This crate is securely fastened shut.")
        held("horncrate.before.nolabel", "tribal_totem_label", 0)
        go("0_41_51_11_41") -- 2635,3305
        t.exec("horacio.goto", t.player.goto_tile, 2635, 3306, 0)
        t.exec("yardGate.in", t.player.pass_door, { closed = "metalgateclosedl", open = "metalgateopenl",
            at = { 2635, 3307, 0 }, near = { 2635, 3306 }, far = { 2635, 3308 } })
        local WHO = { "npc:It's a fine day to be out in the garden isn't it?",
            "options", "choose:So... who are you?", "player:So... who are you?",
            "npc:My name is Horacio Dobson. I'm the gardener to Lord Handelmort. Take a look around this beautiful garden, all of this is my handiwork." }
        local before = { table.unpack(WHO) }
        before[#before + 1] = "end"
        talk("horacio.before", "horacio", before)

        -- the manhole [1235..1243]: the player's own tile, 6400 down and up
        go("0_41_51_7_30") -- 2631,3294
        t.exec("manhole.goto", t.player.goto_tile, 2631, 3294, 0)
        t.exec("manhole.open", t.player.click_loc, "manholeclosed", 1)
        line("manhole.open.line", "You pull back the cover from over the manhole.")
        t.exec("manhole.down", t.player.climb, { loc = "manholeopen", op = 1, op_name = "Climb-down",
            at = { 2632, 3294, 0 }, src = { 2631, 3294 }, dest = { 2631, 9694, 0 }, slack = 0 })
        t.exec("manhole.up", t.player.climb, { loc = "ladder_from_cellar", op = 1, op_name = "Climb-up",
            at = { 2632, 9694, 0 }, src = { 2631, 9694 }, dest = { 2631, 3294, 0 }, slack = 0 })

        -- Barnaby's Talk-to [255..257]
        t.exec("barnaby.goto", t.player.goto_tile, 2678, 3275, 0)
        local ASKS = "npc:Hello there. Would you like to travel somewhere? I can take you to Rimmington or Brimhaven for 30 coins."
        talk("barnaby.no", "captain_barnaby", { ASKS, "options", "choose:I'm good thanks.", "player:I'm good thanks.", "end" })
        talk("barnaby.yes", "captain_barnaby", { ASKS, "options", "choose:I'd like to go to Brimhaven.",
            "player:I'd like to go to Brimhaven." })
        line("barnaby.paid", "You pay Captain Barnaby 30 coins.")
        line("barnaby.sails", "You board the ship and sail to Brimhaven.")
        t.ticks(3)
        tile("barnaby.deck", 2775, 3233, 1)

        -- Garv [159..164] and Kangai Mau
        go("0_43_49_21_50") -- 2773,3186
        talk("garv", "garv", { "npc:Hello. What do you want?", "options", "choose:Can I go in there?",
            "player:Can I go in there?", "npc:No. In there is private.", "end" })
        go("0_43_49_42_43") -- 2794,3179
        t.exec("kangai.goto", t.player.walk_to, 2794, 3182, 20)
        local HELLO = "npc:Hello. I Kangai Mau of the Rantuki tribe."
        local MISSION = {
            "npc:I need someone to go on a mission to the city of Ardougne. There you will find the house of Lord Handelmort. In his house he has our tribal totem.",
            "npc:We need it back.",
            "player:Why does he have it?",
            "npc:Lord Handelmort is an Ardougnese explorer which means he think he have the right to come to my tribal home, steal our stuff and put in his private museum.",
            "options" }
        local function pages(...)
            local out = {}
            for _, part in ipairs({ ... }) do
                for _, p in ipairs(type(part) == "table" and part or { part }) do out[#out + 1] = p end
            end
            return out
        end
        local NO = { "choose:No.", "player:Well good luck with that.", "npc:Let's hope I find some help soon.", "end" }
        talk("kangai.adventure.no", "kangai_mau", pages(HELLO, "options", "choose:I'm in search of adventure!",
            "player:I'm in search of adventure!", "npc:Adventure is something I may be able to give.", MISSION, NO))
        stage(0, "kangai.adventure.no.stage")
        talk("kangai.tribe.yes", "kangai_mau", pages(HELLO, "options", "choose:Who are the Rantuki tribe?",
            "player:Who are the Rantuki tribe?",
            "npc:A proud and noble tribe of Karamja. But now we are few, as men come from across sea, steal our land, and settle on our hunting grounds.",
            "player:And what are you doing in Brimhaven?",
            "npc:I looking for someone brave to go on important mission for me. Someone skilled in thievery and sneaking about. I am told I can find such people in Brimhaven.",
            "player:Tell me of this mission.", MISSION, "choose:Yes.", "player:Ok, I will get it back.",
            "npc:Best of luck with that adventurer.",
            "player:How can I find Handelmort's house? Ardougne is a big place...",
            "npc:I don't know Ardougne. You tell me.", "end"))
        stage(1, "kangai.tribe.yes.stage")

        -- the label: a second look while carrying one, then with a full pack
        go("0_41_51_25_7") -- 2649,3271
        t.exec("horncrate.take", t.player.click_loc, "horncrate", 2)
        t.exec("horncrate.take.box", t.chat.drain, {})
        held("horncrate.take.label", "tribal_totem_label", 1)
        t.exec("horncrate.again", t.player.click_loc, "horncrate", 2)
        t.exec("horncrate.again.box", t.chat.play, {
            "mesbox:You can see the gluey outline from where you peeled the address label off.", "end" })
        held("horncrate.again.label", "tribal_totem_label", 1)
        t.cheat("::clearinv")
        t.cheat("::give bones 28")
        t.ticks(2)
        t.exec("horncrate.full", t.player.click_loc, "horncrate", 2)
        t.exec("horncrate.full.box", t.chat.drain, {})
        held("horncrate.full.notHeld", "tribal_totem_label", 0)
        local r, d = t.world.obj_near("tribal_totem_label", 2)
        t.check("horncrate.full.onFloor", r == "ok", "obj_near -> " .. tostring(r) .. " " .. tostring(d and d.tile_x))
        t.cheat("::clearinv")

        -- Horacio's other option
        go("0_41_51_11_45") -- 2635,3309
        local help = { table.unpack(WHO) }
        for _, p in ipairs({ "options", "choose:Do you need any help?", "player:Do you need any help?",
            "npc:Trying to muscle in on my job eh? I'm more than happy to do this all by myself!", "end" }) do
            help[#help + 1] = p
        end
        talk("horacio.help", "horacio", help)

        -- Cromperty: leaving
        go("0_41_51_58_61") -- 2682,3325
        local WIZ = "ardounge_wizard"
        local CHAT = { "npc:Hello there. My name is Cromperty. I am a wizard, and an inventor.",
            "npc:My good friend Sedridor has told me about you.", "options" }
        talk("cromperty.leave", WIZ, pages(CHAT, "choose:Two jobs? That's got to be tough.",
            "player:Two jobs? That's got to be tough.", "npc:Not when you combine them it isn't! I invent MAGIC things!",
            "options", "choose:Well, I shall leave you to your inventing.",
            "player:Well, I shall leave you to your inventing.", "npc:Thanks for dropping by! Stop again anytime!", "end"))

        -- the stairs below Thieving 21: the line, and the trap still set; the journal at the door
        t.cheat("::setvar varp_totemquest 4")
        go("0_41_51_7_61") -- 2631,3325
        t.exec("stairs.low", t.player.click_loc, "totemtrapstairs", 2)
        line("stairs.low.line", "You don't find anything interesting.")
        local tr, traps = t.var.server("varp_torirs_handelmort_traps_disabled")
        t.check("stairs.low.stillSet", tr == "ok" and traps == 0, "traps = " .. tostring(traps))
        local DONE = { "I agreed to help Kangai Mau on Brimhaven recover the tribal",
            "totem stolen from his village by Lord Handelmort.",
            "I found a package due for delivery to Lord Handelmort at the",
            "G.P.D.T. depot, and swapped the label for the Wizard",
            "Cromperty's experimental teleport block.",
            "I got the G.P.D.T. men to deliver the teleport block to Lord",
            "Handelmort and teleported myself inside." }
        journal("journal.stage4.door", pages(DONE, "I need to find the combination for the security door."))
        t.cheat("::setvar varp_torirs_handelmort_traps_disabled 1")
        t.ticks(1)
        journal("journal.stage4.inside", pages(DONE, "I worked out the combination for the door.",
            "I should find the Tribal Totem and return it!"))

        -- the chest with a totem already in the pack, and shut again
        t.cheat("::give tribal_totem 1")
        go("1_41_51_14_59") -- 2638,3323
        t.exec("chest.open", t.player.click_loc, "totemshutchest", 1)
        t.ticks(3)
        t.exec("chest.empty", t.player.click_loc, "totemopenchest", 1)
        line("chest.empty.line", "The chest is empty.")
        held("chest.empty.oneTotem", "tribal_totem", 1)
        t.exec("chest.close", t.player.click_loc, "totemopenchest", 2)
        line("chest.close.line", "You close the chest.")

        -- after the quest Cromperty's block has no signal
        t.cheat("::setvar varp_totemquest 5")
        go("0_41_51_58_61")
        talk("cromperty.nosignal", WIZ, pages(CHAT, "choose:So what have you invented?", "player:So what have you invented?",
            "npc:Ah! My latest invention is my patent pending teleportation block! It emits a low level magical signal, that will allow me to locate it anywhere in the world, and teleport anything",
            "npc:directly to it! I hope to revolutionise the entire teleportation system! Don't you think I'm great? Uh, I mean it's great?",
            "options", "choose:Can I be teleported please?", "player:Can I be teleported please?",
            "npc:By all means! I'm afraid I can't give you any specifics as to where you will come out however. Presumably wherever the other block is located.",
            "options", "choose:Yes, that sounds good. Teleport me!", "player:Yes, that sounds good. Teleport me!",
            "npc:Okey dokey! Ready?", "npc:Hmmm.... that's odd... I can't seem to get a signal...",
            "player:Oh well, never mind.", "end"))
        t.finish(0)
    end,
}
