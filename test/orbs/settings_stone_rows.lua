-- The settings stone's right-click rows open the settings tab on their page.
--
-- toplevel_redraw (clientscript 907) names ops 2, 3 and 4 of the stone
-- Controls, Audio and Display; its own op script (914) acts on op 1 alone, so
-- the rows are the server's to answer (settings_side.rs2,
-- [if_button2..4,<root>:stone11]). They did nothing but open the tab as it was
-- until 2026-12-31.
--
-- Scriptrun runs no clientscripts: there the page is the varbit the panel
-- draws from. On a client the panel's own title has to say it too:
--   tools/quest_gate/run.py --no-publish --script test/orbs/settings_stone_rows.lua --name settings_stone_rows
local STONE = "toplevel_osrs_stretch:stone11"

return {
    id = "settings_stone_rows",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},
    run = function(t)
        local function page()
            local _, shown = t.var.varbit("varbit_settings_side_panel_tab")
            local _, kept = t.var.server("varbit_settings_side_panel_tab")
            return shown, kept
        end

        t.ticks(3)
        -- From another tab, and once more from the page before it.
        for i, row in ipairs({ { 3, 1, "Audio" }, { 4, 2, "Display" }, { 2, 0, "Controls" }, { 4, 2, "Display" } }) do
            if i ~= 3 then
                t.ui.tab("inventory")
            end
            t.ticks(1)
            local wr, stone = t.ui.widget(STONE)
            local pr, pd = t.ui.invoke(stone, row[1])
            t.ticks(2)
            local shown, kept = page()
            t.check("row." .. i .. "." .. row[3], wr == "ok" and pr == "ok" and shown == row[2] and kept == row[2],
                "op " .. row[1] .. " " .. tostring(pr) .. " " .. tostring(pd) .. ": page " .. tostring(shown)
                .. ", the server's " .. tostring(kept) .. " (want " .. row[2] .. ")")
            t.shot("settings_" .. row[3])
        end
    end,
}
