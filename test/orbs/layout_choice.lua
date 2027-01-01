-- The Display tab's layout drop-down: each row puts the client into its layout,
-- and soon enough that the drop-down goes on saying what was chosen.
--
-- Its own script (settings_side) writes the mode that the client is in into it
-- 30 cycles after the click. The world answered two ticks later until
-- 2026-12-31, so "Fixed" turned back into "Resizable". The real one sends the
-- mode at once, and the frame on the next tick (RSProx index 3879 [7796]),
-- or the frame at once between Classic and Modern ([7793]).
--
-- On a client the pictures show the drop-down:
--   tools/quest_gate/run.py --no-publish --script test/orbs/layout_choice.lua --name layout_choice
local BUTTONS = "settings_side:display_dynamic_setting_1_buttons"
local FRAMES = { "toplevel", "toplevel_osrs_stretch", "toplevel_pre_eoc" }
local NAMES = { "Fixed", "Classic", "Modern" }

-- The list is not there until the drop-down is clicked, which is in the lower half
-- of its component, under the words. Scriptrun has no pointer, and no such list.
local function open_list(t)
    local found, box = t.ui._bounds_of("settings_side:display_dynamic_setting_1")
    if found ~= "ok" then
        return
    end
    local x, y = box.x + box.width // 2, box.y + box.height * 3 // 4
    t.drive.pointer_to(x, y)
    t.ui._frames(2, "the drop-down")
    t.drive.left_click(x, y)
    t.ui._frames(4, "the drop-down")
end

return {
    id = "layout_choice",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},
    run = function(t)
        t.ticks(3)
        local frame = "toplevel_osrs_stretch"
        local function display()
            local _, stone = t.ui.widget(frame .. ":stone11")
            t.ui.invoke(stone, 4)
            t.ticks(2)
        end
        display()
        for i, row in ipairs({ 1, 3, 2, 1, 2 }) do
            open_list(t)
            local wr, button = t.ui.widget(BUTTONS, row)
            local pr, pd = "none", nil
            if wr == "ok" then
                pr, pd = t.ui.invoke(button, 1)
            end
            t.ticks(3)
            frame = FRAMES[row]
            local there = t.ui.widget(frame .. ":stone11") == "ok"
            local _, kept = t.var.server("varp_torirs_client_layout")
            t.check("row." .. i .. "." .. NAMES[row], pr == "ok" and there and kept == row - 1,
                "widget " .. tostring(wr) .. ", press " .. tostring(pr) .. " " .. tostring(pd) .. ": " .. frame
                .. (there and " is open" or " is NOT open") .. ", the server's layout " .. tostring(kept)
                .. " (want " .. (row - 1) .. ")")
            t.shot("layout_" .. i .. "_" .. NAMES[row])
        end
    end,
}
