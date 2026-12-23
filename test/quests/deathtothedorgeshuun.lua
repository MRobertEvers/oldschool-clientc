-- Death to the Dorgeshuun -- the flow of RSProx index 4523 (rev 242, 2026-11-11), the only
-- recorded playthrough: docs/rsprox-analysis/quests/death_to_the_dorgeshuun.md.
--
-- The whole quest in recorded order, start to scroll, every scene with its camera row. Set by
-- cheat, each its own npc's talk: five of the tour's sights, the three H.A.M. talks, the body in
-- the pack. test/quests/_deathtothedorgeshuun_branches.lua has Zanik with Lumbridge's people and
-- the captures in the store rooms.
return {
    id = "deathtothedorgeshuun",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::complete quest_losttribe", "::setlevel agility 23", "::setlevel thieving 23",
        "::give lit_black_candle 1", "::give poh_tablet_lumbridgeteleport 5" },
    run = function(t)
        local br, bd = t.quest.bind({
            varp = "varbit_dttd_main",
            constants = { not_started = 0, find_zanik = 1, get_robes = 2, tour = 3, to_ham = 4, trapdoor_found = 5,
                captured = 6, body_at_juna = 7, revived = 8, to_mill = 9, mill_fight = 10, sigmund_fled = 11,
                drill_smashed = 12, complete = 13 },
            row = "quest_deathtothedorgeshuun", display = "Death to the Dorgeshuun", points = 1,
        })
        t.step("quest.bind", br == "ok" and "PASS" or "FAIL", bd)
        t.ticks(3)
        local r, d, tr, tl

        local function tile_text()
            local rr, tt = t.world.tile()
            if rr ~= "ok" or type(tt) ~= "table" then
                return tostring(rr)
            end
            return tt.x .. "," .. tt.z .. "," .. tostring(tt.level)
        end
        local function choose(tag, choice)
            r, d = t.chat.drain({ stop_at = "options" }); t.expect(tag .. ".opts", r, d)
            t.exec(tag, t.chat.choose, choice)
        end
        local function drain_all(tag)
            r, d = t.chat.drain({ stop_at = "none" }); t.expect(tag, r, d)
        end

        -- A scene's pages: clicked through until none has come up for $quiet ticks (a fade,
        -- a walk or a shot plays between two of them).
        local function drain_quiet(tag, quiet)
            local waited = 0
            r, d = "ok", "none"
            while waited <= quiet do
                if t.chat.kind() == "none" then
                    waited = waited + 1
                    t.ticks(1)
                else
                    waited = 0
                    r, d = t.chat.drain({ stop_at = "options" })
                    if r ~= "ok" or d == "options" then break end
                end
            end
            t.expect(tag, r, d)
        end

        t.ticklog.start()

        -- [2811..2866] Mistag's favour and the start, then his way out of the mines
        t.cheat("::deathtothedorgeshuun"); t.ticks(1)
        t.ticks(3)
        t.exec("mistag.talk", t.player.talk_to, "lost_tribe_mistag", 1)
        choose("mistag.favour", "What is this favour?")
        choose("mistag.start", "Yes.")
        choose("mistag.wayout", "Can you show me the way out of the mines?")
        t.exec("mistag.started", t.var.await, "varbit_dttd_main", 1, 2)
        t.exec("mistag.cellar", t.var.await, "varbit_dttd_zanik_in_cellar", 1, 2)
        drain_all("mistag.end")
        t.ticks(6)
        tr, tl = t.world.tile()
        t.check("mistag.guided", tr == "ok" and tl.x < 3260, "after the guide: " .. tile_text())

        -- [2906..2957] Zanik in the cellar: the name, the stage on her second page, "OK"
        t.exec("cellar.tp", t.player.goto_tile, 3221, 9618, 0)
        t.exec("cellar.hole", t.player.cross_trap, { loc = "lost_tribe_cellar_wall_back", at = { 3221, 9618, 0 },
            src = { 3221, 9618 }, dest = { 3219, 9618 }, attempts = 1 })
        t.exec("zanik.walk", t.player.walk_route, { { 3216, 9616 }, { 3214, 9620 }, { 3211, 9622 } }, { level = 0 })
        t.exec("zanik.talk", t.player.talk_to, "dttd_zanik_cellar", 1)
        -- "Yes, I'm <displayname>!": matched by its unvarying part, the name is the server's
        choose("zanik.name", "/^Yes, I'm /")
        choose("zanik.robes", "Where do I get the robes?")
        t.exec("zanik.met", t.var.await, "varbit_dttd_main", 2, 2)
        choose("zanik.ok", "OK")
        drain_all("zanik.end")

        -- [3433..3440] both sets: she takes hers and follows
        t.cheat("::give ham_shirt 2"); t.ticks(1)
        t.cheat("::give ham_robe 2"); t.ticks(1)
        t.cheat("::give ham_hood 2"); t.ticks(1)
        t.cheat("::give ham_cloak 2"); t.ticks(1)
        t.cheat("::give ham_gloves 2"); t.ticks(1)
        t.cheat("::give ham_boots 2"); t.ticks(1)
        t.cheat("::give ham_badge 2"); t.ticks(1)
        t.exec("robes.talk", t.player.talk_to, "dttd_zanik_cellar", 1)
        drain_all("robes.end")
        t.expect("quest.stage.tour", t.quest.expect_stage("tour"))
        t.exec("robes.left", t.inv.await, "ham_shirt", 1, 2)
        t.exec("follower.obj", t.var.await, "varp_follower_obj", 8887, 2)

        -- [3595..3615] out of the castle on the west: the sun
        t.exec("kitchen.up", t.player.climb, { loc = "ladder_from_cellar", op = 1, op_name = "Climb-up",
            at = { 3209, 9616, 0 }, src = { 3210, 9616 }, dest = { 3210, 3216, 0 } })
        t.exec("sun.walk", t.player.walk_route, { { 3208, 3214 }, { 3205, 3214 }, { 3203, 3214 } }, { level = 0 })
        t.ticks(3)
        drain_all("sun.pages")
        t.exec("sun.seen", t.var.await, "varbit_dttd_tour_sun", 1, 4)

        -- [3639..3654] Hans with Zanik: her line before his, his rows after
        t.exec("hans.goto", t.player.goto_tile, 3219, 3214, 0)
        t.exec("hans.talk", t.player.talk_to, "hans", 1)
        r, d = t.chat.drain({ stop_at = "options" }); t.expect("hans.opts", r, d)
        t.exec("hans.bye", t.chat.choose, "No, I'm good.")
        drain_all("hans.end")

        -- [5338..5480] the story of her mark, the sights seen (their varbits set: each is its
        -- npc's own talk, audited in the write-up): the copy, and the stage on the way out
        for _, sight in ipairs({ "duke", "priest", "goblins", "citizens", "shop" }) do
            t.cheat("::setvar varbit_dttd_tour_" .. sight .. " 1"); t.ticks(1)
        end
        t.exec("mark.goto", t.player.goto_tile, 3222, 3218, 0)
        t.ticks(3)
        t.exec("mark.talk", t.player.talk_to, "dttd_zanik_follower", 1)
        choose("mark.ask", "Will you tell me about the mark on your forehead?")
        local mark = t.cutscene.mark()
        drain_all("mark.answer")
        t.ticks(17) -- the fade, the copy, her walk to Juna under the box
        drain_quiet("mark.pages", 8)
        t.exec("mark.scene", t.cutscene.await, "mark", { since = mark, expect = {
            { op = "moveto", height = 500 }, { op = "lookat", height = 100 },
            { op = "moveto", height = 300 }, { op = "lookat", height = 300 },
            { op = "moveto", height = 350 }, { op = "lookat", height = 100 },
            { op = "moveto", height = 275 }, { op = "reset" } } })
        t.expect("quest.stage.to_ham", t.quest.expect_stage("to_ham"))
        t.ticks(3)
        t.check("mark.disguised", (t.npc.tiles("dttd_zanik_follower_ham", 3)) == "ok", "she follows in her disguise")

        -- [6214..6249] the hidden trapdoor, the three HAM talks done
        for _, talk in ipairs({ "civilians", "deacon", "johanhus" }) do
            t.cheat("::setvar varbit_dttd_tour_ham_" .. talk .. " 1"); t.ticks(1)
        end
        t.exec("ham.goto", t.player.goto_tile, 3166, 3251, 0)
        t.cheat("::setvar varbit_ham_thief 1"); t.ticks(2)
        t.exec("ham.enter", t.player.climb, { loc = "osf_trapdoor_open", op = 1, op_name = "Climb-down",
            at = { 3166, 3252, 0 }, dest = { 3149, 9652, 0 } })
        t.exec("ham.tp", t.player.goto_tile, 3172, 9628, 0)
        t.ticks(4)
        mark = t.cutscene.mark()
        t.player.walk_to(3169, 9624)
        t.ticks(2)
        drain_all("rubble.pages")
        t.exec("rubble.scene", t.cutscene.await, "rubble", { since = mark, expect = {
            { op = "lookat", height = 300 }, { op = "moveto", height = 400 }, { op = "reset" } } })
        t.expect("quest.stage.trapdoor_found", t.quest.expect_stage("trapdoor_found"))

        -- [6291..7438] the store rooms, the flow of the last attempt ([7122..7438])
        t.exec("trapdoor.goto", t.player.goto_tile, 3166, 9623, 0)
        t.exec("trapdoor.pick", t.player.click_loc, "dttd_ham_trapdoor", 2)
        t.exec("trapdoor.unlocked", t.var.await, "varbit_dttd_ham_trapdoor_state", 2, 6)
        t.exec("trapdoor.down", t.player.click_loc, "dttd_ham_trapdoor", 1)
        t.ticks(4)
        tr, tl = t.world.tile()
        t.check("storerooms.copy", tr == "ok" and tl.x > 6400, "in the copy: " .. tile_text())
        local bx, bz = tl.x - 9, tl.z - 1
        local function at(dx, dz) return bx + dx, bz + dz end
        local function walk(tag, points)
            for i, p in ipairs(points) do
                local x, z = at(p[1], p[2])
                t.exec(tag .. "." .. i, t.player.walk_to, x, z)
            end
        end
        local function guard_x(sym)
            local gr, _, rows = t.npc.tiles(sym, 20)
            if gr ~= "ok" or type(rows) ~= "table" or rows[1] == nil then return nil end
            return rows[1].x - bx, rows[1].z - bz
        end
        -- Waits until guard 3 is walking east with $room tiles to go, at most.
        local function guard3_east(from, to)
            local last = nil
            for _ = 1, 60 do
                local gx = guard_x("dttd_ham_guard_3")
                if gx ~= nil and last ~= nil and gx > last and gx >= from and gx <= to then return true end
                last = gx
                t.ticks(1)
            end
            return false
        end
        -- guard 1: the warning from the south, the shot once past him
        t.player.walk_to(at(13, 4)); t.ticks(2)
        t.exec("guard1.warned", t.var.await, "varbit_dttd_guard_1_warned", 1, 4)
        drain_all("guard1.warn")
        mark = t.cutscene.mark()
        t.player.walk_to(at(9, 5)); t.ticks(2)
        drain_all("guard1.shot")
        t.exec("guard1.dead", t.var.await, "varbit_dttd_guard_1_dead", 1, 2)
        t.exec("guard1.scene", t.cutscene.await, "guard1", { since = mark, expect = {
            { op = "moveto", height = 275 }, { op = "lookat", height = 100 }, { op = "reset" } } })
        -- guard 2: up through the two cracks, and down on him from the north
        local function crack(tag, dz)
            local x, z = at(9, dz)
            r, d = t.player.click_loc("dttd_cave_walls_cracked", 1, { at = { x, z, 0 } })
            t.expect(tag, r, d); t.ticks(1)
        end
        crack("crack.south", 6)
        walk("crack.room", { { 9, 10 } })
        t.check("guard3.away", guard3_east(10, 14), "guard 3 is walking east past the crack")
        crack("crack.north", 10)
        t.player.walk_to(at(6, 9))
        mark = t.cutscene.mark()
        t.exec("guard2.talk", t.player.talk_to, "dttd_ham_guard_2", 1)
        t.ticks(9)
        drain_quiet("guard2.thanks", 2)
        t.exec("guard2.scene", t.cutscene.await, "guard2", { since = mark, expect = {
            { op = "moveto", height = 325 }, { op = "lookat", height = 100 }, { op = "reset" } } })
        -- "Now!": her menu is up already (the thanks' click goes to her); held until he walks east
        r, d = t.chat.drain({ stop_at = "options" }); t.expect("guard3.menu", r, d)
        t.check("guard3.back", guard3_east(8, 12), "guard 3's back is to her")
        mark = t.cutscene.mark()
        t.exec("guard3.now", t.chat.choose, "Now!")
        drain_quiet("guard3.shot", 9)
        t.exec("guard3.dead", t.var.await, "varbit_dttd_guard_3_dead", 1, 2)
        t.exec("guard3.scene", t.cutscene.await, "guard3", { since = mark, expect = {
            { op = "moveto", height = 350 }, { op = "lookat", height = 250 }, { op = "reset" } } })
        -- guard 4: Zanik left at the corridor's end, the player round to his corridor's foot
        walk("guard4.lead", { { 9, 11 }, { 16, 11 } })
        t.ticks(8)
        t.exec("guard4.zanik", t.player.talk_to, "dttd_zanik_follower_ham", 1)
        choose("guard4.wait", "Wait here.")
        drain_all("guard4.waits")
        mark = t.cutscene.mark()
        walk("guard4.round", { { 7, 11 }, { 6, 5 } })
        t.player.walk_to(at(17, 5))
        t.ticks(14)
        drain_quiet("guard4.shot", 9)
        t.exec("guard4.dead", t.var.await, "varbit_dttd_guard_4_dead", 1, 2)
        t.exec("guard4.scene", t.cutscene.await, "guard4", { since = mark, expect = {
            { op = "moveto", height = 325 }, { op = "lookat", height = 250 }, { op = "reset" } } })
        -- guard 5: Zanik left at the west end of his corridor, the player in at the east
        walk("guard5.lead", { { 17, 11 }, { 7, 11 }, { 6, 16 } })
        t.ticks(12)
        t.exec("guard5.zanik", t.player.talk_to, "dttd_zanik_follower_ham", 1)
        choose("guard5.wait", "Wait here.")
        drain_all("guard5.waits")
        mark = t.cutscene.mark()
        walk("guard5.round", { { 7, 11 }, { 16, 11 }, { 17, 16 } })
        t.player.walk_to(at(17, 17))
        t.ticks(9)
        drain_quiet("guard5.shot", 3)
        t.exec("guard5.dead", t.var.await, "varbit_dttd_guard_5_dead", 1, 2)
        t.exec("guard5.scene", t.cutscene.await, "guard5", { since = mark, expect = {
            { op = "moveto", height = 275 }, { op = "lookat", height = 175 }, { op = "reset" } } })
        -- [7388..7434] the meeting room's door, the capture, the cell
        walk("listen.goto", { { 12, 19 } })
        mark = t.cutscene.mark()
        t.exec("listen.door", t.player.click_loc, "dttd_doorr_listenat", 1)
        t.ticks(4)
        drain_quiet("listen.pages", 12)
        t.exec("listen.scene", t.cutscene.await, "listen", { since = mark, expect = {
            { op = "moveto", height = 500 }, { op = "lookat", height = 100 },
            { op = "moveto", height = 300 }, { op = "lookat", height = 100 }, { op = "reset" } } })
        t.expect("quest.stage.captured", t.quest.expect_stage("captured"))
        tr, tl = t.world.tile()
        t.check("cell.in", tr == "ok" and tl.x == 3185 and tl.z == 9609, "in the cell: " .. tile_text())

        -- [7435..7618] out of the cell and up the hideout's ladder: "Zanik?"
        t.exec("climb.goto", t.player.goto_tile, 3149, 9652, 0)
        mark = t.cutscene.mark()
        t.exec("climb.out", t.player.climb, { loc = "osf_ham_ladder", op = 1, op_name = "Climb-up",
            at = { 3149, 9653, 0 }, dest = { 3165, 3251, 0 } })
        drain_quiet("climb.pages", 3)
        t.player.walk_to(3165, 3249) -- a fight there can shut the pages; the next step brings the camera back
        t.exec("climb.scene", t.cutscene.await, "climb", { since = mark, expect = {
            { op = "moveto", height = 350 }, { op = "lookat", height = 100 }, { op = "moveto", height = 500 },
            { op = "reset" } } })

        -- [8602..8618] Juna with the body: laid down, the stage
        t.cheat("::setvar varbit_dttd_zanik_corpse 0"); t.ticks(1)
        t.cheat("::give dttd_dead_zanik 1"); t.ticks(1)
        t.exec("juna.goto", t.player.goto_tile, 3251, 9516, 2)
        t.exec("juna.talk", t.player.click_loc, "tog_juna", 1)
        drain_all("juna.pages")
        t.exec("juna.laid", t.var.await, "varbit_dttd_main", 7, 8)
        t.exec("body.taken", t.inv.await, "dttd_dead_zanik", 0, 2)

        -- [8784..8872] the twenty tears: a stream, and the next one when it runs green or dry
        t.exec("tears.talk", t.player.click_loc, "tog_juna", 1)
        choose("tears.yes", "Yes.")
        drain_all("tears.pages")
        t.exec("tears.started", t.var.await, "varbit_dttd_collecting_tears", 1, 6)
        t.ticks(14) -- past Juna to the streams
        tr, tl = t.world.tile()
        t.check("tears.in", tr == "ok" and tl.x == 3257 and tl.z == 9517, "by the streams: " .. tile_text())
        local walls = { { 3257, 9514 }, { 3258, 9514 }, { 3259, 9514 }, { 3261, 9516 }, { 3261, 9517 }, { 3261, 9518 },
            { 3259, 9520 }, { 3258, 9520 }, { 3257, 9520 } }
        local wall, best = 1, 0
        mark = t.cutscene.mark()
        for _ = 1, 60 do
            local _, n = t.var.varbit("varbit_tog_tears_collected")
            local _, on = t.var.varbit("varbit_dttd_collecting_tears")
            if on ~= 1 or n == nil or n >= 20 then break end
            t.player.click_loc("tog_weepingwall", 1, { at = { walls[wall][1], walls[wall][2], 2 } })
            t.ticks(2)
            local _, m = t.var.varbit("varbit_tog_tears_collected")
            while m ~= nil and m > n and m < 20 do
                n = m; t.ticks(1)
                _, m = t.var.varbit("varbit_tog_tears_collected")
            end
            best = math.max(best, m or 0)
            wall = wall % #walls + 1
        end
        t.check("tears.twenty", best >= 20, "tears collected: " .. tostring(best))

        -- [8872..8952] the revival, and the meeting she overheard
        t.ticks(12)
        drain_quiet("revival.pages", 14)
        t.exec("revival.scene", t.cutscene.await, "revival", { since = mark, expect = {
            { op = "moveto", height = 350 }, { op = "lookat", height = 100 }, { op = "moveto", height = 275 },
            { op = "reset" } } })
        t.exec("meeting.scene", t.cutscene.await, "meeting", { since = mark, expect = {
            { op = "moveto", height = 300 }, { op = "lookat", height = 100 },
            { op = "moveto", height = 300 }, { op = "moveto", height = 800 }, { op = "lookat", height = 100 },
            { op = "moveto", height = 500 }, { op = "lookat", height = 100 }, { op = "moveto", height = 800 },
            { op = "lookat", height = 100 }, { op = "moveto", height = 300 }, { op = "lookat", height = 100 },
            { op = "reset" } } })
        t.expect("quest.stage.to_mill", t.quest.expect_stage("to_mill"))
        t.ticks(4)
        t.check("revival.zanik", (t.npc.tiles("dttd_zanik_follower", 3)) == "ok", "she is with the player again")

        -- [9441..9561] the mill: Zanik into the crate, and down past the dwarf
        t.exec("mill.goto", t.player.goto_tile, 3228, 3282, 0)
        t.ticks(4)
        t.exec("crate.click", t.player.click_loc, "dttd_machine_crate_open_with_lid", 1)
        choose("crate.ask", "I don't know, what are you thinking?")
        choose("crate.idea", "Good idea.")
        t.ticks(10)
        t.exec("trapdoor.mill", t.player.click_loc, "dttd_mill_trapdoor", 1)
        t.ticks(2)
        tr, tl = t.world.tile()
        t.check("cellar.copy", tr == "ok" and tl.x > 6400, "in the cellar's copy: " .. tile_text())
        drain_all("cellar.worked")

        -- [9641..10144] Sigmund's page, and the fight: his guards first, then him
        bx, bz = tl.x - 40, tl.z - 32
        for _, stat in ipairs({ "attack", "strength", "defence", "hitpoints" }) do t.cheat("::setlevel " .. stat .. " 80") end
        t.ticks(1)
        t.cheat("::give rune_scimitar 1"); t.ticks(1)
        t.exec("fight.wield", t.player.equip, "rune_scimitar")
        walk("cellar.to", { { 34, 32 }, { 27, 32 } })
        t.player.walk_to(at(21, 32)); t.ticks(2)
        drain_all("sigmund.page")
        t.expect("quest.stage.mill_fight", t.quest.expect_stage("mill_fight"))
        -- Away from the four of them and back, as the recorder came ([9865], [9992]): in a new copy
        -- the guards come first, and Sigmund waits to be hit
        walk("fight.away", { { 27, 32 }, { 34, 32 }, { 39, 32 } })
        t.exec("fight.ladder", t.player.click_loc, "dttd_ladder_up_out_of_mill_basement", 1)
        choose("fight.leave", "Don't worry, I'll be back!")
        drain_quiet("fight.left", 5)
        tr, tl = t.world.tile()
        t.check("fight.out", tr == "ok" and tl.x < 6400, "up the ladder: " .. tile_text())
        t.exec("fight.back", t.player.click_loc, "dttd_mill_trapdoor", 1)
        t.ticks(2)
        drain_all("fight.greeting")
        tr, tl = t.world.tile()
        t.check("fight.copy", tr == "ok" and tl.x > 6400, "in a new copy: " .. tile_text())
        bx, bz = tl.x - 40, tl.z - 32
        walk("fight.to", { { 34, 32 }, { 27, 32 }, { 22, 32 } })
        local forms = { "dttd_ham_guard_mill", "dttd_sigmund_ranged_vs_zanik", "dttd_sigmund_melee",
            "dttd_sigmund_ranged", "dttd_sigmund_magic" }
        local rounds = 0
        for _ = 1, 80 do
            local _, stage = t.var.varbit("varbit_dttd_main")
            if stage ~= 10 then break end
            rounds = rounds + 1
            for _, form in ipairs(forms) do
                if (t.npc.tiles(form, 20)) == "ok" then
                    t.player.attack(form)
                    break
                end
            end
            t.ticks(6)
        end
        t.check("fight.over", select(2, t.var.varbit("varbit_dttd_main")) == 11, "Sigmund beaten in " .. rounds .. " rounds")
        t.exec("fight.guards", t.var.await, "varbit_dttd_mill_guards_dead", 3, 2)
        drain_quiet("fight.pages", 4)

        -- [10286..10292] the drill
        t.exec("drill.goto", t.player.walk_to, at(17, 32))
        t.exec("drill.smash", t.player.click_loc, "dttd_drilling_machine", 1)
        t.ticks(6)
        drain_quiet("drill.pages", 2)
        t.expect("quest.stage.drill_smashed", t.quest.expect_stage("drill_smashed"))

        -- [10328..10424] south along the tunnel, and home
        walk("tunnel", { { 26, 32 }, { 33, 27 }, { 31, 17 }, { 37, 10 }, { 37, 2 }, { 42, 1 }, { 44, 0 } })
        mark = t.cutscene.mark()
        t.exec("tunnel.enter", t.player.click_loc, "dttd_tunnel_millside", 1)
        drain_quiet("finale.pages", 16)
        t.exec("finale.scene", t.cutscene.await, "finale", { since = mark, expect = {
            { op = "moveto", height = 550 }, { op = "lookat", height = 200 }, { op = "lookat", height = 200 },
            { op = "reset" } } })
        t.expect("quest.stage.complete", t.quest.expect_stage("complete"))
    end,
}
