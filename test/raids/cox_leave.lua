-- Leaving the Chambers of Xeric takes the points panel down, by every way out: the raid's
-- own steps, and a teleport, which runs none of the raid's scripts (cox.rs2
-- [softtimer,cox_left_watch]). RSProx index 4284 [1208]: the numbers go to 0 as he leaves.
--
--   python3 tools/quest_gate/run.py --script test/raids/cox_leave.lua --name cox_leave
return {
    id = "cox_leave",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = { "::clearinv" },

    run = function(t)
        local function enter(name)
            t.cheat("::coxseed 7", false)
            t.ticks(4)
            t.expect(name .. ".panel", t.ui.await_open("raids_overlay", 10))
            t.expect(name .. ".active", t.var.await_server("varp_torirs_cox_active", 1, 5))
        end
        local function out(name)
            t.expect(name .. ".panel_gone", t.ui.await_close("raids_overlay", 5))
            t.expect(name .. ".session_gone", t.var.await_server("varp_torirs_cox_active", 0, 5))
            for _, v in ipairs({ "varp_raids_playerscore", "varbit_raids_client_partyscore", "varbit_raids_timer" }) do
                local r, n = t.var.server(v)
                t.check(name .. "." .. v, r == "ok" and n == 0, v .. " = " .. tostring(n))
            end
        end

        enter("steps")
        t.ticks(3)
        t.exec("steps.climb", t.player.click_loc, "raids_exit_steps_multi", 1)
        t.exec("steps.leave", t.chat.choose, "Leave the Chambers.")
        t.ticks(2)
        out("steps")

        enter("teleport")
        t.ticks(5)
        local r, still = t.var.server("varp_torirs_cox_active")
        t.check("teleport.stays_inside", r == "ok" and still == 1, "the watch leaves a raider alone")
        t.cheat("::goto 3222 3218 0", false)
        t.ticks(2)
        out("teleport")
        t.shot("teleport.lumbridge")

        enter("cheat")
        t.cheat("::cox_leave", false)
        t.ticks(2)
        out("cheat")
        t.finish(0)
    end,
}
