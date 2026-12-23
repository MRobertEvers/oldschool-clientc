-- Clock Tower, on the recorded route (RSProx index 4411, the whole quest;
-- docs/rsprox-analysis/quests/clock_tower.md): Kojo, the red cog (refused by the
-- basement's red spindle [431], placed on the ground floor [442]), the black
-- cog cooled and taken in one press [563..567], carried through the rat cage
-- (the shut gate [684], the levers [651..753], the gate from outside [741], the
-- poison [841], the unhinged gate [870..876], the white cog refused [879]), up
-- the cage's ladder and down to the black spindle [918], the blue cog from
-- Cedric's ladder [1033] to the first floor [1074], back through the cage for
-- the white one [1156] to the top floor [1187], and Kojo [1202..1205].
--
-- The journal is read at the four recorded openings ([327] [908] [1087]
-- [1194]), row for row; the driver reads rows without their colour tags.
--
-- Everything is walked but three overland hops between open outdoor tiles
-- (Lumbridge -> the members' gate -> the tower's east door, and the tower ->
-- Cedric's ladder). Doors: t.player.pass_door; walk-throughs: cross_gate;
-- ladders and stairs: climb.
--
-- Every hostile npc type of the basement is held passive in setup: a level-3
-- account would not live through the ogres. The recorder's fight with one rat
-- ([695..709]) is theirs, not the quest's.

return {
    id = "cog",
    fixture = "fresh_lumbridge.ini",
    max_frames = 240000, -- the whole quest is walked: ~2,000 server ticks did not reach the white cog
    setup = {
        "::clearinv", -- the fixture's fourteen tutorial slots, so bucket_water fits
        "::give bucket_water 1", -- ClockTower.java's own bucketOfWater requirement
        "::passive rat",
        "::passive dungeon_rat",
        "::passive clocktower_rat",
        "::passive clocktower_rat2",
        "::passive clocktower_rat3",
        "::passive goblin",
        "::passive goblin_helmet",
        "::passive goblin_armed",
        "::passive hobgoblin_unarmed",
        "::passive thief_blanket",
        "::passive headthief_blanket",
        "::passive ogre",
        "::passive giantspider1",
    },

    run = function(t)
        -- Read the setup grant back before anything else touches the pack
        -- (trap 23): an active wait, not a bare count.
        t.exec("setup.bucket_water", t.inv.await, "bucket_water", 1, 10)

        t.ticklog.start()

        local bind_result, bind_detail = t.quest.bind({
            varp = "varp_cogquest",
            constants = {
                complete = 8,
                quest_cog_not_started = 0,
                quest_cog_tasked_with_placing_cogs = 1,
                quest_cog_three_remaining_cogs = 2,
                quest_cog_two_remaining_cogs = 3,
                quest_cog_one_remaining_cog = 4,
                quest_cog_no_remaining_cogs = 5,
                quest_cog_complete = 8,
            },
            row = "quest_clocktower",
            display = "Clock Tower",
            points = 1,
        })
        t.step("quest.bind", bind_result == "ok" and "PASS" or "FAIL", bind_detail)

        -- ---------------------------------------------------------------
        -- Helpers: every crossing is walked and read back.
        -- ---------------------------------------------------------------
        local function tile_text(r, tl)
            if r == "ok" and tl then
                return string.format("%d,%d,%d", tl.x, tl.z, tl.level)
            end
            return tostring(r)
        end

        -- Walk a static-map route (cog_path.py's closed-door BFS, a waypoint
        -- every ~8 tiles) with the driver's t.player.walk_route: one row,
        -- graded on the player standing EXACTLY on the last waypoint.
        local function walk_route(prefix, way)
            t.exec(prefix, t.player.walk_route, way)
        end

        -- Read the player's tile and grade it against a box on one level.
        local function check_at(name, want_level, x0, x1, z0, z1, why)
            local r, tl = t.world.tile()
            t.check(name, r == "ok" and tl.level == want_level and tl.x >= x0 and tl.x <= x1 and tl.z >= z0 and tl.z <= z1,
                string.format("player at %s (want level %d, x %d-%d, z %d-%d: %s)", tile_text(r, tl), want_level, x0, x1, z0, z1, why))
        end

        -- Cross one door on foot: the driver's t.player.pass_door (one graded
        -- row per crossing: walks to the near side, presses the CLOSED leaf on
        -- the exact door tile and level or, if an earlier press left it open,
        -- asserts the OPEN leaf within 1 and walks through without pressing;
        -- then grades the exact far tile). docs/quest_authoring/verbs-pointer.md.
        local function pass_door(prefix, closed_sym, open_sym, door_x, door_z, near_x, near_z, far_x, far_z)
            t.exec(prefix, t.player.pass_door, { closed = closed_sym, open = open_sym, at = { door_x, door_z, 0 },
                near = { near_x, near_z }, far = { far_x, far_z } })
        end

        -- Climb a ladder or stair by clicking it: the driver's t.player.climb,
        -- graded on the new level and a landing inside the box (the box's
        -- centre is the dest, its half-width the slack). A ladder between the
        -- surface and the basement keeps level 0 but changes map frame
        -- (z // 6400), which climb accepts as a climb (b62-seam1).
        local function climb(name, sym, op, at, want_level, x0, x1, z0, z1, why)
            local here_result, here = t.world.tile()
            local from_level = (here_result == "ok" and here) and here.level or 0 -- the floor the press is made from
            local cx, cz = (x0 + x1) // 2, (z0 + z1) // 2
            local slack = math.max(cx - x0, x1 - cx, cz - z0, z1 - cz)
            t.exec(name, t.player.climb, { loc = sym, op = op, at = { at[1], at[2], from_level },
                dest = { cx, cz, want_level }, slack = slack,
                landed_ok = function(tl) return tl.level == want_level and tl.x >= x0 and tl.x <= x1 and tl.z >= z0 and tl.z <= z1 end,
                landed_desc = string.format("level %d, x %d-%d, z %d-%d: %s", want_level, x0, x1, z0, z1, why) })
        end

        -- The tower's two doors, both directions.
        local function tower_east_door_in(prefix)
            pass_door(prefix .. ".eastDoorIn", "poordoor", "poordooropen", 2574, 3250, 2575, 3250, 2573, 3250)
        end
        local function tower_east_door_out(prefix)
            pass_door(prefix .. ".eastDoorOut", "poordoor", "poordooropen", 2574, 3250, 2573, 3250, 2575, 3250)
        end
        local function spindle_room_in(prefix) -- from Kojo's room, south through 2567,3245
            pass_door(prefix .. ".spindleDoorIn", "poordoor", "poordooropen", 2567, 3245, 2567, 3246, 2567, 3245)
        end
        local function spindle_room_out(prefix) -- to Kojo's room, north through 2567,3245
            pass_door(prefix .. ".spindleDoorOut", "poordoor", "poordooropen", 2567, 3245, 2567, 3245, 2567, 3246)
        end
        -- Down the tower's cellar ladder / up from the basement.
        local function tower_ladder_down(name)
            climb(name, "ladder_cellar", 1, { 2566, 3242 }, 0, 2564, 2568, 9640, 9644,
                "beside ladder_from_cellar 2566,9642, maplink.dbrow 0_40_50_5_42 etc. -> +6400")
        end
        local function tower_ladder_up(name)
            climb(name, "ladder_from_cellar", 1, { 2566, 9642 }, 0, 2564, 2568, 3240, 3244,
                "the spindle room beside ladder_cellar 2566,3242")
        end

        -- The journal's rows, against the recorded ones (tags dropped).
        local function journal(name, want)
            local r, j = t.ui.journal_open("Clock Tower")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then
                t.ui.journal_close()
            end
            local diff = nil
            for i = 1, math.max(#want, #lines) do
                if lines[i] ~= want[i] then
                    diff = "row " .. i .. ": want '" .. tostring(want[i]) .. "' read '" .. tostring(lines[i]) .. "'"
                    break
                end
            end
            t.check(name, r == "ok" and diff == nil, tostring(r) .. " " .. #lines .. " rows; " .. (diff or "every row matches"))
        end
        local J1, J2 = "I spoke to Brother Kojo at the Clock Tower South of Ardougne", "and agreed to help him repair the clock."
        local J3, J4 = "To repair the clock I need to find the four coloured cogs and", "place them on the four correctly coloured spindles."
        local function todo(c) return "I haven't placed the " .. c .. " Cog on its spindle yet" end
        local function done(c) return "I have successfully placed the " .. c .. " Cog on its spindle" end

        -- Take a cog and read it in the pack.
        local function take(name, obj)
            local r, d = t.player.click_obj(obj)
            local a = t.inv.await(obj, 1, 10)
            t.check(name, a == "ok", string.format("click_obj(%s) -> %s (%s); inv.await -> %s", obj, tostring(r), tostring(d), tostring(a)))
        end
        -- Place a cog: the varp, the line and the pack.
        local function place(name, obj, pole, stage)
            local r, d = t.player.use_on(obj, t.player.by_symbol("loc", pole))
            local v = t.var.await_server("varp_cogquest", stage, 15)
            local c, n = t.inv.count(obj)
            t.check(name, v == "ok" and c == "ok" and n == 0, string.format("use_on(%s, %s) -> %s (%s); cogquest %d -> %s; left in the pack %s",
                obj, pole, tostring(r), tostring(d), stage, tostring(v), tostring(n)))
            t.expect(name .. ".line", t.msg.expect("The cog fits perfectly."))
        end
        -- A press that only answers with a line.
        local function refused(name, line, press)
            local r, d = press()
            local m, md = t.msg.await(line, 12)
            if m ~= "ok" then
                m, md = t.msg.expect(line)
            end
            t.check(name, m == "ok", string.format("press -> %s (%s); line -> %s (%s)", tostring(r), tostring(d), tostring(m), tostring(md)))
        end
        -- A lever: its other form stands on its tile after the pull.
        local function lever(name, from, to, x)
            local r, d = t.player.click_loc(from, 1, { at = { x, 9661 } })
            t.ticks(3)
            local n, near = t.world.loc_near(to, 10)
            t.check(name, n == "ok" and near.tile_x == x and near.tile_z == 9661,
                string.format("click_loc(%s) -> %s (%s); %s at %s,%s", from, tostring(r), tostring(d), to, tostring(near and near.tile_x), tostring(near and near.tile_z)))
        end
        local function gate_stands(name, sym, x)
            local n, near = t.world.loc_near(sym, 12)
            t.check(name, n == "ok" and near.tile_x == x and near.tile_z == 9657,
                string.format("%s -> %s at %s,%s (want %d,9657)", sym, tostring(n), tostring(near and near.tile_x), tostring(near and near.tile_z), x))
        end
        local function rat_gate(name)
            t.exec(name, t.player.cross_gate, { loc = "ctratgatec", at = { 2579, 9656, 0 }, near = { 2579, 9657 },
                far_ok = function(tl) return tl.x == 2578 and tl.z == 9656 end, far_desc = "2578,9656, west of the gate",
                chat = { "mesbox:The death throes of the rats seem to have shaken the door loose of its hinges. You pick it up and go through." } })
        end

        -- ==== Talk to Brother Kojo, start the quest ====
        -- From the Lumbridge fixture (3206,3233) the only walk on foot into
        -- Kandarin goes through the members' wall south of Taverley (reach.py
        -- 3206,3233 -> 2576,3250: UNREACHABLE at 160; the fewest-door walk at
        -- 400 opens membergater 2933,3320). So: overland to the open ground on
        -- its south side (reach.py 3206,3233 -> 2934,3318: REACH closed-doors
        -- len=387), the walk-through gate membergatel 2934,3320 pressed by the
        -- driver's cross_gate (2934,3318 -> 2934,3322: NEEDS-DOOR len=4 via
        -- membergatel: the only way), then overland from its north side to
        -- the open ground outside the tower's east door (reach.py 2934,3322 ->
        -- 2576,3250: REACH closed-doors len=860 at margins 250/300/400), and the
        -- door is clicked. No teleport, so no Magic is staged and Kojo's
        -- dialogue (no combat-level branch) is the fresh account's.
        t.exec("goto-kojo-start.memberGate", t.player.goto_tile, 2934, 3318, 0)
        t.exec("kojo.memberGate", t.player.cross_gate, { loc = "membergatel", at = { 2934, 3320, 0 },
            near = { 2934, 3318 }, far_ok = function(tile) return tile.z >= 3320 and math.abs(tile.x - 2934) <= 2 end,
            far_desc = "north of the members' gate, z >= 3320", far = { 2934, 3322 } })
        t.exec("goto-kojo-start", t.player.goto_tile, 2576, 3250, 0)
        tower_east_door_in("kojo")
        local kojo_walk = t.player.walk_to(2570, 3249, 20)
        check_at("kojo.inRoom", 0, 2567, 2573, 3246, 3253, "Kojo's room, walk " .. tostring(kojo_walk))
        t.exec("talkToKojo", t.player.talk_to, "brother_kojo", 1)
        t.exec("talkToKojo-dialog", t.chat.play, {
            "player:Hello monk.",
            "npc:Hello adventurer. My name is Brother Kojo. Do you happen to know the time?",
            "player:No, sorry, I don't.",
            "npc:Exactly! This clock tower has recently broken down, and without it nobody can tell the correct time. I must fix it before the town people become too angry!",
            "npc:I don't suppose you could assist me in the repairs? I'll pay you for your help.",
            "choose:Yes.",
            "player:OK old monk, what can I do?",
            "npc:Oh, thank you kindly!",
            "npc:I know one goes on each floor... but I can't exactly remember which goes where specifically. Oh well, I'm sure you can figure it out fairly easily.",
            "player:Well, I'll do my best.",
            "npc:Thank you again! And remember to be careful, the cellar is full of strange beasts!",
        })
        t.expect("started.line", t.msg.expect("You've started a new quest"))
        t.expect("quest.stage.tasked_with_placing_cogs", t.quest.expect_stage("quest_cog_tasked_with_placing_cogs"))

        journal("journal.started", { J1, J2, J3, J4, todo("Blue"), todo("Black"), todo("White"), todo("Red") })

        -- ==== The red cog ([332..442]) ====
        spindle_room_in("red")
        tower_ladder_down("red.down")
        walk_route("red.toDoor", { { 2571, 9644 }, { 2575, 9642 }, { 2578, 9647 } })
        pass_door("red.door", "poordoor", "poordooropen", 2582, 9648, 2581, 9648, 2582, 9648)
        walk_route("red.toCog", { { 2584, 9647 }, { 2584, 9639 }, { 2584, 9631 }, { 2587, 9626 }, { 2591, 9622 },
            { 2594, 9617 }, { 2594, 9609 }, { 2586, 9609 }, { 2584, 9612 } })
        take("red.take", "redcog")
        walk_route("red.back", { { 2586, 9609 }, { 2594, 9609 }, { 2594, 9617 }, { 2591, 9622 }, { 2587, 9626 },
            { 2584, 9631 }, { 2584, 9639 }, { 2584, 9647 } })
        pass_door("red.doorOut", "poordoor", "poordooropen", 2582, 9648, 2582, 9648, 2581, 9648)
        walk_route("red.toSpindle", { { 2578, 9646 }, { 2574, 9642 }, { 2569, 9644 } })
        refused("red.basementSpindle", "The cog doesn't seem to fit.", function()
            return t.player.use_on("redcog", t.player.by_symbol("loc", "clockpole_red"))
        end)
        tower_ladder_up("red.up")
        place("red.place", "redcog", "brokeclockpole_red", 2)
        t.expect("quest.stage.three_remaining_cogs", t.quest.expect_stage("quest_cog_three_remaining_cogs"))

        -- ==== The black cog ([445..567]) ====
        tower_ladder_down("black.down")
        walk_route("black.toDoor1", { { 2571, 9644 }, { 2575, 9642 }, { 2578, 9647 } })
        pass_door("black.door1", "poordoor", "poordooropen", 2582, 9651, 2581, 9651, 2582, 9651)
        walk_route("black.toDoor2", { { 2588, 9649 }, { 2592, 9645 } })
        pass_door("black.door2", "poordoor", "poordooropen", 2595, 9644, 2595, 9644, 2596, 9644)
        walk_route("black.toDoor3", { { 2598, 9646 } })
        pass_door("black.door3", "poordoor", "poordooropen", 2598, 9648, 2598, 9647, 2598, 9648)
        walk_route("black.toCog", { { 2602, 9650 }, { 2606, 9647 }, { 2607, 9641 }, { 2609, 9639 } })
        local black_press, black_detail = t.player.click_obj("blackcog")
        t.exec("black.cool", t.chat.play, { "mesbox:You pour water over the cog. It quickly cools down enough to take." })
        local black_await = t.inv.await("blackcog", 1, 10)
        local _, water = t.inv.count("bucket_water")
        local _, empty = t.inv.count("bucket_empty")
        t.check("black.take", black_await == "ok" and water == 0 and empty == 1, string.format(
            "click_obj(blackcog) -> %s (%s); inv.await -> %s; bucket_water %s, bucket_empty %s", tostring(black_press),
            tostring(black_detail), tostring(black_await), tostring(water), tostring(empty)))
        walk_route("black.fromCog", { { 2608, 9639 }, { 2603, 9638 } })
        pass_door("black.door4Out", "poordoor", "poordooropen", 2602, 9638, 2602, 9638, 2601, 9638)
        walk_route("black.toDoor1Out", { { 2595, 9637 }, { 2590, 9640 }, { 2589, 9646 }, { 2586, 9651 } })
        pass_door("black.door1Out", "poordoor", "poordooropen", 2582, 9651, 2582, 9651, 2581, 9651)

        -- ==== The rat cage, the black cog in hand ([606..885]) ====
        walk_route("cage.toDoor", { { 2578, 9651 } })
        pass_door("cage.door", "poordoor", "poordooropen", 2575, 9651, 2576, 9651, 2575, 9651)
        walk_route("cage.toPoison", { { 2574, 9651 }, { 2568, 9653 }, { 2562, 9655 }, { 2563, 9661 } })
        take("cage.poison", "rat_poison")
        walk_route("cage.toLevers", { { 2562, 9656 }, { 2566, 9658 }, { 2572, 9660 }, { 2579, 9661 }, { 2587, 9661 }, { 2592, 9661 } })
        lever("lever.a.up", "ctlevera", "ctlevera2", 2591)
        -- The gate is off its slot (2593,9657 has an inactiveprisondoor of the
        -- map's own, so the open one is not the nearest); the walk in below
        -- goes through it.
        local shut, shut_at = t.world.loc_near("ctratgatea", 12)
        t.check("lever.a.gateOpen", shut ~= "ok" or shut_at.tile_x ~= 2595, "ctratgatea at 2595,9657 -> " .. tostring(shut))
        lever("lever.b.up", "ctleverb", "ctleverb2", 2593)
        lever("lever.b.down", "ctleverb2", "ctleverb", 2593)
        walk_route("cage.in", { { 2595, 9661 }, { 2596, 9658 }, { 2592, 9657 }, { 2585, 9655 }, { 2580, 9655 } })
        refused("cage.gateShut", "This door does not seem to be openable.", function()
            return t.player.click_loc("ctratgatec", 1, { at = { 2579, 9656 } })
        end)
        walk_route("cage.out", { { 2585, 9655 }, { 2592, 9657 }, { 2596, 9658 }, { 2595, 9661 } })
        lever("lever.a.down", "ctlevera2", "ctlevera", 2591)
        gate_stands("lever.a.gateShut", "ctratgatea", 2595)
        walk_route("cage.outside", { { 2595, 9661 }, { 2596, 9658 } })
        refused("cage.gateOutside", "This door doesn't seem to open from here...", function()
            return t.player.click_loc("ctratgatea", 1, { at = { 2595, 9657 } })
        end)
        walk_route("cage.backToLever", { { 2596, 9660 }, { 2592, 9661 } })
        lever("lever.a.again", "ctlevera", "ctlevera2", 2591)
        walk_route("cage.toTrough", { { 2595, 9661 }, { 2596, 9658 }, { 2592, 9657 }, { 2586, 9655 } })
        t.exec("cage.usePoison", t.player.use_on, "rat_poison", t.player.by_symbol("loc", "ctfoodtrough"))
        t.expect("cage.poison.line1", t.msg.expect("The rats swarm towards the poisoned food..."))
        t.expect("cage.poison.line2", t.msg.expect("... and devour it hungrily."))
        t.expect("cage.poison.line3", t.msg.expect("You see them smashing against the gates in a panic."))
        t.expect("cage.poison.line4", t.msg.expect("They seem to be dying."))
        t.expect("cage.poison.gone", t.inv.expect_absent("rat_poison"))
        t.expect("quest.stage.unmoved_by_the_poison", t.quest.expect_stage("quest_cog_three_remaining_cogs"))
        t.ticks(17)
        for _, rat in ipairs({ "clocktower_rat", "clocktower_rat2", "clocktower_rat3" }) do
            local r = t.npc.tiles(rat)
            t.check("cage.poison.dead." .. rat, r == "no_row", "npc.tiles(" .. rat .. ") -> " .. tostring(r) .. " (want no_row)")
        end
        walk_route("cage.toGate", { { 2580, 9657 } })
        rat_gate("cage.gate")
        refused("cage.whiteTooHeavy", "The cogs are too heavy to carry more than one at a time.", function()
            return t.player.click_obj("whitecog")
        end)
        climb("cage.ladder", "ladder_from_cellar", 1, { 2575, 9655 }, 0, 2576, 2576, 3255, 3255, "straight above ([888])")
        walk_route("black.toEastDoor", { { 2577, 3255 }, { 2577, 3250 } })
        tower_east_door_in("black")
        t.player.walk_to(2568, 3249, 20)
        spindle_room_in("black")
        tower_ladder_down("black.downAgain")
        journal("journal.red", { J1, J2, J3, J4, todo("Blue"), todo("Black"), todo("White"), done("Red") })
        walk_route("black.toSpindle", { { 2571, 9642 } })
        place("black.place", "blackcog", "brokeclockpole_black", 3)
        t.expect("quest.stage.two_remaining_cogs", t.quest.expect_stage("quest_cog_two_remaining_cogs"))

        -- ==== The blue cog ([921..1074]) ====
        tower_ladder_up("blue.up")
        spindle_room_out("blue")
        t.player.walk_to(2573, 3250, 20)
        tower_east_door_out("blue")
        t.exec("goto-cedric-ladder", t.player.goto_tile, 2621, 3260, 0)
        climb("blue.cedricLadder", "ladder_cellar", 1, { 2621, 3261 }, 0, 2619, 2623, 9659, 9663, "the secret path")
        walk_route("blue.secretPath", { { 2613, 9660 }, { 2613, 9652 }, { 2616, 9647 }, { 2616, 9639 }, { 2615, 9632 },
            { 2609, 9630 }, { 2608, 9623 }, { 2607, 9616 }, { 2606, 9609 }, { 2601, 9606 }, { 2596, 9603 },
            { 2590, 9601 }, { 2583, 9600 }, { 2580, 9605 }, { 2580, 9613 }, { 2580, 9621 }, { 2580, 9629 }, { 2577, 9630 } })
        t.exec("blue.wallIn", t.player.cross_gate, { loc = "secretdoor2", at = { 2575, 9631, 0 }, near = { 2576, 9631 },
            far_ok = function(tl) return tl.x == 2575 and tl.z == 9631 end, far_desc = "the wall's own tile ([1029])" })
        take("blue.take", "bluecog")
        climb("blue.cellLadder", "ladder_from_cellar", 1, { 2572, 9631 }, 0, 2571, 2573, 3230, 3232, "south of the tower ([1044])")
        walk_route("blue.toEastDoor", { { 2577, 3235 }, { 2577, 3243 }, { 2577, 3250 } })
        tower_east_door_in("blue")
        t.player.walk_to(2568, 3249, 20)
        spindle_room_in("blue")
        climb("blue.stairs", "spiralstairs", 1, { 2572, 3240 }, 1, 2571, 2571, 3241, 3241, "[1067]")
        place("blue.place", "bluecog", "brokeclockpole_blue", 4)
        t.expect("quest.stage.one_remaining_cog", t.quest.expect_stage("quest_cog_one_remaining_cog"))

        -- ==== The white cog ([1076..1187]) ====
        climb("white.stairsDown", "spiralstairsmiddle", 3, { 2572, 3240 }, 0, 2572, 2572, 3242, 3242, "[1077]")
        tower_ladder_down("white.down")
        journal("journal.redBlackBlue", { J1, J2, J3, J4, done("Blue"), done("Black"), todo("White"), done("Red") })
        walk_route("white.toDoor", { { 2571, 9644 }, { 2575, 9642 }, { 2578, 9647 } })
        pass_door("white.door", "poordoor", "poordooropen", 2575, 9651, 2576, 9651, 2575, 9651)
        walk_route("white.toCage", { { 2574, 9651 }, { 2566, 9655 }, { 2572, 9660 }, { 2579, 9661 }, { 2587, 9661 },
            { 2592, 9661 } })
        -- The lever and its gate are the world's: a pull may have run out.
        local lever_down = t.world.loc_near("ctlevera", 10)
        if lever_down == "ok" then
            lever("white.lever", "ctlevera", "ctlevera2", 2591)
        end
        walk_route("white.throughCage", { { 2595, 9661 }, { 2596, 9658 }, { 2592, 9657 }, { 2584, 9657 }, { 2580, 9657 } })
        rat_gate("white.gate")
        take("white.take", "whitecog")
        climb("white.ladder", "ladder_from_cellar", 1, { 2575, 9655 }, 0, 2576, 2576, 3255, 3255, "straight above ([1160])")
        walk_route("white.toEastDoor", { { 2577, 3255 }, { 2577, 3250 } })
        tower_east_door_in("white")
        t.player.walk_to(2568, 3249, 20)
        spindle_room_in("white")
        climb("white.stairs1", "spiralstairs", 1, { 2572, 3240 }, 1, 2571, 2571, 3241, 3241, "[1178]")
        climb("white.stairs2", "spiralstairsmiddle", 2, { 2572, 3240 }, 2, 2571, 2571, 3241, 3241, "[1180]")
        place("white.place", "whitecog", "brokeclockpole_white", 5)
        t.expect("quest.stage.no_remaining_cogs", t.quest.expect_stage("quest_cog_no_remaining_cogs"))

        -- ==== Kojo ([1189..1205]) ====
        climb("finish.stairs1", "spiralstairstop", 1, { 2572, 3241 }, 1, 2572, 2572, 3242, 3242, "[1193]")
        journal("journal.allPlaced", { J1, J2, "I have placed all four cogs successfully on the spindles.",
            "I should speak to Brother Kojo and claim my reward" })
        climb("finish.stairs2", "spiralstairsmiddle", 3, { 2572, 3240 }, 0, 2572, 2572, 3242, 3242, "[1199]")
        spindle_room_out("finish")
        local coins_before_result, coins_before = t.inv.count("coins")
        local _, fire_before = t.skill.snapshot()
        t.exec("finish.talk", t.player.talk_to, "brother_kojo", 1)
        t.exec("finish.dialog", t.chat.play, {
            "player:I have replaced all the cogs!",
            "npc:Really..? Wait, listen! Well done, well done! Yes yes yes, you've done it! You ARE clever!",
            "npc:The townsfolk will all be able to know the correct time now! Thank you so much for all of your help! And as promised, here is your reward!",
        })
        t.ticks(1)
        t.quest.expect_complete()
        local coins_after_result, coins_after = t.inv.count("coins")
        t.check("reward.coins", coins_before_result == "ok" and coins_after_result == "ok" and coins_after - coins_before == 500,
            string.format("coins %s -> %s", tostring(coins_before), tostring(coins_after)))
        t.expect("reward.firemaking", t.skill.expect_gain("firemaking", 1000, fire_before))

        t.finish(0)
    end,
}
