-- A member who leaves the Chambers of Xeric takes nothing from the raiders still inside
-- (cox.rs2 ~cox_free_instance: the last one out frees the raid). Two raiders by Tekton: one
-- leaves by ::cox_leave, a second time by a teleport; Tekton and the map stay the leader's.
--
--   python3 tools/quest_gate/run.py --script test/raids/cox_leave_party.lua --name cox_leave_party --party 2
return {
    id = "cox_leave_party",
    fixture = "fresh_lumbridge.ini",
    party = 2,
    max_frames = 60000,
    setup = { "::clearinv", "::setlevel hitpoints 99" },

    run = function(t)
        local leader = t.party.role() == 1
        local function barrier(name)
            t.exec("barrier." .. name, t.party.barrier, name, 300)
        end
        local function inside(name)
            local r, tile = t.world.tile()
            t.check(name .. ".inside", r == "ok" and tile.x > 6000, "at " .. tostring(tile and tile.x) .. "," .. tostring(tile and tile.z))
            t.expect(name .. ".tekton", t.npc.await_present("raids_tekton_waiting", 40, 5))
            t.expect(name .. ".active", t.var.await_server("varp_torirs_cox_active", 1, 2))
        end

        if leader then
            t.cheat("::coxtest 0 0", false)
            t.ticks(6)
            inside("built")
        end
        barrier("built")
        for _, way in ipairs({ "::cox_leave", "::goto 3222 3218 0" }) do
            local name = way == "::cox_leave" and "leave" or "teleport"
            if not leader then
                t.cheat("::coxtestjoin", false)
                t.ticks(4)
                t.expect(name .. ".joined", t.ui.await_open("raids_overlay", 10))
                local r, tile = t.world.tile()
                t.check(name .. ".joined_inside", r == "ok" and tile.x > 6000, "at " .. tostring(tile and tile.x))
            end
            barrier(name .. ".in")
            if not leader then
                t.cheat(way, false)
                t.ticks(3)
                t.expect(name .. ".panel_gone", t.ui.await_close("raids_overlay", 5))
            end
            barrier(name .. ".out")
            if leader then
                t.ticks(4)
                inside(name .. ".leader")
            end
        end
        barrier("end")
        t.finish(0)
    end,
}
