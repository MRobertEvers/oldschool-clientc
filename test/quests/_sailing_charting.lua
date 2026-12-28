-- Sea charting ashore, as the recordings have it (RSProx index 3432 [15], the
-- Port Sarim task board; 3449 [16658], the salvaging station; [2590], a Chart
-- op): the object's own note, "Charting complete:" with the task's hint, the
-- sea's count and the ocean's, the varbit, and the notification -- once each,
-- and nothing at all before Pandemonium is done. The Chart op from a boat's deck
-- is test/raids/sailing_tour.lua's.
return {
    id = "_sailing_charting",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::goto 3027 3217 0" },

    run = function(t)
        local BOARD = "varbit_sailing_charting_generic_board_port_sarim_complete"
        local STATION = "varbit_sailing_charting_generic_salvage_station_port_sarim_complete"
        local function charted(name, varbit, want)
            t.ticks(2)
            local r, v = t.var.server(varbit)
            t.check(name, r == "ok" and v == want, varbit .. " = " .. tostring(v) .. " (" .. tostring(r) .. "), want " .. want)
        end
        local function lines(name, note, hint, sea, ocean)
            t.exec(name .. ".note", t.msg.expect, note)
            t.exec(name .. ".complete", t.msg.expect, "Charting complete: <col=0090bc>" .. hint .. "</col>")
            t.exec(name .. ".sea", t.msg.expect, "Bay of Sarim charting completion: <col=0090bc>" .. sea .. "</col>")
            t.exec(name .. ".ocean", t.msg.expect, "Ardent Ocean charting completion: <col=0090bc>" .. ocean .. "</col>")
        end

        t.exec("before.board", t.player.click_loc, "port_task_board_port_sarim", 1)
        charted("before.nothing", BOARD, 0)
        t.ui.close_modal()

        t.cheat("::complete quest_pandemonium")
        t.ticks(3)
        t.ui.close_modal()
        local _, xp = t.skill.snapshot()
        t.exec("board", t.player.click_loc, "port_task_board_port_sarim", 1)
        charted("board.charted", BOARD, 1)
        t.expect("board.xp", t.skill.expect_gain("sailing", 35, xp))
        t.expect("board.open", t.ui.await_open("port_task_board", 2))
        t.expect("board.notification", t.ui.await_open("notification_display", 1))
        lines("board", "You note the position and contents of this port task board in your charts.",
            "Look at the port task board in Port Sarim.", "1/5", "1/69")
        t.ui.close_modal()
        -- Jagex takes the notification down 13 ticks after it opened.
        t.ticks(14)
        t.expect("board.notification.gone", t.ui.await_close("notification_display", 2))

        t.exec("station", t.player.click_loc, "sailing_port_salvaging_station_port_sarim", 1)
        charted("station.charted", STATION, 1)
        lines("station", "This station is perfect for sorting any salvage you can pull up from shipwrecks. You make a note of it.",
            "Interact with the salvaging station in Port Sarim.", "2/5", "2/69")

        local _, after = t.skill.snapshot()
        t.exec("board.again", t.player.click_loc, "port_task_board_port_sarim", 1)
        t.ticks(3)
        local _, now = t.skill.snapshot()
        t.check("board.once", type(after) == "table" and type(now) == "table"
                and after.sailing.experience == now.sailing.experience,
            "sailing xp " .. tostring(after.sailing.experience) .. " -> " .. tostring(now.sailing.experience))
        t.finish(0)
    end,
}
