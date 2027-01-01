-- "Add ignore" on a line of the chat, pressed as a person does: what that player says
-- after it is not shown, aloud or privately.
--
--     python3 tools/quest_gate/run.py --script test/quests/chat_line_ignore_live.lua \
--         --name chatignore --no-publish
return {
    id = "chat_line_ignore_live",
    fixture = "fresh_lumbridge.ini",
    party = 2,
    max_frames = 20000,
    setup = {},

    run = function(t)
        local role = t.party.role()
        local function meet(name)
            t.expect("meet." .. name, t.party.barrier(name, 300))
        end
        local function told(text)
            local _, rows = t.chat.lines(-1)
            for _, row in ipairs(rows) do
                if string.lower(row.text) == text then
                    return true
                end
            end
            return false
        end
        local function whisper(text)
            t.check("menu", t.ui.menu("chatbox:line0"))
            t.check("message", t.ui.menu_pick("Message"))
            t.ticks(1)
            t.text(text)
            t.key("enter")
            t.ticks(2)
        end

        t.ticks(3)
        meet("ready")
        if role == 1 then
            t.chat.say("a first line")
        end
        meet("first")
        t.ticks(2)
        if role == 2 then
            t.check("first.seen", told("a first line") and "ok" or "hollow", "before")
            t.check("menu", t.ui.menu("chatbox:line0"))
            t.check("ignore", t.ui.menu_pick("Add ignore"))
            t.ticks(3)
            t.shot("ignored")
            t.chat.say("your turn")
        end
        meet("ignored")
        t.ticks(2)
        if role == 1 then
            t.check("menu", t.ui.menu("chatbox:line0"))
            t.check("friend", t.ui.menu_pick("Add friend"))
            t.ticks(3)
            whisper("a private line")
            t.chat.say("a second line")
        end
        meet("second")
        t.ticks(3)
        if role == 1 then
            t.check("second.sent", told("a private line") and "ok" or "hollow", "the private line was sent")
        else
            t.shot("after")
            -- The line is kept and not shown: the newest that is shown is one's own.
            local _, rows = t.ui.menu("chatbox:line0")
            t.ui.menu_pick("Cancel")
            t.check("second.public", string.find(rows[2], t.party.name(2), 1, true) and "ok" or "hollow", tostring(rows[2]))
            local _, above = t.ui.menu("chatbox:line1")
            t.check("second.private", above == nil or #above < 3 and "ok" or "hollow", "no private line either")
        end
        meet("end")
    end,
}
