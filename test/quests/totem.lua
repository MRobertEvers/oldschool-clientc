-- Tribal Totem as RSProx index 4458 plays it (rev 241.1, world 495):
-- docs/rsprox-analysis/quests/tribal_totem.md. Bracketed ticks are the recording's.
--   [89..127]    the Ardougne tablet, Captain Barnaby's Brimhaven op, the gangplank
--   [175..216]   Kangai Mau: the start, "Bah, you no good.", the journal
--   [220..345]   the depot: an employee, both crates, the label on the wrong crate
--   [369..477]   the yard gate, Horacio twice, the locked front door
--   [589..736]   Cromperty before the delivery (into the depot), the label swapped
--   [749..805]   a second label, the employees, the journal
--   [849..879]   the guide book; [909..963] Cromperty: no, then yes
--   [967..1088]  the combination door, wrong three times, then K U R T; out by the front
--   [1145..1243] the trapped stairs and the sewer
--   [1275..1375] the stairs investigated, the chest, the way out
--   [1416..1502] Barnaby, the hand-in, the journal
-- Every other branch is test/quests/_totem_branches.lua.
return {
    id = "totem",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel thieving 37",             -- the recorder's
        "::setlevel hitpoints 29",            -- [0]; the fall takes 5
        -- A guard dog in Handelmort's garden bites anyone up to combat 88 ([433]), which shuts Horacio's chat.
        "::setlevel attack 99",
        "::setlevel strength 99",
        "::setlevel defence 99",
        "::give coins 60",                    -- Barnaby twice
        "::give poh_tablet_ardougneteleport 2", -- [89], [220]
        "::setvar varp_runemysteries 6",      -- the recorder had finished it: Cromperty's second page
        "::setvar varp_elenaquest 29",        -- and Plague City
    },

    run = function(t)
        local function stage(want, label)
            local r, v = t.var.server("varp_totemquest")
            t.check(label, r == "ok" and v == want, "varp_totemquest = " .. tostring(v) .. ", want " .. want)
        end
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or 0
        end
        local function held(name, item, want)
            t.check(name, count(item) == want, item .. " = " .. count(item) .. ", want " .. want)
        end
        local function at(name, x, z, level, slack)
            slack = slack or 0
            local last = "?"
            local r = t.await({
                level = function()
                    local tr, tt = t.world.tile()
                    last = tr == "ok" and (tt.x .. "," .. tt.z .. "," .. tt.level) or tostring(tr)
                    return tr == "ok" and tt.level == level and math.abs(tt.x - x) <= slack and math.abs(tt.z - z) <= slack
                end,
                note = name,
            }, 12)
            t.check(name, r == "ok", "at " .. last .. ", want " .. x .. "," .. z .. "," .. level .. " +-" .. slack)
        end
        -- the line is in the chat log, now or within a few ticks
        local function line(name, text)
            local r, d
            for _ = 1, 8 do
                r, d = t.msg.expect(text)
                if r == "ok" then break end
                t.ticks(1)
            end
            t.check(name, r == "ok", text .. " -> " .. tostring(r) .. " " .. tostring(d))
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Tribal Totem")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got == table.concat(want, "/"), tostring(r) .. " " .. got)
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function crate(name, loc, pages)
            t.exec(name .. ".investigate", t.player.click_loc, loc, 2)
            t.exec(name, t.chat.play, pages)
        end
        local function barnaby(name)
            t.exec(name .. ".goto", t.player.goto_tile, 2678, 3275, 0)
            local before = count("coins")
            t.exec(name .. ".op", t.player.talk_to, "captain_barnaby", 3)
            line(name .. ".paid", "You pay Captain Barnaby 30 coins.")
            at(name .. ".deck", 2775, 3233, 1)
            line(name .. ".sails", "You board the ship and sail to Brimhaven.")
            held(name .. ".fare", "coins", before - 30)
            t.ticks(3)
            t.exec(name .. ".gangplank", t.player.climb, { loc = "ardougneshipplank_off", op_name = "Cross",
                at = { 2774, 3234, 1 }, dest = { 2772, 3234, 0 }, slack = 0 })
        end
        local function restaurant(name)
            t.exec(name .. ".doorway", t.player.goto_tile, 2794, 3179, 0)
            t.exec(name .. ".in", t.player.walk_to, 2794, 3182, 20)
        end
        local function tablet(name)
            t.exec(name .. ".break", t.player.inv_op, "poh_tablet_ardougneteleport", 1)
            at(name .. ".landed", 2661, 3302, 0, 1)
        end

        t.quest.bind({
            varp = "varp_totemquest",
            constants = { not_started = 0, started = 1, crate_marked = 2, crate_delivered = 3, teleported = 4, complete = 5 },
            row = "quest_tribaltotem",
            display = "Tribal Totem",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        -- [89..127]
        t.ticklog.mark("leg.start")
        tablet("tablet1")
        barnaby("barnaby1")

        -- [175..216]
        restaurant("restaurant1")
        talk("kangai.start", "kangai_mau", {
            "npc:Hello. I Kangai Mau of the Rantuki tribe.",
            "options", "choose:And what are you doing in Brimhaven?",
            "player:And what are you doing in Brimhaven?",
            "npc:I looking for someone brave to go on important mission for me. Someone skilled in thievery and sneaking about. I am told I can find such people in Brimhaven.",
            "player:Tell me of this mission.",
            "npc:I need someone to go on a mission to the city of Ardougne. There you will find the house of Lord Handelmort. In his house he has our tribal totem.",
            "npc:We need it back.",
            "player:Why does he have it?",
            "npc:Lord Handelmort is an Ardougnese explorer which means he think he have the right to come to my tribal home, steal our stuff and put in his private museum.",
            "options", "choose:Yes.",
            "player:Ok, I will get it back.",
            "npc:Best of luck with that adventurer.",
            "player:How can I find Handelmort's house? Ardougne is a big place...",
            "npc:I don't know Ardougne. You tell me.",
            "end",
        })
        line("kangai.start.line", "You've started a new quest")
        t.expect("quest.stage.started", t.quest.expect_stage("started"))
        talk("kangai.nototem", "kangai_mau", {
            "npc:Have you got our totem back?",
            "player:No, it's not that easy.",
            "npc:Bah, you no good.",
            "end",
        })
        local AGREED = "I agreed to help Kangai Mau on Brimhaven recover the tribal"
        local STOLEN = "totem stolen from his village by Lord Handelmort."
        journal("journal.stage1", { AGREED, STOLEN,
            "I need to get into Lord Handelmort's Mansion in Ardougne." })

        -- [220..345]
        t.ticklog.mark("leg.depot")
        tablet("tablet2")
        t.exec("goto-depot", t.player.goto_tile, 2649, 3271, 0)
        talk("employee.welcome", "rpdt_employee", { "npc:Welcome to GPDT!", "player:Thank you very much.", "end" })
        t.exec("goto-crates", t.player.goto_tile, 2649, 3271, 0)
        local SAYS = "mesbox:There is a label on this crate. It says;"
        local CLERK = "mesbox:Senior Patents Clerk, Chamber of Invention, The Wizards' Tower, Misthalin. The crate is securely fastened shut and ready for delivery."
        local MANSION = "mesbox:To Lord Handelmort, Handelmort Mansion, Ardougne."
        crate("crate.clerk", "teleportcrate", { SAYS, CLERK, "end" })
        -- the label is in the pack while the box is still up [326]
        local function take_label(name)
            t.exec(name .. ".investigate", t.player.click_loc, "horncrate", 2)
            t.exec(name .. ".text", t.chat.expect_text, "You carefully peel it off and take it.")
            held(name .. ".onTheBox", "tribal_totem_label", 1)
            t.exec(name .. ".close", t.chat.play, { "mesbox:There is a label on this crate. It says:", "end" })
        end
        take_label("label1")
        t.player.use_on("tribal_totem_label", t.player.by_symbol("loc", "horncrate")) -- [335]
        line("label1.onHornCrate.line", "Nothing interesting happens.")

        -- [369..424]
        t.ticklog.mark("leg.mansionfront")
        t.exec("goto-yardGate", t.player.goto_tile, 2635, 3306, 0)
        t.exec("yardGate.in", t.player.pass_door, { closed = "metalgateclosedl", open = "metalgateopenl",
            at = { 2635, 3307, 0 }, near = { 2635, 3306 }, far = { 2635, 3308 } })
        local FINE = "npc:It's a fine day to be out in the garden isn't it?"
        talk("horacio.nice", "horacio", { FINE,
            "options", "choose:Yes, it's very nice.", "player:Yes, it's very nice.",
            "npc:Days like these make me glad to be alive!", "end" })
        talk("horacio.clue", "horacio", { FINE,
            "options", "choose:So... who are you?", "player:So... who are you?",
            "npc:My name is Horacio Dobson. I'm the gardener to Lord Handelmort. Take a look around this beautiful garden, all of this is my handiwork.",
            "options", "choose:So... do you garden round the back too?", "player:So... do you garden round the back too?",
            "npc:That I do!",
            "player:Doesn't all of the security around the house get in your way then?",
            "npc:Ah, I'm used to all that. I have my keys, the guard dogs know me, and I know the combination to the door lock. It's rather easy, it's his middle name.",
            "player:Whose middle name?",
            "npc:Hum. I probably shouldn't have said that. Forget I mentioned it.", "end" })
        t.exec("frontDoor.goto", t.player.walk_to, 2635, 3319, 30)
        t.exec("frontDoor.locked", t.player.click_loc, "tribaltotemdoor", 1)
        line("frontDoor.locked.line", "This door is securely locked.")
        t.exec("frontDoor.back", t.player.walk_to, 2635, 3308, 30)
        t.exec("yardGate.out", t.player.pass_door, { closed = "metalgateclosedl", open = "metalgateopenl",
            at = { 2635, 3307, 0 }, near = { 2635, 3308 }, far = { 2635, 3306 } })

        -- [589..699] every option but the leaving one, then into the depot: the crate is still there
        t.ticklog.mark("leg.cromperty1")
        local function cromperty_in(name)
            t.exec(name .. ".goto", t.player.goto_tile, 2677, 3324, 0)
            t.exec(name, t.player.pass_door, { closed = "castledoubledoorr", open = "opencastledoubledoorr",
                at = { 2678, 3324, 0 }, near = { 2677, 3324 }, far = { 2680, 3324 } })
        end
        local HELLO = "npc:Hello there. My name is Cromperty. I am a wizard, and an inventor."
        local SEDRIDOR = "npc:My good friend Sedridor has told me about you."
        local BLOCK = { "player:So what have you invented?",
            "npc:Ah! My latest invention is my patent pending teleportation block! It emits a low level magical signal, that will allow me to locate it anywhere in the world, and teleport anything",
            "npc:directly to it! I hope to revolutionise the entire teleportation system! Don't you think I'm great? Uh, I mean it's great?",
            "options" }
        local BLOCKS = { "player:So where is the other block?",
            "npc:Well... Hmm. I would guess somewhere between here and the Wizards' Tower in Misthalin. All I know is that it hasn't got there yet as the wizards there would have contacted me.",
            "npc:I'm using the GPDT for delivery. They assured me it would be delivered promptly.",
            "options" }
        local ASK = { "player:Can I be teleported please?",
            "npc:By all means! I'm afraid I can't give you any specifics as to where you will come out however. Presumably wherever the other block is located.",
            "options" }
        local GO = { "choose:Yes, that sounds good. Teleport me!", "player:Yes, that sounds good. Teleport me!", "npc:Okey dokey! Ready?" }
        local function pages(...)
            local out = {}
            for _, part in ipairs({ ... }) do
                if type(part) == "table" then
                    for _, p in ipairs(part) do out[#out + 1] = p end
                else
                    out[#out + 1] = part
                end
            end
            return out
        end
        local WIZ = "ardounge_wizard"
        local TWOJOBS = { "choose:Two jobs? That's got to be tough.", "player:Two jobs? That's got to be tough.",
            "npc:Not when you combine them it isn't! I invent MAGIC things!", "options" }
        cromperty_in("cromperty1.door")
        talk("cromperty.gpdt", WIZ, pages(HELLO, SEDRIDOR, "options", TWOJOBS, "choose:So what have you invented?", BLOCK,
            "choose:So where is the other block?", BLOCKS, "choose:Who are the GPDT?", "player:Who are the GPDT?",
            "npc:The Gielinor Parcel Delivery Team. They come very highly recommended. Their motto is: 'We aim to deliver your stuff at some point after you have paid us!'", "end"))
        talk("cromperty.clever", WIZ, pages(HELLO, SEDRIDOR, "options", "choose:So what have you invented?", BLOCK,
            "choose:Well done, that's very clever.", "player:Well done, that's very clever.",
            "npc:Yes it is isn't it? Forgive me for feeling a little smug, this is a major breakthrough in the field of teleportation!", "end"))
        talk("cromperty.depot", WIZ, pages(HELLO, SEDRIDOR, "options", TWOJOBS, "choose:So what have you invented?", BLOCK,
            "choose:So where is the other block?", BLOCKS, "choose:Can I be teleported please?", ASK, GO))
        at("cromperty.depot.landed", 2649, 3271, 0)
        stage(1, "cromperty.depot.stage")

        -- [728..736] the swap: nothing moves until the box's click
        t.ticklog.mark("leg.label")
        t.exec("label1.swap", t.player.use_on, "tribal_totem_label", t.player.by_symbol("loc", "teleportcrate"))
        t.exec("label1.swap.text", t.chat.expect_text, "You carefully place the delivery address label over the existing label, covering it completely.")
        stage(1, "label1.swap.stageOnTheBox")
        held("label1.swap.stillHeld", "tribal_totem_label", 1)
        t.exec("label1.swap.pages", t.chat.play, {
            "mesbox:You carefully place the delivery address label over the existing label, covering it completely.",
            "player:Now I just need someone to deliver it for me.", "end" })
        stage(2, "quest.stage.crate_marked")
        held("label1.swap.gone", "tribal_totem_label", 0)
        local PACKAGE = "I found a package due for delivery to Lord Handelmort at the"
        local DEPOT = "G.P.D.T. depot, and swapped the label for the Wizard"
        local BLOCKROW = "Cromperty's experimental teleport block."
        journal("journal.stage2", { AGREED, STOLEN, PACKAGE, DEPOT, BLOCKROW,
            "I should get the G.P.D.T. men to deliver the crate now." })
        crate("crate.mansion", "teleportcrate", { SAYS, MANSION, "end" })
        -- [756..770] a second label comes off, and will not go on
        take_label("label2")
        t.exec("label2.swap", t.player.use_on, "tribal_totem_label", t.player.by_symbol("loc", "teleportcrate"))
        line("label2.swap.line", "You have already replaced the delivery address label.")
        held("label2.stillHeld", "tribal_totem_label", 1)

        -- [771..805]
        talk("employee.interesting", "rpdt_employee", { "npc:Welcome to GPDT!",
            "options", "choose:Thank you, it's interesting in here.", "player:Thank you, it's interesting in here.",
            "npc:We're the premier delivery service in ALL of Gielinor!", "end" })
        stage(2, "employee.interesting.stage")
        talk("employee.deliver", "rpdt_employee", { "npc:Welcome to GPDT!",
            "options", "choose:So, when are you going to deliver this crate?", "player:So, when are you going to deliver this crate?",
            "npc:Well... I guess we could do it now...", "end" })
        stage(3, "quest.stage.crate_delivered")
        journal("journal.stage3", { AGREED, STOLEN, PACKAGE, DEPOT, BLOCKROW,
            "I got the G.P.D.T. men to deliver the teleport block.",
            "I should get Wizard Cromperty to teleport me inside now." })
        talk("employee.after", "rpdt_employee", { "npc:Welcome to GPDT!", "player:Thank you very much.", "end" })

        -- [849..879] the estate agent's guide book, which names Lord Francis Kurt Handelmort
        t.ticklog.mark("leg.book")
        t.exec("book.goto", t.player.goto_tile, 2639, 3295, 0)
        t.exec("book.take", t.player.click_obj, "ardougne_book", 3)
        t.exec("book.held", t.inv.await, "ardougne_book", 1, 12)
        t.exec("book.read", t.player.inv_op, "ardougne_book", 1)
        t.exec("book.pages", t.ui.read_book, 10)

        -- [909..963]
        t.ticklog.mark("leg.cromperty2")
        cromperty_in("cromperty2.door")
        talk("cromperty.no", WIZ, pages(HELLO, SEDRIDOR, "options", "choose:So what have you invented?", BLOCK,
            "choose:Can I be teleported please?", ASK, "choose:That sounds dangerous. Leave me here.",
            "player:That sounds dangerous. Leave me here.", "npc:As you wish.", "end"))
        local function into_mansion(name)
            talk(name, WIZ, pages(HELLO, SEDRIDOR, "options", "choose:So what have you invented?", BLOCK,
                "choose:Can I be teleported please?", ASK, GO))
            at(name .. ".landed", 2638, 3321, 0)
        end
        into_mansion("cromperty.mansion")
        stage(4, "quest.stage.teleported")
        crate("crate.inMansion", "teleportcrate", { SAYS, MANSION, "end" })

        -- [998..1074]
        t.ticklog.mark("leg.lock")
        local function hall_door(name)
            t.exec(name, t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { 2636, 3323, 0 }, near = { 2637, 3323 }, far = { 2635, 3323 } })
        end
        local wheels = { "a", "b", "c", "d" }
        -- the server's own wheel, 1..26 = A..Z; the letter is drawn by the client's script
        local function wheel(name, i, want)
            local r, v = t.var.server("varbit_totemquest_combodoor_code" .. i)
            t.check(name, r == "ok" and v == want, "wheel " .. i .. " = " .. tostring(v) .. ", want " .. want)
        end
        local function lock(name)
            t.exec(name, t.player.click_loc, "combodoor", 1)
            t.exec(name .. ".open", t.ui.await_open, "tribal_door")
            for i = 1, 4 do
                wheel(name .. "." .. wheels[i] .. "_isA", i, 1)
            end
        end
        local function press(com, n)
            local _, w = t.ui.widget("tribal_door:" .. com)
            for _ = 1, n or 1 do
                t.ui.invoke(w, 1)
                t.ticks(1)
            end
        end
        local function solved(want, name)
            local r, v = t.var.server("varp_torirs_handelmort_traps_disabled")
            t.check(name, r == "ok" and v % 2 == want, "traps = " .. tostring(v) .. ", want bit 0 = " .. want)
        end
        hall_door("hallDoor")
        lock("lock.close")
        press("close")
        solved(0, "lock.close.unsolved")
        lock("lock.wrong")
        press("tribalenter")
        line("lock.wrong.line", "This combination is incorrect.")
        solved(0, "lock.wrong.unsolved")
        lock("lock.wrongC")
        press("tribalc_right")
        wheel("lock.wrongC.isB", 3, 2)
        press("tribalenter")
        solved(0, "lock.wrongC.unsolved")
        lock("lock.kurt") -- the third wheel is back on A [1054]
        press("tribala_right", 10)
        press("tribalb_left", 6)
        press("tribalc_left", 9)
        press("tribald_left", 7)
        for i = 1, 4 do
            wheel("lock.kurt." .. wheels[i], i, string.byte("KURT", i) - 64)
        end
        press("tribalenter")
        line("lock.kurt.line", "The combination seems correct!")
        solved(1, "lock.kurt.solved")

        -- [1077..1088] through and back, then out at the front, which locks behind
        t.ticklog.mark("leg.doors")
        local function combo(name, x)
            t.exec(name, t.player.cross_gate, { loc = "combodoor", at = { 2634, 3323, 0 },
                near = { x == 2633 and 2634 or 2633, 3323 }, far_ok = function(tile) return tile.x == x end,
                far_desc = "x = " .. x })
            at(name .. ".crossed", x, 3323, 0)
            t.ticks(3)
        end
        combo("comboDoor.in", 2633)
        combo("comboDoor.out", 2634)
        t.exec("frontDoor.out", t.player.click_loc, "tribaltotemdoor", 1)
        at("frontDoor.out.crossed", 2635, 3321, 0)
        t.ticks(3)
        t.exec("frontDoor.relocked", t.player.click_loc, "tribaltotemdoor", 1)
        at("frontDoor.relocked.stillOut", 2635, 3321, 0)
        t.exec("frontDoor.leave", t.player.walk_to, 2635, 3308, 30)
        t.exec("yardGate.out2", t.player.pass_door, { closed = "metalgateclosedl", open = "metalgateopenl",
            at = { 2635, 3307, 0 }, near = { 2635, 3308 }, far = { 2635, 3306 } })

        -- [1145..1243]
        t.ticklog.mark("leg.trap")
        cromperty_in("cromperty3.door")
        into_mansion("cromperty.again")
        stage(4, "cromperty.again.stage")
        hall_door("hallDoor2")
        combo("comboDoor.in2", 2633)
        t.exec("trap.goto", t.player.walk_to, 2631, 3325, 20)
        local _, hp0 = t.skill.read("hitpoints")
        t.exec("trap.climb", t.player.click_loc, "totemtrapstairs", 1)
        line("trap.click", "As you climb the stairs you hear a click...")
        at("trap.fell", 2640, 9719, 0)
        line("trap.line", "You have fallen through a trap!")
        t.ticks(4)
        local _, hp1 = t.skill.read("hitpoints")
        local before, after = hp0 and (hp0.level or hp0.current), hp1 and (hp1.level or hp1.current)
        t.check("trap.hit", before and after and before - after == math.floor(before / 5),
            "hitpoints " .. tostring(before) .. " -> " .. tostring(after))
        t.exec("sewer.goto", t.player.goto_tile, 2631, 9694, 0)
        t.exec("sewer.ladder", t.player.climb, { loc = "ladder_from_cellar", op = 1, op_name = "Climb-up",
            at = { 2632, 9694, 0 }, src = { 2631, 9694 }, dest = { 2631, 3294, 0 }, slack = 0 })

        -- [1275..1375]
        t.ticklog.mark("leg.totem")
        cromperty_in("cromperty4.door")
        into_mansion("cromperty.third")
        hall_door("hallDoor3")
        combo("comboDoor.in3", 2633)
        t.exec("stairs.investigate", t.player.click_loc, "totemtrapstairs", 2)
        t.exec("stairs.investigate.pages", t.chat.play, {
            "mesbox:Your trained senses as a thief enable you to see that there is a trap in these stairs. You make a note of its location for future reference when using these stairs.",
            "end" })
        t.exec("stairs.climb", t.player.click_loc, "totemtrapstairs", 1)
        at("stairs.climb.landed", 2632, 3321, 1)
        line("stairs.climb.line", "You climb up the stairs.")
        local function upstairs_door(name, x, near_z, far_z)
            t.exec(name, t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { x, 3319, 1 }, near = { x, near_z }, far = { x, far_z } })
        end
        upstairs_door("landing.out", 2632, 3320, 3318)
        upstairs_door("chestRoom.in", 2638, 3318, 3320)
        t.exec("chest.goto", t.player.walk_to, 2638, 3323, 20)
        t.exec("chest.open", t.player.click_loc, "totemshutchest", 1)
        line("chest.open.line", "You open the chest.")
        t.ticks(3)
        t.exec("chest.search", t.player.click_loc, "totemopenchest", 1)
        t.exec("chest.search.pages", t.chat.play, { "objbox:Inside the chest you find the tribal totem.", "end" })
        held("chest.totem", "tribal_totem", 1)
        local MEN = "I got the G.P.D.T. men to deliver the teleport block to Lord"
        local INSIDE = "Handelmort and teleported myself inside."
        journal("journal.stage4.totem", { AGREED, STOLEN, PACKAGE, DEPOT, BLOCKROW, MEN, INSIDE,
            "I should take the tribal totem back to Kangai Mau in Brimhaven",
            "and claim my reward for helping his tribe." })
        upstairs_door("chestRoom.out", 2638, 3320, 3318)
        upstairs_door("landing.in", 2632, 3318, 3320)
        t.exec("stairs.goto", t.player.walk_to, 2632, 3321, 10)
        t.exec("stairs.down", t.player.click_loc, "stairstop", 1)
        at("stairs.down.landed", 2631, 3325, 0)
        t.exec("comboDoor.out2.goto", t.player.walk_to, 2633, 3323, 10)
        combo("comboDoor.out2", 2634)
        t.exec("frontDoor.out2", t.player.click_loc, "tribaltotemdoor", 1)
        at("frontDoor.out2.crossed", 2635, 3321, 0)
        t.exec("frontDoor.leave2", t.player.walk_to, 2635, 3308, 30)
        t.exec("yardGate.out3", t.player.pass_door, { closed = "metalgateclosedl", open = "metalgateopenl",
            at = { 2635, 3307, 0 }, near = { 2635, 3308 }, far = { 2635, 3306 } })

        -- [1416..1502]
        t.ticklog.mark("leg.reward")
        barnaby("barnaby2")
        restaurant("restaurant2")
        local _, snap = t.skill.snapshot()
        t.exec("kangai.totem.talk", t.player.talk_to, "kangai_mau", 1)
        t.exec("kangai.totem", t.chat.play, {
            "npc:Have you got our totem back?",
            "player:Yes I have.",
            "npc:You have??? Many thanks brave adventurer! Here, have some freshly cooked Karamjan fish, caught specially by my tribe.",
            "mesbox:You hand over the Tribal Totem.",
        })
        t.ticks(2)
        held("reward.totem_gone", "tribal_totem", 0)
        held("reward.swordfish", "swordfish", 5)
        t.exec("reward.thieving_xp", t.skill.expect_gain, "thieving", 1775, snap)
        stage(5, "quest.stage.complete")
        t.quest.expect_complete()
        talk("kangai.after", "kangai_mau", { "npc:Many greetings esteemed thief.", "player:Hey.", "end" })
        journal("journal.complete", { AGREED, STOLEN, PACKAGE, DEPOT, BLOCKROW, MEN, INSIDE,
            "After bypassing the traps and security inside the mansion I",
            "was able to reclaim the totem, and take it back to Kangai Mau,",
            "who rewarded me for all of my help.", "", "QUEST COMPLETE!" })
        t.finish(0)
    end,
}
