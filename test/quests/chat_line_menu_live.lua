-- The right-click rows of a name in the chat, pressed as a person does, between
-- two players: Report, Add friend, Message and the friends chat's Kick ("Add
-- ignore" has chat_line_ignore_live.lua). On a public line, a private one (in the
-- chatbox and in the split private chat) and a friends chat line, on one's own
-- line, and on the line of somebody who is out of sight.
--
--     python3 tools/quest_gate/run.py --script test/quests/chat_line_menu_live.lua \
--         --name chatmenu --no-publish
--
-- What was kept of the one report sent is in build/quest_gate/chatmenu/saves/reports/.
return {
    id = "chat_line_menu_live",
    fixture = "fresh_lumbridge.ini",
    party = 2,
    max_frames = 40000,
    setup = {},

    run = function(t)
        local role = t.party.role()
        local other = t.party.name(3 - role)
        local seen = -1

        local function meet(name)
            t.expect("meet." .. name, t.party.barrier(name, 300))
        end

        local function plain(name)
            return t.party._fold(name)
        end

        -- The newest line of a type since the last look: whose it is, and its words.
        local function newest(types)
            local result, rows = t.chat.lines(seen)
            assert(result == "ok")
            local found
            for _, row in ipairs(rows) do
                seen = math.max(seen, row.serial)
                if types[row.type] then
                    found = row
                end
            end
            return found
        end

        -- The menu of a line says exactly `want` (in any order, "Cancel" aside)
        -- about the other player.
        local function menu(step, line, want)
            local result, rows = t.ui.menu(line)
            local got = {}
            if result == "ok" then
                for _, text in ipairs(rows) do
                    if plain(text) ~= "cancel" then
                        got[#got + 1] = plain(text)
                    end
                end
            end
            local have = table.concat(got, " / ")
            local ok = result == "ok" and #got == #want
            for _, text in ipairs(want) do
                ok = ok and string.find(" / " .. have .. " / ", " / " .. plain(text) .. " / ", 1, true) ~= nil
            end
            t.check(step .. ".rows", ok and "ok" or "hollow", have .. " (want " .. table.concat(want, " / ") .. ")")
            t.shot(step)
        end

        local function pick(step, text)
            t.check(step .. ".pick", t.ui.menu_pick(text))
            t.ticks(2)
        end

        -- "Report" opened the form, on the page with the rules, with the name in it.
        local function form(step)
            t.check(step .. ".open", t.ui.await_open("reportabuse", 5), "the report form")
            t.ticks(1)
            local _, name = t.ui.text("reportabuse:name2")
            t.check(step .. ".name", plain(name) == plain(other) and "ok" or "hollow", tostring(name))
            local _, page = t.ui.shown("reportabuse:page2")
            t.check(step .. ".page", page == true and "ok" or "hollow", "the rules: " .. tostring(page))
            t.shot(step .. "_form")
        end

        local function shut(step)
            local _, close = t.ui.widget("reportabuse:close")
            t.ui.invoke(close, 1)
            t.check(step .. ".shut", t.ui.await_close("reportabuse", 5), "the form is gone")
        end

        t.ticks(3)
        newest({})
        meet("ready")

        -- A public line.
        if role == 2 then
            t.chat.say("buy my very fine gold")
        end
        meet("said")
        t.ticks(2)
        if role == 1 then
            menu("public", "chatbox:line0", { "Add friend " .. other, "Add ignore " .. other, "Report " .. other, "Crown Info " .. other })
            pick("public", "Report")
            form("public")
            shut("public")
            menu("friend", "chatbox:line0", { "Add friend " .. other, "Add ignore " .. other, "Report " .. other, "Crown Info " .. other })
            pick("friend", "Add friend")
            t.ticks(2)
            menu("befriended", "chatbox:line0", { "Message " .. other, "Report " .. other, "Crown Info " .. other })
            pick("befriended", "Message")
            t.text("psst")
            t.key("enter")
            t.ticks(2)
            local sent = newest({ [6] = true })
            t.check("message.sent", sent ~= nil and string.lower(sent.text) == "psst" and sent.sender == other
                and "ok" or "hollow", sent and (sent.sender .. ": " .. sent.text) or "no line")
        end
        meet("message")

        -- One's own line offers nothing about a player but the crown.
        if role == 2 then
            menu("own", "chatbox:line1", { "Crown Info " .. t.party.name(2) })
            t.ui.menu_pick("Cancel")
            -- A private line in the chatbox.
            local got = newest({ [3] = true, [7] = true })
            t.check("private.got", got ~= nil and plain(got.sender) == plain(other) and "ok" or "hollow",
                got and (got.sender .. ": " .. got.text) or "no line")
            menu("private", "chatbox:line0", { "Add friend " .. other, "Add ignore " .. other, "Report " .. other, "Crown Info " .. other })
            pick("private", "Report")
            form("private")
            shut("private")
            -- And in the split private chat, above the chatbox.
            t.cheat("setvar varp_option_pm 1")
            t.ticks(3)
            menu("split", "pm_chat:pm1", { "Add friend " .. other, "Add ignore " .. other, "Report " .. other, "Crown Info " .. other })
            pick("split", "Report")
            form("split")
            shut("split")
            menu("split_friend", "pm_chat:pm1", { "Add friend " .. other, "Add ignore " .. other, "Report " .. other, "Crown Info " .. other })
            pick("split_friend", "Add friend")
            t.ticks(2)
            menu("split_message", "pm_chat:pm1", { "Message " .. other, "Report " .. other, "Crown Info " .. other })
            pick("split_message", "Message")
            t.text("hello back")
            t.key("enter")
            t.ticks(2)
        end
        meet("private")
        if role == 1 then
            local got = newest({ [3] = true, [7] = true })
            t.check("split_message.got", got ~= nil and string.lower(got.text) == "hello back" and "ok" or "hollow",
                got and (got.sender .. ": " .. got.text) or "no line")
        end
        meet("replied")

        -- A friends chat line, in seat 1's channel.
        local function press(sym, op)
            local found, widget = t.ui.widget(sym)
            assert(found == "ok", sym)
            return t.ui.invoke(widget, op)
        end
        local function join()
            t.check("channel.ask", press("chatchannel_current:joinleave", 1), "Join Chat")
            t.ticks(1)
            t.text(t.party.name(1))
            t.key("enter")
            t.ticks(6)
        end
        if role == 1 then
            t.ui.tab("clan")
            t.ticks(2)
            t.shot("channel_tab")
            t.check("channel.setup", press("chatchannel_current:setup", 1), "Chat Setup")
            t.check("channel.setup_open", t.ui.await_open("chatchannel_setup", 5), "the setup")
            press("chatchannel_setup:opt_prefix", 1)
            t.ticks(2)
            t.text("fine gold")
            t.key("enter")
            t.ticks(2)
            t.ui.close_modal()
            t.ticks(1)
            join()
        end
        meet("channel")
        if role == 2 then
            t.ui.tab("clan")
            t.ticks(2)
            join()
            t.text("/for sale")
            t.key("enter")
        end
        meet("channel_said")
        t.ticks(2)
        if role == 1 then
            newest({})
            menu("channel", "chatbox:line0", { "Message " .. other, "Report " .. other, "Crown Info " .. other, "Kick " .. other })
            pick("channel", "Report")
            form("channel")
            shut("channel")
            menu("kick", "chatbox:line0", { "Message " .. other, "Report " .. other, "Crown Info " .. other, "Kick " .. other })
            pick("kick", "Kick")
            t.ticks(2)
            t.exec("kick.line", t.msg.expect, "Your request to kick/ban this user was successful.")
        end
        meet("kicked")
        if role == 2 then
            t.exec("kicked.line", t.msg.expect, "You have been kicked from the channel.")
            t.chat.say("last words")
            t.ticks(2)
        end
        meet("last_words")

        -- Seat 2 goes where nobody sees them: their line stays, and so does the
        -- report's evidence. (A party's seat may not log out. v4's play_through.py
        -- has the line of somebody who did, chat_line_menu.)
        if role == 2 then
            t.exec("away", t.player.goto_tile, 2965, 3380, 0)
        end
        meet("away")
        if role == 1 then
            t.ticks(2)
            local _, _, near = t.party.players(15)
            t.check("away.gone", #near == 0 and "ok" or "hollow", #near .. " other player(s) in sight")
            menu("away", "chatbox:line0", { "Message " .. other, "Report " .. other, "Crown Info " .. other })
            pick("away", "Report")
            form("away")
            t.text("2")
            t.check("away.sent", t.ui.await_close("reportabuse", 5), "a rule picked sends it")
            t.ticks(2)
            t.exec("away.told", t.msg.expect, "Thank-you, your abuse report has been received")
        end
        meet("end")
    end,
}
