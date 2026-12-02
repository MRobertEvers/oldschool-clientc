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
-- relog. Its readers are `ui.shown` and server ticks only: an await's
-- deadline counts world cycles, and no world runs under toplevel_display.
--
--     python3 tools/quest_gate/run.py --script test/quests/escape_by_scripts.lua --name escape_by_scripts
return {
    id = "escape_by_scripts",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {},

    run = function(t)
        t.ticks(3)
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
    end,
}
