-- Every right-click row of the gameframe's side stones does what it says.
--
-- toplevel_redraw (clientscript 907) names the rows, the stone's own op script
-- (914) acts on op 1 alone, so the rest are the server's to answer
-- (player/osrs243/stone_rows.rs2; the settings stone's in
-- interface_settings_side). None of them was answered until 2026-12-31.
--
-- A row is right when the page's varbit is the row's, on the client and on the
-- server, and the page's interface is mounted. Scriptrun runs no clientscripts,
-- so that the tab comes forward (915) is seen on a client's pictures:
--   tools/quest_gate/run.py --no-publish --script test/orbs/stone_rows.lua --name stone_rows
--
-- Left out, for there is nothing behind them here: World Switcher (stone 10),
-- Adventure Paths and Leagues (stone 2 ops 5 and 6), the Ironman groups'
-- channel (stone 7 op 2).
local JOURNAL, CHANNELS = "varbit_side_journal_tab", "varbit_side_channels_tab_selected"
local ACCOUNT, SETTINGS = "varbit_account_current_tab", "varbit_settings_side_panel_tab"
local FRIENDS = "varbit_friends_panel"
local PRAYER, SPELLS = "varbit_prayer_hidefilterbutton", "varbit_magic_spellbook_hidefilterbutton"

-- stone, op, the row, its varbit and value, a component of what it mounts
local ROWS = {
    { 2, 4, "Achievement Diaries", JOURNAL, 2, "area_task:universe" },
    { 2, 2, "Character Summary", JOURNAL, 0, "account_summary_sidepanel:universe" },
    { 2, 3, "Quest List", JOURNAL, 1, "questlist:universe" },
    { 5, 2, "Disable prayer filtering", PRAYER, 1 },
    { 5, 2, "Enable prayer filtering", PRAYER, 0 },
    { 6, 2, "Disable spell filtering", SPELLS, 1 },
    { 6, 2, "Enable spell filtering", SPELLS, 0 },
    { 7, 4, "Your Clan", CHANNELS, 1, "clans_sidepanel:universe" },
    { 7, 5, "View another clan", CHANNELS, 2, "clans_guest_sidepanel:universe" },
    { 7, 6, "Grouping", CHANNELS, 3, "grouping:universe" },
    { 7, 3, "Chat-channel", CHANNELS, 0, "chatchannel_current:universe" },
    { 8, 3, "Community", ACCOUNT, 1, "account:universe" },
    { 8, 4, "Useful links", ACCOUNT, 2, "account:universe" },
    { 8, 2, "Account", ACCOUNT, 0, "account:universe" },
    { 9, 2, "Ignore List", FRIENDS, 1, "ignore:universe" },
    { 9, 2, "Friends List", FRIENDS, 0, "friends:universe" },
    { 11, 3, "Audio", SETTINGS, 1, "settings_side:universe" },
    { 11, 4, "Display", SETTINGS, 2, "settings_side:universe" },
    { 11, 2, "Controls", SETTINGS, 0, "settings_side:universe" },
}

return {
    id = "stone_rows",
    fixture = "fresh_lumbridge.ini",
    max_frames = 40000,
    setup = {},
    run = function(t)
        t.ticks(3)
        for i, row in ipairs(ROWS) do
            local stone, op, name, varbit, value, mounted = table.unpack(row)
            t.ui.tab("inventory")
            t.ticks(1)
            local wr, com = t.ui.widget("toplevel_osrs_stretch:stone" .. stone)
            local pr = wr == "ok" and t.ui.invoke(com, op) or wr
            t.ticks(2)
            local _, shown = t.var.varbit(varbit)
            local _, kept = t.var.server(varbit)
            local there = mounted == nil or t.ui.widget(mounted) == "ok"
            t.check("row." .. stone .. "." .. op .. "." .. i, pr == "ok" and shown == value and kept == value and there,
                name .. ": press " .. tostring(pr) .. ", " .. varbit .. " " .. tostring(shown) .. ", the server's "
                .. tostring(kept) .. " (want " .. value .. ")" .. (there and "" or ", not mounted: " .. mounted))
        end
        -- The panel's own button writes the varbit too, so that the stone's
        -- row is the other list's (RSProx index 753 [2425]).
        t.ui.tab("friends")
        t.ticks(1)
        local _, view = t.ui.widget("friends:ignore")
        t.ui.invoke(view, 1)
        t.ticks(2)
        local _, kept = t.var.server(FRIENDS)
        t.check("friends.own_button", kept == 1 and t.ui.widget("ignore:universe") == "ok",
            "View Ignore List: friends_panel " .. tostring(kept) .. " (want 1)")
    end,
}
