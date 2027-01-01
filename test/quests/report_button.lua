-- The Report button beside the chat buttons: "Report abuse" opens its form over
-- the chatbox and the X shuts it, "Report game bug" opens its window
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

        t.check("bug.press", t.ui.invoke(report, 4), "chatbox:reportabuse op 4")
        t.check("bug.open", t.ui.await_open("bugreport", 5), "the bug report")
        t.ticks(1)
        t.key("escape")
        t.check("bug.closed", t.ui.await_close("bugreport", 5), "Escape shuts it")
    end,
}
