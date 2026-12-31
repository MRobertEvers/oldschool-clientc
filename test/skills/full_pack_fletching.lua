-- full_pack_fletching: a knife on a full pack of logs makes arrow shafts.
-- The log leaves its slot as the shafts arrive, so a pack with no free slot
-- still has room; the space check used to be asked before the log went and
-- refused "Your inventory is too full to hold any more arrow shaft."
-- (reported live 2026-11-29). The same holds for every fletch that uses up an
-- unstackable item: strung bows, gem tips, crossbows, battlestaves, ballistas.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/full_pack_fletching.lua \
--       --bots 1 --name fpf0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

return {
    id = "full_pack_fletching",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give knife 1",
        "::give logs 27",
    },

    run = function(t)
        t.ticks(2)
        t.check("setup.full", count(t, "logs") == 27, "logs " .. count(t, "logs"))
        t.player.use_item_on_item("knife", "logs")
        t.exec("shafts.menu", t.ui.make, "a", 1)
        t.ticks(6)
        t.check("shafts.made", count(t, "arrow_shaft") == 15 and count(t, "logs") == 26,
            "arrow shafts " .. count(t, "arrow_shaft") .. ", logs " .. count(t, "logs"))

        -- A full pack of unstrung shortbows and one bow string: the bow takes
        -- the unstrung bow's slot.
        t.cheat("::clearinv")
        t.cheat("::give bow_string 1")
        t.cheat("::give unstrung_shortbow 27")
        t.cheat("::maxstats")
        -- a level-up box per skill; a batch (a weak queue) waits while one is open
        for _ = 1, 40 do
            t.chat.close()
            t.ticks(1)
        end
        t.player.use_item_on_item("bow_string", "unstrung_shortbow")
        t.exec("bow.menu", t.ui.make, "a", 1)
        t.ticks(4)
        t.check("bow.strung", count(t, "shortbow") == 1 and count(t, "unstrung_shortbow") == 26,
            "shortbows " .. count(t, "shortbow") .. ", unstrung " .. count(t, "unstrung_shortbow"))
        t.finish(0)
    end,
}
