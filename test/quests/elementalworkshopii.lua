-- Elemental Workshop II, as RSProx index 4437 plays it (bracketed ticks are its), start to completion:
--   [117..194]   a Digsite scroll, the Exam Centre's bookcase, the book, the slip of paper
--   [202..227]   a Camelot tablet, the quest journal
--   [242..285]   the odd wall, both books dropped, the machinery's key, the hatch
--   [285..338]   the two schematics, the crane tried with its claw broken
--   [373..558]   two rocks, two bars, the claw at the workbench
--   [564..629]   the crates by the stairs, the mind room's chair with nothing under the gun
--   [641..895]   the claw fitted, the junction box, every crate, the pipe, the cogs one of them wrong
--   [909..1176]  the bar through the crane, the press, the tank and the wind tunnel
--   [1184..1239] the Mind Door, the bar filled in the chair
--   [1245..1365] the bench refused without the book, back for it, the helmet
-- docs/rsprox-analysis/quests/elemental_workshop_ii.md has the tables;
-- _elementalworkshopii_branches.lua has every state and wrong order this one does not take.
--
-- What the recorder had from index 4436: the first quest, its key and slashed book, a hammer and a
-- pickaxe. The rune scimitar, the lobsters and the combat levels are margin for the two level-35
-- elementals.
return {
    id = "elementalworkshopii",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::complete quest_elementalworkshop1",
        "::give elemental_workshop_key 1",
        "::give elemental_workshop_shield_book_slashed 1",
        "::give hammer 1",
        "::give bronze_pickaxe 1",
        "::give coal 8", -- four a bar, two bars
        "::give teleportscroll_digsite 2",
        "::give poh_tablet_camelotteleport 2",
        "::give rune_scimitar 1",
        "::give lobster 6",
        "::setlevel magic 24", -- the recorder's: 24 -> 4 in the chair [1214]
        "::setlevel smithing 33",
        "::setlevel mining 20",
        "::setlevel attack 60",
        "::setlevel strength 60",
        "::setlevel defence 60",
        "::setlevel hitpoints 60",
    },

    run = function(t)
        t.quest.bind({
            varp = "varbit_elemental_quest_2_main",
            constants = { not_started = 0, book_taken = 1, book_read = 2, note_read = 3, key_found = 4,
                hatch_opened = 5, entered = 6, primed_bar_taken = 7, mind_door_opened = 8,
                primed_bar_placed = 9, mind_bar_made = 10, complete = 11 },
            row = "quest_elementalworkshop2",
            display = "Elemental Workshop II",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        -- The lower workshop is the player's own copy of square 30_80, its levels 2 and 3 on 0 and 1:
        -- every tile below is written as the template's.
        local function tc(x, z)
            local r, tl = t.world.tile()
            if r ~= "ok" or tl.x < 6400 then return x, z end
            return tl.x - tl.x % 64 + (x - 1920), tl.z - tl.z % 64 + (z - 5120)
        end
        local function here()
            local r, tl = t.world.tile()
            local _, level = t.world.level()
            if r ~= "ok" then return "?" end
            if tl.x >= 6400 then return (1920 + tl.x % 64) .. "," .. (5120 + tl.z % 64) .. "," .. level end
            return tl.x .. "," .. tl.z .. "," .. level
        end
        local function stand(name, want, ticks)
            t.await({ level = function() return here() == want end, note = name }, ticks or 12)
            t.check(name, here() == want, "at " .. here() .. ", want " .. want)
        end
        local function walk(x, z)
            local a, b = tc(x, z)
            t.exec("walk-" .. x .. "," .. z, t.player.walk_to, a, b, 60)
        end
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function held(name, item, n)
            t.await({ level = function() return count(item) == n end, note = item }, 10)
            t.check(name, count(item) == n, item .. " " .. tostring(count(item)) .. " (want " .. n .. ")")
        end
        local function server(v)
            local r, n = t.var.server("varbit_elemental_quest_2_" .. v)
            return r == "ok" and n or nil
        end
        -- "jig_state 1 fire_pos 0 ..." all at once.
        local function state(name, want, ticks)
            local function read()
                local got, ok = {}, true
                for v, n in want:gmatch("(%S+) (%-?%d+)") do
                    got[#got + 1] = v .. " " .. tostring(server(v))
                    if server(v) ~= tonumber(n) then ok = false end
                end
                return ok, table.concat(got, " ")
            end
            t.await({ level = function() return (read()) end, note = name }, ticks or 12)
            local ok, got = read()
            t.check(name, ok, got .. " (want " .. want .. ")")
        end
        local function stage(name) t.expect("quest.stage." .. name, t.quest.expect_stage(name)) end
        local function line(name, text)
            t.await({ level = function() return t.msg.expect(text) == "ok" end, note = text }, 12)
            t.expect(name, t.msg.expect(text))
        end
        local function page(name, ...)
            local list = { ... }
            list[#list + 1] = "end"
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = name }, 14)
            t.exec(name, t.chat.play, list)
        end
        -- One op on a loc, graded by what comes next.
        local function op(loc)
            t.ticklog.mark(loc)
            t.drive.op(t.player.by_symbol("loc", loc), 1)
        end
        local function use(item, kind, target)
            t.ticklog.mark("use." .. target)
            t.player.use_on(item, t.player.by_symbol(kind, target))
        end
        local function loc_at(name, loc, x, z)
            local a, b = tc(x, z)
            local function there()
                local r, _, copies = t.world.loc_copies(loc, 40)
                if r ~= "ok" then return false end
                for _, c in ipairs(copies) do
                    if c.x == a and c.z == b then return true end
                end
                return false
            end
            t.await({ level = there, note = loc }, 10)
            t.check(name, there(), loc .. " at " .. x .. "," .. z)
        end

        t.exec("equipScimitar", t.player.equip, "rune_scimitar")

        -- [117..194]
        t.ticklog.mark("leg.exam_centre")
        t.exec("digsite.scroll", t.player.inv_op, "teleportscroll_digsite", 1)
        t.ticks(8)
        local function exam_centre(sfx)
            t.exec("goto-exam" .. sfx, t.player.goto_tile, 3355, 3345, 0)
            t.exec("exam.door" .. sfx, t.player.pass_door, { closed = "qip_digsite_poshdoor",
                open = "qip_digsite_poshdoor_open", at = { 3357, 3344, 0 }, near = { 3356, 3344 }, far = { 3358, 3344 } })
            t.exec("walk-bookcase" .. sfx, t.player.walk_to, 3366, 3336, 60)
        end
        exam_centre("")
        op("elemental_workshop_2_bookcase")
        t.await({ level = function() return t.chat.kind() == "options" end, note = "the start" }, 12)
        t.exec("start.no", t.chat.play, { "options", "choose:No.", "end" })
        stage("not_started")
        op("elemental_workshop_2_bookcase")
        t.await({ level = function() return t.chat.kind() == "options" end, note = "the start" }, 12)
        t.exec("start.yes", t.chat.play, { "options", "choose:Yes.", "objbox:You find an old-looking book.", "end" })
        line("start.line", "You've started a new quest: ")
        stage("book_taken")
        held("book", "elemental_workshop_helm_book", 1)
        t.exec("book.read", t.player.inv_op, "elemental_workshop_helm_book", 1)
        line("book.read.line", "The book has two parts; an introduction and an instruction section.")
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "the bookmark" }, 6)
        t.exec("book.slip", t.chat.play, {
            "objbox:You find a slip of paper that has been used for a bookmark. You put it in your pack to study later.", "end" })
        stage("book_read")
        line("book.flip.line", "You flip the book open to the introduction and start reading.")
        t.exec("book.open", t.ui.await_open, "book", 5)
        t.expect("book.title", t.ui.expect_text("book:title", "Book of the Elemental Helm", 3))
        t.expect("book.row", t.ui.expect_text("book:page_left_text_1", "This is the second book in a", 3))
        t.exec("book.pages", t.ui.read_book, 10)
        t.exec("note.read", t.player.inv_op, "elemental_workshop_2_note", 1)
        t.exec("note.open", t.ui.await_open, "messagescroll_handwriting", 5)
        local rows = {}
        for i = 2, 9 do
            local _, text = t.ui.text("messagescroll_handwriting:messagescroll" .. i .. "_hw")
            rows[#rows + 1] = tostring(text)
        end
        t.check("note.rows", table.concat(rows, "|") == "Down|2 N|2 E|2 N|2 E|10 N|4 W|Pipe 3.", table.concat(rows, "|"))
        t.ui.close_modal()
        stage("note_read")
        state("note.var", "hide_key 1")

        -- [202..227]
        t.ticklog.mark("leg.seers")
        t.ticks(2)
        t.exec("tablet.break", t.player.inv_op, "poh_tablet_camelotteleport", 1)
        t.ticks(8)
        local function journal(name, ...)
            local r, j = t.ui.journal_open("Elemental Workshop II")
            local text = table.concat((r == "ok" and j and j.lines) or {}, " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            if r == "ok" then t.ui.journal_close() end
            local ok = r == "ok"
            for _, want in ipairs({ ... }) do ok = ok and text:find(want, 1, true) ~= nil end
            t.check(name, ok, tostring(r) .. " " .. text)
        end
        journal("journal.note_read", "I have found a book at the Dig Site. The book tells of a way to make elemental items even more powerful than before. The note found with the book has a strange code written on it; I wonder what it means.")

        -- [242..285]
        local function into_workshop(sfx)
            t.exec("goto-wall" .. sfx, t.player.goto_tile, 2709, 3493, 0)
            t.exec("wall" .. sfx, t.player.cross_gate, { loc = "elemental_workshop_oddwall_l", at = { 2709, 3495, 0 },
                near = { 2709, 3494 },
                far_ok = function(tile) return tile.z >= 3496 and tile.z <= 3498 and tile.x >= 2709 and tile.x <= 2711 end,
                far_desc = "in the stairwell north of the odd wall" })
            t.exec("stairs" .. sfx, t.player.climb, { loc = "elemental_workshop_spiralstairstop", op = 1,
                op_name = "Climb-down", at = { 2710, 3497, 0 }, dest = { 2716, 9888, 0 } })
            -- The first quest's page, here because its own stairs were never climbed in this save.
            t.ticks(2)
            t.chat.drain({})
        end
        into_workshop("")
        t.ticklog.mark("leg.key")
        walk(2719, 9899)
        t.exec("drop.helm_book", t.player.drop, "elemental_workshop_helm_book")
        walk(2721, 9903)
        t.exec("drop.slashed_book", t.player.drop, "elemental_workshop_shield_book_slashed")
        walk(2717, 9905)
        op("elemental_workshop_2_boiler_multi")
        page("key", "objbox:You find a key hidden in the third pipe.")
        stage("key_found")
        held("key.held", "elemental_workshop_2_key", 1)
        walk(2719, 9893)
        op("elem2_stairs_door")
        page("hatch", "objbox:The key fits the lock in the hatch perfectly.")
        stage("hatch_opened")
        state("hatch.var", "hatch 1")
        held("hatch.key", "elemental_workshop_2_key", 0)

        local function down_hatch(name)
            walk(2719, 9892)
            op("elem2_stairs_door")
            stand(name, "1955,5155,0")
            line(name .. ".line", "You climb down the stairs.")
        end
        local function up_stairs(name)
            walk(1955, 5155)
            op("elem2_stairs1")
            stand(name, "2720,9892,0")
            line(name .. ".line", "You climb up the stairs.")
        end
        t.ticklog.mark("leg.first_visit")
        down_hatch("down")
        stage("entered")
        loc_at("down.crane", "elem2_crane_track_up_broken", 1952, 5143)

        -- [290..303]
        walk(1953, 5150)
        op("elem2_maintenance_book_crate")
        page("schematic.crane", "options", "choose:Crane schematic",
            "objbox:You take a copy of the schematic drawing.")
        op("elem2_maintenance_book_crate")
        page("schematic.lever", "options", "choose:Lever schematic",
            "objbox:You take a copy of the schematic drawing.")
        held("schematic.crane.held", "elemental_workshop_claw_book", 1)
        held("schematic.lever.held", "elemental_workshop_lever_book", 1)

        -- [306..333]: up and down, over the lava and back, with nothing to hold.
        local function arm(name, loc, want, crane)
            op(loc)
            state(name, want)
            loc_at(name .. ".crane", crane, 1952, 5143)
            t.ticks(1)
        end
        walk(1953, 5149)
        arm("arm.down", "elem2_fire_lever_2", "fire_pos 1", "elem2_crane_track_down_broken")
        arm("arm.up", "elem2_fire_lever_2", "fire_pos 0", "elem2_crane_track_up_broken")
        arm("arm.over_lava", "elem2_fire_lever_1", "fire_pos 2", "elem2_crane_lava_up_broken")
        arm("arm.back", "elem2_fire_lever_1", "fire_pos 0", "elem2_crane_track_up_broken")
        up_stairs("up")

        -- [373..535]
        t.ticklog.mark("leg.ore")
        local eat = { eat = { item = "lobster", below = 30 } }
        for n = 1, 2 do
            local s = "." .. n
            t.exec("walk-rock" .. s, t.player.walk_to, 2704, 9893, 60)
            -- One of the room's 47: the press is graded on the copy it names.
            t.exec("rock" .. s, t.player.press, "elem1_qip_earth_elemental_rock_version_rock", 1, 4, { at = { 2703, 9894 } })
            t.exec("rock.woken" .. s, t.npc.await_present, "elem1_qip_earth_elemental_rock_version", 10, 10)
            t.exec("rock.attack" .. s, t.player.attack, "elem1_qip_earth_elemental_rock_version", 2, 20, eat)
            t.exec("rock.kill" .. s, t.npc.await_dead_engaged, 120, 40, eat)
            t.ticks(6)
            t.player.click_obj("elemental_workshop_ore", 3)
            held("ore" .. s, "elemental_workshop_ore", n)
        end
        t.exec("walk-furnace", t.player.walk_to, 2724, 9875, 60)
        for n = 1, 2 do
            t.exec("smelt." .. n, t.player.use_on, "elemental_workshop_ore", t.player.by_symbol("loc", "elemental_workshop_furnace"))
            held("bar." .. n, "elemental_workshop_bar", n)
        end

        -- [547..558]: two bars, so the bench asks how many.
        t.ticklog.mark("leg.claw")
        walk(2718, 9888)
        local _, xp = t.skill.snapshot()
        op("elemental_workshop_workbench")
        t.exec("claw.menu", t.ui.await_open, "skillmulti", 8)
        t.exec("claw.one", t.ui.make, "a", 1)
        line("claw.line", "Following the instructions from the schematic, you make an elemental claw.")
        held("claw.held", "elem_broken_finger", 1)
        held("claw.bar", "elemental_workshop_bar", 1)
        t.expect("claw.xp", t.skill.expect_gain("smithing", 20, xp))
        stage("entered")

        -- [564..582]
        t.ticklog.mark("leg.mind_early")
        down_hatch("down.2")
        -- Which crate holds which part is the player's roll; the recorder's was 1.
        local PARTS = {
            { obj = "elem2_smallgear", line = "You find a small cog." },
            { obj = "elem2_medgear", line = "You find a medium-sized cog." },
            { obj = "elem2_biggear", line = "You find a big cog." },
            { obj = "elem2_spare_pipe", line = "You find a pipe." },
        }
        local CRATE = { { 7, 6, 5, 8 }, { 3, 5, 4, 6 }, { 2, 1, 3, 4 }, { 1, 8, 7, 2 }, { 6, 8, 7, 1 }, { 5, 4, 6, 7 }, { 4, 3, 2, 5 } }
        local roll = server("box_state")
        t.check("crates.roll", roll ~= nil and roll >= 1 and roll <= 7, "box_state " .. tostring(roll))
        local function crate(n, x, z)
            walk(x, z)
            local part = nil
            for i, c in ipairs(CRATE[roll]) do
                if c == n then part = PARTS[i] end
            end
            if part and count(part.obj) == 1 then part = nil end
            op("elemental_workshop_2_box_" .. n)
            line("crate." .. n, part and part.line or "It's empty.")
            if part then held("crate." .. n .. ".held", part.obj, 1) end
            t.ticks(1)
        end
        local function plain(loc, x, z)
            walk(x, z)
            op(loc)
            line("plain." .. loc .. "." .. x .. "," .. z, "You search the crate but find nothing.")
            t.ticks(1)
        end
        plain("elem_crate_1", 1952, 5153)
        crate(3, 1951, 5155)
        plain("elem_crate_2", 1947, 5158)
        crate(8, 1948, 5160)

        -- [582..629]: the chair with nothing under the gun.
        local function to_mind(name)
            walk(1950, 5158)
            op("elem2_stairs_door_open_no_hatch")
            stand(name, "1947,5159,0")
            line(name .. ".line", "You climb down the stairs.")
        end
        local function mind_door(name)
            walk(1951, 5150)
            op("elem2_door_mind")
            loc_at(name, "elem2_door_mind_open", 1951, 5150)
            loc_at(name .. ".left", "elem2_door_mindl_open", 1951, 5149)
        end
        local function from_mind(name)
            walk(1950, 5150)
            walk(1947, 5159)
            op("elem2_stairs2")
            stand(name, "1950,5158,0")
            line(name .. ".line", "You climb up the stairs.")
        end
        local CHAIR_CAM = { { op = "moveto", height = 500 }, { op = "lookat", height = 300 }, { op = "reset" } }
        to_mind("mind")
        mind_door("mind.door")
        stage("entered")
        walk(1960, 5150)
        local _, hp = t.skill.read("hitpoints")
        local mark = t.cutscene.mark()
        op("elem_extractor_hat")
        t.exec("chair.empty.camera", t.cutscene.await, "chair.empty", { since = mark, quiet = 30, timeout = 40, expect = CHAIR_CAM })
        stand("chair.empty.out", "1961,5150,0")
        t.ticks(2)
        local _, hp2 = t.skill.read("hitpoints")
        t.check("chair.empty.hurt", type(hp) == "table" and type(hp2) == "table" and hp.level - hp2.level >= 1 and hp.level - hp2.level <= 2,
            "hitpoints " .. tostring(hp and hp.level) .. " -> " .. tostring(hp2 and hp2.level))
        loc_at("chair.empty.hat", "elem_extractor_hat", 1962, 5150)
        from_mind("mind.up")

        -- [641..654]
        t.ticklog.mark("leg.repairs")
        walk(1953, 5149)
        arm("claw.arm_down", "elem2_fire_lever_2", "fire_pos 1", "elem2_crane_track_down_broken")
        use("elem_broken_finger", "loc", "elem2_crane_track_down_broken")
        page("claw.fit", "objbox:You replace the broken claw.")
        state("claw.fit.var", "fire_state 1 fire_pos 1")
        loc_at("claw.fit.crane", "elem2_crane_track_down_empty", 1952, 5143)
        held("claw.fit.gone", "elem_broken_finger", 0)

        -- [656..682]
        local function gantry_up(name)
            walk(1950, 5149)
            op("elem_gantry_stairs")
            stand(name, "1948,5149,1")
        end
        local function gantry_down(name)
            walk(1948, 5149)
            op("elem_gantry_stairs_top")
            stand(name, "1950,5149,0")
        end
        gantry_up("gantry.up")
        walk(1943, 5152)
        op("elem2_press_junction_box")
        t.exec("box.open", t.ui.await_open, "elem_magicpress_pipes", 8)
        t.ui.close_modal()
        t.ticks(1)
        op("elem2_press_junction_box")
        t.exec("box.open.2", t.ui.await_open, "elem_magicpress_pipes", 8)
        local function pipe_end(e)
            local r, id = t.ui.widget("elem_magicpress_pipes:inlet" .. e)
            if r == "ok" then t.ui.invoke(id, 0) end
            t.ticks(1)
        end
        local function laid(name, layer)
            local r, on = t.ui.shown("elem_magicpress_pipes:connection" .. layer .. "_l")
            t.check(name, r == "ok" and on, layer .. " shown " .. tostring(on))
        end
        pipe_end("3m")
        pipe_end("am")
        laid("box.a3", "a_3")
        state("box.a3.var", "earth_pipe_1_state 5")
        pipe_end("bm")
        pipe_end("cm")
        laid("box.bc", "b_c")
        state("box.bc.var", "earth_pipe_2_state 6")
        pipe_end("2m")
        pipe_end("1m")
        state("box.12.var", "earth_pipe_3_state 13 earth_pipe_state_all 3429")
        page("box.right", "player:I hope I got that right.")

        -- [683..788]
        plain("elem_crate_1", 1942, 5152)
        plain("elem_crate_2", 1941, 5154)
        crate(6, 1941, 5157)
        plain("elem_crate_1", 1962, 5163)
        crate(7, 1957, 5142)
        plain("elem_crate_3", 1952, 5141)
        plain("elem_crate_2", 1944, 5148)
        gantry_down("gantry.down")
        plain("elem_crate_2", 1949, 5148)
        crate(1, 1950, 5148)
        plain("elem_crate_3", 1948, 5152)
        crate(2, 1950, 5160)
        plain("elem_crate_2", 1948, 5160)
        plain("elem_crate_3", 1959, 5152)
        crate(5, 1960, 5150)
        crate(4, 1959, 5150)
        for _, part in ipairs(PARTS) do held("parts." .. part.obj, part.obj, 1) end

        -- [794..819]
        gantry_up("gantry.up.2")
        walk(1953, 5167)
        use("elem2_spare_pipe", "loc", "elemental_piping_blue_broken_multi")
        page("pipe", "objbox:You replace the section of broken pipe.")
        state("pipe.var", "water_state 1")
        held("pipe.gone", "elem2_spare_pipe", 0)
        gantry_down("gantry.down.2")

        -- [872..895]: the medium cog on the right-hand pin first, the big one refused below.
        walk(1959, 5155)
        use("elem2_medgear", "loc", "elem2_wind_pin_left_multi")
        page("cog.medium_right", "objbox:You put the medium-sized cog onto the shaft.")
        state("cog.medium_right.var", "air_cog3 2")
        stand("cog.medium_right.stand", "1958,5156,0")
        use("elem2_smallgear", "loc", "elem2_wind_pin_high_multi")
        page("cog.small", "objbox:You put the small cog onto the shaft.")
        state("cog.small.var", "air_cog1 1")
        stand("cog.small.stand", "1958,5157,0")
        use("elem2_biggear", "loc", "elem2_wind_pin_low_multi")
        page("cog.big_low", "objbox:The big cog won't fit here.")
        state("cog.big_low.var", "air_cog2 0")
        op("elem2_wind_pin_left_multi")
        page("cog.take", "objbox:You take the medium-sized cog.")
        state("cog.take.var", "air_cog3 0")
        held("cog.take.held", "elem2_medgear", 1)
        use("elem2_biggear", "loc", "elem2_wind_pin_left_multi")
        page("cog.big", "objbox:You put the big cog onto the shaft.")
        use("elem2_medgear", "loc", "elem2_wind_pin_low_multi")
        page("cog.medium", "objbox:You put the medium-sized cog onto the shaft.")
        state("cogs.var", "air_cog1 1 air_cog2 2 air_cog3 3 air_cogs 57")
        stage("entered")

        -- [909..981]
        t.ticklog.mark("leg.crane")
        walk(1954, 5148)
        use("elemental_workshop_bar", "loc", "elem2_crane_track_down_empty")
        line("crane.unreachable", "I can't reach that!")
        walk(1953, 5149)
        arm("crane.up", "elem2_fire_lever_2", "fire_pos 0", "elem2_crane_track_up_empty")
        use("elemental_workshop_bar", "npc", "elem2_cart_npc")
        state("cart.loaded", "jig_state 1")
        held("cart.loaded.bar", "elemental_workshop_bar", 0)
        arm("crane.down", "elem2_fire_lever_2", "fire_pos 1 jig_state 1", "elem2_crane_track_down_empty")
        arm("crane.lift", "elem2_fire_lever_2", "fire_pos 0 fire_state 2 jig_state 0", "elem2_crane_track_up_cool_bar")
        arm("crane.over_lava", "elem2_fire_lever_1", "fire_pos 2 fire_state 2", "elem2_crane_lava_up_cool_bar")
        arm("crane.dip", "elem2_fire_lever_2", "fire_pos 3 fire_state 3", "elem2_crane_lava_down_hot_bar")
        arm("crane.out", "elem2_fire_lever_2", "fire_pos 2 fire_state 3", "elem2_crane_lava_up_hot_bar")
        arm("crane.back", "elem2_fire_lever_1", "fire_pos 0 fire_state 3", "elem2_crane_track_up_hot_bar")
        arm("crane.down_hot", "elem2_fire_lever_2", "fire_pos 1 fire_state 3", "elem2_crane_track_down_hot_bar")
        arm("crane.drop", "elem2_fire_lever_2", "fire_pos 0 fire_state 1 jig_state 2", "elem2_crane_track_up_empty")

        local function cart_to(name, pos, x, z)
            walk(1953, 5150)
            op("elem2_lever_3way")
            state(name, "jig_pos " .. pos)
            local a, b = tc(x, z)
            local function there()
                local r, n = t.npc.nearest("elem2_cart_npc", 40)
                return r == "ok" and n ~= nil and n.x == a and n.z == b
            end
            t.await({ level = there, note = name }, 24)
            t.check(name .. ".cart", there(), "the cart at " .. x .. "," .. z)
        end

        -- [983..1016]: the schematics are read while the cart rolls.
        t.ticklog.mark("leg.press")
        walk(1953, 5150)
        op("elem2_lever_3way")
        state("cart.press", "jig_pos 1")
        t.ticks(3)
        t.exec("lever_book", t.player.inv_op, "elemental_workshop_lever_book", 1)
        t.exec("lever_book.open", t.ui.await_open, "elem2_maintenance_scroll", 5)
        t.ui.close_modal()
        t.exec("claw_book", t.player.inv_op, "elemental_workshop_claw_book", 1)
        page("claw_book.box", "mesbox:The schematic drawing details the construction and maintenance of a mechanical arm. One of the sections you notice is an explanation of how to make an elemental claw.")
        t.ticks(12)
        walk(1951, 5152)
        op("elem2_earth_lever_1")
        page("press", "mesbox:You pull the lever and the press responds. The hardy comes down, hitting the elemental bar. The bar has been flattened.")
        state("press.var", "jig_state 3 earth_fixed 1")

        -- [1022..1112]
        t.ticklog.mark("leg.tank")
        cart_to("cart.tank", 2, 1953, 5162)
        local function tank(name, loc, x, want, door)
            walk(x, 5160)
            op(loc)
            state(name, want)
            loc_at(name .. ".door", door, 1953, 5162)
        end
        tank("tank.open", "elem2_water_lever", 1953, "water_door 1", "elemental_waterdoor_open_retracted_none")
        tank("tank.out", "elem2_corkscrew", 1955, "water_door 2", "elemental_waterdoor_open_extended_none")
        t.ticks(1)
        tank("tank.in", "elem2_corkscrew", 1955, "water_door 4 jig_state 6", "elemental_waterdoor_open_retracted_hotbar")
        tank("tank.shut", "elem2_water_lever", 1953, "water_door 3", "elemental_waterdoor_closed_retracted_hotbar")
        walk(1949, 5160)
        op("elem2_valve_1")
        page("valve.in", "mesbox:You open the valve.")
        state("valve.in.var", "water_valve_1 1 water_level 1 water_door 6")
        loc_at("valve.in.water", "elem_watertank_water_full", 1951, 5164)
        loc_at("valve.in.door", "elemental_waterdoor_closed_retracted_coldbar", 1953, 5162)
        walk(1957, 5160)
        op("elem2_valve_2")
        page("valve.out", "mesbox:You open the valve.")
        state("valve.out.var", "water_valve_2 1 water_level 1")
        loc_at("valve.out.water", "elem_watertank_water", 1951, 5164)
        walk(1949, 5160)
        op("elem2_valve_1")
        page("valve.in_shut", "mesbox:You close the valve.")
        state("valve.in_shut.var", "water_valve_1 0 water_level 0")
        tank("tank.open.2", "elem2_water_lever", 1953, "water_door 7", "elemental_waterdoor_open_retracted_coldbar")
        tank("tank.out.2", "elem2_corkscrew", 1955, "water_door 8", "elemental_waterdoor_open_extended_coldbar")
        t.ticks(1)
        tank("tank.in.2", "elem2_corkscrew", 1955, "water_door 1 jig_state 4", "elemental_waterdoor_open_retracted_none")
        tank("tank.shut.2", "elem2_water_lever", 1953, "water_door 0", "elemental_waterdoor_closed_retracted_none")

        -- [1121..1176]
        t.ticklog.mark("leg.tunnel")
        cart_to("cart.tunnel", 3, 1961, 5155)
        walk(1958, 5154)
        op("elem2_air_lever")
        page("fan.on", "mesbox:The fan starts to blow.", "mesbox:The machine starts rumbling.")
        state("fan.on.var", "air_state 1 air_fan_state 1 jig_state 5")
        op("elem2_air_lever")
        page("fan.off", "mesbox:The machine grinds to a standstill.")
        state("fan.off.var", "air_state 0 air_fan_state 0 jig_state 5")
        cart_to("cart.home", 0, 1954, 5147)
        walk(1954, 5148)
        t.player.talk_to("elem2_cart_npc", 1)
        page("primed", "objbox:You take the primed bar.")
        stage("primed_bar_taken")
        held("primed.held", "elem_primed_bar", 1)

        -- [1184..1239]
        t.ticklog.mark("leg.mind")
        to_mind("mind.2")
        mind_door("mind.door.2")
        stage("mind_door_opened")
        walk(1961, 5148)
        use("elem_primed_bar", "loc", "elem_extractor_gun")
        page("gun", "objbox:You place the primed bar under the device.")
        stage("primed_bar_placed")
        state("gun.var", "mind_jig 1")
        local _, before = t.skill.read("magic")
        mark = t.cutscene.mark()
        op("elem_extractor_hat")
        -- Read as it drops ([1214]: 24 -> 4): a level comes back while the camera is waited out.
        local after
        t.await({ level = function()
            after = select(2, t.skill.read("magic"))
            return type(after) == "table" and type(before) == "table" and after.level < before.level
        end, note = "the chair takes Magic levels" }, 40)
        t.exec("chair.camera", t.cutscene.await, "chair", { since = mark, quiet = 30, timeout = 40, expect = CHAIR_CAM })
        line("chair.line", "You feel magically weakened.")
        stage("mind_bar_made")
        state("chair.var", "mind_jig 2")
        t.check("chair.magic", type(before) == "table" and type(after) == "table" and before.level - after.level == 20,
            "magic " .. tostring(before and before.level) .. " -> " .. tostring(after and after.level))
        stand("chair.out", "1961,5150,0")
        op("elem_extractor_gun")
        page("mind_bar", "objbox:You take the elemental mind bar.")
        held("mind_bar.held", "elem_mind_bar", 1)
        state("mind_bar.var", "mind_jig 0")
        from_mind("mind.up.2")
        up_stairs("up.2")

        -- [1245..1323]: the book is on the floor upstairs, long gone.
        t.ticklog.mark("leg.book_again")
        walk(2718, 9888)
        op("elemental_workshop_workbench")
        page("bench.no_book", "mesbox:This workbench is too complicated. You need instructions to follow.")
        held("bench.no_book.bar", "elem_mind_bar", 1)
        t.exec("digsite.scroll.2", t.player.inv_op, "teleportscroll_digsite", 1)
        t.ticks(8)
        exam_centre(".2")
        op("elemental_workshop_2_bookcase")
        page("book.again", "objbox:You find an old-looking book.")
        held("book.again.held", "elemental_workshop_helm_book", 1)
        t.exec("book.again.read", t.player.inv_op, "elemental_workshop_helm_book", 1)
        t.exec("book.again.open", t.ui.await_open, "book", 5)
        t.exec("book.again.pages", t.ui.read_book, 10)
        stage("mind_bar_made")
        t.ticks(2)
        t.exec("tablet.break.2", t.player.inv_op, "poh_tablet_camelotteleport", 1)
        t.ticks(8)
        into_workshop(".2")

        -- [1359..1379]
        t.ticklog.mark("leg.helmet")
        _, xp = t.skill.snapshot()
        op("elemental_workshop_workbench")
        line("helmet.line", "Following the instructions in the book, you make a mind helmet.")
        line("helmet.diary", "Well done! You have completed a medium task in the Kandarin area.")
        line("helmet.done", "Congratulations, you've completed a quest: ")
        t.exec("scroll.open", t.ui.await_open, "questscroll", 10)
        local got = {}
        for i = 1, 5 do
            local _, text = t.ui.text("questscroll:quest_reward" .. i)
            got[#got + 1] = tostring(text)
        end
        t.check("scroll.rows", table.concat(got, "|") ==
            "1 Quest Point|7,500 Crafting XP|7,500 Smithing XP|Ability to make Mind|Equipment", table.concat(got, "|"))
        t.expect("quest.complete", t.quest.expect_complete())
        t.ticks(3)
        t.chat.drain({})
        held("helmet.held", "elem_mind_helm", 1)
        held("helmet.book", "elemental_workshop_helm_book", 1)
        held("helmet.note", "elemental_workshop_2_note", 0)
        held("helmet.claw_book", "elemental_workshop_claw_book", 0)
        held("helmet.lever_book", "elemental_workshop_lever_book", 1)
        t.expect("reward.smithing", t.skill.expect_gain("smithing", 7530, xp))
        t.expect("reward.crafting", t.skill.expect_gain("crafting", 7500, xp))
        journal("journal.complete", "I have found a book at the Dig Site.", "QUEST COMPLETE!")
    end,
}
