-- moss_lizard_catch: the lizard is caught as the trap springs, with no click on
-- the sprung trap. RSProx index 1677 (rev 226): the trap's varbit goes to 2 with
-- loc_anim pmoon_lizard_trap_trigger [2174], to 0 the next tick [2175], and the
-- lizard is the player's [2180]. The cache's pmoon_trap_activated has no op, so
-- a script that waited for a "Check" click left the lizard in the trap for good.
--
--   ./src/build_opt/torirsserver --scriptrun test/hunter/moss_lizard_catch.lua --bots 1 \
--       --name lizard0 --ticks 400 --session /tmp/lizard --fixture test/quests/fixtures/fresh_lumbridge.ini

local function count(t, obj) local _, n = t.inv.count(obj) return tonumber(n) or 0 end

return {
    id = "moss_lizard_catch",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel hunter 50",
        -- Past the quest's tail step (^pm_eya2): the catch is the rope and the lizard.
        "::setvar varbit_pmoon_quest 27",
        "::give rope 1",
    },
    run = function(t)
        t.exec("goto", t.player.goto_tile, 1382, 9682, 0)
        t.ticks(3)
        t.ticklog.start()
        t.ticklog.mark("trap")
        t.exec("rock", t.player.click_loc, "pmoon_lizard_rock", 1, { at = { 1381, 9680 } })
        t.ticks(5)
        local _, lines = t.msg.last(3)
        local said = {}
        for _, l in ipairs(type(lines) == "table" and lines or {}) do said[#said + 1] = tostring(type(l) == "table" and (l.text or l[1]) or l) end
        t.check("rope.used", count(t, "rope") == 0, "rope " .. count(t, "rope") .. "; said: " .. table.concat(said, " | "))
        t.ticklog.mark("rustle")
        t.exec("bush", t.player.click_loc, "pmoon_lizard_bush", 1, { at = { 1380, 9684 } })
        local caught = false
        for _ = 1, 12 do
            t.ticks(1)
            if count(t, "raw_lizard") == 1 then caught = true break end
        end
        t.check("caught", caught, "the lizard is in the pack without a click on the sprung trap")
        t.check("rope.back", count(t, "rope") == 1, "rope " .. count(t, "rope"))
        local _, s1 = t.var.varbit("varbit_pmoon_lizard_trap_set_1")
        local _, s2 = t.var.varbit("varbit_pmoon_lizard_trap_set_2")
        local _, s3 = t.var.varbit("varbit_pmoon_lizard_trap_set_3")
        t.check("trap.cleared", tonumber(s1) == 0 and tonumber(s2) == 0 and tonumber(s3) == 0,
            "trap varbits " .. tostring(s1) .. "/" .. tostring(s2) .. "/" .. tostring(s3))
        t.ticklog.mark("end")
    end,
}
