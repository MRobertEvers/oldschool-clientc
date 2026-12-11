-- "Esc closes the current interface" (varbit 4681) is on by default, as every
-- Jagex login burst has it (907 of 907 cached RSProx transcripts send 1).
--
-- OSRS-Content settings_side.rs2: ~settings_keybinding_defaults gives a new
-- account the setting with its keys, and ~settings_esc_close_default gives a
-- save from before the default (it holds 0 only because nothing wrote it) the
-- setting ONCE, marked by %varp_torirs_keybinding_esc_default; the player's own
-- later 0 -- the All Settings toggle's write, which `::setting 4681 0` makes
-- through the same door (ToriRSServer_SettingsVarWrite) -- is kept.
-- Server-side only: runs under scriptrun and on the live client alike.
--
--     torirsserver --scriptrun test/quests/esc_close_default.lua ...
return {
    id = "esc_close_default",
    fixture = "fresh_lumbridge.ini",
    max_frames = 30000,
    setup = {},

    run = function(t)
        t.ticks(3)
        local function setting()
            local _, value = t.var.varbit("varbit_keybinding_esc_to_close")
            return value
        end

        local fresh = setting()
        t.check("fresh_account_on", fresh == 1 and "ok" or "hollow",
            "varbit 4681 on a fresh account: " .. tostring(fresh))

        -- A save from before the default: no marker, the setting 0.
        t.cheat("::setvar varp_torirs_keybinding_esc_default 0")
        t.cheat("::setting 4681 0")
        t.ticks(2)
        local before = setting()
        local relogged, relog_detail = t.session.relog()
        t.check("relog_1", relogged, tostring(relog_detail))
        t.ticks(2)
        local given = setting()
        t.check("old_save_given_once", (before == 0 and given == 1) and "ok" or "hollow",
            "an unmarked save with 4681 " .. tostring(before) .. " logs in with " .. tostring(given))

        -- The player turns it off; the marker keeps the login from undoing that.
        t.cheat("::setting 4681 0")
        t.ticks(2)
        local relogged2, relog_detail2 = t.session.relog()
        t.check("relog_2", relogged2, tostring(relog_detail2))
        t.ticks(2)
        local kept = setting()
        t.check("player_off_kept", kept == 0 and "ok" or "hollow",
            "the player's own 0, then a relog: " .. tostring(kept))
    end,
}
