-- The storage unit's two stores: the "Shared" button of the private one opens
-- the shared one, and "Private" goes back.
--
-- A button's script has no active loc. The tier was read from the unit's own
-- tile there, so the press ended the script and nothing opened.
--
-- The unit on Mount Quidamortem opens the private store; the tier is stated, as
-- a unit built in the raid states it.
--
--     torirsserver --scriptrun test/raids/cox_storage_switch.lua --fixture fresh_lumbridge.ini
return {
    id = "cox_storage_switch",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = { "::maxstats", "::tele 0_19_55_18_50" },

    run = function(t)
        t.ticks(3)
        t.player.click_loc("raids_storage_lobby", 2)
        t.check("private.open", t.ui.await_open("raids_storage_private", 20), "the unit on the summit")
        t.cheat("::setvar varp_torirs_cox_storage_tier 1")
        t.ticks(1)
        local _, shared = t.ui.widget("raids_storage_private:shared")
        t.check("shared.press", t.ui.invoke(shared, 1), "raids_storage_private:shared")
        t.check("shared.open", t.ui.await_open("raids_storage_shared", 6), "the shared store")
        local _, private = t.ui.widget("raids_storage_shared:private")
        t.check("private.press", t.ui.invoke(private, 1), "raids_storage_shared:private")
        t.check("private.again", t.ui.await_open("raids_storage_private", 6), "the private store")
    end,
}
