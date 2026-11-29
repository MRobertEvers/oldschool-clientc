-- makex_interrupt: walking away ends a Make-X batch. Jagex runs each item as a
-- WEAK queue entry, and any click (a walk, an op, an interface) clears the
-- weak queue (RuneDocs "Weak - cancelled by movement ... Make-X"; LostCity's
-- clearPendingAction -> closeModal -> weakQueue.clear() on every click
-- handler, and its cut_logs' weakqueue*(fletch_logs, ...)). Ours held the
-- player in a p_delay loop through the whole batch, so a walk did nothing.
--
-- Each row starts a batch of several, lets the first item land, walks two
-- tiles, and checks the batch stopped well short of the end.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/makex_interrupt.lua \
--       --bots 1 --name mxi0 --ticks 3000 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

-- { id, give, use = { selected, target }, product, full = what a batch of 5 would make }
local ROWS = {
    { id = "arrowShafts", give = { { "knife", 1 }, { "logs", 8 } }, use = { "knife", "logs" },
      product = "arrow_shaft", full = 75 },
    { id = "stringBows", give = { { "bow_string", 8 }, { "unstrung_shortbow", 8 } }, use = { "bow_string", "unstrung_shortbow" },
      product = "shortbow", full = 5 },
    { id = "cutSapphires", give = { { "chisel", 1 }, { "uncut_sapphire", 8 } }, use = { "chisel", "uncut_sapphire" },
      product = "sapphire", full = 5 },
    { id = "unfPotions", give = { { "vial_water", 8 }, { "guam_leaf", 8 } }, use = { "guam_leaf", "vial_water" },
      product = "guamvial", full = 5 },
    { id = "stringAmulets", give = { { "ball_of_wool", 8 }, { "unstrung_gold_amulet", 8 } },
      use = { "ball_of_wool", "unstrung_gold_amulet" }, product = "strung_gold_amulet", full = 5 },
    { id = "headlessArrows", give = { { "feather", 150 }, { "arrow_shaft", 150 } }, use = { "feather", "arrow_shaft" },
      product = "headless_arrow", full = 75 },
    { id = "gemTips", give = { { "chisel", 1 }, { "sapphire", 6 } }, use = { "chisel", "sapphire" },
      product = "xbows_bolt_tips_sapphire", full = 60 },
}

return {
    id = "makex_interrupt",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::god 1", "::maxstats", "::setvar varp80_druidquest 4" },

    run = function(t)
        t.ticks(2)
        -- ::maxstats queues a level-up box per skill; a weak queue waits while a
        -- box is open (as the reference's does), so clear them all first.
        for _ = 1, 40 do
            t.chat.close()
            t.ticks(1)
        end
        for _, r in ipairs(ROWS) do
            t.chat.close()
            t.cheat("::tele 0_50_50_22_18")
            t.cheat("::clearinv")
            for _, g in ipairs(r.give) do
                t.cheat("::give " .. g[1] .. " " .. g[2])
            end
            t.ticks(2)
            t.player.use_item_on_item(r.use[1], r.use[2])
            -- 5: a button every menu mode has (the plain-bar modes offer 1/5/10/X/All)
            t.exec(r.id .. ".menu", t.ui.make, "a", 5)
            -- the first item lands within a few ticks
            local first = 0
            for _ = 1, 8 do
                t.ticks(1)
                first = count(t, r.product)
                if first > 0 then break end
            end
            local _, here = t.world.tile()
            t.exec(r.id .. ".walk", t.player.goto_tile, here.x + 2, here.z, here.level)
            t.ticks(12)
            local made = count(t, r.product)
            t.check(r.id .. ".started", first > 0, "first item " .. first)
            t.check(r.id .. ".stopped", made < r.full and made <= first * 3,
                r.product .. ": " .. first .. " when the walk began, " .. made .. " after (a full batch makes " .. r.full .. ")")
        end
        t.chat.close()
        t.finish(0)
    end,
}
