-- Lumbridge's cows moo (flavour_text/cows.rs2): graze, "Moo" and cow_atmospheric on one
-- tick, 70..89 ticks apart or a whole number of missed turns.
return {
    id = "cow_moo",
    fixture = "fresh_lumbridge.ini",
    setup = {},
    run = function(t)
        t.ticklog.start()
        t.exec("field", t.player.goto_tile, 3258, 3270, 0)
        t.ticks(400)
        local _, says = t.ticklog.rows({ kind = "npc_say", text = "Moo" })
        local last, bad, gaps = {}, 0, 0
        for _, r in ipairs(says or {}) do
            local before = last[r.slot]
            if before then
                local gap, fits = r.tick - before, false
                gaps = gaps + 1
                for n = 1, 6 do
                    if gap >= 70 * n and gap <= 89 * n then fits = true end
                end
                if not fits then bad = bad + 1 end
            end
            last[r.slot] = r.tick
        end
        t.check("cow.moos", #(says or {}) >= 10 and "ok" or "hollow", #(says or {}) .. " in 400 ticks")
        t.check("cow.gaps", gaps > 0 and bad == 0 and "ok" or "mismatch", gaps .. " gaps, " .. bad .. " outside 70..89 a turn")
    end,
}
