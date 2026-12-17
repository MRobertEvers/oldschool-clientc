-- Between a Rock... -- the recorded quest, RSProx index 4755..4758 (rev 243.1),
-- against server/scripts/osrs243/quests/quest_betweenarock/ and
-- docs/rsprox-analysis/quests/between_a_rock.md. Tier 1.
--
-- The route is the recording's: the Keldagrim boatmen both ways (Travel, op3),
-- the two Dwarven Ferrymen across Dondakan's river (2 coins a crossing, the
-- first ride of each talked through, later ones by Ferry, op3), Rolad's hut
-- and the Dwarven Mine under it, Wemund's house for the Engineer, Khorvak
-- under White Wolf Mountain. From the surface the Rellekka troll tunnels lead
-- to the south bank (the recorder came by the Grand Exchange's cart instead,
-- which this fixture cannot ride).
--
-- Every talk is one `converse` row: it continues each page, answers each menu
-- from its list, waits out the scenes inside a talk (the granite boots kick,
-- the golden shot, the cannon cutscene) and then checks that the recorded
-- lines came in their recorded order. The pages' full text is the scripts';
-- these rows check the order and the branches.
--
-- The pages are found by chance as recorded: a Dwarven Mine scorpion's corpse
-- 1 in 2, a rock of the mine 1 in 8, page 2 in the cart at 3025,9821. The
-- schematics puzzle is solved from the pieces' places (5 px a press, within
-- 10 of each place, every piece on its first turn). Inside the rock, entry 0
-- (2329,4939) is the one recorded walking to the gold and the west gap of the
-- flames, so the test takes the helmet off and is fired in again until it
-- lands there.

local EAT_BELOW = 50

