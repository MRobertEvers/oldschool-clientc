-- minimise_minimap: the world map orb's "Minimise Minimap" / "Restore Minimap"
-- (op 4), and the map opened from the minimised orb, as RSProx index 4737
-- (rev 243, 2026-12-03) ran them:
--   [10] orbs:worldmap op 4        -> minimap_toggle 1, orbs_nomap (895) in the
--                                     orbs slot, MINIMAP_TOGGLE 5
--   [14] orbs_nomap:worldmap op 3  -> Fullscreen: root toplevel_display, map
--   [17] worldmap:close            -> back to the frame, orbs_nomap remounted
--   [21] op 3 again, [22] close
--   [25] orbs_nomap:worldmap op 2  -> Floating: the map in the frame's floater
--   [27] worldmap:close
-- and restore from index 1185 [57] (rev 238): orbs_nomap:worldmap op 4 ->
-- minimap_toggle 0, orbs (160), MINIMAP_TOGGLE 0.
-- Between them the run orb is pressed on orbs_nomap: its buttons are the
-- same orbs and must answer.
--
--   torirsserver --scriptrun test/orbs/minimise_minimap.lua
-- (TORIRS_SCRIPTRUN_WIRELOG=<file> for the packets, diffed against 4737 with
-- tools/rsprox/wirelog_tells.py.)
local function varbit(t, name)
    local _, v = t.var.varbit(name)
    return v
end

local function server(t, name)
    local _, v = t.var.server(name)
    return v
end

local function press(t, sym, op)
    local wr, w = t.ui.widget(sym)
    local pr, pd = t.ui.invoke(w, op)
    return wr == "ok" and pr == "ok", tostring(sym) .. " op " .. tostring(op) .. ": widget " .. tostring(wr)
        .. ", invoke " .. tostring(pr) .. " " .. tostring(pd)
end

local function map_round(t, name, op)
    local ok, d = press(t, "orbs_nomap:worldmap", op)
    t.expect(name .. ".press", ok and "ok" or "fail", d)
    t.expect(name .. ".map_open", t.ui.await_open("worldmap", 3))
    if op == 3 then
        t.expect(name .. ".fullscreen_root", t.ui.await_open("toplevel_display", 1))
    end
    t.expect(name .. ".orbs_nomap_kept", t.ui.await_open("orbs_nomap", 1))
    t.ticks(2)
    t.shot(name .. "_map")
    ok, d = press(t, "worldmap:close", 1)
    t.expect(name .. ".close_press", ok and "ok" or "fail", d)
    t.expect(name .. ".map_closed", t.ui.await_close("worldmap", 3))
    t.expect(name .. ".orbs_nomap_back", t.ui.await_open("orbs_nomap", 2))
    t.ticks(1)
    t.shot(name .. "_closed")
    t.check(name .. ".still_minimised", varbit(t, "varb12986_minimap_toggle") == 1,
        "minimap_toggle " .. tostring(varbit(t, "varb12986_minimap_toggle")))
    t.ticks(2)
end

return {
    id = "minimise_minimap",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},
    run = function(t)
        t.ticklog.start()
        t.expect("orbs.open", t.ui.await_open("orbs", 5))
        t.ticks(3)
        t.shot("shown")
        t.check("start.shown", varbit(t, "varb12986_minimap_toggle") == 0,
            "minimap_toggle " .. tostring(varbit(t, "varb12986_minimap_toggle")))

        local ok, d = press(t, "orbs:worldmap", 4)
        t.expect("minimise.press", ok and "ok" or "fail", d)
        t.expect("minimise.orbs_nomap", t.ui.await_open("orbs_nomap", 2))
        t.expect("minimise.orbs_gone", t.ui.await_close("orbs", 1))
        t.check("minimise.varbit", varbit(t, "varb12986_minimap_toggle") == 1,
            "minimap_toggle " .. tostring(varbit(t, "varb12986_minimap_toggle")))
        t.ticks(3)
        t.shot("minimised")

        map_round(t, "fullscreen1", 3)
        map_round(t, "fullscreen2", 3)
        map_round(t, "floating", 2)

        local run = server(t, "varp173_option_run")
        ok, d = press(t, "orbs_nomap:runbutton", 1)
        t.ticks(2)
        t.check("nomap.run_orb", ok and server(t, "varp173_option_run") == 1 - run,
            d .. "; option_run " .. tostring(run) .. " -> " .. tostring(server(t, "varp173_option_run")))

        ok, d = press(t, "orbs_nomap:worldmap", 4)
        t.expect("restore.press", ok and "ok" or "fail", d)
        t.expect("restore.orbs", t.ui.await_open("orbs", 2))
        t.expect("restore.orbs_nomap_gone", t.ui.await_close("orbs_nomap", 1))
        t.check("restore.varbit", varbit(t, "varb12986_minimap_toggle") == 0,
            "minimap_toggle " .. tostring(varbit(t, "varb12986_minimap_toggle")))
        t.ticks(3)
        t.shot("restored")
    end,
}
