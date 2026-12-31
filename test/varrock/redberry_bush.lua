-- redberry_bush: the wild redberry bushes south-east of Varrock
-- (areas/varrock/scripts/redberry_bush.rs2). The pick's shape is RSProx index
-- 213 [21014..21066]: picking_low on the op tick, the berry and synth `pick`
-- the tick after, "Your inventory is too full..." with no berry when full.
-- Here: two berries step the bush 23628 -> 23629 -> 23630, the empty bush
-- gives nothing, and a full pack gets nothing from the next full bush.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/varrock/redberry_bush.lua \
--       --bots 1 --name redberry0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local BUSH = { 3272, 3375, 0 }
local OTHER = { 3277, 3371, 0 }

local function count(t, name)
    local _, n = t.inv.count(name)
    return n
end

return {
    id = "redberry_bush",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
    },

    run = function(t)
        t.ticklog.start()
        t.exec("goto", t.player.goto_tile, 3272, 3374, 0)

        t.exec("pick1", t.player.click_loc, "fai_varrock_redberrybush_2", 1, { at = BUSH })
        t.exec("pick1.berry", t.inv.await, "redberries", 1, 8)

        t.exec("pick2", t.player.click_loc, "fai_varrock_redberrybush_1", 1, { at = BUSH })
        t.exec("pick2.berry", t.inv.await, "redberries", 2, 8)

        -- the bush is now the empty stage: its op answers, no berry
        t.exec("pick3.empty", t.player.click_loc, "fai_varrock_redberrybush_0", 1, { at = BUSH })
        t.ticks(4)
        t.check("pick3.noBerry", count(t, "redberries") == 2, "an empty bush gave a berry")

        -- a full pack: the other bush (still two berries) gives nothing
        t.cheat("::give bronze_arrow 1")
        for _ = 1, 25 do
            t.cheat("::give pot_empty 1")
        end
        t.ticks(1)
        t.exec("full.pick", t.player.click_loc, "fai_varrock_redberrybush_2", 1, { at = OTHER })
        t.ticks(6)
        t.check("full.noBerry", count(t, "redberries") == 2, "a full pack got a berry")
    end,
}
