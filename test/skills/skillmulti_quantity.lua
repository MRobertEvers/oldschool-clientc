-- skillmulti_quantity: the make-menu remembers the last quantity
-- (interface_skillmulti/scripts/skill_multi.rs2 ~skill_multi_default /
-- ~skill_multi_remember, varp_torirs_skillmulti_quantity). From the RSProx
-- index: a pick below the menu's max is remembered as itself, a pick of the
-- whole max as "All" (^skillmulti_max, 28), and the next menu opens on
-- min(remembered, its max).
--
-- Here: cook 3 of 5 shrimps (remembers 3), then both of the next 2 (remembers
-- All), on the Lumbridge castle range.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/skillmulti_quantity.lua \
--       --bots 1 --name smq0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function remembered(t)
    local r, v = t.var.server("varp_torirs_skillmulti_quantity")
    return r == "ok" and v or nil
end

-- Use the raw shrimp on the range and answer the menu's first cell with `sub`
-- (the quantity the client would send).
local function cook(t, label, sub, want)
    t.player.use_on("raw_shrimp", t.player.by_symbol("loc", "cooksquestrange"))
    t.exec(label .. ".pick", t.ui.make, "a", sub)
    t.exec(label .. ".cooked", t.inv.await, "shrimp", want, 30)
    t.ticks(5)
end

return {
    id = "skillmulti_quantity",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel cooking 99",
        "::setvar varp_cookquest 2",
        "::give raw_shrimp 5",
    },

    run = function(t)
        t.exec("goto", t.player.goto_tile, 3211, 3214, 0)
        t.check("fresh", (remembered(t) or -1) == 0,
            "a fresh player remembers " .. tostring(remembered(t)))

        cook(t, "part", 3, 3)
        t.check("part.count", count(t, "shrimp") == 3 and count(t, "raw_shrimp") == 2,
            "shrimp " .. count(t, "shrimp") .. " raw " .. count(t, "raw_shrimp"))
        t.check("part.remembered", remembered(t) == 3,
            "a pick of 3 of 5 remembered " .. tostring(remembered(t)))

        cook(t, "all", 2, 5)
        t.check("all.remembered", remembered(t) == 28,
            "a pick of the whole 2 remembered " .. tostring(remembered(t)))
    end,
}
