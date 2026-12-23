-- Witch's House, driven as RSProx index 4377 plays it (2026-10-25, rev 241):
-- the Boy refused once and then taken up; the front door without its key; the
-- key; the mouse lured before there is a magnet for it; the diary at stage 1;
-- the upstairs wardrobes and the spare key; the gramophone, drawers and piano;
-- the gate bare-handed; the boxes; the gate gloved; the cupboard, twice; the
-- mouse and the magnet; the diary again; the garden; the fountain, twice; the
-- shed by its key; the ball under the experiment's eye; the four forms; the
-- ball; the Boy. Pages the recording lacks are test/quests/_ball_branches.lua's.
-- docs/rsprox-analysis/quests/witchs_house.md has the audit.
--
-- `setup` gives what the recorder brought (cheese, food, armour, a weapon) and
-- the leather gloves the boxes gave him: they give a pair once in 27 searches,
-- so the test searches the boxes and does not wait for one. The combat levels
-- are staged after the Boy's warning page, which a player under level 35 gets.
--
-- Doors: every closed space is entered and left by its own loc. The front,
-- garden and shed doors and the basement gate are walked through and leave no
-- open leaf (cross_gate); the interior doors swing (pass_door).

return {
    id = "ball",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give cheese 3",
        "::give leather_gloves 1",
        "::give rune_scimitar 1",
        "::give adamant_platebody 1", -- rune_platebody needs Dragon Slayer
        "::give rune_platelegs 1",
        "::give rune_full_helm 1",
        "::give rune_kiteshield 1",
        "::give shark 4",
        -- The trip out of Lumbridge is a real Falador Teleport.
        "::setlevel magic 37",
        "::give waterrune 1",
        "::give airrune 3",
        "::give lawrune 1",
    },

    run = function(t)
        t.ticklog.start()
        local bind_result, bind_detail = t.quest.bind({
            varp = "varp_ballquest",
            constants = {
                complete = 7,
                defeated_experiment = 6,
                found_magnet = 2,
                not_started = 0,
                questpoints = 4,
                read_diary_after_door = 5,
                started = 1,
                unlocked_mousedoor = 3,
            },
            row = "quest_witchshouse",
            display = "Witch's House",
            points = 4,
        })
        t.step("quest.bind", bind_result == "ok" and "PASS" or "FAIL", bind_detail)
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            if r == "ok" then
                return n
            end
            return nil
        end
        local function tile_now()
            local r, tt = t.world.tile()
            if r == "ok" and type(tt) == "table" then
                return tt
            end
            return nil
        end
        local function tile_text(tt)
            if tt then
                return tt.x .. "," .. tt.z .. "," .. tt.level
            end
            return "unknown"
        end

        -- The witch's house doors (all walk-throughs, cross_gate).
        local function front_door_in(name)
            t.exec(name, t.player.cross_gate, { loc = "witchhousedoor", at = { 2900, 3473, 0 },
                near = { 2900, 3473 }, far_ok = function(tile) return tile.x >= 2901 end,
                far_desc = "inside the witch's house, x >= 2901" })
        end
        local function front_door_out(name)
            t.exec(name, t.player.cross_gate, { loc = "witchhousedoor", at = { 2900, 3473, 0 },
                near = { 2901, 3473 }, far_ok = function(tile) return tile.x <= 2900 end,
                far_desc = "outside the witch's house, x <= 2900" })
        end
        local function back_door_out(name)
            t.exec(name, t.player.cross_gate, { loc = "witchbackdoor", at = { 2901, 3465, 0 },
                near = { 2901, 3466 }, far_ok = function(tile) return tile.z <= 3465 end,
                far_desc = "in the garden, z <= 3465" })
        end
        local function back_door_in(name)
            t.exec(name, t.player.cross_gate, { loc = "witchbackdoor", at = { 2901, 3465, 0 },
                near = { 2901, 3465 }, far_ok = function(tile) return tile.z >= 3466 end,
                far_desc = "in the south room, z >= 3466" })
        end
        -- The two interior doors (plain doors.loc doors, opened leaf stays 500 ticks).
        local INTERIOR = {
            ladder = { 2902, 3474 }, -- middle room z <= 3474 | ladder room z >= 3475
            south = { 2902, 3467 }, -- south room z <= 3467 | middle room z >= 3468
        }
        local function interior_door(name, which, near_z, far_z)
            local d = INTERIOR[which]
            t.exec(name, t.player.pass_door, { closed = "grim_witch_house_door", open = "grim_witch_house_door_open",
                at = { d[1], d[2], 0 }, near = { d[1], near_z }, far = { d[1], far_z } })
        end

        local function level(skill)
            local _, r = t.skill.read(skill)
            return type(r) == "table" and r.level or nil
        end
        -- Press a loc and read the server's line for it.
        local function press(name, loc, op, line)
            t.exec(name .. ".press", t.player.click_loc, loc, op)
            t.exec(name, t.msg.expect, line)
        end
        local function read_diary(name)
            t.exec(name, t.player.inv_op, "witches_diary", 1)
            t.exec(name .. ".book", t.ui.read_book, 30)
            t.ticks(2)
        end

        -- ---- The garden: sneak past the witch (nora_t_hagg.rs2) ----
        -- She patrols z=3463 between x 2904 and 2930 (witches_house.npc patrol1-6)
        -- inside a sealed hedge strip, about a tile a tick, and every tick
        -- huntall(npc_coord, 3) catches a player within 3 tiles in line of sight
        -- unless a hedge shields him: north of her, a `hedge`/`hedgecorner` on
        -- the tile south of him; south of her, a `hedge` on the tile north of him
        -- (on her own row, plain sight is enough). Caught = teleported out to 2929,3456 with the
        -- shed key and the ball deleted and the shed relocked. The hedge rows
        -- have GAPS (locs_near.py, m45_54.jl2): z=3461 holds `hedge` only at x
        -- 2900 2903 2907-2909 2915-2917 2923-2925 2929-2931; z=3465 holds
        -- hedge/hedgecorner at x 2902-2909 2911-2914 2919-2921 2926-2928 2932.
        -- So the perimeter lanes (z=3460 below her, z=3466 above her, x=2901 and
        -- x=2933 at the ends) are walked in hops from one shielded or out-of-
        -- reach tile to the next, each hop started only when her LIVE tile
        -- cannot come within 3 of any exposed tile of the hop in the time the
        -- hop takes (worst case: she walks straight at it). The waits are
        -- notes; each hop is a graded walk_route row; the outcome is the shed
        -- key / ball still in the pack.
        local WITCH_MIN_X, WITCH_MAX_X, WITCH_Z = 2904, 2930, 3463
        local SHIELD_BELOW, SHIELD_ABOVE = {}, {}
        for _, x in ipairs({ 2900, 2903, 2907, 2908, 2909, 2915, 2916, 2917, 2923, 2924, 2925, 2929, 2930, 2931 }) do
            SHIELD_BELOW[x] = true -- a `hedge` at x,3461 shields x,3460
        end
        for _, x in ipairs({ 2902, 2903, 2904, 2905, 2906, 2907, 2908, 2909, 2911, 2912, 2913, 2914,
            2919, 2920, 2921, 2926, 2927, 2928, 2932 }) do
            SHIELD_ABOVE[x] = true -- a `hedge`/`hedgecorner` at x,3465 shields x,3466
        end
        local function exposed(x, z)
            local dz = z - WITCH_Z
            if dz == 0 then
                return x >= 2904 and x <= 2931 -- her own row, between the end hedges
            end
            if dz > 3 or dz < -3 then
                return false
            end
            if x <= WITCH_MIN_X - 4 or x >= WITCH_MAX_X + 4 then
                return false
            end
            if x <= 2903 and z >= 3466 then
                return false -- inside the south room: the house wall blocks her sight
            end
            if dz < 0 then
                return not (z == 3460 and SHIELD_BELOW[x])
            end
            return not (z == 3466 and SHIELD_ABOVE[x])
        end
        local function witch_x()
            local r, row = t.npc.nearest("nora_t_hagg", 30)
            if r == "ok" and type(row) == "table" and row.x then
                return row.x, row.x .. "," .. row.z
            end
            return nil, tostring(r)
        end
        -- Every tile of an axis-aligned corner chain, from (x0, z0); a corner
        -- tile carries .corner.
        local function expand(x0, z0, corners)
            local tiles, x, z = {}, x0, z0
            for _, c in ipairs(corners) do
                while x ~= c[1] or z ~= c[2] do
                    if x ~= c[1] then
                        x = x + (c[1] > x and 1 or -1)
                    else
                        z = z + (c[2] > z and 1 or -1)
                    end
                    tiles[#tiles + 1] = { x, z }
                end
                if #tiles > 0 then
                    tiles[#tiles].corner = true
                end
            end
            return tiles
        end
        -- Can she reach 3 tiles of an exposed tile of `tiles` (k-th tile entered
        -- about k ticks from now, plus `lead` ticks before the first step)?
        local SLACK, MARGIN = 3, 1
        local function hop_safe(tiles, wx, px, lead)
            -- Where she can be now: her live x, or -- not in the client's npc pool --
            -- anywhere on the strip more than 15 tiles from the player.
            local spans = {}
            if wx then
                spans[1] = { wx, wx }
            else
                if px - 16 >= WITCH_MIN_X then
                    spans[#spans + 1] = { WITCH_MIN_X, math.min(px - 16, WITCH_MAX_X) }
                end
                if px + 16 <= WITCH_MAX_X then
                    spans[#spans + 1] = { math.max(px + 16, WITCH_MIN_X), WITCH_MAX_X }
                end
            end
            for k, tile in ipairs(tiles) do
                if exposed(tile[1], tile[2]) then
                    local reach_ticks = k + SLACK + lead
                    for _, span in ipairs(spans) do
                        local lo = math.max(WITCH_MIN_X, span[1] - reach_ticks)
                        local hi = math.min(WITCH_MAX_X, span[2] + reach_ticks)
                        local nearest = math.min(math.max(tile[1], lo), hi)
                        if math.abs(tile[1] - nearest) <= 3 + MARGIN then
                            return false
                        end
                    end
                end
            end
            return true
        end
        -- Wait (at most `limit` ticks) for a window in which `tiles` are safe.
        local function await_window(what, tiles, lead, limit)
            local here = tile_now()
            local px = here and here.x or 2917
            local waited, seen = 0, "none"
            local wx
            for _ = 0, limit do
                wx, seen = witch_x()
                if hop_safe(tiles, wx, px, lead) then
                    t.note(what .. ": witch at " .. tostring(seen) .. ", window after " .. waited .. " tick(s)")
                    return true
                end
                t.ticks(1)
                waited = waited + 1
            end
            t.note(what .. ": NO safe window in " .. limit .. " tick(s), witch last at " .. tostring(seen) .. " -- walking anyway")
            return false
        end
        -- Walk a corner chain as alternating runs: a run of unexposed tiles is
        -- walked at once; a run of exposed tiles (with the safe tile that ends
        -- it) is walked only in a window. One walk_route row per run:
        -- <name>.1, <name>.2, ...
        local function sneak(name, corners)
            local here = tile_now()
            assert(here ~= nil, name .. ": no tile reading before the garden walk")
            local runs, cur = {}, nil
            for _, tile in ipairs(expand(here.x, here.z, corners)) do
                local e = exposed(tile[1], tile[2])
                if cur ~= nil and e and not cur.exposed then
                    runs[#runs + 1] = cur
                    cur = nil
                end
                cur = cur or { tiles = {}, way = {}, exposed = false }
                cur.tiles[#cur.tiles + 1] = tile
                cur.exposed = cur.exposed or e
                local last_way = cur.way[#cur.way]
                if tile.corner or (#cur.tiles - (cur.last_way_index or 0)) >= 8 then
                    cur.way[#cur.way + 1] = { tile[1], tile[2] }
                    cur.last_way_index = #cur.tiles
                end
                if cur.exposed and not e then
                    if last_way == nil or cur.way[#cur.way][1] ~= tile[1] or cur.way[#cur.way][2] ~= tile[2] then
                        cur.way[#cur.way + 1] = { tile[1], tile[2] }
                    end
                    runs[#runs + 1] = cur
                    cur = nil
                end
            end
            if cur ~= nil then
                runs[#runs + 1] = cur
            end
            for i, run in ipairs(runs) do
                local last = run.tiles[#run.tiles]
                local tail = run.way[#run.way]
                if tail == nil or tail[1] ~= last[1] or tail[2] ~= last[2] then
                    run.way[#run.way + 1] = { last[1], last[2] }
                end
                local row = name .. "." .. i
                if run.exposed then
                    await_window(row, run.tiles, 0, 160)
                end
                t.exec(row, t.player.walk_route, run.way)
            end
        end

        -- ---- Lumbridge -> Taverley: Falador Teleport, then the members' east gate ----
        t.player.teleport_cast("falador_teleport", { 2965, 3378, 0 }, { name = "talkToBoy.faladorTeleport",
            runes = { { "waterrune", 1 }, { "airrune", 3 }, { "lawrune", 1 } },
            where = "Falador square, tele_coord 0_46_52_21_50" })
        -- Overland from Falador's square to the open ground east of the members'
        -- east gate (reach.py 2965,3378 -> 2938,3450 REACH closed-doors).
        t.exec("goto-talkToBoy.memberGate", t.player.goto_tile, 2938, 3450, 0)
        -- membergater 2935,3450 (gates.rs2 [label,member_fencegate_try], a
        -- walk-through, rot 2: Taverley is x <= 2935).
        t.exec("talkToBoy.memberGate", t.player.cross_gate, { loc = "membergater", at = { 2935, 3450, 0 },
            near = { 2936, 3450 }, far_ok = function(tile) return tile.x <= 2935 end,
            far_desc = "inside Taverley, x <= 2935" })

        -- ---- The Boy [69..90] ----
        t.exec("goto-talkToBoy", t.player.goto_tile, 2928, 3456, 0)
        t.exec("boyRefused", t.player.talk_to, "ballboy", 1)
        t.exec("boyRefused-dialog", t.chat.play, {
            "player:Hello young man.",
            "mesbox:The boy sobs.",
            "choose:Well if you're not going to answer, I'll go.",
            "player:Well if you're not going to answer, I'll go.",
            "mesbox:The boy sniffs slightly.",
        })
        t.expect("boyRefused.stage", t.quest.expect_stage("not_started"))
        t.exec("talkToBoy", t.player.talk_to, "ballboy", 1)
        t.exec("talkToBoy-dialog", t.chat.play, {
            "player:Hello young man.",
            "mesbox:The boy sobs.",
            "choose:What's the matter?",
            "player:What's the matter?",
            "npc:I've kicked my ball over that hedge, into that garden! The old lady who lives there is scary... She's locked the ball in her wooden shed! Can you get my ball back for me please?",
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 35.",
            "choose:Yes.",
            "player:Ok, I'll see what I can do.",
            "npc:Thanks, mister!",
        })
        t.ticks(2)
        t.exec("talkToBoy.line", t.msg.expect, "You've started a new quest: ")
        t.expect("quest.stage.started", t.quest.expect_stage("started"))

        -- The fight's levels, staged now that the warning page has been read.
        for _, skill in ipairs({ "attack", "strength", "defence", "hitpoints" }) do
            t.cheat("setlevel " .. skill .. " 99")
        end
        t.ticks(2)
        t.exec("wearWeapon", t.player.equip, "rune_scimitar")
        t.exec("wearBody", t.player.equip, "adamant_platebody")
        t.exec("wearLegs", t.player.equip, "rune_platelegs")
        t.exec("wearHelm", t.player.equip, "rune_full_helm")
        t.exec("wearShield", t.player.equip, "rune_kiteshield")

        -- ---- The front door and its key [112..135]; locked, 3229 [954] ----
        t.exec("goto-getKey", t.player.goto_tile, 2899, 3473, 0)
        press("getKey.doorLocked", "witchhousedoor", 1, "This door is locked.")
        local still_out = tile_now()
        t.check("getKey.stillOutside", still_out ~= nil and still_out.x <= 2900, "at " .. tile_text(still_out))
        t.exec("getKey", t.player.click_loc, "witchpot", 1)
        t.exec("getKey-box", t.chat.play, { "objbox:You find a key hidden under the flower pot." })
        t.exec("keyFound.await", t.inv.await, "witches_doorkey", 1, 10)
        press("getKey.again", "witchpot", 1, "You already have the key, and there's nothing else interesting here.")
        front_door_in("enterHouse")
        t.check("enterHouse.key", count("witches_doorkey") == 1, "the key is kept: " .. tostring(count("witches_doorkey")))

        -- ---- The porch: the mouse, before the magnet [139..149] ----
        interior_door("lure1.southRoomDoorIn", "south", 3468, 3467)
        local mousehole = t.player.by_symbol("loc", "witchmousehole")
        t.exec("lure1", t.player.use_on, "cheese", mousehole)
        t.exec("lure1-box", t.chat.play, { "mesbox:A mouse runs out of the hole." })
        t.check("lure1.cheese", count("cheese") == 2, "cheese 3 -> " .. tostring(count("cheese")))
        interior_door("lure1.southRoomDoorOut", "south", 3467, 3468)

        -- ---- The diary at stage 1 [160..171]: nothing is written ----
        t.note("click_obj witches_diary -> " .. tostring(t.player.click_obj("witches_diary", 3)))
        t.exec("pickupDiary.await", t.inv.await, "witches_diary", 1, 10)
        read_diary("readDiary1")
        t.expect("readDiary1.stage", t.quest.expect_stage("started"))

        -- ---- Upstairs [171..216] ----
        t.exec("upstairs", t.player.climb, { loc = "grim_witch_house_spookystairs", op = 1, op_name = "Walk-up",
            at = { 2906, 3469, 0 }, src = { 2906, 3468 }, dest = { 2906, 3472, 1 } })
        t.exec("wardrobe.open", t.player.click_loc, "grim_witch_house_spookywardrobe", 1)
        t.ticks(1)
        press("wardrobe.search", "grim_witch_house_spookywardrobe_open", 2, "The wardrobe is empty.")
        press("wardrobe.shut", "grim_witch_house_spookywardrobe_open", 3, "You shut the wardrobe.")
        t.note("click_obj witches_doorkey -> " .. tostring(t.player.click_obj("witches_doorkey", 3)))
        t.exec("spareKey.await", t.inv.await, "witches_doorkey", 2, 10)
        t.exec("downstairs", t.player.climb, { loc = "grim_witch_house_spookystairstop", op = 1, op_name = "Walk-down",
            at = { 2906, 3470, 1 }, src = { 2906, 3472 }, dest = { 2906, 3468, 0 } })

        -- ---- The middle room [220..248] ----
        press("gramophone", "grim_grammaphone", 1, "The gramophone doesn't have a record on it.")
        t.exec("drawers.open", t.player.click_loc, "grim_witch_house_drawers", 1)
        t.ticks(1)
        press("drawers.search", "grim_witch_house_drawers_open", 2, "The drawers are empty.")
        press("drawers.shut", "grim_witch_house_drawers_open", 3, "You shut the drawers.")

        -- ---- The basement [250..342] ----
        interior_door("goDownstairs.ladderRoomDoorIn", "ladder", 3474, 3475)
        t.exec("goDownstairs", t.player.climb, { loc = "grim_witch_ladder_down", op = 1, op_name = "Climb-down",
            at = { 2907, 3476, 0 }, src = { 2906, 3476 }, dest = { 2906, 9876, 0 } })
        press("piano", "grim_grandpiano", 1, "You decide not to attract the attention of the witch by playing on the piano.")
        local hp_before = level("hitpoints")
        press("gateBare", "shockgater", 1, "As your hands touch the gate you feel a shock.")
        t.ticks(2)
        local hp_after = level("hitpoints")
        t.check("gateBare.shock", hp_before == 99 and hp_after == 80,
            "hitpoints " .. tostring(hp_before) .. " -> " .. tostring(hp_after) .. " (3229 [2505]: 19 of 99)")
        -- Eight searches: each answers with one of the six recorded lines.
        local BOXES = { "You search the boxes but find nothing.", "You find an old cabbage in the bottom of one of the boxes!",
            "You find a sewing needle in the bottom of one of the boxes!", "You find some sewing thread in the bottom of one of the boxes!",
            "You find a pair of leather gloves in the bottom of one of the boxes!",
            "You find a pair of leather boots in the bottom of one of the boxes!" }
        local boxes = 0
        for _ = 1, 8 do
            t.player.click_loc("grim_basement_crate_many", 1)
            for _, line in ipairs(BOXES) do
                if t.msg.expect(line) == "ok" then
                    boxes = boxes + 1
                    break
                end
            end
            t.ticks(1)
        end
        t.check("boxes", boxes == 8, boxes .. " of 8 searches answered with a recorded line")
        t.exec("wearGloves", t.player.equip, "leather_gloves")
        t.exec("enterGate", t.player.cross_gate, { loc = "shockgater", at = { 2902, 9873, 0 },
            near = { 2903, 9873 }, far_ok = function(tile) return tile.x <= 2902 end, far_desc = "past the gate, x <= 2902" })
        t.check("enterGate.noShock", level("hitpoints") == hp_after, "hitpoints " .. tostring(level("hitpoints")))
        press("musicStand", "grim_music_stand_multi", 1, "You can't see anything of interest on the stand.")
        t.exec("cupboard", t.player.click_loc, "magnetcbshut", 1)
        t.exec("cupboard-box", t.chat.play, { "objbox:You find a magnet in the cupboard." })
        t.exec("magnetFound.await", t.inv.await, "magnet", 1, 10)
        t.expect("quest.stage.found_magnet", t.quest.expect_stage("found_magnet"))
        press("cupboard.again", "magnetcbopen", 1, "You don't find anything else that you need.")
        t.exec("goBackUpstairs.gateOut", t.player.cross_gate, { loc = "shockgatel", at = { 2902, 9874, 0 },
            near = { 2902, 9874 }, far_ok = function(tile) return tile.x >= 2903 end, far_desc = "out of the gate, x >= 2903" })
        t.exec("goBackUpstairs", t.player.climb, { loc = "grim_witch_ladder_up", op = 1, op_name = "Climb-up",
            at = { 2907, 9876, 0 }, src = { 2906, 9876 }, dest = { 2906, 3476, 0 } })

        -- ---- The mouse and the magnet [379..421] ----
        interior_door("lure2.ladderRoomDoorOut", "ladder", 3475, 3474)
        interior_door("lure2.southRoomDoorIn", "south", 3468, 3467)
        t.exec("lure2", t.player.use_on, "cheese", mousehole)
        t.exec("lure2-box", t.chat.play, { "mesbox:A mouse runs out of the hole." })
        t.exec("fitMagnetToMouse", t.player.use_on, "magnet", t.player.by_symbol("npc", "witchrat"))
        t.exec("fitMagnetToMouse-box", t.chat.play, { "mesbox:You attach the magnet to the mouse's harness. The mouse finishes the cheese and runs back into its hole. You hear some odd noises from inside the walls. There is a strange whirring noise from above the door frame." })
        t.ticks(2)
        t.check("fitMagnetToMouse.magnet", count("magnet") == 0, "magnet 1 -> " .. tostring(count("magnet")))
        t.expect("quest.stage.unlocked_mousedoor", t.quest.expect_stage("unlocked_mousedoor"))
        read_diary("readDiary2")
        t.expect("quest.stage.read_diary_after_door", t.quest.expect_stage("read_diary_after_door"))

        -- ---- The garden to the fountain [423..507] ----
        -- The press lands on 2901,3465, so it waits for a window that also
        -- covers the walk on to 2901,3463.
        await_window("searchFountain.backDoorOut", { { 2901, 3465 }, { 2901, 3464 }, { 2901, 3463 } }, 6, 160)
        back_door_out("searchFountain.backDoorOut")
        t.exec("searchFountain.toLane", t.player.walk_route, { { 2901, 3463 } })
        sneak("searchFountain.garden", { { 2901, 3460 }, { 2933, 3460 }, { 2933, 3466 }, { 2912, 3466 },
            { 2912, 3467 }, { 2911, 3467 }, { 2911, 3470 } })
        t.exec("searchFountain", t.player.click_loc, "witchfountain", 2)
        t.exec("searchFountain-box", t.chat.play, { "objbox:You search for the secret compartment mentioned in the diary. Inside it you find a small key. You take the key." })
        t.exec("searchFountain.await", t.inv.await, "witches_shedkey", 1, 10)
        t.exec("searchFountain.again", t.player.click_loc, "witchfountain", 2)
        t.exec("searchFountain.again-box", t.chat.play, { "objbox:You already have the key that was in the secret compartment in this fountain." })
        t.check("searchFountain.oneKey", count("witches_shedkey") == 1, "witches_shedkey " .. tostring(count("witches_shedkey")))

        -- ---- The shed [513..541] ----
        sneak("enterShed.garden", { { 2911, 3467 }, { 2912, 3467 }, { 2912, 3466 }, { 2933, 3466 }, { 2933, 3463 } })
        t.check("enterShed.keyKept", count("witches_shedkey") == 1,
            "witches_shedkey " .. tostring(count("witches_shedkey")) .. " at the shed door (the witch takes it if she sees you)")
        t.exec("enterShed", t.player.cross_gate, { loc = "witchsheddoor", at = { 2934, 3463, 0 },
            near = { 2933, 3463 }, far_ok = function(tile) return tile.x >= 2934 end, far_desc = "in the shed, x >= 2934" })
        local glob_result = t.npc.await_present("shapeshifterglob", 6, 6)
        t.check("enterShed.experiment", glob_result == "ok", "shapeshifterglob -> " .. tostring(glob_result))
        -- The ball under its eye [537..541]: 1 + 5% off three stats, then the hit.
        t.exec("glare.stand", t.player.walk_to, 2935, 3459)
        local before = { level("attack"), level("defence"), level("strength"), level("hitpoints") }
        t.note("click_obj ball -> " .. tostring(t.player.click_obj("ball", 3)))
        t.exec("glare", t.msg.expect, "The shapeshifter glares at you. You feel slightly weakened.")
        t.ticks(1)
        local after = { level("attack"), level("defence"), level("strength"), level("hitpoints") }
        -- (4 where the minute's stat regeneration lands on the same tick)
        local function drained(i)
            local d = before[i] - after[i]
            return d == 5 or d == 4
        end
        t.check("glare.drain", drained(1) and drained(2) and drained(3) and after[4] < before[4] and count("ball") == 0,
            "attack/defence/strength/hitpoints " .. table.concat(before, "/") .. " -> " .. table.concat(after, "/"))
        t.expect("quest.stage.read_diary_after_door.still", t.quest.expect_stage("read_diary_after_door"))

        -- ---- The four forms [543..904] ----
        -- Each form is a new npc. The last one's attack still holds the player for
        -- eight ticks (single-way), so a press on the next is refused at first
        -- ([580..581], [637], [718..719]) and lands once they are over.
        local EAT = { item = "shark", below = 50 }
        local FORMS = {
            { sym = "shapeshifterglob" },
            { sym = "shapeshifterspider", lines = { "The shapeshifters' body begins to deform!", "The shapeshifter turns into a spider!" } },
            { sym = "shapeshifterbear", lines = { "The shapeshifters' body begins to twist!", "The shapeshifter turns into a bear!" } },
            { sym = "shapeshifterwolf", lines = { "The shapeshifters' body pulses!", "The shapeshifter turns into a wolf!" } },
        }
        for i, form in ipairs(FORMS) do
            local name = "form" .. i
            if form.lines then
                local here = t.npc.await_present(form.sym, 8, 120)
                local r1 = t.msg.expect(form.lines[1])
                local r2 = t.msg.expect(form.lines[2])
                t.check(name .. ".comes", here == "ok" and r1 == "ok" and r2 == "ok",
                    form.sym .. " " .. tostring(here) .. ", lines " .. tostring(r1) .. " " .. tostring(r2))
                t.ticks(8)
            end
            t.exec(name .. ".attack", t.player.attack, form.sym, 2, 10, { eat = EAT })
            if i == #FORMS then
                t.exec(name .. ".dead", t.npc.await_dead_engaged, 240, 12, { eat = EAT })
            end
        end
        t.exec("experiment.finalLine", t.msg.expect, "You finally kill the shapeshifter once and for all.")
        t.expect("quest.stage.defeated_experiment", t.quest.expect_stage("defeated_experiment"))

        -- ---- The crate and the ball [906..915] ----
        press("crate", "crate", 1, "You search the crate but find nothing.")
        t.note("click_obj ball -> " .. tostring(t.player.click_obj("ball", 3)))
        t.exec("pickupBall.await", t.inv.await, "ball", 1, 10)

        -- ---- Out again [918..1024] ----
        t.exec("returnToBoy.shedDoorOut", t.player.cross_gate, { loc = "witchsheddoor", at = { 2934, 3463, 0 },
            near = { 2934, 3463 }, far_ok = function(tile) return tile.x <= 2933 end,
            far_desc = "in the garden, x <= 2933" })
        sneak("returnToBoy.garden", { { 2933, 3460 }, { 2901, 3460 }, { 2901, 3463 } })
        t.check("returnToBoy.ballKept", count("ball") == 1, "ball " .. tostring(count("ball")) .. " after the garden")
        await_window("returnToBoy.backDoorIn", { { 2901, 3464 }, { 2901, 3465 }, { 2901, 3465 }, { 2901, 3465 } }, 3, 160)
        back_door_in("returnToBoy.backDoorIn")
        interior_door("returnToBoy.southRoomDoorOut", "south", 3467, 3468)
        front_door_out("returnToBoy.frontDoorOut")

        -- ---- The Boy [1049..1055] ----
        t.exec("goto-returnToBoy", t.player.goto_tile, 2928, 3456, 0)
        local _, snapshot = t.skill.snapshot()
        -- He wanders: walk to his live tile until the press opens his page.
        local returnToBoy_result, returnToBoy_detail
        for attempt = 1, 6 do
            local boy_result, boy_row = t.npc.nearest("ballboy", 20)
            if boy_result == "ok" and type(boy_row) == "table" then
                local wr, wd = t.player.walk_to(boy_row.x, boy_row.z)
                t.note("returnToBoy attempt " .. attempt .. ": boy at " .. tostring(boy_row.x) .. "," .. tostring(boy_row.z)
                    .. "; walk_to -> " .. tostring(wr) .. " " .. tostring(wd))
            else
                t.note("returnToBoy attempt " .. attempt .. ": npc.nearest(ballboy) -> " .. tostring(boy_result))
            end
            returnToBoy_result, returnToBoy_detail = t.player.talk_to("ballboy", 1)
            if returnToBoy_result == "ok" and not tostring(returnToBoy_detail):find("no dialogue") then
                break
            end
            t.note("returnToBoy attempt " .. attempt .. ": talk_to -> " .. tostring(returnToBoy_result) .. " " .. tostring(returnToBoy_detail))
        end
        t.check("returnToBoy", returnToBoy_result == "ok" and not tostring(returnToBoy_detail):find("no dialogue"),
            tostring(returnToBoy_result) .. " " .. tostring(returnToBoy_detail))
        t.exec("returnToBoy-dialog", t.chat.play, {
            "player:Hi, I have got your ball back. It was MUCH harder than I thought it would be.",
            "mesbox:You give the ball back.",
            "npc:Thank you so much!",
        })
        t.ticks(2)

        t.quest.expect_complete()
        t.exec("reward.hitpoints_xp", t.skill.expect_gain, "hitpoints", 6325, snapshot)
        t.check("reward.ballHandedOver", count("ball") == 0, "ball " .. tostring(count("ball")))

        t.finish(0)
    end,
}
