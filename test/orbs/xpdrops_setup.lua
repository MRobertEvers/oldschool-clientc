-- The XP drops Configure panel (interface 137, the orb's Setup op) keeps what
-- the player picked across a relog.
--
-- Clientscript 1036 writes the picked row into the client's copy of the varbit
-- and sends nothing itself; it is not an All Settings apply hub, so the
-- client's settings mirror (TORIRS_CONTROL_SETTINGS_VAR) does not carry it
-- either. The server hears the choice only as the row's IF_BUTTON1
-- (xpdrops_setup:<list>_options, sub = row + 1), which
-- interface_chrome/scripts/xpdrops_setup.rs2 arms on open and applies. Before
-- that, nothing reached the server: the logout save kept the defaults and the
-- next login's varp burst put them back.
--
-- Scriptrun runs no clientscripts, so it sends the rows' IF_BUTTON1 directly,
-- which is what the client sends after 1036 runs.
return {
    id = "xpdrops_setup",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},

    run = function(t)
        t.ticks(3)
        local function varbit(name)
            local _, value = t.var.varbit(name)
            return value
        end

        local SIZE = "varb4693_xpdrops_size"
        local COLOUR = "varb4695_xpdrops_colour"
        local COUNTER = "varb4697_xpdrops_counter_type"
        local FAKES = "varb8120_xpdrops_fakesoff"
        -- One row of each kind: an enum list's middle row, its last row, a
        -- skill list's "Most recent" (sub 32 = value 31), a one-bit list.
        local picks = {
            { list = "xpdrops_setup:size_options", sub = 3, var = SIZE, want = 2 },
            { list = "xpdrops_setup:colour_options", sub = 8, var = COLOUR, want = 7 },
            { list = "xpdrops_setup:counter_options", sub = 32, var = COUNTER, want = 31 },
            { list = "xpdrops_setup:fakes_options", sub = 2, var = FAKES, want = 1 },
        }

        for _, p in ipairs(picks) do
            t.check("default." .. p.var, varbit(p.var) == 0 and "ok" or "set",
                p.var .. " on a fresh account = " .. tostring(varbit(p.var)))
        end

        local orb_r, orb = t.ui.widget("orbs:xp_drops")
        t.expect("orb", orb_r, tostring(orb))
        t.expect("setup.op", t.ui.invoke(orb, 2))
        t.expect("setup.open", t.ui.await_open("xpdrops_setup"))

        for _, p in ipairs(picks) do
            local wr, row = t.ui.widget(p.list, p.sub)
            t.expect("row." .. p.var, wr, p.list .. "[" .. p.sub .. "]")
            if wr == "ok" then
                t.expect("pick." .. p.var, t.ui.invoke(row, 1))
            end
            t.ticks(1)
        end
        t.ticks(2)
        for _, p in ipairs(picks) do
            local v = varbit(p.var)
            t.check("applied." .. p.var, v == p.want and "ok" or "hollow",
                string.format("%s = %s (want %d)", p.var, tostring(v), p.want))
        end

        -- A sub-id the list never built changes nothing.
        local _, stray = t.ui.widget("xpdrops_setup:size_options", 30)
        t.ui.invoke(stray, 1)
        t.ticks(2)
        t.check("stray_row_ignored", varbit(SIZE) == 2 and "ok" or "hollow",
            "size after a click on sub 30 = " .. tostring(varbit(SIZE)))

        t.ui.close_modal()
        local relogged, detail = t.session.relog()
        t.check("relog", relogged, tostring(detail))
        t.ticks(3)
        for _, p in ipairs(picks) do
            local v = varbit(p.var)
            t.check("saved." .. p.var, v == p.want and "ok" or "hollow",
                string.format("after relog %s = %s (want %d)", p.var, tostring(v), p.want))
        end
    end,
}
