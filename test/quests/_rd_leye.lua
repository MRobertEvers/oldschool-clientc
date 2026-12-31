-- Recruitment Drive, room 3: Sir Leye, each way the fight can end.
-- Content: OSRS-Content/osrs-content/scripts/quests/quest_recruitmentdrive/osrs243/
-- recruitmentdrive_kuam.rs2. Analysis: docs/rsprox-analysis/quests/recruitment_drive.md,
-- "Sir Leye". No recording holds the fight: the rules are the OSRS wiki's (any weapon hurts him,
-- a bladed one wielded as he dies fails the room, the warhammer or bare hands pass it).
-- ::rdroom 3 puts the player in the room as Sir Tiffy does, with every room uncleared.
return {
    id = "rd_leye",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel attack 41", -- the recorder's Attack and Strength (index 4414 [0])
        "::setlevel strength 30",
        "::setlevel defence 25",
        "::setlevel hitpoints 25",
    },

    run = function(t)
        t.ticklog.start()
        local LEYE = "rd_combat_npc_room_3"
        local function var(name)
            local r, v = t.var.server(name)
            return r == "ok" and v or -1
        end
        local function at(x, z)
            local r, tt = t.world.tile()
            return r == "ok" and type(tt) == "table" and tt.x == x and tt.z == z
        end
        local function carried(item)
            local _, n = t.inv.count(item)
            return n
        end
        local function enter(name)
            t.cheat("::setlevel hitpoints 25", false)
            t.ticks(1)
            t.cheat("::rdroom 3", false)
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = "Sir Kuam's greeting" }, 10)
            t.exec(name .. ".greeting", t.chat.play, { "npc:you're finally here.", "npc:If you are having problems" })
            t.ticks(2)
            local r = t.npc.nearest(LEYE, 12)
            t.check(name .. ".leye_spawned", r == "ok", "Sir Leye after the second page -> " .. tostring(r))
        end
        local function fight(name, weapon)
            t.ticklog.mark("leg." .. name)
            enter(name)
            if weapon then
                t.exec(name .. ".take", t.player.click_obj, weapon, 3)
                t.await({ level = function() return (carried(weapon) or 0) > 0 end, note = weapon .. " in the pack" }, 10)
                t.exec(name .. ".wield", t.player.equip, weapon)
            end
            t.exec(name .. ".attack", t.player.attack, LEYE, 2, 20)
            t.exec(name .. ".leye_dead", t.npc.await_dead_engaged, 400, 30)
        end
        local function to_park(name)
            t.await({ level = function() return at(2996, 3375) and t.chat.kind() ~= "none" end,
                note = "Sir Tiffy in Falador Park" }, 12)
            t.exec(name .. ".tiffy", t.chat.play, { "npc:Oh, jolly bad luck, what?", "npc:Well, never mind!" })
            t.ticks(2)
            t.check(name .. ".left", var("varbit_rd_room3_complete") == 0 and var("varbit_minimap_state") == 0,
                "room 3 " .. var("varbit_rd_room3_complete") .. ", minimap_state " .. var("varbit_minimap_state") .. " (want 0, 0)")
        end

        for _, blade in ipairs({ "steel_sword", "steel_claws", "steel_battleaxe" }) do
            fight(blade, blade)
            t.exec(blade .. ".fail", t.chat.play, { "npc:No... I am very sorry." })
            to_park(blade)
        end

        -- Leaving by the room's entrance portal gives the room up and the kit back.
        local function leave(name)
            t.exec(name .. ".portal", t.player.click_loc, "rd_portal_room3_entrance", 1)
            to_park(name .. ".portal")
        end

        fight("warhammer", "steel_warhammer")
        t.exec("warhammer.won", t.chat.play, { "npc:Excellent work, " })
        t.check("warhammer.passed", var("varbit_rd_room3_complete") == 1, "rd_room3_complete")
        leave("warhammer")

        -- Bare hands count as no blade.
        fight("unarmed", nil)
        t.exec("unarmed.won", t.chat.play, { "npc:Excellent work, " })
        t.check("unarmed.passed", var("varbit_rd_room3_complete") == 1, "rd_room3_complete")
        leave("unarmed")

        -- Dying to him: an ordinary death, and the grounds let go of the minimap.
        t.ticklog.mark("leg.death")
        enter("death")
        t.cheat("::setvar varbit_minimap_state 2", false)
        t.cheat("::setlevel hitpoints 1", false)
        t.await({ level = function()
            local r, tt = t.world.tile()
            return r == "ok" and tt.z < 4000
        end, note = "dead and up again" }, 120)
        t.ticks(6)
        t.check("death.minimap_back", var("varbit_minimap_state") == 0, "minimap_state " .. var("varbit_minimap_state") .. " (want 0)")

        -- Logging back in inside Sir Spishyus' room (index 4414 [5]): Play takes the minimap
        -- away again and he greets on the same click.
        t.ticklog.mark("leg.login")
        t.cheat("::clearinv", false)
        t.cheat("::setvar varbit_rd_room1_intro_chat 1", false)
        t.cheat("::rdroom 1", false)
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "Sir Spishyus" }, 10)
        t.chat.close()
        t.ticks(2)
        t.cheat("::welcome", false)
        local rr, rd = t.session.relog()
        t.check("login.relog", rr == "ok", tostring(rd))
        t.ticks(2)
        local pr, pd = t.session.welcome_play(0)
        t.check("login.play", pr == "ok", tostring(pd))
        if var("varbit_minimap_state") ~= 2 then
            -- scriptrun logs in with no welcome screen, so nothing pressed Play: the proc Play
            -- calls is run by name here. The press itself is only checked on a live client.
            t.note("no welcome screen: ~rd_welcome_play through ::rdplay")
            t.cheat("::rdplay", false)
            t.ticks(2)
        end
        t.ticks(2)
        t.check("login.minimap_off", var("varbit_minimap_state") == 2, "minimap_state " .. var("varbit_minimap_state") .. " (want 2)")
        t.exec("login.greeting", t.chat.play, { "npc:Ah, welcome ", "player:Listen, this is really annoying me." })
        t.finish(0)
    end,
}
