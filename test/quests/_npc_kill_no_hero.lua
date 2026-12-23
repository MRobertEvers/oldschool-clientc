-- A death no player had a part in has no hero: Tree Gnome Village's battlefield, where gnomes
-- and khazard troops kill each other round a player who touches nobody. RSProx index 4394: 20
-- soldier deaths, not one object dropped. Before 2026-12-23 every one left bones, and could
-- leave a clue scroll and slayer credit, to whichever player the npc phase had last bound.
return {
    id = "npc_kill_no_hero",
    fixture = "fresh_lumbridge.ini",
    setup = { "::god" },
    run = function(t)
        t.ticklog.start()
        t.exec("field", t.player.goto_tile, 2524, 3230, 0)
        t.ticks(600)
        local _, deaths = t.ticklog.rows({ kind = "npc_death" })
        local _, drops = t.ticklog.rows({ kind = "obj_add" })
        t.check("field.deaths", #(deaths or {}) >= 5 and "ok" or "hollow", #(deaths or {}) .. " npc deaths")
        t.check("field.no_drops", #(drops or {}) == 0 and "ok" or "mismatch", #(drops or {}) .. " objects dropped")
    end,
}
