-- chocolate_dust: a knife or a pestle and mortar on a chocolate bar makes
-- chocolate dust (wiki Chocolate dust), with no skill or quest, and keeps
-- going through every bar in the pack (wiki Chocolate bar, 19 July 2018;
-- "0, then 2, then 3 ticks"). Both ways round: tool on bar and bar on tool.
-- skill_herblore/scripts/chocolate_dust.rs2.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/chocolate_dust.lua \
--       --bots 1 --name choc0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

return {
    id = "chocolate_dust",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give knife 1",
        "::give chocolate_bar 3",
    },

    run = function(t)
        t.ticks(2)
        -- Knife on a bar: all three, unattended (0 + 2 + 3 = 5 ticks).
        t.exec("knife.use", t.player.use_item_on_item, "knife", "chocolate_bar")
        t.ticks(8)
        t.check("knife.allDust", count(t, "chocolate_dust") == 3 and count(t, "chocolate_bar") == 0,
            "dust " .. count(t, "chocolate_dust") .. ", bars " .. count(t, "chocolate_bar"))

        -- A bar on the pestle and mortar, from a player without Druidic Ritual.
        t.cheat("::clearinv")
        t.cheat("::give pestle_and_mortar 1")
        t.cheat("::give chocolate_bar 2")
        t.ticks(2)
        t.exec("pestle.use", t.player.use_item_on_item, "chocolate_bar", "pestle_and_mortar")
        t.ticks(6)
        t.check("pestle.allDust", count(t, "chocolate_dust") == 2 and count(t, "chocolate_bar") == 0,
            "dust " .. count(t, "chocolate_dust") .. ", bars " .. count(t, "chocolate_bar"))

        -- A walk stops it: one bar on the click, then the step cancels the rest.
        t.cheat("::clearinv")
        t.cheat("::give knife 1")
        t.cheat("::give chocolate_bar 4")
        t.ticks(2)
        t.exec("interrupt.use", t.player.use_item_on_item, "chocolate_bar", "knife")
        t.ticks(1)
        local _, here = t.world.tile()
        t.exec("interrupt.walk", t.player.goto_tile, here.x + 2, here.z, here.level)
        t.ticks(6)
        t.check("interrupt.stopped", count(t, "chocolate_bar") >= 2,
            "bars left " .. count(t, "chocolate_bar") .. " (a walk should stop the auto-crush)")
        t.finish(0)
    end,
}
