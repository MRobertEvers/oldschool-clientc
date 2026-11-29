-- pick_crop_walk: picking a crop steps the player onto it at WALK speed even
-- with the run orb on. RSProx index 4503 [5852] (a potato): the WALK opcode,
-- human_pickupfloor, move_speed=run and temp_move_speed=walk on the same
-- tick. Ours moves the player with a one-tile `p_teleport`
-- (player/scripts/pickup.rs2 ~pickup_loc_floor), a glide; before the encoder
-- gave a WALK glide its temp, the client ran the tile.
--
-- The bot cannot see extended info, so this run is the fixture for the wire
-- check: record it (--record) and replay it in the client with
-- TORIRS_NET_DEBUG=1, where the step onto the cabbage logs `traversal=1`.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/pick_crop_walk.lua \
--       --bots 1 --name crop0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function set_run(t, on)
    local _, run = t.var.server("varp173_option_run")
    if (run == 1) ~= on then
        local _, orb = t.ui.widget("orbs:runbutton")
        t.exec("run." .. (on and "on" or "off"), t.ui.invoke, orb, 1)
        t.ticks(1)
    end
end

return {
    id = "pick_crop_walk",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- The cabbage field west of Draynor Manor.
        "::tele 0_47_51_47_24",
    },

    run = function(t)
        t.ticks(3)
        set_run(t, true)
        local _, run = t.var.server("varp173_option_run")
        t.check("run.on", run == 1, "varp173_option_run " .. tostring(run))
        local cabbage, why = t.player.by_symbol("loc", "cabbage")
        t.check("cabbage.near", cabbage ~= nil, tostring(why))
        if not cabbage then return end
        t.ticklog.start()
        t.exec("pick", t.player.click_loc, "cabbage", 2)
        t.exec("picked", t.inv.await, "cabbage", 1, 20)
        t.ticks(3)
        t.check("picked.count", count(t, "cabbage") == 1, "cabbage " .. count(t, "cabbage"))
    end,
}
