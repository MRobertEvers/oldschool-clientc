-- The live half of settings_persist.lua: the real All Settings page, clicked
-- the way a player clicks it, by an ORDINARY player on a server that checks
-- passwords.
--
-- The rows are pressed as Jagex's client presses them: the settings:
-- settings_clickzone child whose index is the row's place on its tab (RSProx
-- index 4632 [983]: sub 11 = row 318, Display tab place 11). Its onop runs the
-- cache's apply hub (settings_toggle_op -> settings_clicked_toggle), which
-- writes the varbit in the client; the client sends that write as
-- TORIRS_CONTROL_SETTINGS_VAR and the server keeps it if a settings row may
-- write it (ToriRSServer_SettingsVarWrite). Graded on the SERVER's copy the
-- client was sent back (t.var.server), and again after a relog.
--
-- Rows: setting 57 "Esc closes the current interface" (Controls tab, place
-- 44; varbit 4681) and setting 118 "Chambers of Xeric helper" (Activities,
-- place 57; varbit 12347 on settings_varp_1, a varp that was session-only
-- before this change). Places from the cache's enum_423 order
-- (tools/settings/gen_settings_player_vars.py reads the same).
--
-- Graded as flips from the value the login brought, so it reads the same on
-- the embedded lane (whose server never checks passwords: every player may
-- cheat there) and on a password-checking standalone server. That an
-- ordinary player's write is let through, and nothing else is, is
-- settings_persist.lua's (scriptrun, TORIRSSERVER_DEV=0); this one proves the
-- client half -- the real rows, the frame they send, the save, the login burst.
return {
    id = "settings_persist_live",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {},

    run = function(t)
        local api_drive = t.drive.api()
        t.ticks(3)
        local ESC = "varb4681_keybinding_esc_to_close"
        local COX = "varb12347_cox_helper_disabled"
        local SELECTED = "varb9657_settings_selected_setting"
        local function server(name)
            local _, value = t.var.server(name)
            return value
        end
        local function client(name)
            local _, value = t.var.varbit(name)
            return value
        end

        local esc0, cox0 = server(ESC), server(COX)

        -- 1. Open All Settings from the side panel.
        t.ui.tab(11)
        t.ticks(1)
        local _, opener = t.ui.widget("settings_side:settings_open")
        t.ui.invoke(opener, 1)
        t.check("all_settings_open", t.ui.await_open("settings", 6), "All Settings mounted")

        local function press_row(tab, place, setting)
            local r1, d1 = t.ui.press_row({ sym = "settings:categories_clickzone", sub = tab })
            t.ticks(1)
            local r2, d2 = t.ui.press_row({ sym = "settings:settings_clickzone", sub = place })
            t.ticks(2)
            local selected = client(SELECTED)
            return (r1 == "ok" and r2 == "ok" and selected == setting),
                string.format("tab %d: %s %s; place %d: %s %s; the panel applied row %s",
                    tab, tostring(r1), tostring(d1 or ""), place, tostring(r2), tostring(d2 or ""),
                    tostring(selected))
        end

        -- 2. Esc closes: off. CoX helper: flipped.
        local ok57, d57 = press_row(3, 44, 57)
        t.check("row57_pressed", ok57 and "ok" or "hollow", d57)
        local ok118, d118 = press_row(0, 57, 118)
        t.check("row118_pressed", ok118 and "ok" or "hollow", d118)
        t.ticks(3)
        local esc1, cox1 = server(ESC), server(COX)
        t.check("server_kept", (esc1 == 1 - esc0 and cox1 == 1 - cox0) and "ok" or "hollow",
            string.format("server's copy: 4681 %s -> %s, 12347 %s -> %s",
                tostring(esc0), tostring(esc1), tostring(cox0), tostring(cox1)))

        -- A write no settings row makes (a modified client's): Cook's Assistant's
        -- stage. The client's copy takes it at once; the server refuses it and
        -- sends its own value back over it.
        local QUEST = "varp29_cookquest"
        local _, quest_id = api_drive.symbol("varp", QUEST)
        local _, quest0 = t.var.server(QUEST)
        api_drive.settings_var("varp", quest_id, 2)
        local _, quest_sent = t.var.varp(QUEST)
        t.ticks(3)
        local _, quest_client = t.var.varp(QUEST)
        local _, quest_server = t.var.server(QUEST)
        t.check("refused_and_resent",
            (quest_sent == 2 and quest_client == quest0 and quest_server == quest0) and "ok" or "hollow",
            string.format("varp29 server %s; client %s right after the write, %s three ticks later; server %s",
                tostring(quest0), tostring(quest_sent), tostring(quest_client), tostring(quest_server)))

        local _, close = t.ui.widget("settings:close")
        t.ui.invoke(close, 1)
        t.ui.await_close("settings", 3)

        -- 3. Log out, log in: both held, sent back in the login burst.
        -- A password-checking server wants 8..20 characters; QD's "test" is
        -- the embedded server's. live.py makes the account with this one.
        local relogged, detail = t.session.relog(nil, "Qx7hold9pw")
        t.check("relog", relogged, tostring(detail))
        t.ticks(5)
        local esc2, cox2 = server(ESC), server(COX)
        local esc2c = client(ESC)
        t.check("saved_across_relog", (esc2 == esc1 and esc2c == esc1 and cox2 == cox1) and "ok" or "hollow",
            string.format("after relog: 4681 server %s client %s, 12347 %s",
                tostring(esc2), tostring(esc2c), tostring(cox2)))

        -- 4. The page draws from the saved state: pressing the row again flips
        -- what the login burst brought back, not the fresh default.
        t.ui.tab(11)
        t.ticks(1)
        local _, opener2 = t.ui.widget("settings_side:settings_open")
        t.ui.invoke(opener2, 1)
        t.ui.await_open("settings", 6)
        local ok57b, d57b = press_row(3, 44, 57)
        t.ticks(3)
        local esc3 = server(ESC)
        t.check("pressed_again", (ok57b and esc3 == esc0) and "ok" or "hollow",
            "pressed the row again (" .. d57b .. "): server's 4681 " .. tostring(esc3))
    end,
}
