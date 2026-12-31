-- All Settings: a click on a category opens its page, and the page stays.
--
-- The panel turns the page in the client (clientscript settings_tab_op writes
-- varbit settings_category) and the click goes to the server, which keeps the
-- page as Jagex's does (RSProx index 2827 [472]: settings:categories_clickzone
-- sub 3, answered by settings_category 4 -> 3).
--
-- Until 2026-12-31 the server had no answer, and from the second click on the
-- client also sent the page as a settings write (TORIRS_CONTROL_SETTINGS_VAR).
-- The server refused it, no row writes that var, and sent its own copy back:
-- every page fell back to Activities after a third of a second.
--
-- Scriptrun grades the server's half. A client (tools/quest_gate/run.py)
-- runs the panel's own scripts, so there the client's copy is graded too.
return {
    id = "settings_pages",
    fixture = "fresh_lumbridge.ini",
    max_frames = 30000,
    setup = {},

    run = function(t)
        local api_drive = t.drive.api()
        local CATEGORY = "varbit_settings_category"

        t.ticks(3)
        t.ui.tab(11)
        t.ticks(1)
        local _, opener = t.ui.widget("settings_side:settings_open")
        t.ui.invoke(opener, 1)
        t.check("all_settings_open", t.ui.await_open("settings", 6), "All Settings mounted")

        for _, page in ipairs({ 4, 2, 7, 3, 1, 0, 5 }) do
            local found, tab = api_drive.component("settings:categories_clickzone", page)
            local pressed, detail = found, nil
            if found == "ok" then
                pressed, detail = api_drive.if_click(tab, 1)
            end
            -- Longer than the refusal took to come back.
            t.ticks(3)
            local _, client = t.var.varbit(CATEGORY)
            local _, server = t.var.server(CATEGORY)
            t.check("page_" .. page,
                (pressed == "ok" and client == page and server == page) and "ok" or "hollow",
                string.format("pressed %s %s; three ticks later the client is on page %s, the server on %s",
                    tostring(pressed), tostring(detail or ""), tostring(client), tostring(server)))
        end
    end,
}
