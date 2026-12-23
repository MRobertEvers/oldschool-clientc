-- Death to the Dorgeshuun, the parts test/quests/deathtothedorgeshuun.lua does not pass through:
-- Zanik with Lumbridge's people, the goblins, the cellar hole and the stairs after the player,
-- and the four recorded ways to be caught in the store rooms. RSProx index 4523 (rev 242);
-- docs/rsprox-analysis/quests/death_to_the_dorgeshuun.md.
return {
    id = "deathtothedorgeshuun",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::complete quest_losttribe", "::setlevel agility 23", "::setlevel thieving 23",
        -- too strong for the goblins east of the river to start on
        "::setlevel attack 50", "::setlevel strength 50", "::setlevel defence 50", "::setlevel hitpoints 50" },
    run = function(t)
        local r, d, tl, bx, bz
        t.ticklog.start()
        t.ticks(3)

        -- Clicks a scene's pages through until none has come up for $q ticks.
        local function quiet(tag, q)
            local waited = 0
            r, d = "ok", "none"
            while waited <= q do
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
        local function zanik_near(tag, form, n)
            local zr, zd = t.npc.tiles(form, n)
            t.check(tag, zr == "ok", tostring(zd))
        end

        -- ---- the tour ----------------------------------------------------------------
        t.cheat("::dttdstage 3"); t.ticks(8)
        quiet("sun", 6)
        t.exec("sun.seen", t.var.await, "varbit_dttd_tour_sun", 1, 2)
        local function talk(tag, x, z, level, sym)
            t.player.goto_tile(x, z, level); t.ticks(6)
            t.exec(tag .. ".talk", t.player.talk_to, sym, 1)
            quiet(tag .. ".pages", 1)
        end
        -- she comes up beside the player for each ([3513], [3566], [5269], [3921]) and bows
        talk("cook", 3209, 3213, 0, "cook"); zanik_near("cook.zanik", "dttd_zanik_follower", 2)
        t.chat.choose(4); quiet("cook.end", 1)
        talk("man", 3222, 3218, 0, "man3"); zanik_near("man.zanik", "dttd_zanik_follower", 2)
        t.exec("man.citizens", t.var.await, "varbit_dttd_tour_citizens", 1, 2)
        talk("duke", 3208, 3219, 1, "duke_of_lumbridge"); zanik_near("duke.zanik", "dttd_zanik_follower", 2)
        t.exec("duke.met", t.var.await, "varbit_dttd_tour_duke", 1, 2)
        t.chat.choose("Have you heard of any HAM activity lately?"); quiet("duke.end", 1)
        talk("donie", 3222, 3262, 0, "lumbridge_guide2_woman"); zanik_near("donie.zanik", "dttd_zanik_follower", 2)
        -- the goblins, after the shop ([4058..4092])
        t.cheat("::setvar varbit_dttd_tour_shop 1"); t.ticks(1)
        t.player.goto_tile(3248, 3234, 0); t.ticks(8)
        -- a goblin wanders off or is fought: up to one, and the talk, until it is hers with him
        for _ = 1, 6 do
            for i = 1, 7 do
                local gr, gd, rows = t.npc.tiles("goblin_unarmed_melee_" .. i, 25)
                if gr == "ok" and rows and rows[1] then
                    t.player.goto_tile(rows[1].x + 1, rows[1].z, 0)
                    break
                end
            end
            t.ticks(2)
            t.player.talk_to("dttd_zanik_follower", 1)
            quiet("goblins.pages", 1)
            if select(2, t.var.varbit("varbit_dttd_tour_goblins")) == 1 then break end
            if d == "options" then t.chat.choose("Follow me!"); quiet("goblins.again", 1) end
        end
        t.exec("goblins.met", t.var.await, "varbit_dttd_tour_goblins", 1, 2)

        -- the hole in the cellar: she comes through after ([5064..5067])
        t.player.goto_tile(3216, 9618, 0); t.ticks(8)
        t.player.walk_to(3218, 9618); t.ticks(3)
        t.exec("hole.squeeze", t.player.click_loc, "lost_tribe_cellar_wall", 1)
        t.ticks(8)
        r, tl = t.world.tile()
        t.check("hole.through", tl.x == 3221 and tl.z == 9618, tl.x .. "," .. tl.z)
        zanik_near("hole.zanik", "dttd_zanik_follower", 1)
        -- the stairs: on the floor above a tick later ([3459..3460])
        t.player.goto_tile(3206, 3210, 0); t.ticks(6)
        t.exec("stairs.up", t.player.click_loc, "spiralstairsbottom_3", 1)
        t.ticks(4)
        zanik_near("stairs.zanik", "dttd_zanik_follower", 2)

        -- ---- caught ------------------------------------------------------------------
        local function to(x, z) t.player.walk_to(bx + x, bz + z) end
        local function enter(tag)
            t.cheat("::dttdstage 5"); t.ticks(2)
            t.player.goto_tile(3166, 9623, 0); t.ticks(3)
            t.player.click_loc("dttd_ham_trapdoor", 2); t.ticks(4)
            t.player.click_loc("dttd_ham_trapdoor", 1); t.ticks(5)
            r, tl = t.world.tile()
            t.check(tag .. ".copy", tl.x > 6400, tl.x .. "," .. tl.z)
            bx, bz = tl.x - 9, tl.z - 1
        end
        local function guard1(tag)
            to(13, 4); quiet(tag .. ".warned", 2)
            to(9, 5); quiet(tag .. ".shot", 8)
        end
        -- The cell, and let out by Zanik onto the tile outside its door ([6352..6369]).
        local function out_of_cell(tag)
            r, tl = t.world.tile()
            t.check(tag .. ".let_out", tl.x == 3182 and tl.z == 9611, tl.x .. "," .. tl.z)
            t.exec(tag .. ".trapdoor", t.var.await, "varbit_dttd_ham_trapdoor_state", 1, 2)
            t.ticks(5)
        end

        -- guard 2 looks round ([6351])
        enter("seen2"); guard1("seen2")
        to(6, 5); quiet("seen2.caught", 9); out_of_cell("seen2")

        -- guard 5 with her following ([6833]); the others cleared by their varbits
        enter("seen5")
        t.cheat("::setvar varbit_dttd_guard_1_warned 1")
        for i = 1, 4 do t.cheat("::setvar varbit_dttd_guard_" .. i .. "_dead 1") end
        t.ticks(2)
        t.player.goto_tile(bx + 6, bz + 13, 0); t.ticks(4)
        to(6, 16); t.ticks(3)
        to(6, 17); quiet("seen5.caught", 9); out_of_cell("seen5")

        -- "Now!" with guard 3 walking west ([7091]); then guard 4 with her following ([6939])
        for _, west in ipairs({ true, false }) do
            local tag = west and "seen3" or "seen4"
            enter(tag); guard1(tag)
            local function guard3()
                local gr, gd, rows = t.npc.tiles("dttd_ham_guard_3", 20)
                return rows and rows[1] and rows[1].x - bx
            end
            local function await_guard3(ok)
                local last = nil
                for _ = 1, 60 do
                    local g = guard3()
                    if g and last and ok(g, last) then return true end
                    last = g
                    t.ticks(1)
                end
                return false
            end
            t.player.click_loc("dttd_cave_walls_cracked", 1, { at = { bx + 9, bz + 6, 0 } }); t.ticks(1)
            to(9, 10)
            t.check(tag .. ".gap", await_guard3(function(g, last) return g > last and g >= 10 end), "guard 3 is past the crack")
            t.player.click_loc("dttd_cave_walls_cracked", 1, { at = { bx + 9, bz + 10, 0 } }); t.ticks(1)
            to(6, 9)
            t.exec(tag .. ".guard2", t.player.talk_to, "dttd_ham_guard_2", 1)
            t.ticks(9); quiet(tag .. ".menu", 2)
            t.check(tag .. ".back", await_guard3(function(g, last)
                if west then return g < last and g <= 10 end
                return g > last and g <= 12
            end), "guard 3 is walking " .. (west and "west" or "east"))
            t.exec(tag .. ".now", t.chat.choose, "Now!")
            quiet(tag .. ".after", 9)
            if not west then
                t.exec(tag .. ".guard3", t.var.await, "varbit_dttd_guard_3_dead", 1, 2)
                to(9, 11); to(16, 11); to(17, 12); quiet(tag .. ".caught", 12)
            end
            out_of_cell(tag)
        end
    end,
}
