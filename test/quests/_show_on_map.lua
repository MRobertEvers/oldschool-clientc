-- Login: "Welcome to Old School RuneScape." and a "Did you know?" tip (RSProx index 4696 [0]).
-- The quest overview's "Show on Map" (a cc child of questjournal_overview:content_inner
-- made by script 6822) opens the world map (RSProx index 4405 [2175]).
return {
    id = "show_on_map",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },
    run = function(t)
        t.ticks(3)
        local r, rows = t.chat.lines(0)
        local welcome, tip = false, false
        for _, row in ipairs(rows or {}) do
            if row.text == "Welcome to Old School RuneScape." then welcome = true end
            if string.find(row.text or "", "Did you know?", 1, true) then tip = row.text end
        end
        t.expect("login.welcome", welcome and "ok" or "missing", "Welcome to Old School RuneScape.")
        t.expect("login.tip", tip and "ok" or "missing", tostring(tip))
        t.ui.journal_open("Demon Slayer")
        t.expect("overview.open", t.ui.await_open("questjournal_overview", 5))
        t.ticks(3)
        local found = nil
        for k = 0, 40 do
            local r, text = t.ui.text("questjournal_overview:content_inner", k)
            if r == "ok" and text and string.find(text, "Show on Map", 1, true) then found = k break end
        end
        t.expect("button.found", found and "ok" or "missing", tostring(found))
        if not found then t.finish(1) return end
        local _, w = t.ui.widget("questjournal_overview:content_inner", found)
        t.expect("button.press", t.ui.invoke(w, 1))
        t.expect("worldmap.open", t.ui.await_open("worldmap", 6))
        t.finish(0)
    end,
}
