-- Jewellery at a furnace by the clicks a player makes: the bar on the furnace,
-- the product on the panel. The panel closes on the click (RSProx index 4567,
-- 4477 [2648]) and the item comes after it; while the panel stayed open nothing
-- was made (content ff6097ef95 .. 291e513f9c). The slayer ring asks its
-- quantity in the make-menu first, over the gold panel.
--
-- Al Kharid's furnace. A client test: the panels are pressed as widgets.

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local ROWS = {
    { id = "gold", bar = "gold_bar", with = "ring_mould", panel = "crafting_gold", cell = "gold_ring", makes = "gold_ring" },
    { id = "silver", bar = "silver_bar", with = "unholy_symbol_mould", panel = "silver_crafting", cell = "unholy_symbol", makes = "nostringsnake" },
    { id = "slayer", bar = "gold_bar", with = "ring_mould", gem = "slayer_gem", panel = "crafting_gold", cell = "slayer_ring", makes = "slayer_ring_8", menu = true },
}

return {
    id = "furnace_jewellery",
    fixture = "fresh_lumbridge.ini",
    -- ::setlevel, not ::maxstats: that one leaves a level-up box per skill, and
    -- a weak queue entry waits while one is open.
    setup = { "::clearinv", "::setlevel crafting 99" },

    run = function(t)
        t.exec("goto", t.player.goto_tile, 3275, 3186, 0)
        for _, r in ipairs(ROWS) do
            t.cheat("::clearinv")
            t.cheat("::give " .. r.bar .. " 2")
            t.cheat("::give " .. r.with .. " 1")
            if r.gem then t.cheat("::give " .. r.gem .. " 2") end
            t.ticks(2)
            local fr, furnace = t.world.loc_near("fai_falador_furnace", 10, { level = "here" })
            t.check(r.id .. ".furnace", fr == "ok", tostring(fr))
            t.player.use_on(r.bar, furnace)
            t.exec(r.id .. ".panel", t.ui.await_open, r.panel, 10)
            local _, cell = t.ui.widget(r.panel .. ":" .. r.cell)
            t.exec(r.id .. ".click", t.ui.invoke, cell, 1)
            if r.menu then
                t.exec(r.id .. ".menu", t.ui.make, "a", 1)
            end
            t.exec(r.id .. ".made", t.inv.await, r.makes, 1, 8)
            t.check(r.id .. ".closed", t.ui.await_close(r.panel, 2) == "ok", r.panel .. " closed")
            t.ticks(6)
            t.check(r.id .. ".one", count(t, r.makes) == 1 and count(t, r.bar) == 1 and count(t, r.with) == 1
                and (not r.gem or count(t, r.gem) == 1),
                r.makes .. " " .. count(t, r.makes) .. ", " .. r.bar .. " " .. count(t, r.bar) .. ", " .. r.with .. " " .. count(t, r.with)
                .. (r.gem and (", " .. r.gem .. " " .. count(t, r.gem)) or ""))
        end
    end,
}
