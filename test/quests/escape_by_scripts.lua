-- Escape closes what the interfaces' own key scripts close, and nothing else.
--
-- The rev-239 deob never closes a modal on a key: closeModal
-- (Statics.method9167: CLOSE_MODAL, every type 0 / 3 sub unmounted) runs after
-- a clientscript's if_close and for an IF1 close button, nowhere else. Escape
-- reaches the interfaces as a key event and the cache scripts decide, gated on
-- the player's "Esc closes the current interface" (varbit 4681):
-- toplevel_keypress (2068) on the layout, torirs_esc_close_sub (8183) and the
-- framed close button's torirs_esc_triggerop (8184, if_triggerop) on a
-- steelborder interface. The client used to turn every Escape into an engine
-- close, which unmounted the welcome screen (toplevel_display:displaymodal,
-- type modal, as Jagex opens it) and left the session black with no Play
-- (DEFECTS CLIENT-WELCOME-ESCAPE-BLACK-SESSION;
-- logs/taskq/world_cpu_copy/BLACK_NOTES.md section 9).
--
-- The welcome screen is reached through the real login: `::welcome` makes this
-- account's next login show it (a content test's logins skip it), then a
-- relog. Its readers are `ui.shown` and server ticks; one row proves an
-- await's deadline ends there too (frames stand in for world cycles once none
-- has run for a second, torirs_plugin_drive.c DriveAwait.idle_frames).
--
--     python3 tools/quest_gate/run.py --script test/quests/escape_by_scripts.lua --name escape_by_scripts
return {
    id = "escape_by_scripts",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {},

    run = function(t)
        t.ticks(3)
        local function esc_setting()
            local _, value = t.var.varbit("varb4681_keybinding_esc_to_close")
            return value
        end

        -- 0. A fresh account has "Esc closes the current interface" on, as every
        -- Jagex login burst has it (~settings_keybinding_defaults).
        local fresh = esc_setting()
        t.check("setting.fresh_account_on", fresh == 1 and "ok" or "hollow",
            "varbit 4681 on a fresh account: " .. tostring(fresh))

        local function welcome_up()
            local result, shown = t.ui.shown("welcome_screen:play")
            return result == "ok" and shown == true
        end

        -- 1. The welcome screen stays up under Escape; its Play still works.
        t.cheat("::welcome")
        local relogged, relog_detail = t.session.relog()
        t.check("welcome.relog", relogged, tostring(relog_detail))
        t.ticks(2)
        t.check("welcome.up", welcome_up() and "ok" or "hollow",
            "welcome_screen:play shown after the relog")
        -- An await's deadline still ends with no world running (it used to
        -- count world cycles only, and none run under toplevel_display).
        local waited = t.ui.await_close("welcome_screen", 1)
        t.check("welcome.await_deadline_ends", waited == "timeout" and "ok" or "hollow",
            "await_close on the open welcome screen answered " .. tostring(waited))
        t.key("escape")
        t.ticks(1)
        t.key("escape")
        t.ticks(2)
        t.check("welcome.escape_leaves_it", welcome_up() and "ok" or "hollow",
            "two Escapes on the welcome screen: its Play is still shown (the old engine close unmounted it: black)")
        local played, play_detail = t.session.welcome_play(0)
        t.check("welcome.play", played, tostring(play_detail))
        -- Read after server ticks, not through an await: with the session left
        -- on an empty toplevel_display no world runs, so a deadline in world
        -- cycles would never come and the run would hang instead of failing.
        t.ticks(3)
        local api = t.drive.api()
        local _, layout_id = api.symbol("interface", "toplevel_osrs_stretch")
        local _, layout = api.group_present(layout_id)
        local _, backpack = t.ui.shown("inventory:items")
        t.check("welcome.play_reaches_the_layout",
            (layout == true and backpack == true and not welcome_up()) and "ok" or "hollow",
            "after Play: toplevel_osrs_stretch open " .. tostring(layout) .. ", backpack shown " .. tostring(backpack)
                .. ", welcome gone " .. tostring(not welcome_up()))

        -- 2. "Esc closes the current interface" on: a framed modal closes.
        t.cheat("::setvar varb4681_keybinding_esc_to_close 1")
        t.ticks(2)
        t.cheat("::equipstats")
        t.exec("equip.open", t.ui.await_open, "equipment", 6)
        t.key("escape")
        local closed = t.ui.await_close("equipment", 3)
        t.check("equip.escape_closes", closed,
            "Escape with varbit 4681 on closes Equipment stats (torirs_esc_close_sub's if_close): " .. tostring(closed))

        -- 3. The setting off: the scripts leave it open, and so must the client.
        t.cheat("::setvar varb4681_keybinding_esc_to_close 0")
        t.ticks(2)
        t.cheat("::equipstats")
        t.exec("equip.reopen", t.ui.await_open, "equipment", 6)
        t.key("escape")
        local kept = t.ui.await_close("equipment", 2)
        t.check("equip.escape_off_keeps_it", kept ~= "ok" and "ok" or "hollow",
            "Escape with varbit 4681 off leaves Equipment stats open (await_close answered " .. tostring(kept) .. ")")
        t.ui.close_modal()
        t.ticks(1)

        -- 4. All Settings: its Escape is an op key on settings:close op 2
        -- (settings_window_setup, 3828), unconditional in the cache, sent to the
        -- server, which closes the floater. With the setting on and off.
        local function all_settings(label)
            t.ui.tab(11)
            t.ticks(1)
            local _, opener = t.ui.widget("settings_side:settings_open")
            t.ui.invoke(opener, 1)
            local opened = t.ui.await_open("settings", 6)
            t.key("escape")
            local gone = t.ui.await_close("settings", 3)
            t.check(label, (opened == "ok" and gone == "ok") and "ok" or "hollow",
                "All Settings opened " .. tostring(opened) .. "; Escape closed it " .. tostring(gone)
                    .. " (varbit 4681 " .. tostring(esc_setting()) .. ")")
            if gone ~= "ok" then
                local _, close = t.ui.widget("settings:close")
                t.ui.invoke(close, 1)
                t.ticks(2)
            end
        end
        t.cheat("::setvar varb4681_keybinding_esc_to_close 1")
        t.ticks(2)
        all_settings("settings.escape_closes_on")
        t.cheat("::setvar varb4681_keybinding_esc_to_close 0")
        t.ticks(2)
        all_settings("settings.escape_closes_off")

        -- 5. A save from before the default (the marker unset, the setting 0)
        -- is given the setting once at login; a player's own 0 afterwards (the
        -- All Settings toggle's write; `::setting 4681 0` makes it through the same
        -- door, ToriRSServer_SettingsVarWrite) survives a relog.
        t.cheat("::setvar varp9857_keybinding_esc_default 0")
        t.cheat("::setting 4681 0")
        t.ticks(2)
        local before = esc_setting()
        local r1 = t.session.relog()
        t.ticks(2)
        local migrated = esc_setting()
        t.check("setting.old_save_given_once", (before == 0 and r1 == "ok" and migrated == 1) and "ok" or "hollow",
            "an unmarked save with 4681 " .. tostring(before) .. " logs in with " .. tostring(migrated))
        t.cheat("::setting 4681 0")
        t.ticks(2)
        local r2 = t.session.relog()
        t.ticks(2)
        local kept = esc_setting()
        t.check("setting.player_off_kept", (r2 == "ok" and kept == 0) and "ok" or "hollow",
            "the player's own 0 after the migration, then a relog: " .. tostring(kept))
    end,
}
