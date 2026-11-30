-- Eagles' Peak (quest_eaglepeak), rebuilt 2026-11-30 from RSProx index 4696, the owner's own
-- playthrough of the whole quest (docs/rsprox-analysis/quests/eagles_peak.md). Each leg is one
-- recorded section, entered at its place (`::tele`): the travel between them (the necklace of
-- passage, Varrock teleports, the gates) is generic content and not this test's subject. Every
-- page prefix below is the recording's, in its order; every stage is checked on the click the
-- recording writes it with.
--
--   start    Charlie: the animals' talk, the No, the Yes (stage 5, [107..166]);
--   camp     the campfire, the climbing rocks both ways, the books (the bird book), its Read
--            (stage 10 and the feather), the outcrop's Inspect and the feather (stage 15);
--   cavern   the arrival on the ledge ([704..736]), the shout talks to "Could I help at all?"
--            (chat 3), ten giant feathers;
--   asyff    the costume request (chat 4), "too expensive", the costumes (chat 5);
--   chasm    the hatchling talk across the chasm in the disguise ([1179..1187]); the door locked;
--   bronze   the net trap, four winches, the bronze feather, into the door ([1240..1329]);
--   silver   pedestal, two rock piles, the opening's kebbit, the taunt, the feather ([1343..1507]);
--   gold     the recorded solve, lever for lever and feed for feed, each varbit checked as
--            recorded ([1542..1998]); the last feather (stage 20, [2030]);
--   nest     the door walked through, the sneak past the eagle, the disguise handed over
--            (stage 25), back out of the cavern (stage 30);
--   camp2    Nickolaus at his camp: the lesson's copy, the trap, the ferret (stage 35);
--   finish   Charlie takes the ferret (complete, [2662..2667]).
return {
    id = "eaglepeak",
    fixture = "fresh_lumbridge.ini",
    max_frames = 160000,
    setup = {
        "::clearinv",
        "::setlevel hunter 27",
        "::give yellowdye 1",
        "::give swamp_tar 1",
        "::give coins 100",
    },
    run = function(t)
        t.ticklog.start()
        t.quest.bind({
            varp = "varb2780_eaglepeak_quest",
            constants = { not_started = 0, find_book = 5, use_feather = 10, entered = 15, freed_path = 20,
                meet_camp = 25, lesson = 30, got_ferret = 35, complete = 40 },
            row = "quest_eaglespeak",
            display = "Eagles' Peak",
            points = 2,
        })
        t.ticks(3)

        local function reading()
            local r, tile = t.world.tile()
            if r ~= "ok" or type(tile) ~= "table" then
                return "tile " .. tostring(r)
            end
            return string.format("%d,%d,%d", tile.x, tile.z, tile.level)
        end
        local function var(name)
            local _, v = t.var.varbit(name)
            return v
        end

        -- start: Charlie at the zoo ([107..166]).
        t.ticklog.mark("leg.start")
        t.cheat("::tele 0_40_51_45_0")
        t.ticks(3)
        t.exec("start.animals", t.player.talk_to, "eaglepeak_zookeeper_charlie", 1)
        t.exec("start.animals-dialog", t.chat.play, {
            "player:Hi!", "npc:Yes, er, welcome to the zoo!",
            "choose:Where did you get the animals from?", "player:Where did you get the animals from?",
            "npc:We get them from all over the place!", "player:Where on Gielinor did you get that scary looking Cyclops?!",
            "npc:Yes he is scary looking!", "npc:He's from a very far away land",
        })
        t.chat.close()
        t.exec("start.no", t.player.talk_to, "eaglepeak_zookeeper_charlie", 1)
        t.exec("start.no-dialog", t.chat.play, {
            "player:Hi!", "npc:Yes, er, welcome to the zoo!",
            "choose:Ah, you sound like someone who needs a quest doing!", "player:Ah, you sound like someone",
            "npc:Actually, now that you come to mention it", "npc:A few weeks ago we had a delivery",
            "npc:Whilst we were unloading him", "npc:This was obviously a bit of a blow",
            "npc:We got in contact with one of our associates", "npc:Funny thing is we haven't heard from him",
            "choose:No.", "player:Sorry, I don't have the time.", "npc:Oh well, I'm sure he'll be okay",
        })
        t.chat.close()
        t.expect("start.stage0", t.quest.expect_stage("not_started"))
        t.exec("start.yes", t.player.talk_to, "eaglepeak_zookeeper_charlie", 1)
        t.exec("start.yes-dialog", t.chat.play, {
            "player:Hi!", "npc:Yes, er, welcome to the zoo!",
            "choose:Ah, you sound like someone who needs a quest doing!", "player:Ah, you sound like someone",
            "npc:Actually, now that you come to mention it", "npc:A few weeks ago", "npc:Whilst we were unloading",
            "npc:This was obviously", "npc:We got in contact", "npc:Funny thing is",
            "choose:Yes.", "player:Sure. Any idea where I should start looking?",
            "npc:Well the northern ferret is mostly found", "player:Okay, thanks.",
        })
        t.chat.close()
        t.expect("start.stage5", t.quest.expect_stage("find_book"))
        t.exec("start.again", t.player.talk_to, "eaglepeak_zookeeper_charlie", 1)
        t.exec("start.again-dialog", t.chat.play, {
            "npc:Ah, hello again. Have you had any luck finding out about Nickolaus' whereabouts yet?",
            "player:No, nothing yet I'm afraid.", "npc:Like I said, he's most likely to be camping out",
        })
        t.chat.close()

        -- camp: the campfire, the rocks, the books and the outcrop ([486..676]).
        t.ticklog.mark("leg.camp")
        t.cheat("::tele 0_36_54_14_51")
        t.ticks(3)
        t.exec("camp.campfire", t.player.click_loc, "eaglepeak_campfire_multi", 1)
        t.ticks(3)
        t.exec("camp.books", t.player.click_loc, "eaglepeak_books_multi", 1)
        t.exec("camp.books-dialog", t.chat.play, { "mesbox:Amongst the scattered books one in particular grabs your attention;" })
        t.chat.close()
        t.exec("camp.books.book", t.inv.await, "hunting_book_of_birds", 1, 8)
        t.exec("camp.read", t.player.inv_op, "hunting_book_of_birds", 1)
        t.exec("camp.read-dialog", t.chat.play, { "mesbox:As you open the book something falls out" })
        t.expect("camp.stage10", t.quest.expect_stage("use_feather"))
        t.exec("camp.feather", t.inv.await, "eaglepeak_metal_feather", 1, 8)
        t.exec("camp.book.open", t.ui.await_open, "indexed_book", 10)
        t.exec("camp.book.row", t.ui.expect_text, "indexed_book:page_right_text_1", "Crimson Swift", 5)
        local rr, right = t.ui.widget("indexed_book:page_right_button")
        t.check("camp.book.turn", t.ui.invoke(right, 1), "indexed_book:page_right_button " .. tostring(rr))
        t.exec("camp.book.turned", t.ui.expect_text, "indexed_book:page_left_text_1", "Cerulean Twitch", 5)
        local cr, close = t.ui.widget("indexed_book:close_button")
        t.check("camp.book.close", t.ui.invoke(close, 1), "indexed_book:close_button " .. tostring(cr))
        t.ticks(2)
        t.exec("camp.rocks.up", t.player.click_loc, "ep_climbing_rocks01", 1)
        t.await({ match = function() return reading() == "2324,3497,0" end, note = "up the rocks to 2324,3497" }, 15)
        t.check("camp.rocks.top", reading() == "2324,3497,0", "after the climb: " .. reading())
        t.ticks(8)
        t.exec("camp.outcrop.inspect", t.player.click_loc, "eaglepeak_entrance_cave_multi", 2)
        t.exec("camp.outcrop.inspect-dialog", t.chat.play, { "mesbox:This area of rock doesn't quite seem to match" })
        t.chat.close()
        t.exec("camp.outcrop.feather", t.player.use_on, "eaglepeak_metal_feather", t.player.by_symbol("loc", "eaglepeak_entrance_cave_multi"))
        t.exec("camp.outcrop.feather-dialog", t.chat.play, {
            "mesbox:You place the metal feather into the groove", "mesbox:Part of the cliff face swings outwards",
        })
        t.chat.close()
        t.expect("camp.stage15", t.quest.expect_stage("entered"))
        t.exec("camp.enter", t.player.click_loc, "eaglepeak_entrance_cave_multi", 1)
        t.await({ match = function() return reading() == "1994,4983,3" end, note = "into the cavern at 1994,4983,3" }, 15)
        t.check("camp.inside", reading() == "1994,4983,3", "after Enter: " .. reading())

        -- cavern: the ledge, Nickolaus across the chasm, the feathers ([698..845]).
        t.ticklog.mark("leg.cavern")
        t.exec("cavern.book", t.player.click_obj, "ep_transport_book01")
        t.exec("cavern.book.held", t.inv.await, "ep_transport_book01", 1, 10)
        t.exec("cavern.ledge", t.player.walk_to, 2006, 4974, 40)
        t.await({ match = function() return var("varb3110_eaglepeak_nickolaus_chat") == 1 end, note = "the arrival scene's chat 1" }, 10)
        t.expect("cavern.met", t.var.expect("varb3110_eaglepeak_nickolaus_chat", 1))
        t.ticks(10)
        t.exec("cavern.arrival-dialog", t.chat.play, {
            "npc:Hello?  Er... excuse me?", "player:Hello, are you Nickolaus?",
            "npc:Aha, I see my reputation precedes me.", "npc:eagle.  And a most amazing discovery",
            "choose:Aren't giant eagles mythical?", "player:Aren't giant eagles mythical?",
            "npc:Oh many people believe so", "player:How did you manage to find the nest?",
            "npc:Through unfaltering dedication", "player:So in fact the eagle found you?",
            "npc:So it might appear to an amateur",
            "choose:Well, I'll let you get on with your work then.", "player:Well, I'll let you get on with your work then.",
            "npc:It's always a pleasure to discuss my discoveries.",
        })
        t.chat.close()
        t.check("cavern.ledge.tile", reading() == "2004,4967,3", "walked to the ledge: " .. reading())
        -- He wanders the nest: a shout can find him out of sight for a tick; try again as a player would.
        local function shout(name)
            -- From 2005,4967, where the recorder stood for every shout ([757..824]): from 2004,4967
            -- the diagonal wall at 2004,4966 cuts the line, and Jagex's walk toward him steps east
            -- into sight where ours routes round the chasm.
            t.player.goto_tile(2005, 4967, 3)
            for _ = 1, 3 do
                local r = t.player.talk_to("eaglepeak_nickolaus", 1)
                if r == "ok" then
                    return "ok", name .. ": shouted"
                end
                t.ticks(4)
            end
            return t.player.talk_to("eaglepeak_nickolaus", 1)
        end
        t.exec("cavern.shout1", shout, "cavern.shout1")
        t.exec("cavern.shout1-dialog", t.chat.play, {
            "player:Hello Nickolaus, how are you getting on with your discoveries?", "npc:Wonderfully, these giant eagles",
            "choose:A pet?  Are you crazy?", "player:A pet?  Are you crazy?", "npc:Quite possibly, quite possibly",
            "choose:I've come to rescue you.", "player:I've come to rescue you.", "npc:How very kind of you.",
            "choose:Oh, so you're not really trapped?", "player:Oh, so you're not really trapped?",
            "npc:Well I think trapped is quite a negative way", "npc:I will admit however",
            "choose:Well it'll give you a lot of time to study the eagles.", "player:Well it'll give you a lot of time",
            "npc:Very true, and certainly an opportunity", "player:Well, I'll let you get on with your work then.",
            "npc:It's always a pleasure",
        })
        t.chat.close()
        t.exec("cavern.shout2", shout, "cavern.shout2")
        t.exec("cavern.shout2-dialog", t.chat.play, {
            "player:Hello Nickolaus", "npc:Wonderfully, these giant eagles",
            "choose:The Ardougne zookeeper sent me to find you.", "player:The Ardougne zookeeper sent me to find you.",
            "npc:Ah yes, he sent me to find a ferret.",
            "choose:Well if you gave me a ferret I could take it back for you.", "player:Well if you gave me a ferret",
            "npc:Well that's very kind of you", "npc:I'd go with you but currently I'm somewhat, er...",
            "player:Trapped?", "npc:Well I think trapped", "npc:I will admit however",
            "choose:Could I help at all?", "player:Could I help at all?", "npc:Actually I believe you could.",
            "player:What would that involve?", "npc:Well, you could go and speak to the fancy dress shop owner",
            "player:That's a good idea.",
        })
        t.chat.close()
        t.expect("cavern.asked", t.var.expect("varb3110_eaglepeak_nickolaus_chat", 3))
        t.exec("cavern.feathers.walk", t.player.goto_tile, 2005, 4971, 3)
        for i = 1, 10 do
            t.exec("cavern.feather-" .. i, t.player.click_loc, "eaglepeak_feather_pile", 1, { settle_edge = function()
                local _, n = t.inv.count("hunting_eagle_feather")
                if n ~= nil and n >= i then
                    return "feathers " .. tostring(n)
                end
            end })
            t.exec("cavern.feather-" .. i .. ".count", t.inv.await, "hunting_eagle_feather", i, 8)
        end

        -- asyff: the fancy dress shop in Varrock ([886..961]).
        t.ticklog.mark("leg.asyff")
        t.cheat("::tele 0_51_53_15_6")
        t.ticks(3)
        t.exec("asyff.ask", t.player.talk_to, "tailorp", 1)
        t.exec("asyff.ask-dialog", t.chat.play, {
            "npc:Now you look like someone who goes to a lot of fancy dress parties.",
            "player:Errr... what are you saying exactly?", "npc:I'm just saying that perhaps", "npc:Or, if that doesn't interest you",
            "choose:Well, specifically I'm after a couple of bird costumes.", "player:Well, specifically",
            "npc:Ah, an inspired choice.", "player:A giant eagle.", "npc:Very interesting.", "npc:Of course if I had the materials",
            "player:What materials would you need?", "npc:Well, the main problem", "player:Wait a second, you have a supplier?",
            "npc:Well, there was some chap in desert clothing.", "npc:Anyway, you're probably looking at about 10",
            "npc:I'd also need some swamp tar", "player:I'll see what I can do.",
        })
        t.chat.close()
        t.expect("asyff.asked", t.var.expect("varb3110_eaglepeak_nickolaus_chat", 4))
        t.exec("asyff.expensive", t.player.talk_to, "tailorp", 1)
        t.exec("asyff.expensive-dialog", t.chat.play, {
            "npc:Now you look like someone", "player:Errr...", "npc:I'm just saying", "npc:Or, if that doesn't interest you",
            "choose:I've got the feathers and materials you requested.", "player:I've got the feathers and materials you requested.",
            "npc:Certainly. It'll also cost you 50 gold pieces.",
            "choose:On second thoughts, that's too expensive.", "player:On second thoughts, that's too expensive.",
            "npc:Well, feel free to come back if you change your mind.",
        })
        t.chat.close()
        t.exec("asyff.make", t.player.talk_to, "tailorp", 1)
        t.exec("asyff.make-dialog", t.chat.play, {
            "npc:Now you look like someone", "player:Errr...", "npc:I'm just saying", "npc:Or, if that doesn't interest you",
            "choose:I've got the feathers and materials you requested.", "player:I've got the feathers",
            "npc:Certainly. It'll also cost you 50 gold pieces.",
            "choose:Okay, here are the materials. Eagle me up.", "player:Okay, here are the materials.  Eagle me up.",
            "npc:There we go; two eagle costumes.", "player:Thanks.",
        })
        t.chat.close()
        t.expect("asyff.costumes", t.var.expect("varb3110_eaglepeak_nickolaus_chat", 5))
        t.exec("asyff.beaks", t.inv.await, "hunting_fake_beak", 2, 8)
        t.exec("asyff.capes", t.inv.await, "hunting_eagle_cape", 2, 8)

        -- chasm: the disguise worn across the chasm ([1179..1187]); the door locked ([1221..1230]).
        t.ticklog.mark("leg.chasm")
        t.cheat("::tele 3_31_77_21_39")
        t.ticks(3)
        t.exec("chasm.wear.beak", t.player.equip, "hunting_fake_beak")
        t.exec("chasm.wear.cape", t.player.equip, "hunting_eagle_cape")
        t.exec("chasm.hatchling", shout, "chasm.hatchling")
        t.exec("chasm.hatchling-dialog", t.chat.play, {
            "player:Hello Nickolaus", "npc:What's this, a young hatchling?", "player:No, Nickolaus, it's me!",
            "npc:You're sure...you're sure", "player:No of course not.", "npc:Wow, that really is a very convincing disguise.",
            "player:Yes, I have one right here.", "npc:Well bring it over here then.",
        })
        t.chat.close()
        t.exec("chasm.door.walk", t.player.goto_tile, 2002, 4947, 3)
        t.exec("chasm.door.locked", t.player.click_loc, "eaglepeak_gate", 1)
        t.exec("chasm.door.locked-dialog", t.chat.play, { "mesbox:The door seems to be locked in place." })
        t.chat.close()

        -- The rooms are copies; a room tile is the copy's corner + (template - 1920,4864).
        local cx, cz = 0, 0
        local function enter_room(name, loc, landing_dx, landing_dz)
            t.exec(name, t.player.click_loc, loc, 1)
            t.await({ match = function()
                local r, tile = t.world.tile()
                return r == "ok" and type(tile) == "table" and tile.x > 6400 and tile.level == 2
            end, note = name .. ": into the room's copy" }, 15)
            local _, tile = t.world.tile()
            t.check(name .. ".copy", type(tile) == "table" and tile.x > 6400, "in the copy at " .. reading())
            if type(tile) == "table" then
                cx, cz = tile.x - landing_dx, tile.z - landing_dz
            end
            t.ticks(2)
        end
        local function room(tx, tz)
            return cx + (tx - 1920), cz + (tz - 4864)
        end
        local function room_goto(name, tx, tz)
            local x, z = room(tx, tz)
            t.exec(name, t.player.goto_tile, x, z, 2)
        end
        local function leave_room(name, loc, x, z)
            t.exec(name, t.player.click_loc, loc, 1)
            t.await({ match = function() return reading() == string.format("%d,%d,3", x, z) end,
                note = name .. ": back in the cavern" }, 15)
            t.check(name .. ".out", reading() == string.format("%d,%d,3", x, z), "after the tunnel: " .. reading())
        end

        -- bronze ([1240..1329]).
        t.ticklog.mark("leg.bronze")
        t.exec("bronze.walk", t.player.goto_tile, 1987, 4949, 3)
        enter_room("bronze.enter", "eaglepeak_puzzle3_entrancemid", 54, 44)
        t.expect("bronze.entered", t.var.expect("varb3113_eaglepeak_entered_puzzle3", 1))
        room_goto("bronze.net.walk", 1973, 4913)
        t.exec("bronze.net", t.player.click_loc, "eaglepeak_net_trap_inactive", 1)
        t.await({ match = function() return var("varb3105_eaglepeak_puzzle3_nettrap") == 1 end, note = "the net up" }, 15)
        t.expect("bronze.netup", t.var.expect("varb3105_eaglepeak_puzzle3_nettrap", 1))
        for _, w in ipairs({ { "eaglepeak_winch3", 1970, 4911 }, { "eaglepeak_winch4", 1978, 4911 },
                { "eaglepeak_winch1", 1970, 4918 }, { "eaglepeak_winch2", 1978, 4918 } }) do
            room_goto("bronze." .. w[1] .. ".walk", w[2], w[3])
            t.exec("bronze." .. w[1], t.player.click_loc, w[1], 1)
            t.ticks(4)
        end
        t.expect("bronze.allwinches", t.var.expect("varb3100_eaglepeak_puzzle3_allwinches", 15))
        t.expect("bronze.netdown", t.var.expect("varb3105_eaglepeak_puzzle3_nettrap", 0))
        t.ticks(3)
        room_goto("bronze.pedestal.walk", 1974, 4916)
        t.exec("bronze.take", t.player.click_loc, "eaglepeak_dungeon_pedestal_puzzle3", 1)
        t.exec("bronze.feather", t.inv.await, "eaglepeak_crystal_feather3", 1, 10)
        room_goto("bronze.exit.walk", 1974, 4908)
        leave_room("bronze.leave", "eaglepeak_puzzle3_exitmid", 1987, 4949)
        t.exec("bronze.door.walk", t.player.goto_tile, 2002, 4948, 3)
        t.exec("bronze.door.metal", t.player.use_on, "eaglepeak_metal_feather", t.player.by_symbol("loc", "eaglepeak_gate_mirror"))
        t.exec("bronze.door.metal-dialog", t.chat.play, { "mesbox:Unfortunately this metal feather doesn't seem to match" })
        t.chat.close()
        t.exec("bronze.door.insert", t.player.use_on, "eaglepeak_crystal_feather3", t.player.by_symbol("loc", "eaglepeak_gate_mirror"))
        t.exec("bronze.door.insert-dialog", t.chat.play, { "mesbox:You insert the metallic feather into one of the feather-shaped" })
        t.chat.close()
        t.expect("bronze.door.status", t.var.expect("varb3106_eaglepeak_eagledoor_status", 2))

        -- silver ([1343..1507]).
        t.ticklog.mark("leg.silver")
        t.exec("silver.walk", t.player.goto_tile, 1987, 4972, 3)
        enter_room("silver.enter", "eaglepeak_puzzle2_entrancemid", 27, 4)
        room_goto("silver.pedestal.walk", 1947, 4872)
        t.exec("silver.pedestal", t.player.click_loc, "eaglepeak_dungeon_pedestal_puzzle2", 1)
        t.exec("silver.pedestal-dialog", t.chat.play, { "mesbox:There is a clear patch in the layer of dust" })
        t.chat.close()
        t.expect("silver.tracking1", t.var.expect("varb3099_eaglepeak_puzzle2_tracking", 1))
        room_goto("silver.dummy.walk", 1938, 4874)
        t.exec("silver.dummy", t.player.click_loc, "eaglepeak_hunting_trail_spawn_dummy", 1)
        t.ticks(5)
        room_goto("silver.rocks1.walk", 1960, 4875)
        t.exec("silver.rocks1", t.player.click_loc, "eaglepeak_hunting_trail_spawn1", 1)
        t.exec("silver.rocks1-dialog", t.chat.play, { "mesbox:These rocks appear to have shifted recently." })
        t.chat.close()
        t.expect("silver.tracking2", t.var.expect("varb3099_eaglepeak_puzzle2_tracking", 2))
        room_goto("silver.rocks2.walk", 1966, 4879)
        t.exec("silver.rocks2", t.player.click_loc, "eaglepeak_hunting_trail_spawn2", 1)
        t.exec("silver.rocks2-dialog", t.chat.play, { "mesbox:After carefully examining the rocks" })
        t.chat.close()
        t.expect("silver.tracking3", t.var.expect("varb3099_eaglepeak_puzzle2_tracking", 3))
        room_goto("silver.opening.walk", 1971, 4885)
        t.exec("silver.opening", t.player.click_loc, "eaglepeak_kebbit_cavemid", 1)
        t.await({ match = function() return var("varb3099_eaglepeak_puzzle2_tracking") == 4 end, note = "the kebbit leaps out" }, 15)
        t.ticks(6)
        -- The server tile is the landing (4880); the client may draw the exactmove's end (4883).
        local kx, kz = room(1971, 4880)
        local _, kz2 = room(1971, 4883)
        t.check("silver.stumbled", reading() == string.format("%d,%d,2", kx, kz) or reading() == string.format("%d,%d,2", kx, kz2),
            "knocked back to the copy's 1971,4880 (or the move's end 4883): " .. reading())
        t.exec("silver.threaten", t.player.talk_to, "eaglepeak_uber_kebbit", 3)
        t.exec("silver.threaten-dialog", t.chat.play, {
            "player:Hey, give me that!", "mesbox:The kebbit stares at you.", "choose:Taunt the kebbit.",
            "player:Give me that or... Er...", "player:Your mother was a hamster",
        })
        t.chat.close()
        t.await({ match = function() return var("varb3099_eaglepeak_puzzle2_tracking") == 5 end, note = "the feather dropped" }, 15)
        t.expect("silver.tracking5", t.var.expect("varb3099_eaglepeak_puzzle2_tracking", 5))
        t.exec("silver.take", t.player.click_obj, "eaglepeak_crystal_feather2")
        t.exec("silver.feather", t.inv.await, "eaglepeak_crystal_feather2", 1, 10)
        room_goto("silver.exit.walk", 1947, 4868)
        leave_room("silver.leave", "eaglepeak_puzzle2_exitmid", 1987, 4972)
        t.exec("silver.door.walk", t.player.goto_tile, 2002, 4947, 3)
        t.exec("silver.door.insert", t.player.use_on, "eaglepeak_crystal_feather2", t.player.by_symbol("loc", "eaglepeak_gate"))
        t.exec("silver.door.insert-dialog", t.chat.play, { "mesbox:You insert the metallic feather" })
        t.chat.close()
        t.expect("silver.inserted", t.var.expect("varb3099_eaglepeak_puzzle2_tracking", 6))

        -- gold: the recorded solve ([1542..1998]), each action's varbits as recorded.
        t.ticklog.mark("leg.gold")
        t.exec("gold.walk", t.player.goto_tile, 2022, 4982, 3)
        enter_room("gold.enter", "eaglepeak_puzzle1_entrancemid", 36, 43)
        room_goto("gold.seed.walk", 1957, 4906)
        for i = 1, 11 do
            t.exec("gold.seed-" .. i, t.player.click_loc, "eaglepeak_birdseed_dispenser", 1)
            t.exec("gold.seed-" .. i .. ".count", t.inv.await, "eaglepeak_bird_seed", i, 8)
        end
        local function lever(name, loc, op, tx, tz, reset)
            room_goto(name .. ".walk", tx, tz)
            t.exec(name, t.player.click_loc, loc, op)
            t.await({ match = function() return var("varb3089_eaglepeak_puzzle1_reset") == reset end, note = name .. " -> " .. reset }, 15)
            t.expect(name .. ".reset", t.var.expect("varb3089_eaglepeak_puzzle1_reset", reset))
        end
        local function feed(name, loc, tx, tz, reset, ticks)
            room_goto(name .. ".walk", tx, tz)
            t.exec(name, t.player.use_on, "eaglepeak_bird_seed", t.player.by_symbol("loc", loc))
            t.ticks(ticks)
            t.expect(name .. ".reset", t.var.expect("varb3089_eaglepeak_puzzle1_reset", reset))
        end
        lever("gold.lever3", "eaglepeak_puzzle1_lever3", 1, 1944, 4911, 4)
        feed("gold.feeder4", "eaglepeak_bird_feeder4", 1965, 4890, 260, 12)
        feed("gold.feeder3", "eaglepeak_bird_feeder3", 1961, 4894, 388, 12)
        lever("gold.lever4", "eaglepeak_puzzle1_lever4", 1, 1977, 4891, 396)
        feed("gold.feeder3a", "eaglepeak_bird_feeder3a", 1961, 4901, 268, 12)
        feed("gold.feeder2", "eaglepeak_bird_feeder2", 1948, 4898, 300, 18)
        lever("gold.lever1", "eaglepeak_puzzle1_lever1", 1, 1936, 4902, 301)
        feed("gold.feeder2a.bounce", "eaglepeak_bird_feeder2a", 1935, 4896, 301, 14)
        feed("gold.feeder1", "eaglepeak_bird_feeder1", 1946, 4915, 317, 14)
        feed("gold.feeder1a", "eaglepeak_bird_feeder1a", 1931, 4917, 301, 14)
        lever("gold.lever3.up", "eaglepeak_puzzle1_lever3", 2, 1944, 4911, 297)
        feed("gold.feeder1.again", "eaglepeak_bird_feeder1", 1946, 4915, 313, 14)
        lever("gold.lever2", "eaglepeak_puzzle1_lever2", 1, 1926, 4915, 315)
        feed("gold.feeder2a", "eaglepeak_bird_feeder2a", 1935, 4896, 283, 14)
        feed("gold.feeder2.again", "eaglepeak_bird_feeder2", 1948, 4898, 347, 14)
        room_goto("gold.pedestal.walk", 1929, 4907)
        t.exec("gold.take", t.player.click_loc, "eaglepeak_dungeon_pedestal_puzzle1", 1)
        t.exec("gold.feather", t.inv.await, "eaglepeak_crystal_feather1", 1, 10)
        room_goto("gold.exit.walk", 1957, 4908)
        leave_room("gold.leave", "eaglepeak_puzzle1_exitmid", 2022, 4982)
        t.exec("gold.door.walk", t.player.goto_tile, 2002, 4947, 3)
        t.exec("gold.door.insert", t.player.use_on, "eaglepeak_crystal_feather1", t.player.by_symbol("loc", "eaglepeak_gate"))
        t.exec("gold.door.insert-dialog", t.chat.play, { "mesbox:As you insert the metallic feather into the final indentation" })
        t.chat.close()
        t.expect("gold.stage20", t.quest.expect_stage("freed_path"))

        -- nest: through the door, past the eagle, the disguise handed over ([2034..2163]).
        t.ticklog.mark("leg.nest")
        t.exec("nest.door", t.player.click_loc, "eaglepeak_gate", 1, { settle_edge = function()
            if reading() == "2003,4947,3" then
                return "through at 2003,4947"
            end
        end })
        t.await({ match = function() return reading() == "2003,4947,3" end, note = "through the stone door" }, 10)
        t.check("nest.door.through", reading() == "2003,4947,3", "after the door: " .. reading())
        t.exec("nest.guard.walk", t.player.goto_tile, 2007, 4953, 3)
        t.exec("nest.sneak", t.player.talk_to, "eaglepeak_eagle_guard", 1)
        t.await({ match = function() return reading() == "2007,4957,3" end, note = "past the eagle" }, 12)
        t.check("nest.sneak.past", reading() == "2007,4957,3", "after the sneak: " .. reading())
        t.ticks(2)
        t.exec("nest.handover", t.player.talk_to, "eaglepeak_nickolaus", 1)
        t.exec("nest.handover-dialog", t.chat.play, {
            "player:Hello Nickolaus", "npc:What's this, a young hatchling?", "player:No, Nickolaus, it's me!",
            "npc:You're sure...", "player:No of course not.", "npc:Wow, that really is a very convincing disguise.",
            "player:Yes, I have one right here.", "mesbox:You give Nickolaus a fake beak and an eagle feather cape.",
            "npc:Excellent, now there is no way the eagle", "npc:Now you run off",
        })
        t.chat.close()
        t.expect("nest.stage25", t.quest.expect_stage("meet_camp"))
        t.exec("nest.again", t.player.talk_to, "eaglepeak_nickolaus", 1)
        t.exec("nest.again-dialog", t.chat.play, {
            "player:I've given you the disguise you needed, can we go now?", "npc:Calm down.",
        })
        t.chat.close()
        t.exec("nest.out.walk", t.player.goto_tile, 2007, 4957, 3)
        t.exec("nest.out", t.player.talk_to, "eaglepeak_eagle_guard", 1)
        t.await({ match = function() return reading() == "2007,4953,3" end, note = "back past the eagle" }, 12)
        t.exec("nest.unwear.beak", t.player.unequip, "hunting_fake_beak")
        t.exec("nest.unwear.cape", t.player.unequip, "hunting_eagle_cape")
        t.ticks(2)
        t.exec("nest.swipe", t.player.talk_to, "eaglepeak_eagle_guard", 1)
        t.exec("nest.swipe-dialog", t.chat.play, { "mesbox:As you approach the eagle it takes a swipe at you" })
        t.chat.close()
        t.check("nest.swipe.back", reading() == "2007,4952,3", "knocked back to 2007,4952: " .. reading())
        t.exec("nest.door.back.walk", t.player.goto_tile, 2003, 4948, 3)
        t.exec("nest.door.back", t.player.click_loc, "eaglepeak_gate_mirror", 1, { settle_edge = function()
            if reading() == "2002,4948,3" then
                return "back through at 2002,4948"
            end
        end })
        t.ticks(3)
        t.exec("nest.exit.walk", t.player.walk_to, 1994, 4983, 60)
        t.exec("nest.exit", t.player.click_loc, "eaglepeak_human_exitmid", 1)
        t.await({ match = function() return reading() == "2328,3496,0" end, note = "out of the cavern" }, 12)
        t.ticks(2)
        t.expect("nest.stage30", t.quest.expect_stage("lesson"))

        -- camp2: Nickolaus at his camp and the lesson ([2228..2313]).
        t.ticklog.mark("leg.camp2")
        t.exec("camp2.rocks", t.player.click_loc, "ep_climbing_rocks01", 1)
        t.await({ match = function() return reading() == "2322,3502,0" end, note = "down the rocks" }, 15)
        t.ticks(9)
        t.exec("camp2.later", t.player.talk_to, "eaglepeak_nickolaus_campsite", 1)
        t.exec("camp2.later-dialog", t.chat.play, {
            "player:Hello again Nickolaus.", "npc:Ah, hello again.  Can I help at all?",
            "choose:Well I was originally sent to find you because of a ferret.", "player:Well I was originally sent",
            "npc:I'll do better than that.", "choose:I've not got the time right now.",
            "player:I've not got the time right now.", "npc:Ah you don't get out of it that easily.",
        })
        t.chat.close()
        local lesson = t.cutscene.mark()
        t.exec("camp2.lesson", t.player.talk_to, "eaglepeak_nickolaus_campsite", 1)
        t.exec("camp2.lesson-dialog", t.chat.play, {
            "player:Hello again Nickolaus.", "npc:Ah, hello again.",
            "choose:Well I was originally sent to find you because of a ferret.", "player:Well I was originally sent",
            "npc:I'll do better than that.", "choose:That sounds good to me.", "player:That sounds good to me.  What do I do.",
            "npc:Come with me and I'll show you.",
        })
        -- The copy's frame: nine ticks to the first page, ten from "Shhh" to "Ha ha", thirteen
        -- from "Ha ha" to his last page (the walk, the trap, the unlock).
        t.ticks(11)
        t.exec("camp2.lesson.pages", t.chat.play, {
            "player:Okay, so we've baited the trap with meat, now what?", "npc:And now...we wait. Quietly!",
            "player:But what if I don't like waiting for things?", "npc:Did I mention we wait quietly?",
            "npc:Shhh, here comes something.",
        })
        t.ticks(12)
        t.exec("camp2.lesson.caught", t.chat.play, { "npc:Ha ha, there you go!" })
        t.ticks(15)
        t.exec("camp2.lesson.end", t.chat.play, { "npc:See, it's all just a matter of patience.", "player:Great, thanks!" })
        t.chat.close()
        t.exec("camp2.scene", t.cutscene.await, "lesson", { since = lesson, timeout = 10, expect = {
            { op = "moveto", height = 400 }, { op = "lookat", height = 25 }, { op = "moveto", height = 425 }, { op = "reset" } } })
        t.expect("camp2.stage35", t.quest.expect_stage("got_ferret"))
        t.exec("camp2.ferret", t.inv.await, "hunting_ferret", 1, 5)
        t.exec("camp2.trap", t.inv.await, "hunting_box_trap", 1, 5)
        t.check("camp2.back", reading() == "2314,3510,0", "back in the world at the trap's tile: " .. reading())

        -- finish: Charlie takes the ferret ([2660..2667]).
        t.ticklog.mark("leg.finish")
        t.cheat("::tele 0_40_51_45_0")
        t.ticks(3)
        local _, before = t.skill.snapshot()
        t.exec("finish.talk", t.player.talk_to, "eaglepeak_zookeeper_charlie", 1)
        t.exec("finish.talk-dialog", t.chat.play, {
            "npc:Ah, hello again. Have you had any luck finding a clue", "player:Yes I have actually.",
            "npc:Giant eagles? What a strange notion.", "player:Even better, I have a ferret right here for you.",
            "npc:You do? Ah, yes, wonderful",
        })
        t.ticks(3)
        t.expect("finish.xp", t.skill.expect_gain("hunter", 2500, before))
        t.inv.expect_absent("hunting_ferret")
        t.quest.expect_complete()
    end,
}
