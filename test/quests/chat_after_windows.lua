-- The chat line takes letters again when a window that took the keys has gone.
--
-- Such a window's own client script stops the chat line (chatdefault_stopinput)
-- and nothing in the cache starts it again: Jagex's server does, with
-- clientscript chatdefault_restoreinput (2158) at every close (2,000 and more
-- recorded; RSProx index 818 [7616] the furniture window). Where our content
-- did not, one piece of furniture built left the chat dead for the session.
--
-- Typed as a person types, so this needs the client's own scripts:
--
--     python3 tools/quest_gate/run.py --script test/quests/chat_after_windows.lua --name chat_after_windows
return {
    id = "chat_after_windows",
    fixture = "fresh_lumbridge.ini",
    max_frames = 40000,
    setup = { "::clearinv", "::give hammer 1", "::give saw 1", "::give bronze_bar 7" },

    run = function(t)
        t.ticks(3)
        local _, _, seen = t.chat.public(-1)

        local function type_line(step, text)
            -- What was made may have been a level: its page takes the keys too.
            t.chat.drain()
            t.ticks(1)
            t.text(text)
            t.key("enter")
            t.ticks(3)
            local _, rows, newest = t.chat.public(seen)
            seen = newest
            local said = #rows > 0 and rows[#rows].text or "nothing"
            t.check(step, string.lower(said) == text and "ok" or "hollow",
                "typed '" .. text .. "', said '" .. said .. "'")
        end

        type_line("typed.before", "one")

        -- The furniture window, closed by Escape and then by building.
        t.cheat("::pohbuild")
        t.ticks(4)
        t.player.click_loc("poh_crude_garden_1", 5)
        t.check("build.open", t.ui.await_open("poh_furniture_creation", 10), "the furniture window")
        t.key("escape")
        t.check("build.escape", t.ui.await_close("poh_furniture_creation", 5), "Escape closes it")
        type_line("typed.after_escape", "two")

        t.player.click_loc("poh_crude_garden_1", 5)
        t.check("build.again", t.ui.await_open("poh_furniture_creation", 10), "the furniture window")
        local _, row = t.ui.widget("poh_furniture_creation:01")
        t.ui.invoke(row, 1)
        t.check("build.picked", t.ui.await_close("poh_furniture_creation", 5), "a row picked")
        t.ticks(5)
        type_line("typed.after_building", "three")

        -- The anvil's.
        t.cheat("::pohleave")
        t.ticks(3)
        t.cheat("::tele 0_49_53_52_35")
        t.ticks(3)
        t.player.click_loc("anvil", 1)
        t.check("smith.open", t.ui.await_open("smithing", 10), "the anvil's window")
        local _, dagger = t.ui.widget("smithing:dagger")
        t.ui.invoke(dagger, 1)
        t.ticks(5)
        type_line("typed.after_smithing", "four")
    end,
}
