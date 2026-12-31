-- Both reports, written as a person writes them, and what the player is told.
--
-- The client says "Your bug report has been submitted. Thank you." by itself,
-- also when it sent none; the world keeps a report as a file for staff
-- (src/torirsserver/torirs_server_report.h) and has to say so when it did not.
-- The typing and the sending are the client's own scripts', so this is a live
-- test:
--
--     python3 tools/quest_gate/run.py --script test/quests/report_kept_live.lua \
--         --name reporter --no-publish
--
-- What was kept is then in build/quest_gate/reporter/saves/reports/.
return {
    id = "report_kept_live",
    fixture = "fresh_lumbridge.ini",
    max_frames = 40000,
    setup = {},

    run = function(t)
        t.ticks(3)
        local seen = -1

        -- The chatbox's lines since the last call, as one text.
        local function told()
            local result, rows = t.chat.lines(seen)
            assert(result == "ok")
            local lines = {}
            for _, row in ipairs(rows) do
                seen = math.max(seen, row.serial)
                lines[#lines + 1] = row.text
            end
            return table.concat(lines, " / ")
        end

        local function said(step, text, want, unwanted)
            local ok = string.find(text, want, 1, true) ~= nil
                and (unwanted == nil or string.find(text, unwanted, 1, true) == nil)
            t.check(step, ok and "ok" or "hollow", text)
        end

        local function press(name, op)
            local found, widget = t.ui.widget(name)
            assert(found == "ok", name)
            return t.ui.invoke(widget, op)
        end

        local function write_bug(step, text, how)
            t.check(step .. ".press", press("chatbox:reportabuse", 4), "Report game bug")
            t.check(step .. ".open", t.ui.await_open("bugreport", 5), "the form")
            t.ticks(1)
            t.check(step .. ".continue", t.ui._click("bugreport:continue"))
            t.ticks(1)
            told()
            t.text(text)
            t.check(step .. ".next", t.ui._click("bugreport:next"))
            t.ticks(1)
            t.text(how)
            t.ticks(1)
            t.shot(step)
            t.check(step .. ".submit", t.ui._click("bugreport:submit"))
            t.check(step .. ".closed", t.ui.await_close("bugreport", 5), "the form is gone")
            t.ticks(2)
        end

        write_bug("short", "it broke", "i do not know")
        said("short.told", told(), "Your bug report was not sent")

        write_bug("bug", "The door is <shut> and says 100% nothing, twice.", "Open it & wait")
        said("bug.told", told(), "Your bug report has been submitted", "not ")

        press("chatbox:reportabuse", 4)
        t.ticks(3)
        said("bug.again", told(), "before you send another bug report.")
        t.check("bug.again_closed", t.ui.await_close("bugreport", 2), "no form that would be lost")

        -- Public chat, then an abuse report of oneself: the world has nobody
        -- else in it, and the evidence is what the reported name said.
        t.chat.say("buy my very fine gold")
        t.ticks(2)
        local _, spoken = t.chat.public(seen)
        assert(#spoken == 1)
        t.check("abuse.press", press("chatbox:reportabuse", 2), "Report abuse")
        t.check("abuse.open", t.ui.await_open("reportabuse", 5), "the form")
        t.ticks(1)
        -- (The crown of a staff speaker comes before the name.)
        t.text((string.gsub(spoken[1].sender, "<[^>]*>", "")))
        t.ticks(1)
        t.shot("abuse_name")
        t.key("enter")
        t.ticks(2)
        t.shot("abuse_rules")
        told()
        -- The second rule of the list has the key 2: seriously offensive language.
        t.text("2")
        t.check("abuse.closed", t.ui.await_close("reportabuse", 5), "a rule picked sends it")
        t.ticks(2)
        said("abuse.told", told(), "Thank-you, your abuse report has been received")

        press("chatbox:reportabuse", 2)
        t.ticks(3)
        said("abuse.again", told(), "before you send another abuse report.")
    end,
}
