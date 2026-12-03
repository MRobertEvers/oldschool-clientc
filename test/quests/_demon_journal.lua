-- Demon Slayer: what the quest list's Read journal opens, at every stage.
--   Not started: the overview (questjournal_overview, 782) with its title, never
--   the journal -- RSProx index 4375 [12]. The journal shown there used to
--   switch to an overview with no Switch View back (6820 hides it for a quest
--   not started).
--   Started: the journal, its rows as demon_journal.rs2 writes them (LostCity's
--   captured Jagex rows; UNVERIFIED against the January 2026 journal update --
--   no recording opens this journal).
--
--     python3 tools/quest_gate/run.py --script test/quests/_demon_journal.lua --name demon_journal --fixture fresh_lumbridge.ini
local function plain(s) return (string.gsub(s, "<[^>]*>", "")) end
local function plain_read(s) return (string.gsub(plain(s), "^%s*(.-)%s*$", "%1")) end

local VARS = {
    "varb2561_demonslayer_main", "varb2567_delrith_silverlight_case",
    "varp7821_demon_traiborn_started", "varp7818_demon_bones_given",
}
local KEYS = { "silverlight_key_1", "silverlight_key_2", "silverlight_key_3" }

local STRUCK = {
    "<str>I spoke to Aris in Varrock Square who saw my future.",
    "<str>Unfortunately it involved killing a demon who nearly",
    "<str>destroyed Varrock over 150 years ago.",
}
local function rows(...)
    local out = {}
    for _, r in ipairs(STRUCK) do out[#out + 1] = r end
    for _, r in ipairs({ ... }) do out[#out + 1] = r end
    return out
end
local SILVERLIGHT = "<col=000080>To defeat the <col=800000>demon<col=000080> I need the magical sword of <col=800000>Silverlight<col=000080>."

local STATES = {
    { name = "talked to Aris", set = { varb2561_demonslayer_main = 1 }, rows = rows(
        "", SILVERLIGHT,
        "<col=000080>I should ask <col=800000>Sir Prysin<col=000080> in <col=800000>Varrock Palace<col=000080> where it is.") },
    { name = "key hunt, no keys", set = { varb2561_demonslayer_main = 2 }, rows = rows(
        "", SILVERLIGHT,
        "<col=800000>Sir Prysin<col=000080> needs <col=800000>3 keys<col=000080> before he can give me <col=800000>Silverlight<col=000080>.",
        "",
        "<col=000080>The <col=800000>1st Key<col=000080> was dropped down the <col=800000>palace kitchen drains<col=000080>.",
        "<col=000080>Maybe some water can dislodge it.",
        "<col=000080>The <col=800000>2nd Key<col=000080> is with Captain Rovin in Varrock Palace.",
        "<col=000080>The <col=800000>3rd Key<col=000080> is with Wizard Traiborn at the Wizards' Tower,",
        "<col=000080>south of Draynor Village.") },
    { name = "key hunt, Rovin's key, Traiborn owed 18 bones",
      set = { varb2561_demonslayer_main = 2, varp7821_demon_traiborn_started = 1, varp7818_demon_bones_given = 7 },
      keys = { "silverlight_key_2" }, rows = rows(
        "", SILVERLIGHT,
        "<col=800000>Sir Prysin<col=000080> needs <col=800000>3 keys<col=000080> before he can give me <col=800000>Silverlight<col=000080>.",
        "",
        "<col=000080>The <col=800000>1st Key<col=000080> was dropped down the <col=800000>palace kitchen drains<col=000080>.",
        "<col=000080>Maybe some water can dislodge it.",
        "<str>I have the 2nd Key with me.",
        "<col=000080>The <col=800000>3rd Key<col=000080> is with Wizard Traiborn at the Wizards' Tower,",
        "<col=000080>south of Draynor Village.",
        "<col=800000>Traiborn<col=000080> needs <col=800000>18<col=000080> more <col=800000>bones<col=000080>.") },
    { name = "key hunt, all 3 keys", set = { varb2561_demonslayer_main = 2 },
      keys = { "silverlight_key_1", "silverlight_key_2", "silverlight_key_3" }, rows = rows(
        "", SILVERLIGHT,
        "<col=000080>Now I have <col=800000>all 3 keys<col=000080> I should go and speak to <col=800000>Sir",
        "<col=800000>Prysin<col=000080> and collect the magical sword <col=800000>Silverlight<col=000080> from him.") },
    { name = "Silverlight", set = { varb2561_demonslayer_main = 2, varb2567_delrith_silverlight_case = 1 }, rows = rows(
        "<str>I reclaimed the magical sword Silverlight from Sir Prysin.",
        "",
        "<col=000080>Now I should go to the stone circle south of the city and",
        "<col=000080>destroy <col=800000>Delrith<col=000080> using <col=800000>Silverlight<col=000080>!") },
    { name = "complete", set = { varb2561_demonslayer_main = 3, varb2567_delrith_silverlight_case = 1 }, rows = rows(
        "",
        "<str>I reclaimed the magical sword Silverlight from Sir Prysin.",
        "<str>Using its power I managed to destroy the demon Delrith",
        "<str>like the great hero Wally did many years before.",
        "",
        "<col=ff0000>QUEST COMPLETE!") },
}

return {
    id = "demon_journal",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::setvar varp7820_demon_save_v2 1" },
    run = function(t)
        t.ticks(3)
        local api_drive = t.drive.api()
        local function set(cmd) t.cheat(cmd, false) end

        -- Not started: the overview, titled, with the recorded start line.
        for _, v in ipairs(VARS) do set("::setvar " .. v .. " 0") end
        t.ticks(2)
        local r = t.ui.journal_open("Demon Slayer")
        local ok_id, overview = api_drive.symbol("interface", "questjournal_overview")
        local present_ok, present = api_drive.group_present(overview)
        local title = t.ui._journal_text("questjournal_overview:title")
        local journal_ok, journal = api_drive.symbol("interface", "questjournal")
        local _, journal_up = api_drive.group_present(journal)
        t.check("overview.not_started",
            r ~= "ok" and ok_id == "ok" and present_ok == "ok" and present == true and journal_up ~= true
                and title ~= nil and plain(title) == "Demon Slayer",
            "journal_open=" .. tostring(r) .. " overview=" .. tostring(present)
                .. " journal=" .. tostring(journal_up) .. " title=" .. tostring(title))
        local close_ok, close_id = api_drive.component("questjournal_overview:close", -1)
        if close_ok == "ok" then api_drive.if_click(close_id, 1) end
        t.ticks(2)

        for i, st in ipairs(STATES) do
            set("::clearinv")
            for _, v in ipairs(VARS) do set("::setvar " .. v .. " " .. tostring(st.set[v] or 0)) end
            for _, k in ipairs(st.keys or {}) do set("::give " .. k .. " 1") end
            t.ticks(2)
            local res, j = t.ui.journal_open("Demon Slayer")
            if res == "ok" then t.ui.journal_close() end
            local lines = (res == "ok" and j and j.lines) or {}
            local want = st.rows
            local diff, bad = nil, 0
            for k = 1, math.max(#want, #lines) do
                if (lines[k] or "") ~= (want[k] and plain_read(want[k]) or "") then
                    bad = bad + 1
                    if diff == nil then diff = "row " .. k .. ": want '" .. tostring(want[k] and plain_read(want[k])) .. "' read '" .. tostring(lines[k]) .. "'" end
                end
            end
            t.check("journal." .. i, res == "ok" and diff == nil, st.name .. ": " .. tostring(res) .. " " .. #lines
                .. " rows (want " .. #want .. "); " .. (diff and (bad .. " row(s) differ, first " .. diff) or "every row matches"))
        end
        t.finish(0)
    end,
}
