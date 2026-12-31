-- Hazeel Cult, in the order RSProx index 4410 plays it: the start, the cave, Clivet's
-- questions and the refusal, the raft tried with valve 3 alone, with 1-3, with 1-4 and
-- with all five, Alomone, the chest, the hand-in, the cupboard and the arrest. Then the
-- quest again from a reset, on the cult's side (the wiki's walkthrough).
-- The write-up is docs/rsprox-analysis/quests/hazeel_cult.md; the other talks and the
-- refusals are test/quests/_hazeelcult_branches.lua.
return {
    id = "hazeelcult",
    fixture = "fresh_lumbridge.ini",
    max_frames = 240000,
    -- Combat 9: below the quest's recommended 10, so its warning box comes up.
    setup = { "::clearinv", "::setlevel attack 10", "::setlevel strength 10",
        "::give steel_scimitar 1", "::give shark 10" },
    run = function(t)
        t.quest.bind({ varp = "varp_hazeelcultquest", constants = { not_started = 0, started = 2, spoken_clivet = 3, clivet_decision = 4,
            poured_poison = 5, finished_side_task = 6, given_armour_or_scroll = 7, complete = 9 }, display = "Hazeel Cult", points = 1 })
        t.ticklog.start()

        -- The house. Its rooms on the ground floor: the hall (2568..2569, 3271..3272) behind the front door,
        -- Ceril's to the west, the stairs and the kitchen ladder to the east. The staircase is worked from the hall.
        local FRONT = { closed = "poshdoor", open = "poshdooropen", at = { 2569, 3273, 0 } }
        local WEST = { closed = "poshdoor_reverse", open = "poshdooropen_reverse", at = { 2567, 3271, 0 } }
        local EAST = { closed = "poshdoor_reverse", open = "poshdooropen_reverse", at = { 2570, 3271, 0 } }
        local UPDOOR = { closed = "poshdoor", open = "poshdooropen", at = { 2572, 3268, 1 } }
        local function door(name, base, near, far)
            t.exec(name, t.player.pass_door, { closed = base.closed, open = base.open, at = base.at, near = near, far = far })
        end
        local function room()
            local _, tile = t.world.tile()
            assert(tile and tile.level == 0, "house room read needs the ground floor")
            if tile.z >= 3273 then return "out" end
            if tile.z == 3272 or (tile.z == 3271 and tile.x >= 2568 and tile.x <= 2569) then return "hall" end
            if tile.x <= 2567 then return "west" end
            return "east"
        end
        local function go_room(tag, want)
            local here = room()
            if here == want then return end
            if here == "west" then door(tag .. ".westDoorOut", WEST, { 2567, 3271 }, { 2568, 3271 }); here = "hall"
            elseif here == "east" then door(tag .. ".eastDoorOut", EAST, { 2570, 3271 }, { 2569, 3271 }); here = "hall"
            elseif here == "out" then door(tag .. ".frontDoorIn", FRONT, { 2569, 3274 }, { 2569, 3272 }); here = "hall" end
            if here == want then return end
            if want == "out" then door(tag .. ".frontDoorOut", FRONT, { 2569, 3272 }, { 2569, 3274 })
            elseif want == "west" then door(tag .. ".westDoorIn", WEST, { 2568, 3271 }, { 2567, 3271 })
            elseif want == "east" then door(tag .. ".eastDoorIn", EAST, { 2569, 3271 }, { 2570, 3271 }) end
        end
        local function enter_house(tag, want)
            t.exec(tag .. ".goto-front", t.player.goto_tile, 2569, 3275, 0)
            go_room(tag, want or "west")
        end
        local function stage(name, tag) t.expect("quest.stage." .. name .. (tag or ""), t.quest.expect_stage(name)) end
        local function bit(name, want) t.expect(name .. "=" .. want, t.var.await_server("varbit_" .. name, want, 5)) end
        local function at(name, x, z, level)
            local r, tile = t.world.tile()
            t.check(name, r == "ok" and tile and tile.x == x and tile.z == z and (level == nil or tile.level == level),
                "tile " .. tostring(tile and tile.x) .. "," .. tostring(tile and tile.z) .. "," .. tostring(tile and tile.level))
        end
        -- chat.play, with "options:A|B" also reading the menu's rows, all of them and in order.
        local function play(name, pages)
            local part, menus = {}, 0
            for _, page in ipairs(pages) do
                local want = page:match("^options:(.*)$")
                part[#part + 1] = want and "options" or page
                if want then
                    menus = menus + 1
                    t.exec(name .. ".to-menu" .. menus, t.chat.play, part)
                    local r, rows = t.chat.options()
                    local got = {}
                    for i, row in ipairs(r == "ok" and rows or {}) do got[i] = type(row) == "table" and (row.text or row.label) or tostring(row) end
                    t.check(name .. ".menu" .. menus, table.concat(got, "|") == want, tostring(r) .. " " .. table.concat(got, "|"))
                    part = {}
                end
            end
            t.exec(name, t.chat.play, part)
        end
        local function talk(name, sym, pages)
            t.exec(name .. ".talk", t.player.talk_to, sym, 1)
            play(name, pages)
        end
        local function cave_in(tag)
            t.exec(tag .. ".goto-cave", t.player.goto_tile, 2587, 3238, 0)
            t.exec(tag .. ".cave", t.player.click_loc, "hazeelcultcave", 1)
            t.ticks(4)
            at(tag .. ".cave.landing", 2570, 9682)
        end
        local function cave_out(tag)
            t.exec(tag .. ".stairs", t.player.click_loc, "hazeelcultstairs", 1)
            t.ticks(4)
            at(tag .. ".stairs.landing", 2587, 3237)
        end
        local VALVE_AT = { { 2562, 3248 }, { 2572, 3262 }, { 2584, 3245 }, { 2597, 3262 }, { 2611, 3243 } }
        local function valve(tag, n, from, to)
            t.exec(tag .. ".goto-valve" .. n, t.player.goto_tile, VALVE_AT[n][1], VALVE_AT[n][2], 0)
            t.exec(tag .. ".valve" .. n, t.player.click_loc, "sewervalve" .. n, 1)
            play(tag .. ".valve" .. n .. ".dialog", { "options:Turn it to the " .. to .. ".|Do nothing.",
                "choose:Turn it to the " .. to .. ".",
                "mesbox:You turn the valve to the " .. to .. ". Beneath your feet you hear the sudden sound of rushing water.", "end" })
        end
        -- A ride: the line with nothing to click, black, the far end, the line again with its continue.
        local function ride(tag, line, x, z)
            t.exec(tag .. ".board", t.player.click_loc, "hazeelsewerraft", 1)
            t.ticks(6)
            play(tag .. ".line", { "mesbox:" .. line, "end" })
            at(tag .. ".landing", x, z)
        end
        local function island(which)
            return "The raft washes up the sewer and stops at the " .. which .. " island. You'll need to find the right combination of the five sewer valves above if you want to go further."
        end
        local HIDEOUT = "The raft washes up the sewer until it reaches the end of the passage."
        local BACK = "The raft flows back to the cave entrance."
        local START = { "player:Hello there.", "npc:Blooming, thieving cultists! Why don't they leave me alone? String them all up, that's what I say!",
            "options:What's wrong?|You probably deserve it.|You seem uptight. I'll leave you alone.", "choose:What's wrong?", "player:What's wrong?",
            "npc:It's those blooming cultists from the south! They keep breaking into my house!", "player:Have they taken much?",
            "npc:Well... no. They stole a suit of armour when they first broke in months ago, but they've been back four more times since then and taken nothing.",
            "player:I see. And you are?", "npc:You don't know me? Why, I am Sir Ceril Carnillean!", "player:Well I'm",
            "npc:Interesting... I suppose the authorities haven't been much help so far.",
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 10.",
            "options:Yes.|No.", "choose:Yes.", "player:Yes, of course, I'd be happy to help.", "npc:That's very noble of you!",
            "npc:Now, I caught a glimpse of the thieves leaving", "npc:What I do know is that they belong to some sort of cult.",
            "player:How do you know that?", "npc:My old butler, Higson, once followed them there.", "player:That's awful!",
            "npc:No, it's okay. Jones, a replacement from the Servants' Guild", "player:Right... I'll see if I can find this cave.", "end" }
        local CLIVET = { "player:Hello there. Who are you?", "npc:You can call me Clivet. What do you want, adventurer?",
            "player:Do you know the Carnilleans?", "npc:Carnilleans? Don't think I've ever heard of them.",
            "player:Look, I know you're lying. I know all about your cult.", "npc:Is that so? In that case, I'd say you'd be wise to leave now.",
            "player:Unfortunately, I have a job to do. I'm not leaving until it's done.", "npc:Ah, I see. That two-faced snob has made you fall for his propaganda, eh?",
            "player:What's that supposed to mean?", "npc:The Carnillean home does not belong to them.", "npc:Many years ago, the Carnilleans led a rebellion",
            "npc:The following morning, the Carnillean forefathers", "player:Right... And what happened to this Hazeel?",
            "npc:The foolish Carnilleans believed him dead.", "npc:As they stormed his home, Lord Hazeel made preparations",
            "player:What makes you think I care about the politics and histories of Ardougne?", "npc:I could kill you right now and be done with it",
            "npc:Help us bring about the return of Lord Hazeel", "player:Hmm..." }
        local function clivet_pages(tail)
            local out = {}
            for _, p in ipairs(CLIVET) do out[#out + 1] = p end
            for _, p in ipairs(tail) do out[#out + 1] = p end
            return out
        end

        t.ticks(3)
        stage("not_started")
        -- The members' gate is the only way on foot from the Lumbridge fixture.
        t.exec("goto-memberGate", t.player.goto_tile, 2933, 3318, 0)
        t.exec("startQuest.memberGate", t.player.cross_gate, { loc = "membergater", at = { 2933, 3320, 0 },
            near = { 2933, 3318 }, far_ok = function(tile) return tile.z >= 3320 and math.abs(tile.x - 2933) <= 2 end,
            far_desc = "north of the members' gate, z >= 3320", far = { 2933, 3322 } })

        -- ---------------------------------------------- [273..315] the start
        t.ticklog.mark("leg.start")
        enter_house("startQuest")
        talk("ceril.start", "sir_ceril_carnillean", START)
        stage("started")
        go_room("caveTrip1", "out")

        -- ---------------------------------------------- [417..508] Clivet
        t.ticklog.mark("leg.clivet")
        cave_in("caveTrip1")
        talk("clivet", "clivet_hazeel_cultist", clivet_pages({
            "options:Before I decide, I have some questions for you.|Alright, I've made my decision.|I need some time to think on this.",
            "choose:Before I decide, I have some questions for you.", "player:Before I decide, I have some questions for you.", "npc:Very well.",
            "options:Tell me more about Hazeel.|Why did the Carnilleans rebel against Hazeel?|Why do you keep breaking into the Carnillean Mansion?|What can you tell me about the Mahjarrat?|Actually, I have no questions.",
            "choose:Tell me more about Hazeel.", "player:Tell me more about Hazeel.", "npc:Lord Hazeel is one of the great Mahjarrat", "player:But he survived?", "npc:Of course! The Mahjarrat know magic",
            "options:Why did the Carnilleans rebel against Hazeel?|Why do you keep breaking into the Carnillean Mansion?|What can you tell me about the Mahjarrat?|I have no more questions.",
            "choose:Why did the Carnilleans rebel against Hazeel?", "player:Why did the Carnilleans rebel against Hazeel?", "npc:The Carnilleans served the pathetic Saradomin.", "player:Saradominist propaganda?", "npc:Yes! Something even more prevalent today.",
            "options:Tell me more about Hazeel.|Why do you keep breaking into the Carnillean Mansion?|What can you tell me about the Mahjarrat?|I have no more questions.",
            "choose:Why do you keep breaking into the Carnillean Mansion?", "player:Why do you keep breaking into the Carnillean Mansion?", "npc:There is something we need inside.",
            "options:Tell me more about Hazeel.|Why did the Carnilleans rebel against Hazeel?|What can you tell me about the Mahjarrat?|I have no more questions.",
            "choose:What can you tell me about the Mahjarrat?", "player:What can you tell me about the Mahjarrat?", "npc:Surely you have heard of the Mahjarrat?", "player:And Hazeel is one of them?", "npc:More than that!", "player:I see.",
            "options:Tell me more about Hazeel.|Why did the Carnilleans rebel against Hazeel?|Why do you keep breaking into the Carnillean Mansion?|I have no more questions.",
            "choose:I have no more questions.", "player:I have no more questions.", "npc:Then we have nothing more to discuss until you've made your choice.",
            "options:Alright, I've made my decision.|I need some time to think on this.", "choose:Alright, I've made my decision.", "player:Alright, I've made my decision.", "npc:And?",
            "options:I'll help you.|I won't help you.|Actually, I need more time to think on this.", "choose:I won't help you.", "player:I won't help you.",
            "npc:Then you are a fool. Go back to your small-minded little life.", "player:You know I'm going to stop you, right?", "npc:You'll try, but you'll never find us." }))
        t.ticks(6)
        play("clivet.gone.line", { "mesbox:Clivet jumps onto the nearby raft and pushes off into the sewer system.", "end" })
        stage("clivet_decision")
        bit("hazeelcult_clivet_location", 1)
        t.check("clivet.gone", t.npc.nearest("clivet_hazeel_cultist_vis", 8) ~= "ok", "no Clivet by the raft")

        -- ---------------------------------------------- [516..806] the valves and the raft
        t.ticklog.mark("leg.raft")
        t.exec("raft.none.board", t.player.click_loc, "hazeelsewerraft", 1)
        play("raft.none", { "mesbox:The current is flowing against the raft. It won't move.", "end" })
        cave_out("caveTrip1")
        valve("trip2", 3, "right", "left")
        cave_in("caveTrip2")
        t.exec("raft.three_only.board", t.player.click_loc, "hazeelsewerraft", 1)
        play("raft.three_only", { "mesbox:The current is flowing against the raft. It won't move.", "end" })
        cave_out("caveTrip2")
        valve("trip3", 1, "left", "right")
        valve("trip3", 2, "left", "right")
        do
            local r, j = t.ui.journal_open("Hazeel Cult")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local want = { "I spoke to Ceril Carnillean at his home in southern East", "Ardougne. He told me that a group of Cultists broke into his",
                "home and stole some Armour. He asked me to find the Cultists", "and recover the Stolen Armour.",
                "I found the entrance to the Cultist Hideout in some Sewers", "south of East Ardougne, near the Clock Tower. There, I",
                "encountered a Cultist named Clivet, but he escaped deeper", "into the Sewers when I confronted him. I'll need to find a way", "to follow him." }
            t.check("journal.635", table.concat(lines, "/") == table.concat(want, "/"), tostring(r) .. " " .. table.concat(lines, "/"))
        end
        cave_in("caveTrip3")
        ride("raft.third", island("third"), 2599, 9712)
        ride("raft.third.back", BACK, 2567, 9680)
        cave_out("caveTrip3")
        valve("trip4", 4, "left", "right")
        cave_in("caveTrip4")
        ride("raft.fourth", island("fourth"), 2616, 9725)
        ride("raft.fourth.back", BACK, 2567, 9680)
        cave_out("caveTrip4")
        valve("trip5", 5, "left", "right")
        t.expect("valves.all", t.var.await_server("varp_torirs_hazeelcult_valves", 31, 5))
        cave_in("caveTrip5")
        ride("raft.hideout", HIDEOUT, 2606, 9692)

        -- ---------------------------------------------- [810..914] the hideout
        t.ticklog.mark("leg.hideout")
        talk("cultist", "hazeel_cultist", { "player:Hello.", "npc:You shouldn't be here. Leave now, before someone makes you.", "end" })
        talk("cultist2", "hazeel_cultist_2", { "player:Hello.", "npc:You shouldn't be here. Leave now, before someone makes you.", "end" })
        talk("clivet.hideout", "clivet_hazeel_cultist_hideout", { "npc:You! How did you get here? Leave at once, before we're forced to make you!", "end" })
        t.exec("goto-chest", t.player.goto_tile, 2609, 9674, 0)
        t.exec("chest.guarded.search", t.player.click_loc, "hazeel_chest_closed", 1)
        play("chest.guarded", { "npc:Get away from that chest!", "end" })
        t.exec("equip.weapon", t.player.equip, "steel_scimitar")
        t.ticklog.mark("leg.alomone")
        talk("alomone", "alomone_hazeel_cultist", { "npc:How did you get in here?",
            "player:I've come for the Carnillean family armour. Hand it over, or face the consequences.",
            "npc:I thought I made it clear to Jones that you could not be allowed to interfere with our mission. The incompetent fool must be going soft.",
            "player:So the butler's part of your little cult? Why is it always the butler? I should have known...",
            "npc:Well you won't live long enough to tell anyone! Die!", "end" })
        bit("hazeelcult_alomone_met", 1)
        bit("hazeelcult_alomone_vis", 1)
        local eat = { item = "shark", below = 5 }
        t.exec("alomone.attack", t.player.attack, "alomone_hazeel_cultist", 2, 15, { eat = eat })
        t.exec("alomone.dead", t.npc.await_dead_engaged, 240, 6, { eat = eat })
        t.ticks(4)
        stage("finished_side_task")
        bit("hazeelcult_alomone_vis", 2)
        t.exec("chest.search", t.player.click_loc, "hazeel_chest_closed", 1)
        play("chest.armour", { "objbox:You find some armour in the chest.", "end" })
        t.exec("armour.received", t.inv.await, "carnillean_armour", 1, 6)
        bit("hazeelcult_found_armour", 1)
        -- Alomone is a map spawn, back after 50 ticks, and the cult's side below needs him. Waited out
        -- here: a dead spawn whose npc slot is taken before it is due never returns (npc_spawn in
        -- torirs_server_world.c skips the respawn check), and leaving the hideout takes it.
        t.ticks(50)
        ride("raft.return", BACK, 2567, 9680)
        cave_out("caveTrip5")

        -- ---------------------------------------------- [999..1044] the hand-in
        t.ticklog.mark("leg.handin")
        enter_house("armour")
        talk("ceril.armour", "sir_ceril_carnillean", { "npc:You're back. Have you had any luck yet?", "player:Look! I've recovered your armour!",
            "npc:Well done! I must say I am very impressed! Come on, hand it over.", "objbox:You give the armour to Ceril.",
            "npc:Before we send you on your way with your payment", "player:I'd rather not if it's all the same to you. Apparently Jones is in league with the cultists.",
            "npc:What? Right! You! We're going to blooming well sort this out right now, once and for all!", "npc:Jones! This commoner says you had something to do with the cultists",
            "npc:Nothing to do with me, sir. I am, as you know, a loyal servant.", "npc:Humph. Quite right too.", "npc:Right, I have made a decision.",
            "npc:Now take this and leave! And don't darken my doorstep again!", "npc:Don't worry, sir, he won't be bothering us any more.",
            "mesbox:Jones smirks at you. You are going to need more than words to prove his treachery.", "end" })
        bit("hazeelcult_given_armour", 1)
        stage("given_armour_or_scroll")
        t.exec("coins.5", t.inv.await, "coins", 5, 2)
        t.ticks(2)
        t.expect("scroll.kind_of", t.ui.expect_text("questscroll:quest_title", "You have... kind of... completed Hazeel Cult!", 5))
        local _, close = t.ui.widget("questscroll:close_button")
        t.check("scroll.kind_of.close", t.ui.invoke(close, 1) == "ok", "questscroll:close_button " .. tostring(close))
        t.ticks(2)
        talk("jones.after", "butler_jones_hazeel_cultist", { "npc:I believe you've been asked to leave, adventurer.", "player:You won't get away with this, Jones! I know who you really are!",
            "npc:That's quite enough of that. All of us here are starting to tire of your theatrics.", "player:This isn't over! I will find proof!", "end" })
        talk("ceril.after", "sir_ceril_carnillean", { "player:Hey! You owe me money.", "npc:I owe you nothing you scoundrel! Now get out or I'll have Jones throw you out!", "end" })

        -- ---------------------------------------------- [1049..1100] the arrest
        t.ticklog.mark("leg.arrest")
        go_room("arrest", "hall")
        t.exec("arrest.stairs", t.player.climb, { loc = "carnillean_stairs", op = 1, op_name = "Climb-up",
            at = { 2568, 3268, 0 }, src = { 2569, 3271 }, dest = { 2569, 3267, 1 } })
        t.ticks(2)
        door("arrest.bedroomDoor", UPDOOR, { 2571, 3268 }, { 2573, 3268 })
        local _, snap = t.skill.snapshot()
        t.exec("cupboard.open", t.player.click_loc, "hazeelcbshut", 1)
        t.ticks(3)
        t.exec("cupboard.search", t.player.click_loc, "hazeelcbopen", 1)
        local since = t.cutscene.mark()
        play("cupboard.found", { "objbox:You search the cupboard and find a bottle of poison along with a mysterious amulet.",
            "player:And what do we have here...", "player:Ceril!" })
        t.ticks(14)
        play("arrest.pages", { "npc:What do you want now you scoundrel?", "player:Take a look at what I've found.", "npc:What's this... Poison?", "npc:Jones?",
            "npc:Just for killing rats, sir.", "npc:Right... but this amulet... I recognise this! Those cultists wore amulets like this!",
            "npc:Jones! We trusted you! We took you into our home!", "npc:You senile old fool... it was all too easy!", "npc:Guard!" })
        t.ticks(3)
        play("arrest.guard", { "npc:This man is one of those cultists! Take him away!", "npc:Don't think this is over, Ceril!" })
        t.exec("arrest.cutscene", t.cutscene.await, "arrest", { since = since, quiet = 60, expect = {
            { op = "moveto", height = 1400 }, { op = "lookat", height = 100 }, { op = "reset" } } })
        bit("hazeelcult_jones_cutscene", 1)
        bit("hazeelcult_jones_location", 1)
        t.ticks(7)
        at("arrest.return", 2566, 3269, 0)
        t.check("jones.gone", t.npc.nearest("butler_jones_hazeel_cultist_op", 8) ~= "ok", "no Jones in the house")
        play("ceril.indebted", { "npc:Well... It looks like I am indebted to you!", "player:No problem. We all make mistakes.",
            "npc:But if it weren't for you... my whole family... we could have been...", "npc:I apologise for my harshness before.", "player:Thank you.",
            "npc:No, no, thank you! Feel free to stop by anytime, adventurer!" })
        t.ticks(3)
        stage("complete")
        t.quest.expect_complete()
        t.exec("coins.2005", t.inv.await, "coins", 2005, 4)
        t.expect("thieving.xp", t.skill.expect_gain("thieving", 1500, snap))

        -- ============================================== the cult's side
        -- The reset cheat only rewinds the varps of the quest finished above; every step is driven.
        t.ticklog.mark("leg.cult")
        t.check("h.reset", t.cheat("::hazeelcultreset") == "ok", "::hazeelcultreset after the Carnillean side")
        t.ticks(3)
        stage("not_started", ".cult")
        go_room("h.start", "west")
        talk("h.ceril.start", "sir_ceril_carnillean", START)
        stage("started", ".cult")
        go_room("h.trip1", "out")
        cave_in("h.trip1")
        talk("h.clivet", "clivet_hazeel_cultist", clivet_pages({ "options", "choose:Alright, I've made my decision.", "player:Alright, I've made my decision.", "npc:And?",
            "options", "choose:I'll help you.", "player:I'll help you.", "npc:Good. Now, we are not the monsters", "player:Meaning?", "npc:You must prove your loyalty to our cause",
            "options:Alright, how do I do it?|I need some time to think on this.", "choose:Alright, how do I do it?", "player:Alright, how do I do it?", "npc:I can already tell I was right about you.",
            "npc:Here, take this poison", "objbox:Clivet gives you some poison.", "end" }))
        stage("clivet_decision", ".cult")
        bit("hazeelcult_clivet_location", 0)
        t.exec("h.raft.refused.board", t.player.click_loc, "hazeelsewerraft", 1)
        play("h.raft.refused", { "npc:Hey! I don't remember saying you could use that raft!", "end" })
        cave_out("h.trip1")
        enter_house("h.poison", "east")
        t.exec("h.ladder.down", t.player.climb, { loc = "carnillean_ladder_down", op = 1, op_name = "Climb-down",
            at = { 2570, 3267, 0 }, src = { 2570, 3268 }, dest = { 2544, 9695, 0 } })
        t.ticks(2)
        t.exec("h.range.inspect", t.player.click_loc, "carnilleanrange", 1)
        play("h.range.poison", { "mesbox:A pot of soup is bubbling away on the range.", "options:Yes.|No.", "choose:Yes.",
            "objbox:You pour the poison into the pot and it dissolves into the soup.", "end" })
        stage("poured_poison", ".cult")
        bit("carnillean_dog_vis", 1)
        t.exec("h.ladder.up", t.player.climb, { loc = "carnillean_ladder_up", op = 1, op_name = "Climb-up",
            at = { 2544, 9694, 0 }, src = { 2544, 9695 }, dest = { 2570, 3268, 0 } })
        t.ticks(2)
        go_room("h.trip2", "out")
        cave_in("h.trip2")
        talk("h.clivet.mark", "clivet_hazeel_cultist", { "player:I poisoned the food as requested, but it didn't quite go to plan.", "npc:Yes, we heard all about it", "player:So what now?",
            "npc:I would like you to meet with our leader, Alomone.", "npc:However, be warned that reaching the hideout is impossible", "player:But how will I know how to set the valves?",
            "npc:For that, you'll need this.", "objbox:Clivet gives you an amulet.", "npc:Going from left to right, turn each of the five sewer valves above", "end" })
        bit("hazeelcult_given_amulet", 1)
        cave_out("h.trip2")
        valve("h", 1, "left", "right")
        valve("h", 2, "left", "right")
        valve("h", 3, "right", "left")
        valve("h", 4, "left", "right")
        valve("h", 5, "left", "right")
        cave_in("h.trip3")
        ride("h.raft.hideout", HIDEOUT, 2606, 9692)
        t.exec("h.goto-alomone", t.player.goto_tile, 2607, 9678, 0)
        talk("h.alomone", "alomone_hazeel_cultist", { "player:Hello there.", "npc:Well, well, well... we have a new recruit.", "player:That's right.", "npc:Well if all goes well",
            "npc:Up to now, our attempts", "player:So you want me to find this scroll?", "npc:That is correct.", "player:You do?", "npc:Indeed. Their Butler Jones", "npc:Now, go with haste.", "end" })
        stage("finished_side_task", ".cult")
        bit("carnillean_dog_vis", 2)
        ride("h.raft.return", BACK, 2567, 9680)
        cave_out("h.trip3")
        enter_house("h.scroll", "east")
        t.exec("h.scroll.ladder.down", t.player.climb, { loc = "carnillean_ladder_down", op = 1, op_name = "Climb-down",
            at = { 2570, 3267, 0 }, src = { 2570, 3268 }, dest = { 2544, 9695, 0 } })
        t.ticks(2)
        t.exec("h.crate", t.player.click_loc, "carnilleancrate", 1)
        play("h.crate.key", { "objbox:You search the crate and find an old key hidden at the bottom.", "end" })
        t.exec("h.scroll.ladder.up", t.player.climb, { loc = "carnillean_ladder_up", op = 1, op_name = "Climb-up",
            at = { 2544, 9694, 0 }, src = { 2544, 9695 }, dest = { 2570, 3268, 0 } })
        t.ticks(2)
        go_room("h.scroll", "hall")
        t.exec("h.scroll.stairs", t.player.climb, { loc = "carnillean_stairs", op = 1, op_name = "Climb-up",
            at = { 2568, 3268, 0 }, src = { 2569, 3271 }, dest = { 2569, 3267, 1 } })
        t.ticks(2)
        door("h.scroll.bedroomDoor", UPDOOR, { 2571, 3268 }, { 2572, 3268 })
        t.exec("h.wall.knock", t.player.click_loc, "carnilleanbookcase_knock", 1)
        play("h.wall.push", { "mesbox:You knock on the wall. It sounds like there's a hollow space on the other side.", "options:Yes.|No.", "choose:Yes.", "end" })
        t.ticks(2)
        at("h.wall.through", 2572, 3271, 1)
        t.exec("h.ladder.f2", t.player.climb, { loc = "ladder", op = 1, op_name = "Climb-up",
            at = { 2573, 3271, 1 }, src = { 2572, 3271 }, dest = { 2572, 3271, 2 } })
        t.ticks(2)
        t.exec("h.chest", t.player.click_loc, "carnilleanshutchest", 1)
        play("h.chest.scroll", { "objbox:You unlock the chest and find a scroll inside.", "end" })
        stage("given_armour_or_scroll", ".cult")
        t.exec("h.scroll.have", t.inv.await, "hazeel_scroll", 1, 3)
        t.exec("h.laddertop", t.player.climb, { loc = "laddertop", op = 1, op_name = "Climb-down",
            at = { 2573, 3271, 2 }, src = { 2572, 3271 }, dest = { 2572, 3271, 1 } })
        t.ticks(2)
        t.exec("h.wall.back", t.player.click_loc, "carnilleanbookcase_knock", 1)
        t.ticks(2)
        at("h.wall.out", 2572, 3270, 1)
        door("h.scroll.bedroomDoorOut", UPDOOR, { 2572, 3268 }, { 2571, 3268 })
        t.exec("h.scroll.stairsDown", t.player.climb, { loc = "carnillean_stairstop", op = 1, op_name = "Climb-down",
            at = { 2568, 3268, 1 }, src = { 2568, 3267 }, dest = { 2568, 3271, 0 } })
        t.ticks(2)
        go_room("h.trip4", "out")
        cave_in("h.trip4")
        ride("h.raft.hideout2", HIDEOUT, 2606, 9692)
        t.exec("h.goto-ritual", t.player.goto_tile, 2607, 9678, 0)
        local _, snap2 = t.skill.snapshot()
        local _, coins_before = t.inv.count("coins")
        local since2 = t.cutscene.mark()
        talk("h.ritual", "alomone_hazeel_cultist", { "player:Hello, Alomone.", "npc:Have you brought the scroll of restoration?", "player:Yes, I have it right here.",
            "npc:At long last!", "npc:Watch adventurer, and witness the glorious rebirth of Hazeel!" })
        t.ticks(9)
        play("h.ritual.words", { "npc:Sentente sillaberi junque dithmento!", "npc:Dintenta! Sententa! Retenta!" })
        t.ticks(9)
        play("h.ritual.hazeel", { "npc:My loyal followers, I have pride in you all.", "npc:Much time has passed", "npc:Adventurer, I know that your efforts were essential",
            "npc:Now, I must leave you, loyal subjects", "npc:Rest assured, when my work is done, I will return to you." })
        t.exec("h.ritual.cutscene", t.cutscene.await, "ritual", { since = since2, quiet = 60, expect = {
            { op = "moveto", height = 900 }, { op = "lookat", height = 150 }, { op = "reset" } } })
        t.ticks(8)
        stage("complete", ".cult")
        bit("hazeelcult_hazeel_cutscene", 1)
        t.exec("h.reward.coins", t.inv.await, "coins", coins_before + 2000, 4)
        t.expect("h.reward.thieving", t.skill.expect_gain("thieving", 1500, snap2))
        t.finish(0)
    end,
}
