-- The Report button beside the chat buttons: "Report abuse" opens its form over
-- the chatbox and the X shuts it; so does "Report" on a name in the chat (by hand,
-- with a name: chat_line_menu_live.lua). "Report game bug" opens its window
-- (RSProx index 4562 [8587], [8591], [8607]).
return {
    id = "report_button",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},

    run = function(t)
        t.ticks(3)
        local _, report = t.ui.widget("chatbox:reportabuse")
        t.check("abuse.press", t.ui.invoke(report, 2), "chatbox:reportabuse op 2")
        t.check("abuse.open", t.ui.await_open("reportabuse", 5), "the report form")
        t.ticks(1)
        local _, close = t.ui.widget("reportabuse:close")
        t.check("abuse.close", t.ui.invoke(close, 1), "reportabuse:close")
        t.check("abuse.closed", t.ui.await_close("reportabuse", 5), "the form is gone")

        -- "Report" on the name of a line: any of the chatbox's 500 lines, and of the
        -- split private chat's five. Here the name is what the client has (none).
        for _, line in ipairs({ { "chatbox:line0", 8 }, { "chatbox:line37", 8 }, { "pm_chat:pm1", 9 } }) do
            local _, row = t.ui.widget(line[1])
            t.check(line[1] .. ".press", t.ui.invoke(row, line[2]), line[1])
            t.check(line[1] .. ".open", t.ui.await_open("reportabuse", 5), "the report form")
            t.ticks(1)
            t.ui.invoke(close, 1)
            t.check(line[1] .. ".closed", t.ui.await_close("reportabuse", 5), "the form is gone")
        end

        t.check("bug.press", t.ui.invoke(report, 4), "chatbox:reportabuse op 4")
        t.check("bug.open", t.ui.await_open("bugreport", 5), "the bug report")
        t.ticks(1)
        t.key("escape")
        t.check("bug.closed", t.ui.await_close("bugreport", 5), "Escape shuts it")
    end,
}
