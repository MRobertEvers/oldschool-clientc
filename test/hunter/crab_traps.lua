-- crab_traps: Pandemonium crab trap 2 built, baited, caught, emptied and
-- re-baited, against RSProx index 4695 / 4697 (rev 243;
-- docs/rsprox-analysis/skilling/skilling_2026-11-30.md "Crab traps"):
--   build  state 0 -> 1, no line, +30 Construction (4695 [245..250]);
--   bait   "You add some bait to the hinged-lid trap.", state 2 on B;
--   catch  the crab's hunting_crab_trap_success (12544) at B+16, state 3 and
--          "One of your crab traps has been triggered." at B+20 (31 of 31);
--   empty  "You empty the crab trap.", a red crab, state 1; three ticks on
--          "You setup the crab trap and add some bait to it.", state 2.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/hunter/crab_traps.lua --bots 1 \
--       --name crab --ticks 600 --session /tmp/crab --fixture test/raids/fixtures/fresh_lumbridge.ini

local VARBIT = "varb18388_crab_trap_pandemonium_2"
local SEQ_CRAB = 12544

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function tick(t)
    local _, n = t.tick()
    return n
end

local function state(t)
    local _, v = t.var.varbit(VARBIT)
    return v
end

-- Sample once per server tick until the trap reads `want`; the tick it did.
local function await_state(t, want, n)
    for _ = 1, n do
        if state(t) == want then return tick(t) end
        t.ticks(1)
    end
    return nil
end

local function npc_anim_tick(t, seq, from)
    local _, rows = t.ticklog.rows({ kind = "npc_anim" })
    for _, r in ipairs(rows or {}) do
        if r.seq == seq and r.tick >= from then return r.tick end
    end
    return nil
end

return {
    id = "crab_traps",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel hunter 26",
        "::setlevel construction 10",
        "::setlevel hitpoints 99",
        "::goto 3036 2975 0",
        "::give hammer 1",
        "::give poh_saw 1",
        "::give bucket_empty 1",
        "::give woodplank 1",
        "::give nails_mithril 10",
        "::give brut_fish_cuts 20",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()
        local trap = t.player.by_symbol("loc", "crab_trap_pandemonium_2")

        t.ticklog.mark("build")
        t.check("build.start", state(t) == 0, "state " .. tostring(state(t)))
        local okr, det = t.player.click_loc("crab_trap_pandemonium_2", 1)
        t.note("build click: " .. tostring(okr) .. " " .. tostring(det))
        local built = await_state(t, 1, 10)
        local _, ring = t.msg.last(6)
        local seen = {}
        for _, m in ipairs(ring or {}) do seen[#seen + 1] = m.text end
        t.check("build.state", built ~= nil, "built at " .. tostring(built) .. "; lines: " .. table.concat(seen, " | "))
        t.check("build.used", count(t, "woodplank") == 0 and count(t, "bucket_empty") == 0 and count(t, "nails_mithril") == 8,
            "plank " .. count(t, "woodplank") .. ", bucket " .. count(t, "bucket_empty") .. ", nails " .. count(t, "nails_mithril"))

        t.ticklog.mark("bait")
        t.ticks(1)
        t.drive.op(trap, 1)
        local b = await_state(t, 2, 6)
        t.check("bait.state", b ~= nil, "baited at " .. tostring(b))
        t.check("bait.line", t.msg.expect("You add some bait to the hinged-lid trap."))
        t.check("bait.used", count(t, "brut_fish_cuts") == 19, "offcuts " .. count(t, "brut_fish_cuts"))

        t.drive.op(trap, 1)
        t.ticks(2)
        t.check("bait.cant", t.msg.expect("You can't remove the bait right now."))

        local c = await_state(t, 3, 30)
        local seq = npc_anim_tick(t, SEQ_CRAB, b or 0)
        t.check("catch.b20", b ~= nil and c == b + 20, "baited " .. tostring(b) .. ", triggered " .. tostring(c) .. " (recorded B+20)")
        t.check("catch.crab_seq", b ~= nil and seq == b + 16, "crab seq at " .. tostring(seq) .. " (recorded B+16)")
        t.check("catch.line", t.msg.expect("One of your crab traps has been triggered."))

        t.ticklog.mark("empty")
        t.drive.op(trap, 1)
        local e = await_state(t, 1, 6)
        t.check("empty.state", e ~= nil, "emptied at " .. tostring(e))
        t.check("empty.line", t.msg.expect("You empty the crab trap."))
        t.check("empty.crab", count(t, "red_crab") == 1, "red crabs " .. count(t, "red_crab"))
        local r = await_state(t, 2, 8)
        t.check("rebait.e3", e ~= nil and r == e + 3, "emptied " .. tostring(e) .. ", re-baited " .. tostring(r) .. " (recorded +3)")
        t.check("rebait.line", t.msg.expect("You setup the crab trap and add some bait to it."))
        t.ticklog.mark("end")
    end,
}
