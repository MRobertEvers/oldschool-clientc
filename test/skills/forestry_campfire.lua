-- Forester's Campfire (skill_firemaking/scripts/forestry_campfire.rs2), in the
-- order RSProx index 4405 [148..291] did it: light a fire, use logs on it (it
-- becomes the campfire with the first log), Check, Rest, Tend-to with the logs
-- left, then let it burn out to ashes. Read the timing with the tick log:
-- python3 tools/rsprox/ticklog_tells.py <session>/ticklog.tsv
local function has_line(t, since, text)
    local result, rows = t.chat.lines(since)
    if result ~= "ok" then
        return false
    end
    for _, row in ipairs(rows) do
        if string.find(row.text or "", text, 1, true) then
            return true
        end
    end
    return false
end

local function await_line(t, label, since, text, ticks)
    for _ = 1, ticks do
        if has_line(t, since, text) then
            t.expect(label, "ok", text)
            return
        end
        t.ticks(1)
    end
    t.expect(label, "missing", text)
end

-- Poll until fn() is true; a row either way.
local function wait_for(t, label, ticks, fn, detail)
    for i = 0, ticks do
        if fn() then
            t.expect(label, "ok", string.format("%s after %d tick(s)", detail, i))
            return true
        end
        t.ticks(1)
    end
    t.expect(label, "timeout", detail)
    return false
end

local function newest(t)
    local result, _, serial = t.chat.lines(0)
    return result == "ok" and serial or 0
end

return {
    id = "forestry_campfire",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {
        "::clearinv", "::setlevel firemaking 99",
        "::give tinderbox", "::give logs 6", "::give oak_logs 3",
        "::goto 3150 3300 0",
    },
    run = function(t)
        t.ticklog.start()
        t.ticks(2)
        t.ticklog.mark("light")
        t.player.use_item_on_item("tinderbox", "logs")
        wait_for(t, "fire.lit", 30, function()
            return t.world.loc_near("fire", 3) == "ok"
        end, "fire.lit")

        -- Five logs left: the use makes the campfire and adds all five (no
        -- panel for one type), the last with "You finish adding ...".
        local since = newest(t)
        t.ticklog.mark("use_logs")
        t.player.use_on("logs", t.player.by_symbol("loc", "fire"))
        wait_for(t, "campfire.made", 10, function()
            return t.world.loc_near("forestry_fire", 3) == "ok"
        end, "campfire.made")
        wait_for(t, "logs.burned", 60, function() return select(2, t.inv.count("logs")) == 0 end, "logs gone")
        await_line(t, "logs.finish", since, "You finish adding the Logs to the fire.", 5)

        t.ticklog.mark("check")
        t.player.click_loc("forestry_fire", 2)
        t.ticks(2)
        local text = t.chat.text() or ""
        t.expect("check.line", text ~= "" and "ok" or "empty", text)
        t.chat.close()

        since = newest(t)
        t.ticklog.mark("rest")
        t.player.click_loc("forestry_fire", 3)
        await_line(t, "rest.line", since, "You rest by the welcoming fire.", 6)

        since = newest(t)
        t.ticklog.mark("tend")
        t.player.click_loc("forestry_fire", 1)
        wait_for(t, "oak.burned", 60, function() return select(2, t.inv.count("oak_logs")) == 0 end, "oak gone")
        await_line(t, "oak.finish", since, "You finish adding the Oak logs to the fire.", 5)

        -- Lighting logs on the campfire's own tile is refused: a fire is
        -- blockwalk=0, so the tile is walkable, and before ~area_allow_loc_add
        -- looked for a fire there the new fire replaced the campfire.
        local cr, camp = t.world.loc_near("forestry_fire", 3)
        t.expect("onCampfire.found", cr, camp and (camp.tile_x .. "," .. camp.tile_z) or tostring(camp))
        if cr == "ok" then
            t.cheat("::give logs 1")
            t.player.goto_tile(camp.tile_x, camp.tile_z, 0)
            local fr, ft = t.world.tile()
            t.expect("onCampfire.standing",
                (fr == "ok" and ft.x == camp.tile_x and ft.z == camp.tile_z) and "ok" or "elsewhere",
                fr == "ok" and (ft.x .. "," .. ft.z) or tostring(fr))
            since = newest(t)
            t.ticklog.mark("light_on_campfire")
            t.player.use_item_on_item("tinderbox", "logs")
            await_line(t, "onCampfire.refused", since, "You can't light a fire here.", 6)
            t.ticks(6)
            t.expect("onCampfire.noFire",
                t.world.loc_near("fire", 1, { at = { camp.tile_x, camp.tile_z, 0 } }) ~= "ok"
                    and "ok" or "lit", "no plain fire on the campfire's tile")
            t.expect("onCampfire.kept", t.world.loc_near("forestry_fire", 3) == "ok" and "ok" or "gone",
                "the campfire still stands")
            t.expect("onCampfire.logsKept", select(2, t.inv.count("logs")) == 1 and "ok" or "used",
                "the log stays in the backpack")
        end

        -- Made with logs (102) + 4 logs (12) + 3 oak (30): it burns out on its
        -- own, and leaves ashes on its tile.
        t.ticklog.mark("burn_out")
        wait_for(t, "campfire.gone", 200, function()
            return t.world.loc_near("forestry_fire", 3) ~= "ok"
        end, "campfire.gone")
        wait_for(t, "ashes", 5, function()
            return t.world.obj_near("ashes", 3) == "ok"
        end, "ashes")
    end,
}