return {
    id = "betweenarock",
    fixture = "fresh_lumbridge.ini",
    max_frames = 300000,
    setup = {
        "::clearinv",
        "::setlevel attack 99",
        "::setlevel strength 99",
        "::setlevel defence 99",
        "::setlevel hitpoints 99",
        "::setlevel mining 40", -- the quest's requirement
        "::setlevel smithing 50", -- the quest's requirement
        -- the two quests ~dwarfrock_prereqs_met reads
        "::complete quest_dwarfcannon",
        "::complete quest_fishingcontest",
        -- The mines boatman's Travel is offered once The Giant Dwarf is under
        -- way (gdwarf_start.rs2); the recorder had finished it (4755 [1054]).
        "::complete quest_giantdwarf",
        "::give rune_scimitar 1",
        "::give adamant_pickaxe 1", -- mining 40 cannot wield rune (41)
        "::give hammer 1", -- the golden helmet at the anvil
        "::give gold_bar 4", -- 1 for the cannonball, 3 for the helmet
        "::give ammo_mould 1", -- the golden cannonball
        "::give coins 100", -- 2 a crossing
        "::give swordfish 8", -- the scorpions and the Avatar
        -- The Avatar of Magic against a melee build: Protect from Magic, and a
        -- dose for the drain.
        "::setlevel prayer 37",
        "::give 4doseprayerrestore 1",
    },

    run = function(t)
        t.quest.bind({
            varp = "varbit_dwarfrock_quest",
            constants = {
                not_started = 0,
                told_of_rock = 10,
                engineer_confirmed = 20,
                gathering_pages = 30,
                book_ready = 40,
                returned_with_book = 50,
                gold_bar_shown = 60,
                fired_into_rock = 70,
                assembling_schematics = 80,
                in_the_realm = 90,
                avatar_defeated = 100,
                complete = 110,
            },
            row = "quest_betweenarock",
            display = "Between a Rock...",
            scroll_title = "You have been Between a Rock!", -- 4758, questscroll:quest_title
            points = 2,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))
        t.exec("equip.scimitar", t.player.equip, "rune_scimitar")

        local function tile_text(r, tt)
            if r == "ok" and type(tt) == "table" then
                return tt.x .. "," .. tt.z .. "," .. tt.level
            end
            return tostring(r)
        end
        local function here()
            local r, tt = t.world.tile()
            return r == "ok" and tt or nil
        end
        local function stage()
            local r, v = t.quest.stage()
            return r == "ok" and v or -1
        end
        local function held(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or 0
        end
        local function await_tile(pred, ticks, what)
            return t.await({
                level = function()
                    local tt = here()
                    return tt ~= nil and pred(tt)
                end,
                note = what .. ": waiting for the landing",
            }, ticks)
        end

        -- ------------------------------------------------------------
        -- One conversation, whatever its length (see the header).
        -- opts.answers: menu rows in order (exact text or /pattern/).
        -- opts.lines: "kind:fragment" the pages must show, in order.
        -- opts.done(): what must hold once it is over; opts.idle: the
        -- ticks with no dialogue that end it (a scene inside a talk is a
        -- stretch with none); opts.max: the ticks it may take.
        -- ------------------------------------------------------------
        local function plain(s)
            s = tostring(s or "")
            s = s:gsub("<br>", " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            return s
        end
        local function converse(opts)
            local answers = opts.answers or {}
            local lines = opts.lines or {}
            local ai, li = 1, 1
            local log = {}
            local last = nil
            local idle, spent = 0, 0
            local need_idle = opts.idle or 3
            local max = opts.max or 300
            while spent < max do
                local kind = t.chat.kind()
                if kind == "options" then
                    local sel = answers[ai]
                    if sel == nil then
                        local _, rows = t.chat.options()
                        return "mismatch", "a menu with no answer left ("
                            .. table.concat(type(rows) == "table" and rows or {}, " | ") .. ") after "
                            .. table.concat(log, " / ")
                    end
                    local r, d = t.chat.choose(sel)
                    if r ~= "ok" then
                        return r, "choose '" .. sel .. "': " .. tostring(d) .. " after " .. table.concat(log, " / ")
                    end
                    log[#log + 1] = "choose:" .. sel
                    ai = ai + 1
                    idle = 0
                    last = nil
                elseif kind == "npc" or kind == "player" or kind == "mesbox" or kind == "objbox" then
                    -- the text first: it waits for the page a continue
                    -- brought, and the kind read after it is that page's
                    local tr, text = t.chat.text()
                    local now = t.chat.kind()
                    local body = plain(tr == "ok" and text or "")
                    if body == "" or now == "none" or now == "options" then
                        t.ticks(1) -- between two pages
                        spent = spent + 1
                    else
                        local entry = now .. ":" .. body
                        if entry ~= last then
                            log[#log + 1] = entry
                            last = entry
                            local want = lines[li]
                            if want and entry:find(want, 1, true) then
                                li = li + 1
                            end
                        end
                        local r = t.chat.continue_()
                        if r ~= "ok" and r ~= "closed" then
                            -- a page with no continue: a scene is speaking
                            t.ticks(1)
                            spent = spent + 1
                        end
                    end
                    idle = 0
                else
                    if idle >= need_idle and (opts.done == nil or opts.done()) then
                        break
                    end
                    t.ticks(1)
                    spent = spent + 1
                    idle = idle + 1
                end
            end
            local tail = {}
            for i = math.max(1, #log - 5), #log do
                tail[#tail + 1] = log[i]
            end
            local summary = #log .. " page(s)/answers, last: " .. table.concat(tail, " / ")
            if spent >= max then
                return "timeout", "converse: still going after " .. max .. " ticks; " .. summary
            end
            if ai <= #answers then
                return "mismatch", "converse: answer " .. ai .. " ('" .. answers[ai] .. "') never offered; " .. summary
            end
            if li <= #lines then
                return "mismatch", "converse: line " .. li .. " ('" .. lines[li] .. "') not seen in order; " .. summary
            end
            if opts.done and not opts.done() then
                return "mismatch", "converse: over, but its end state does not hold; " .. summary
            end
            return "ok", summary
        end
        local function talk(name, npc, op, opts)
            t.exec(name, t.player.talk_to, npc, op or 1)
            t.exec(name .. "-dialog", converse, opts)
        end
        -- The camera of a scene inside a talk; scriptrun has no camera reader.
        local function scene(name, mark, expect)
            if mark == nil then
                return
            end
            t.exec(name .. ".cutscene", t.cutscene.await, name, { since = mark, expect = expect })
        end

        -- ------------------------------------------------------------
        -- Fights: hitpoints sampled, a swordfish below EAT_BELOW.
        -- ------------------------------------------------------------
        local hp_low, hp_eaten = nil, 0
        local function vitals()
            local hr, hp = t.skill.read("hitpoints")
            if hr == "ok" and type(hp) == "table" and hp.level then
                if hp_low == nil or hp.level < hp_low then
                    hp_low = hp.level
                end
                if hp.level < EAT_BELOW then
                    if t.player.inv_op("swordfish", 1) == "ok" then
                        hp_eaten = hp_eaten + 1
                    end
                    t.ticks(1)
                end
            end
        end
        local function margin_row(name, fight)
            vitals()
            local food = held("swordfish")
            local hr, hp = t.skill.read("hitpoints")
            t.check(name, hp_low ~= nil and hp_low >= 25 and food >= 1,
                fight .. ": lowest hp " .. tostring(hp_low) .. "/99, hp now "
                    .. tostring(hr == "ok" and hp.level or hr) .. ", eaten " .. hp_eaten .. ", left " .. food
                    .. " (margin: lowest hp >= 25 and food left)")
            hp_low = nil
        end

        -- ------------------------------------------------------------
        -- Doors and climbs on foot.
        -- ------------------------------------------------------------
        local function pass_door(prefix, closed_sym, open_sym, door_x, door_z, near_x, near_z, far_x, far_z, far_ok, far_desc)
            t.player.walk_to(near_x, near_z, 30)
            local nr, nt = t.world.tile()
            t.check(prefix .. ".atDoor", nr == "ok" and math.abs(nt.x - near_x) <= 1 and math.abs(nt.z - near_z) <= 1,
                "walked to " .. near_x .. "," .. near_z .. " beside the door at " .. door_x .. "," .. door_z .. " -> " .. tile_text(nr, nt))
            local lvl = (nr == "ok") and nt.level or 0
            local cr, cd = t.world.loc_near(closed_sym, 3)
            if cr == "ok" and cd.tile_x == door_x and cd.tile_z == door_z and cd.level == lvl then
                t.exec(prefix .. ".openDoor", t.player.click_loc, closed_sym, 1, { at = { door_x, door_z } })
                t.ticks(1)
            end
            t.player.walk_to(far_x, far_z, 30)
            local fr, ft = t.world.tile()
            t.check(prefix .. ".throughDoor", fr == "ok" and far_ok(ft),
                "walked through to " .. far_x .. "," .. far_z .. " -> " .. tile_text(fr, ft) .. " (want " .. far_desc .. ")")
        end
        local function climb(name, sym, lx, lz, landed_ok, landed_desc)
            local bt = here()
            local cr, cd = t.player.click_loc(sym, 1, { at = { lx, lz } })
            await_tile(landed_ok, 10, name)
            local wr, wt = t.world.tile()
            t.check(name, (cr == "ok" or cr == "timeout") and bt ~= nil and not landed_ok(bt) and wr == "ok" and landed_ok(wt),
                "from " .. (bt and tile_text("ok", bt) or "?") .. " click_loc(" .. sym .. " at " .. lx .. "," .. lz .. ") -> "
                    .. tostring(cr) .. " " .. tostring(cd) .. "; landed " .. tile_text(wr, wt) .. " (want " .. landed_desc .. ")")
        end

        local function in_rolads_room(tt)
            return tt.level == 0 and tt.x >= 3017 and tt.x <= 3023 and tt.z >= 3450 and tt.z <= 3454
        end
        local function rolad_in(prefix)
            pass_door(prefix .. ".roladDoorIn", "poordoor", "poordooropen", 3016, 3453, 3016, 3453, 3018, 3453,
                in_rolads_room, "inside Rolad's room, x 3017-3023 z 3450-3454")
        end
        local function rolad_out(prefix)
            pass_door(prefix .. ".roladDoorOut", "poordoor", "poordooropen", 3016, 3453, 3017, 3453, 3015, 3456,
                function(tt) return tt.level == 0 and tt.x <= 3016 and tt.z >= 3455 end, "north of the hut, x <= 3016 z >= 3455")
        end

        -- ------------------------------------------------------------
        -- Keldagrim and Dondakan's river.
        -- ------------------------------------------------------------
        local function in_city(tt) return tt.level == 0 and tt.z >= 10176 and tt.z < 10240 and tt.x >= 2816 and tt.x < 2944 end
        local function on_south_bank(tt) return tt.level == 0 and tt.z >= 10112 and tt.z < 10140 and tt.x >= 2832 and tt.x < 2880 end
        local function on_north_bank(tt) return tt.level == 0 and tt.z >= 10140 and tt.z < 10176 and tt.x >= 2816 and tt.x < 2880 end
        local function on_surface(tt) return tt.level == 0 and tt.z < 4000 end
        local function by_dondakan(tt)
            return tt.level == 0 and math.abs(tt.x - 2824) <= 1 and math.abs(tt.z - 10170) <= 1
        end

        -- The Keldagrim boatman: the dock to the south bank (keldagrim_travel.rs2,
        -- 4755 [486]).
        local function city_to_bank(name)
            t.player.walk_to(2889, 10226, 80) -- the dock, 2888,10227
            t.exec(name .. "-cityBoatman", t.player.talk_to, "dwarf_city_boatman_city", 3)
            await_tile(on_south_bank, 15, name)
            local tt = here()
            t.check(name .. ".southBank", tt ~= nil and tt.x == 2838 and tt.z == 10127,
                "landed " .. (tt and tile_text("ok", tt) or "?") .. " (want 2838,10127: 4755 [489])")
        end
        -- The mines boatman: the south bank to the dock (4755 [1062]).
        local function bank_to_city(name)
            t.player.walk_to(2843, 10131, 60) -- the mines boatman, 2842,10129
            t.exec(name .. "-minesBoatman", t.player.talk_to, "dwarf_city_boatman_mines", 3)
            await_tile(in_city, 15, name)
            local tt = here()
            t.check(name .. ".city", tt ~= nil and tt.x == 2892 and tt.z == 10225,
                "landed " .. (tt and tile_text("ok", tt) or "?") .. " (want 2892,10225: 4755 [1062])")
        end

        local ferried1, ferried2 = 0, 0
        -- The south ferryman: the north bank, 2836 or 2837,10143 (4755 [494]).
        local function ferry_north(name)
            local before = held("coins")
            if ferried1 == 0 then
                talk(name, "dwarfrock_ferryman1", 1, {
                    answers = { "Yes please." },
                    lines = { "npc:Want to cross the river? It's just 2 gold pieces!", "player:Yes please." },
                    done = function() local tt = here(); return tt ~= nil and on_north_bank(tt) end,
                })
            else
                t.exec(name, t.player.talk_to, "dwarfrock_ferryman1", 3)
            end
            await_tile(on_north_bank, 10, name)
            local tt = here()
            t.check(name .. ".crossed", tt ~= nil and (tt.x == 2836 or tt.x == 2837) and tt.z == 10143 and held("coins") == before - 2,
                "landed " .. (tt and tile_text("ok", tt) or "?") .. " (want 2836..2837,10143); coins "
                    .. before .. " -> " .. held("coins") .. " (want -2)")
            ferried1 = ferried1 + 1
        end
        -- The north ferryman: the south bank, 2863,10134 (4755 [1008]).
        local function ferry_south(name)
            local before = held("coins")
            t.player.walk_to(2854, 10145, 60) -- the north ferryman, 2855,10144
            if ferried2 == 0 then
                talk(name, "dwarfrock_ferryman2", 1, {
                    answers = { "Yes please." },
                    lines = { "npc:Hello, want to cross the river?", "player:Are you going to charge me too?",
                        "npc:Are you kidding?", "npc:Of course I am! But it's just 2 gold coins", "player:Yes please." },
                    done = function() local tt = here(); return tt ~= nil and on_south_bank(tt) end,
                })
            else
                t.exec(name, t.player.talk_to, "dwarfrock_ferryman2", 3)
            end
            await_tile(on_south_bank, 10, name)
            local tt = here()
            t.check(name .. ".crossed", tt ~= nil and tt.x == 2863 and tt.z == 10134 and held("coins") == before - 2,
                "landed " .. (tt and tile_text("ok", tt) or "?") .. " (want 2863,10134); coins "
                    .. before .. " -> " .. held("coins") .. " (want -2)")
            ferried2 = ferried2 + 1
        end

        -- To Dondakan from the surface, the city or the south bank.
        local function to_dondakan(name)
            local tt = here()
            if tt ~= nil and on_surface(tt) then
                if not (math.abs(tt.x - 2730) <= 4 and math.abs(tt.z - 3712) <= 4) then
                    t.exec(name .. "-goto-trollTunnel", t.player.goto_tile, 2730, 3712, 0)
                end
                t.player.walk_to(2730, 3712, 10)
                climb(name .. "-trollTunnel", "trollromance_stronghold_exit_tunnel", 2731, 3712,
                    function(w) return w.level == 0 and w.x == 2773 and w.z == 10162 end, "the troll room 2773,10162")
                climb(name .. "-caveEntrance", "dwarf_cavewall_tunnel", 2781, 10161,
                    function(w) return w.level == 0 and w.x == 2838 and w.z == 10124 end, "the south bank 2838,10124")
            elseif tt ~= nil and in_city(tt) then
                city_to_bank(name)
            end
            ferry_north(name .. "-ferry")
            t.ticks(3) -- the crossing's fade
            -- the landing is 25 tiles from him (4755 [494] -> [598])
            -- east round the river and back, ~76 tiles (4757 [1656..1703])
            local wr, wd = t.player.walk_to(2826, 10165, 120)
            t.check(name .. ".walk", wr == "ok", "walk_to 2826,10165 -> " .. tostring(wr) .. " " .. tostring(wd))
            t.exec(name .. ".dondakanPresent", t.npc.await_present, "dwarfrock_multi_dondakan", 15, 10)
        end
        -- To Keldagrim from Dondakan's bank.
        local function to_keldagrim(name)
            ferry_south(name .. "-ferry")
            bank_to_city(name)
        end
        -- Out of Keldagrim to the hillside east of Rellekka.
        local function leave_keldagrim(name)
            city_to_bank(name)
            t.ticks(3)
            climb(name .. "-caveEntrance", "dwarf_cave_entrance", 2838, 10123,
                function(w) return w.level == 0 and w.x == 2778 and w.z == 10161 end, "the troll room 2778,10161")
            t.ticks(3)
            climb(name .. "-trollRoomTunnel", "trollromance_piste_exit_tunnel_bottom", 2771, 10161,
                on_surface, "the hillside east of Rellekka (2730,3713)")
            t.ticks(3)
        end

        -- Walk up to the nearest copy of a loc in the city before using it.
        local function approach(name, sym)
            local r, l = t.world.loc_near(sym, 60)
            t.check(name .. ".locate", r == "ok" and type(l) == "table",
                "world.loc_near(" .. sym .. ", 60) -> " .. tostring(r))
            if r == "ok" and type(l) == "table" then
                t.player.walk_to(l.tile_x, l.tile_z, 80)
            end
        end

        -- ============================================================
        -- Dondakan: the quest starts (4755 [633..795]).
        -- ============================================================
        t.ticklog.mark("leg.start")
        t.exec("goto-memberGate", t.player.goto_tile, 2934, 3318, 0)
        t.exec("memberGate", t.player.cross_gate, { loc = "membergatel", at = { 2934, 3320, 0 },
            near = { 2934, 3318 }, far_ok = function(tile) return tile.z >= 3320 and math.abs(tile.x - 2934) <= 2 end,
            far_desc = "north of the members' gate, z >= 3320" })
        to_dondakan("toDondakan")
        talk("talkToDondakan", "dwarfrock_multi_dondakan", 1, {
            answers = { "Why are you firing a cannon at a wall?", "Yes.", "What did you need me to do?" },
            lines = {
                "player:Hello!", "npc:What?", "player:I said hello!", "npc:Hello!",
                "player:Why are you firing a cannon at a wall?", "npc:It's not a wall! It's a rock!",
                "npc:Perhaps a young adventurer like you",
                "player:Sure, sounds interesting!", "npc:Welcome aboard then!",
                "player:What did you need me to do?", "npc:I want you to find out some more information on the rock.",
                "npc:Look, try the city",
            },
            done = function() return stage() == 10 end,
        })
        t.expect("quest.stage.told_of_rock", t.quest.expect_stage("told_of_rock"))

        -- ============================================================
        -- The Dwarven Engineer (4756 [295..305]).
        -- ============================================================
        t.ticklog.mark("leg.engineer")
        to_keldagrim("toEngineer")
        t.player.walk_to(2871, 10200, 80) -- Wemund's house, 4756 [294]
        talk("talkToEngineer", "dwarfrock_engineer1", 1, {
            lines = {
                "player:Do you know anything about this rock in the mines?", "npc:Now what rock would that be, exactly?",
                "npc:Ah, Don's rock, right?", "npc:No, no one knows.", "player:So where can I find this Rolad?",
                "npc:I think he's currently with the Black Guard at Ice Mountain.", "player:Great, thanks a lot!",
            },
            done = function() return stage() == 20 end,
        })
        t.expect("quest.stage.engineer_confirmed", t.quest.expect_stage("engineer_confirmed"))

        -- ============================================================
        -- Rolad (4757 [198..260]).
        -- ============================================================
        t.ticklog.mark("leg.rolad")
        leave_keldagrim("leaveKeldagrimForRolad")
        t.exec("goto-taverleyGate", t.player.goto_tile, 2932, 3450, 0)
        t.exec("taverleyGateOut", t.player.cross_gate, { loc = "membergater", at = { 2935, 3450, 0 },
            near = { 2934, 3450 }, far_ok = function(tl) return tl.x >= 2936 end,
            far_desc = "out of Taverley, x >= 2936", far = { 2937, 3450 } })
        t.exec("goto-roladHut", t.player.goto_tile, 3015, 3457, 0)
        rolad_in("talkToRolad")
        talk("talkToRolad", "dwarfrock_rolad", 1, {
            lines = {
                "player:Excuse me... would you happen to be Rolad the scholar?", "npc:Why, yes, I think so",
                "npc:I'm not entirely sure, but it seems to describe this very rock",
                "npc:Oh dear...", "player:What's wrong?", "player:What? No! I need that book!",
                "npc:I probably lost them in the mines below.",
                "player:Okay, thanks, I'll go and look for the pages then.",
            },
            idle = 4,
            done = function() return stage() == 30 end,
        })
        t.expect("quest.stage.gathering_pages", t.quest.expect_stage("gathering_pages"))

        -- ============================================================
        -- The three pages in the Dwarven Mine (4757 [700..1063]).
        -- ============================================================
        t.ticklog.mark("leg.pages")
        local function has_page(n)
            return held("dwarf_rock_page" .. n) >= 1 or held("dwarf_rock_pagex3") >= 1
        end
        climb("enterDwarvenMine", "fai_dwarf_trapdoor_down", 3019, 3450,
            function(tt) return tt.level == 0 and tt.z > 9800 and tt.z < 9860 and tt.x >= 3012 and tt.x <= 3026 end,
            "the Dwarven Mine under the hut")

        -- Page 1: a scorpion's corpse, 1 in 2.
        t.exec("goto-scorpions", t.player.goto_tile, 3042, 9793, 0)
        local kills = 0
        while not has_page(1) and kills < 12 do
            kills = kills + 1
            vitals()
            local ar = t.player.attack("scorpion", 2, 20)
            if ar == "ok" then
                t.npc.await_dead("scorpion", 60)
            else
                t.ticks(10) -- none in reach: wait for a respawn
            end
            vitals()
            t.ticks(3)
            if t.chat.kind() ~= "none" then
                t.exec("scorpionPage-dialog", converse, {
                    lines = { "objbox:You turn over the corpse of the scorpion and find a missing page of Rolad's book!" },
                })
            end
        end
        t.check("gotPage1", has_page(1), "dwarf_rock_page1 after " .. kills .. " scorpion kill(s) (1 in 2 a kill: 4757 [813], [821])")
        margin_row("killScorpion.margin", "scorpions of the Dwarven Mine")

        -- Page 3: behind a mined rock (not adamantite or coal), 1 in 8. The
        -- ore is dropped as it comes so the page has room.
        local ores = { { "tinrock1", "tin_ore" }, { "tinrock2", "tin_ore" }, { "copperrock1", "copper_ore" },
            { "copperrock2", "copper_ore" }, { "ironrock1", "iron_ore" }, { "ironrock2", "iron_ore" },
            { "clayrock1", "clay" }, { "clayrock2", "clay" } }
        t.player.walk_to(3055, 9779, 40)
        local mined, swings = 0, 0
        while not has_page(3) and swings < 80 do
            swings = swings + 1
            local sym, ore, loc = nil, nil, nil
            for _, row in ipairs(ores) do
                local r, l = t.world.loc_near(row[1], 10)
                if r == "ok" and type(l) == "table" then
                    sym, ore, loc = row[1], row[2], l
                    break
                end
            end
            if sym == nil then
                t.ticks(5) -- every rock near is mined out: wait for a respawn
            else
                local before = held(ore)
                t.player.click_loc(sym, 1, { at = { loc.tile_x, loc.tile_z } })
                t.await({
                    level = function() return held(ore) > before or t.chat.kind() ~= "none" end,
                    note = "mine " .. sym,
                }, 40)
                if held(ore) > before then
                    mined = mined + 1
                end
                if t.chat.kind() ~= "none" then
                    t.exec("minedPage-dialog", converse, {
                        lines = { "objbox:You see something lying just behind the rock you just mined" },
                    })
                end
                if held(ore) > 0 then
                    t.player.drop(ore)
                end
            end
        end
        t.check("gotPage3", has_page(3), "dwarf_rock_page3 after " .. mined .. " ore (1 in 8 an ore: 4757 [887], [947])")

        -- Page 2: the cart at 3025,9821; with all three the pages fold into
        -- one when its box shuts (4757 [1061] -> [1063]).
        t.exec("searchCart", t.player.click_loc, "dwarfrock_book_cart", 1, { at = { 3025, 9821 } })
        t.exec("searchCart-dialog", converse, {
            lines = {
                "objbox:At the bottom of the cart you find a missing page of Rolad's book!",
                "objbox:You've found all three of Rolad's missing pages.",
            },
            idle = 3,
            done = function() return held("dwarf_rock_pagex3") == 1 end,
        })
        t.check("pagesCombined", held("dwarf_rock_pagex3") == 1 and held("dwarf_rock_page1") == 0
                and held("dwarf_rock_page2") == 0 and held("dwarf_rock_page3") == 0,
            "pagex3 " .. held("dwarf_rock_pagex3") .. ", pages " .. held("dwarf_rock_page1") .. "/"
                .. held("dwarf_rock_page2") .. "/" .. held("dwarf_rock_page3"))

        -- ============================================================
        -- Rolad mends the book (4757 [1118..1145]); the first reading
        -- (4757 [1149..1155]).
        -- ============================================================
        t.ticklog.mark("leg.book")
        t.exec("goto-mineLadder", t.player.goto_tile, 3020, 9849, 0)
        climb("goBackUpToRolad", "ladder_from_cellar_directional", 3019, 9850, in_rolads_room, "Rolad's room")
        t.exec("talkToRoladWithPages.roladPresent", t.npc.await_present, "dwarfrock_rolad", 10, 10)
        talk("talkToRoladWithPages", "dwarfrock_rolad", 1, {
            answers = { "Of course." },
            lines = {
                "player:Look, I found all of your missing pages!", "npc:Missing pages..?",
                "npc:Oh yes, quite right... let me see them", "npc:There you go...",
                "player:Of course, I'd be happy to!", "npc:Splendid, now, there's a good dwarf!",
            },
            done = function() return stage() == 40 end,
        })
        t.expect("quest.stage.book_ready", t.quest.expect_stage("book_ready"))

        local function read_book(name)
            t.exec(name, t.player.inv_op, "dwarf_rock_book", 1)
            t.exec(name .. ".open", t.ui.await_open, "book", 10)
            t.exec(name .. ".row1", t.ui.expect_text, "book:page_left_text_1", "... in such a way that the", 5)
            -- The close button is bound by the book's onload clientscript
            -- (closebutton_click), which this runner does not run; the live
            -- client's press sends CLOSE_MODAL, and so does this.
            t.ticks(1)
            t.ui.close_modal()
            local r = t.ui.await_close("book", 5)
            t.check(name .. ".closed", r == "ok", "book closed: " .. tostring(r))
        end
        read_book("readBook")
        t.exec("readBook-dialog", converse, {
            lines = { "objbox:That certainly was an interesting read! You now have enough info for Dondakan." },
        })
        t.expect("quest.stage.returned_with_book", t.quest.expect_stage("returned_with_book"))

        -- ============================================================
        -- Dondakan hears of the book; the granite boots (4757 [1726..1860]).
        -- ============================================================
        t.ticklog.mark("leg.bookReport")
        rolad_out("leaveRolad")
        t.exec("goto-taverleyGateBack", t.player.goto_tile, 2937, 3450, 0)
        t.exec("taverleyGateIn", t.player.cross_gate, { loc = "membergater", at = { 2935, 3450, 0 },
            near = { 2936, 3450 }, far_ok = function(tl) return tl.x <= 2935 end, far_desc = "inside Taverley, x <= 2935" })
        to_dondakan("toDondakanWithBook")
        local kick_mark = t.cutscene.mark()
        talk("talkToDondakanWithBook", "dwarfrock_multi_dondakan", 1, {
            answers = { "What have you tried so far?", "What else did you try?", "I'll be back later." },
            lines = {
                "player:Rolad gave me a book that was quite interesting to read!", "npc:What? What? Tell me!",
                "npc:Well, we're not very much closer to a solution then, are we?",
                "player:What have you tried so far?", "npc:Well, then I had an even more clever idea!",
                "npc:They're made out of granite!", "npc:Did you see? Did you?",
                "npc:Don't be silly, I'm sure there must be some known material", "player:I'll be back later.",
            },
            idle = 25, -- the kick: 19 ticks with no page
            done = function() return stage() == 60 end,
        })
        scene("graniteKick", kick_mark, {
            { op = "moveto", coord = "0_44_158_1_58", height = 500 },
            { op = "lookat", coord = "0_44_158_11_63" },
            { op = "reset" },
        })
        t.expect("quest.stage.gold_bar_shown", t.quest.expect_stage("gold_bar_shown"))

        -- A gold bar shown, not spent (4757 [2421..2470]).
        local dondakan = t.player.by_symbol("npc", "dwarfrock_multi_dondakan")
        t.exec("useGoldBarOnDondakan", t.player.use_on, "gold_bar", dondakan)
        t.exec("useGoldBarOnDondakan-dialog", converse, {
            lines = {
                "npc:Haha, you want me to make a golden cannonball?",
                "player:Well... the book does say that there's gold inside the rock",
                "npc:Tell you what, if you make a golden cannonball and give it to me, I'll fire it at the rock.",
            },
        })
        t.check("useGoldBarOnDondakan.notSpent", held("gold_bar") == 4, "gold_bar " .. held("gold_bar") .. " (want 4)")

        -- ============================================================
        -- The golden cannonball at Keldagrim's furnace (4757 [2805..2813]).
        -- ============================================================
        t.ticklog.mark("leg.cannonball")
        to_keldagrim("toFurnace")
        approach("makeGoldCannonball", "dwarf_keldagrim_furnace")
        t.exec("makeGoldCannonball", t.player.use_on, "gold_bar", t.player.by_symbol("loc", "dwarf_keldagrim_furnace"))
        t.exec("makeGoldCannonball-dialog", converse, {
            answers = { "Yes." },
            idle = 2,
            max = 40,
            done = function() return held("dwarf_rock_cannonball_gold") == 1 end,
        })
        t.check("gotCannonball", held("dwarf_rock_cannonball_gold") == 1 and held("gold_bar") == 3,
            "cannonball " .. held("dwarf_rock_cannonball_gold") .. ", gold_bar " .. held("gold_bar") .. " (want 1, 3)")

        -- ============================================================
        -- The golden shot, and Dondakan's plan (4757 [2861..2989]).
        -- ============================================================
        t.ticklog.mark("leg.goldenShot")
        to_dondakan("toDondakanWithCannonball")
        local shot_mark = t.cutscene.mark()
        t.exec("useGoldCannonballOnDondakan", t.player.use_on, "dwarf_rock_cannonball_gold",
            t.player.by_symbol("npc", "dwarfrock_multi_dondakan"))
        t.exec("useGoldCannonballOnDondakan-dialog", converse, {
            answers = { "Yes, I'm sure this will crack open the rock.", "So you want to... fire me into the rock?",
                "I can't argue with that, shoot me in!" },
            lines = {
                "player:I have that golden cannonball you asked me to make.",
                "npc:It breaks my heart to ruin such a fine piece of crafting",
                "npc:Did... did... did you see that?", "player:The cannonball went right through it!",
                "npc:Don't be silly now. It's just a rock",
                "player:So you want to... fire me into the rock?", "player:I can't argue with that, shoot me in!",
                "npc:That's it, yes! Here, I have one part of the schematics", "player:That's what I thought you'd say.",
            },
            idle = 12, -- the shot: 9 ticks with no page
            done = function() return stage() == 80 and held("dwarf_rock_schematic1") == 1 end,
        })
        scene("goldenShot", shot_mark, {
            { op = "moveto", coord = "0_44_158_6_50", height = 600 },
            { op = "lookat", coord = "0_44_158_6_61", height = 400 },
            { op = "moveto", coord = "0_44_158_6_58", height = 550 },
            { op = "reset" },
        })
        t.check("useGoldCannonballOnDondakan.spent", held("dwarf_rock_cannonball_gold") == 0,
            "cannonball " .. held("dwarf_rock_cannonball_gold") .. " (want 0)")
        t.expect("quest.stage.assembling_schematics", t.quest.expect_stage("assembling_schematics"))

        -- ============================================================
        -- The book's last page (4757 [3026..3052]).
        -- ============================================================
        read_book("readBookAgain")
        t.exec("readBookAgain-dialog", converse, {
            answers = { "Yes." },
            lines = {
                "mesbox:As you finish reading the book, you notice the last page has a very peculiar picture",
                "objbox:You tear out the page and find what appears to be one of the schematics",
            },
            done = function() return held("dwarf_rock_base_schematic") == 1 end,
        })
        t.check("gotBaseSchematic", held("dwarf_rock_base_schematic") == 1 and held("dwarf_rock_book") == 0,
            "base schematic " .. held("dwarf_rock_base_schematic") .. ", book " .. held("dwarf_rock_book") .. " (want 1, 0)")

        -- ============================================================
        -- The Engineer's part and the golden helmet (4757 [3278..3340]).
        -- ============================================================
        t.ticklog.mark("leg.engineerAgain")
        to_keldagrim("toEngineerAgain")
        t.player.walk_to(2871, 10200, 80)
        talk("talkToEngineerAgain", "dwarfrock_engineer1", 1, {
            lines = {
                "player:Do you have any schematics related to the dwarven multicannon?",
                "npc:Why, what do you need them for?", "npc:Haha, that I would like to see!",
                "npc:Here, take this. Khorvak sent it to me", "player:Thanks... I suppose.",
            },
            done = function() return held("dwarf_rock_schematic2") == 1 end,
        })
        approach("smithHelmet", "dwarf_keldagrim_anvil")
        t.exec("smithHelmet", t.player.click_loc, "dwarf_keldagrim_anvil", 1)
        t.exec("smithHelmet-dialog", converse, {
            answers = { "Yes." },
            idle = 2,
            max = 30,
            done = function() return held("dwarf_goldrock_helmet") == 1 end,
        })
        t.check("gotHelmet", held("dwarf_goldrock_helmet") == 1 and held("gold_bar") == 0,
            "helmet " .. held("dwarf_goldrock_helmet") .. ", gold_bar " .. held("gold_bar") .. " (want 1, 0)")

        -- ============================================================
        -- Khorvak's part (4757 [3800..3925]).
        -- ============================================================
        t.ticklog.mark("leg.khorvak")
        leave_keldagrim("leaveKeldagrimForKhorvak")
        t.exec("goto-whiteWolfStairs", t.player.goto_tile, 2820, 3490, 0)
        climb("enterKhorvakRoom", "tunnelstairstop", 2820, 3484,
            function(tt) return tt.level == 0 and tt.z > 9800 and tt.z < 9900 end, "the tunnel under White Wolf Mountain")
        t.player.walk_to(2862, 9877, 120)
        talk("talkToKhorvak", "dwarfrock_engineer2", 1, {
            answers = { "No, I've had enough of buying drinks for people!" },
            lines = {
                "player:I'm looking for schematics to modify the dwarven multicannon", "npc:Just give me a drink",
                "player:No, I've had enough of buying drinks for people!",
                "npc:Pffft, I only wanted a dwarven shtout", "npc:Here, have the shtupid schematic",
            },
            done = function() return held("dwarf_rock_schematic3") == 1 end,
        })

        -- ============================================================
        -- The schematics puzzle (4757 [3934..4006]).
        -- ============================================================
        t.ticklog.mark("leg.puzzle")
        t.exec("assembleSchematic", t.player.inv_op, "dwarf_rock_schematic1", 1)
        t.exec("schematicPuzzle.open", t.ui.await_open, "dwarf_rock_schematics", 10)
        local w = {}
        for _, n in ipairs({ "dr_select1", "dr_select2", "dr_select3", "dr_move_up", "dr_move_down",
            "dr_move_left", "dr_move_right", "dr_rotate_button" }) do
            local _, wd = t.ui.widget("dwarf_rock_schematics_control:" .. n)
            w[n] = wd
        end
        local function var(name)
            local r, v = t.var.server(name)
            return r == "ok" and v or nil
        end
        local function press(n, k)
            for _ = 1, k do
                t.ui.invoke(w[n], 0) -- an IF1 button: the op-less IF_BUTTON
                t.ticks(1)
            end
        end
        local TARGET = { { 239, 171 }, { 236, 173 }, { 239, 174 } }
        local selected0 = { var("varp_if1"), var("varp_if2"), var("varp_if3") }
        t.check("schematicPuzzle.firstSelected", selected0[1] == 1 and selected0[2] == 0 and selected0[3] == 0,
            "select boxes " .. table.concat({ tostring(selected0[1]), tostring(selected0[2]), tostring(selected0[3]) }, "/")
                .. " (want 1/0/0: 4757 [3934])")
        for p = 1, 3 do
            if var("varbit_dwarfrock_schematics_solved") == 1 then
                break
            end
            for q = 1, 3 do
                if (q == p) ~= (var("varp_if" .. q) == 1) then
                    press("dr_select" .. q, 1)
                end
            end
            local rot = var("varp_torirs_dwarfrock_puzzle_rot" .. p) or 1
            press("dr_rotate_button", (5 - rot) % 4)
            local x = var("varp_torirs_dwarfrock_puzzle_x" .. p) or TARGET[p][1]
            local y = var("varp_torirs_dwarfrock_puzzle_y" .. p) or TARGET[p][2]
            local dx, dy = TARGET[p][1] - x, TARGET[p][2] - y
            press(dx > 0 and "dr_move_right" or "dr_move_left", math.floor(math.abs(dx) / 5 + 0.5))
            press(dy > 0 and "dr_move_down" or "dr_move_up", math.floor(math.abs(dy) / 5 + 0.5))
            local ax = var("varp_torirs_dwarfrock_puzzle_x" .. p)
            local ay = var("varp_torirs_dwarfrock_puzzle_y" .. p)
            t.check("schematicPuzzle.piece" .. p,
                var("varp_torirs_dwarfrock_puzzle_rot" .. p) == 1 or var("varbit_dwarfrock_schematics_solved") == 1,
                string.format("piece %d: turn %s -> %s, place %s,%s -> %s,%s (target %d,%d, within 10)", p, tostring(rot),
                    tostring(var("varp_torirs_dwarfrock_puzzle_rot" .. p)), tostring(x), tostring(y), tostring(ax), tostring(ay),
                    TARGET[p][1], TARGET[p][2]))
        end
        local pr = t.ui.await_close("dwarf_rock_schematics", 10)
        t.check("schematicPuzzle.closed", pr == "ok", "the puzzle closed: " .. tostring(pr))
        t.check("gotAssembledSchematic", var("varbit_dwarfrock_schematics_solved") == 1
                and held("dwarf_rock_schematic_assembled") == 1 and held("dwarf_rock_base_schematic") == 0
                and held("dwarf_rock_schematic1") == 0 and held("dwarf_rock_schematic2") == 0 and held("dwarf_rock_schematic3") == 0,
            "solved " .. tostring(var("varbit_dwarfrock_schematics_solved")) .. ", assembled "
                .. held("dwarf_rock_schematic_assembled") .. " (want 1, the four parts gone)")

        -- ============================================================
        -- Fired into the rock (4757 [4152..4315]).
        -- ============================================================
        t.ticklog.mark("leg.cannon")
        t.player.walk_to(2820, 9882, 120)
        climb("leaveKhorvakRoom", "tunnelstairs", 2820, 9883,
            function(tt) return tt.level == 0 and tt.z > 3470 and tt.z < 3500 end, "White Wolf Mountain at the stair hut")
        t.player.walk_to(2820, 3490, 20)
        to_dondakan("toDondakanWithHelmet")
        talk("talkToDondakanHelmetHeld", "dwarfrock_multi_dondakan", 1, {
            lines = {
                "player:I've got your schematics all assembled, and I have that golden helmet as well!",
                "npc:Well, go ahead and wear your helmet!",
            },
        })
        local function in_realm(tt)
            return tt.level == 0 and tt.x >= 2304 and tt.x <= 2431 and tt.z >= 4928 and tt.z <= 4991
        end
        t.exec("equip.helmet", t.player.equip, "dwarf_goldrock_helmet")
        local cannon_mark = t.cutscene.mark()
        talk("talkToDondakanReady", "dwarfrock_multi_dondakan", 1, {
            answers = { "Ready as I'll ever be." },
            lines = {
                "npc:Wonderful! These schematics look simple enough", "player:Ready as I'll ever be...",
                "npc:Okay, here we go, let me have a look at those schematics",
            },
            idle = 12,
            max = 400,
            done = function() local tt = here(); return tt ~= nil and in_realm(tt) end,
        })
        scene("cannonCutscene", cannon_mark, {
            { op = "moveto", coord = "3_32_77_9_40", height = 500 },
            { op = "lookat", coord = "3_32_77_9_50" },
        })
        local lt = here()
        t.check("realm.landed", lt ~= nil and lt.x == 2420 and lt.z == 4965 and lt.level == 0,
            "landed " .. (lt and tile_text("ok", lt) or "?") .. " (want 2420,4965: 4757 [4254])")
        t.expect("quest.stage.in_the_realm", t.quest.expect_stage("in_the_realm"))
        -- The arrival: no-continue pages three ticks apart, then the helmet's
        -- box, the only one with a continue (4757 [4254..4300]).
        t.exec("realm.arrival", converse, {
            lines = { "player:Where... where am I?", "player:What is this place?",
                "mesbox:You hear muffled sounds through the rock wall.",
                "mesbox:You start to feel a little claustrophobic in here...",
                "player:...inside the rock!", "npc:You are in my domain now!",
                "mesbox:Your helmet starts to feel heavier and heavier!" },
            idle = 12,
            max = 200,
        })

        -- Out again by taking off the helmet (4757 [4322]).
        t.exec("realm.helmetOff", t.player.unequip, "dwarf_goldrock_helmet")
        await_tile(by_dondakan, 6, "realm.helmetOff")
        local ot = here()
        t.check("realm.out", ot ~= nil and by_dondakan(ot), "after the helmet came off -> "
            .. (ot and tile_text("ok", ot) or "?") .. " (want within 1 of 2824,10170: 4757 [4322])")

        -- ============================================================
        -- Inside the rock again (4758 [15..46]): until entry 0.
        -- ============================================================
        t.ticklog.mark("leg.realm")
        local entered = nil
        local tries = 0
        local heard = false
        while entered == nil and tries < 8 do
            tries = tries + 1
            if t.chat.kind() ~= "none" then
                t.exec("realm.leftBox-" .. tries, converse, {})
            end
            t.player.equip("dwarf_goldrock_helmet")
            local lines = { "npc:So are you ready to have another go in the rock?", "player:Ready as I'll ever be...",
                "npc:Okay, here we go, hold on to your helmet!" }
            if not heard then
                table.insert(lines, 1, "npc:So, tell me! What did you see inside!")
                heard = true
            end
            talk("talkToDondakanAgain-" .. tries, "dwarfrock_multi_dondakan", 1, {
                answers = { "Ready as I'll ever be." },
                lines = lines,
                idle = 6,
                max = 80,
                done = function() local tt = here(); return tt ~= nil and in_realm(tt) end,
            })
            local et = here()
            if et ~= nil and et.x == 2329 and et.z == 4939 then
                entered = et
            elseif et ~= nil then
                t.check("realm.entry-" .. tries, (et.x == 2391 and et.z == 4936) or (et.x == 2329 and et.z == 4973),
                    "landed " .. tile_text("ok", et) .. " (one of the recorded entries 2391,4936 / 2329,4973; out again for 2329,4939)")
                t.player.unequip("dwarf_goldrock_helmet")
                await_tile(by_dondakan, 6, "realm.out-" .. tries)
            end
        end
        t.check("realm.entry0", entered ~= nil, "landed on 2329,4939 after " .. tries .. " entr(ies)")
        if entered == nil then
            return
        end

        -- Gold: the recorded rocks south-west of the flames (4758 [50..300]).
        local gold_rocks = {
            { "goldrock1", 2334, 4936 }, { "goldrock2", 2338, 4935 }, { "goldrock1", 2348, 4932 },
            { "goldrock2", 2351, 4934 }, { "goldrock2", 2347, 4943 }, { "goldrock1", 2343, 4946 },
        }
        local ri, presses = 1, 0
        while held("gold_ore") < 6 and presses < 60 do
            presses = presses + 1
            local rock = gold_rocks[ri]
            local before = held("gold_ore")
            local cr = t.player.click_loc(rock[1], 1, { at = { rock[2], rock[3] } })
            if cr == "ok" then
                t.await({
                    level = function() return held("gold_ore") > before or t.chat.kind() ~= "none" end,
                    note = "mine gold at " .. rock[2] .. "," .. rock[3],
                }, 40)
            end
            if t.chat.kind() ~= "none" then
                -- the Being's warning (4758 [119])
                t.exec("realm.beingWarns-" .. presses, converse, { lines = { "npc:" } })
            end
            if cr ~= "ok" or held("gold_ore") > before then
                ri = ri % #gold_rocks + 1 -- one ore and the rock is spent
            end
        end
        t.check("realm.mine6GoldOre", held("gold_ore") >= 6,
            "gold_ore " .. held("gold_ore") .. " after " .. presses .. " press(es) (want >= 6: the level-125 Avatar)")

        -- The west gap in the flames (4758 [321..345]).
        t.player.walk_to(2351, 4945, 40)
        t.exec("realm.jumpFlames", t.player.click_loc, "dwarf_firewall_diagonal", 1, { at = { 2352, 4945 } })
        await_tile(function(tt) return tt.x == 2353 and tt.z == 4946 end, 6, "realm.jumpFlames")
        local jt = here()
        t.check("realm.jumpedFlames", jt ~= nil and jt.x == 2353 and jt.z == 4946,
            "after the leap -> " .. (jt and tile_text("ok", jt) or "?") .. " (want 2353,4946: 4758 [322])")
        t.ticks(26) -- the camera follows the leap to its reset at +23 (4758 [322..345])

        -- Protect from Magic before the Avatar comes down.
        local psr, psd = t.prayer.switch({ "protectfrommagic" })
        t.ticks(2)
        local pon_r, pon = t.var.varbit("varbit_prayer_protectfrommagic")
        t.check("killAvatar.protectFromMagic", pon_r == "ok" and pon == 1,
            "prayer.switch " .. tostring(psr) .. " " .. tostring(psd) .. "; varbit_prayer_protectfrommagic " .. tostring(pon))

        -- The Being (4758 [398..428]).
        t.exec("talkToBeing", t.player.click_loc, "dwarf_firewall_centre_diagonal", 2)
        t.exec("talkToBeing-dialog", converse, {
            lines = {
                "npc:You did not heed my messages to stay away!", "npc:There are many aspects to my being",
                "npc:You, I can see, are a skilled warrior.", "npc:Behold, as my avatar descends",
                "npc:You are no match for me!",
            },
        })
        local avatar = "dwarf_rock_avatar_mage_green"
        t.exec("avatarPresent", t.npc.await_present, avatar, 10, 10)

        local prayer_doses = 0
        local function prayer_watch()
            local rr, rp = t.skill.read("prayer")
            if rr == "ok" and type(rp) == "table" and rp.level and rp.level < 10 then
                for _, dose in ipairs({ "4doseprayerrestore", "3doseprayerrestore", "2doseprayerrestore", "1doseprayerrestore" }) do
                    if held(dose) >= 1 then
                        if t.player.inv_op(dose, 1) == "ok" then
                            prayer_doses = prayer_doses + 1
                        end
                        t.ticks(1)
                        break
                    end
                end
            end
        end
        local attempts, killed = 0, false
        vitals()
        while not killed and attempts < 12 do
            attempts = attempts + 1
            t.player.attack(avatar, 2, 30)
            for _ = 1, 15 do
                if stage() == 100 then
                    killed = true
                    break
                end
                t.ticks(1)
                vitals()
                prayer_watch()
            end
        end
        t.check("killAvatar", killed, "stage 100 after " .. attempts .. " attack(s); prayer doses " .. prayer_doses)
        margin_row("killAvatar.margin", "the Arzinian Avatar of Magic (level 125)")
        if not killed then
            return
        end
        t.expect("quest.stage.avatar_defeated", t.quest.expect_stage("avatar_defeated"))
        local bt = here()
        t.check("avatarDefeated.returned", bt ~= nil and by_dondakan(bt),
            "after the kill -> " .. (bt and tile_text("ok", bt) or "?") .. " (want within 1 of 2824,10170: 4758 [1446])")
        t.exec("avatarDefeated.goldAbsorbed", converse, {
            lines = { "mesbox:You suddenly notice all the gold in your inventory has disappeared!" },
            idle = 8,
        })
        t.check("avatarDefeated.goldGone", held("gold_ore") == 0, "gold_ore " .. held("gold_ore") .. " (want 0)")

        t.ui.tab("prayer")
        t.ticks(2)
        local _, pw2 = t.ui.widget("prayerbook:prayer13")
        t.ui.invoke(pw2, 1)
        t.ticks(2)
        t.ui.tab("inventory")
        t.ticks(1)

        -- ============================================================
        -- The end (4758 [1474..1505]).
        -- ============================================================
        t.ticklog.mark("leg.finish")
        local _, reward_before = t.skill.snapshot()
        local picks_before = held("rune_pickaxe")
        talk("finishQuest", "dwarfrock_multi_dondakan", 1, {
            lines = {
                "npc:The whole cave was shaking! What happened in there?",
                "player:I think I killed the Arzinian demon thing.",
                "npc:And here, have this rune pickaxe as well",
                "npc:No no, thank you! After all these years, the riddle of the rock has finally been cracked!",
            },
            done = function() return stage() == 110 end,
        })
        t.quest.expect_complete()
        t.check("reward.defence", t.skill.expect_gain("defence", 5000, reward_before))
        t.check("reward.mining", t.skill.expect_gain("mining", 5000, reward_before))
        t.check("reward.smithing", t.skill.expect_gain("smithing", 5000, reward_before))
        t.check("reward.rune_pickaxe", held("rune_pickaxe") == picks_before + 1,
            "rune_pickaxe " .. picks_before .. " -> " .. held("rune_pickaxe") .. " (want +1)")

        t.finish(0)
    end,
}
