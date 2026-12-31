-- Desert Treasure I: a save from before the rebuild (each diamond's progress in a private varp) is
-- carried over to the quest's own varbits. dt_migrate.rs2 runs it on login; ::dtmigrate runs the
-- same proc here.
--
--     python3 tools/quest_gate/run.py --script test/quests/_dt_migrate.lua --name dt_migrate --fixture fresh_lumbridge.ini
return {
    id = "dt_migrate",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },
    run = function(t)
        local function var(name) return select(2, t.var.server(name)) end
        local function set(name, v) t.cheat("::setvar " .. name .. " " .. v, false) end
        local function expect(step, want)
            t.ticks(2)
            local bad = {}
            for name, v in pairs(want) do
                if var(name) ~= v then bad[#bad + 1] = name .. " = " .. tostring(var(name)) .. " (want " .. v .. ")" end
            end
            t.check(step, #bad == 0, #bad == 0 and "every variable carried over" or table.concat(bad, "; "))
        end
        -- Mid-hunt: Fareed dead, Dessous dead (diamond not yet collected), the ring in hand, agreed to help the troll child.
        set("varbit_deserttreasure", 10)
        set("varp_torirs_dt_smoke_stage", 100)
        set("varp_torirs_dt_blood_stage", 3)
        set("varp_torirs_dt_shadow_stage", 3)
        set("varp_torirs_dt_ice_stage", 2)
        t.cheat("::dtmigrate", false)
        expect("midHunt", {
            varbit_deserttreasure = 11, varbit_fd_firechest = 1, varbit_fd_killed_firewarrior = 1, varbit_fd_firewargate = 1,
            varbit_fdvw_cutscene = 1, varbit_fdvw_subquest = 3, varbit_fd_shadowwarrior_quest = 3, varbit_fd_banditchest_disarmed = 1,
            varbit_fd_icewarrior_subquest = 2, varbit_fd_trollchild_intro = 1, varbit_fd_icewarrior_dead = 0,
            varp_torirs_dt_smoke_stage = 0, varp_torirs_dt_blood_stage = 0, varp_torirs_dt_shadow_stage = 0, varp_torirs_dt_ice_stage = 0,
        })
        -- A second run changes nothing (the old varps are empty), and never lowers what is there.
        set("varbit_fdvw_subquest", 4)
        t.cheat("::dtmigrate", false)
        expect("again", { varbit_fdvw_subquest = 4, varbit_deserttreasure = 11, varbit_fd_shadowwarrior_quest = 3 })
        -- Everything done under the old variables.
        set("varp_torirs_dt_smoke_stage", 100)
        set("varp_torirs_dt_blood_stage", 100)
        set("varp_torirs_dt_shadow_stage", 100)
        set("varp_torirs_dt_ice_stage", 100)
        t.cheat("::dtmigrate", false)
        expect("allFour", {
            varbit_fdvw_subquest = 4, varbit_fd_shadowwarrior_quest = 5, varbit_fd_shadowwar_intro = 1, varbit_fd_icewarrior_subquest = 5,
            varbit_fd_icewarrior_dead = 1, varbit_fd_icewarrior_mumfree = 1, varbit_fd_icewarrior_dadfree = 1, varbit_fd_killed_firewarrior = 1,
        })
        t.finish(0)
    end,
}
