-- max_evergreen: the evergreen at 2828,3543 is chopped in one swing and gives no
-- logs. RSProx index 3127 (rev 232), 7 chops: "You swing your axe at the tree."
-- on the click, max_treestump 2 ticks later, the tree back 9 ticks after that,
-- no logs and no experience. Its cache record has no op3, which the log trees'
-- resume loop needs (woodcut.rs2), and our content used to state one for it.
--
--   ./src/build_opt/torirsserver --scriptrun test/skills/max_evergreen.lua --bots 1 \
--       --name evergreen0 --ticks 300 --session /tmp/evergreen --fixture test/quests/fixtures/fresh_lumbridge.ini

local function count(t, obj) local _, n = t.inv.count(obj) return tonumber(n) or 0 end

return {
    id = "max_evergreen",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel woodcutting 60",
        "::give bronze_axe 1",
    },
    run = function(t)
        -- West of it on the path it closes (3127: the recorder stood at
        -- 2827,3543 and 2830,3543 either side).
        t.exec("goto", t.player.goto_tile, 2826, 3543, 0)
        t.ticks(3)
        t.ticklog.start()
        t.ticklog.mark("chop")
        t.exec("chop", t.player.click_loc, "max_evergreen", 1)
        local stump = false
        for _ = 1, 6 do
            t.ticks(1)
            if t.world.loc_near("max_treestump", 4) == "ok" then stump = true break end
        end
        t.check("stump", stump, "max_treestump stands within 6 ticks of the swing")
        t.check("swing.msg", t.msg.expect("You swing your axe at the tree."))
        t.ticks(4)
        t.check("no.logs", count(t, "logs") == 0, "logs " .. count(t, "logs"))
        local back = false
        for _ = 1, 14 do
            t.ticks(1)
            if t.world.loc_near("max_evergreen", 4) == "ok" then back = true break end
        end
        t.check("respawn", back, "the evergreen is back")
        t.check("still.no.logs", count(t, "logs") == 0, "logs " .. count(t, "logs"))
        t.ticklog.mark("end")
    end,
}
