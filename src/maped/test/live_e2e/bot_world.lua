-- The world end to end's bot (src/maped/test/live_e2e/run.sh on a world).
--
-- Logged in at Lumbridge (square m50_50) when the editor's RUNs land, and
-- never relogged: it only watches. Every few ticks it looks for what run.sh
-- puts beside it through the editor and says when that changes, as one row:
--
--   live_e2e.state  elder=<0|1> copy=<0|1> tick=<n>
--
--   elder  a thistle_elder (the torirs world's own npc) within RADIUS: run.sh
--          adds one to the world's edited spawns, RUNs, and later removes it
--   copy   an npc made by Copy to new from the elder, spawned while no elder
--          is: its name is new to this process's symbols (the boot's), so it
--          is found as the one npc in view the elder's name ("Elder Bramwen")
--          is on that is not the elder
--
-- A square edit is not watched here: this bot keeps the squares it decoded
-- at its login (it has no cache provider to drop them on CACHE_INVALIDATE),
-- so run.sh reads the server's reload line and counts the REBUILD the reload
-- owes the bot in its wire log instead.
-- The cheats run.sh sends this bot through the control link (live-cheat) are
-- answered by the server, not here. run.sh detaches, which stops the process.
local RADIUS = 15
local ELDER_NAME = "Elder Bramwen"

return {
    id = "live_e2e_world",
    fixture = "fresh_lumbridge.ini",
    setup = {},

    run = function(t)
        t.ticks(2)
        local function present_npc(sym)
            local result = t.npc.nearest(sym, RADIUS)
            return result == "ok" and 1 or 0
        end
        local function present_copy(elder)
            local result = t.npc.by_name(ELDER_NAME)
            return (result == "ok" and elder == 0) and 1 or 0
        end
        local shown = ""
        local tick = 0
        for _ = 1, 20000 do
            local elder = present_npc("thistle_elder")
            local state = string.format("elder=%d copy=%d", elder, present_copy(elder))
            if state ~= shown then
                shown = state
                t.check("live_e2e.state", true, state .. " tick=" .. tick)
            end
            t.ticks(3)
            tick = tick + 3
        end
        t.finish(0)
    end,
}
