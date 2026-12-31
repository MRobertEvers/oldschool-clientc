-- A batch in the pottery oven: every item comes out, not only the first.
--
-- The items after the first are fired by a weak queue, and a queue has no
-- active loc. The oven was read there (the Varrock diary's bowl), so from
-- 2026-11-29 to 12-31 the second item of a batch went into the oven, was
-- taken from the pack, and the script ended before the bowl came out.
--
--     torirsserver --scriptrun test/quests/_pottery_batch.lua --fixture fresh_lumbridge.ini
return {
    id = "pottery_batch",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {
        "::clearinv",
        "::give bowl_unfired 3",
        "::setlevel crafting 99",
        "::tele 0_48_53_13_16",
    },

    run = function(t)
        t.ticks(3)
        local function count(name)
            local _, n = t.inv.count(name)
            return n or 0
        end

        t.player.click_loc("fai_barbarian_pottery_oven", 1)
        t.exec("oven.menu", t.ui.await_open, "skillmulti", 10)
        -- One kind held: skillmulti's first cell, All.
        local found, cell = t.ui.widget("skillmulti:c")
        t.check("oven.pick", t.ui.invoke(cell, 1), "skillmulti:c " .. tostring(found))
        -- One every 7 ticks. Crafting 99 cracks none (180..800 of 256).
        t.ticks(24)
        t.check("three_bowls", (count("bowl_empty") == 3 and count("bowl_unfired") == 0) and "ok" or "hollow",
            "bowls " .. count("bowl_empty") .. ", unfired " .. count("bowl_unfired"))
    end,
}
