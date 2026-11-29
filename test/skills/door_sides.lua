-- door_sides: gates that ask something of a player read WHICH SIDE the player
-- is on from ~check_axis, which only says "on the door's own tile". Whether
-- that tile is inside depends on where the map put the wall, and four doors
-- had it backwards (2026-11-29 audit): each let a fresh character in from
-- outside and refused the way out.
--
-- A fresh character (no levels, no quests) clicks each door from both sides.
-- The refusing side must be the OUTSIDE; the way out must always open.
--
--   bravekdoorshut      RSProx 4360 [971] refused from the hall, [1045] out
--   fishguilddoor       RSProx 1139 [9187] in from the south; 3907 [1389] out
--   wcguild_gatel       the guild is x 1563..1657, gates at x 1562 and 1657
--   shantay_prisondoor  RSProx 4448 [1406] out of the cell (it never moved)
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/door_sides.lua \
--       --bots 1 --name doors0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
local OPEN = { [0] = { -1, 0 }, [1] = { 0, 1 }, [2] = { 1, 0 }, [3] = { 0, -1 } }

-- inside = "own" (the door's tile) or "far" (the tile across the wall);
-- out_refuses: the line the refusal from outside shows.
local DOORS = {
    { id = "bravek", loc = "bravekdoorshut", x = 2530, z = 3314, angle = 0, inside = "own",
      refuses = "Go away, I'm busy" },
    { id = "fishguild", loc = "fishguilddoor", x = 2611, z = 3394, angle = 3, inside = "own",
      refuses = "only the top fishers" },
    { id = "wcguild.west", loc = "wcguild_gatel", x = 1562, z = 3488, angle = 2, inside = "far",
      refuses = "Woodcutting level of 60" },
    { id = "wcguild.east", loc = "wcguild_gatel", x = 1657, z = 3505, angle = 2, inside = "own",
      refuses = "Woodcutting level of 60" },
}

local function tele(x, z)
    return string.format("::tele 0_%d_%d_%d_%d", x // 64, z // 64, x % 64, z % 64)
end

-- From one tile back on `side` ("own" or "far"), click the door; the tile the
-- player ends on and the lines since.
local function press(t, d, side)
    local n = OPEN[d.angle]
    local back = side == "own" and -1 or 2
    t.chat.close()
    t.cheat(tele(d.x + back * n[1], d.z + back * n[2]))
    t.ticks(2)
    local since = t.player._message_serial() or 0
    t.player.click_loc(d.loc, 1, { at = { d.x, d.z, 0 } })
    t.ticks(7)
    local _, tile = t.world.tile()
    local text = {}
    local lr, rows = t.chat.lines(since)
    if lr == "ok" then
        for _, m in ipairs(rows) do
            text[#text + 1] = m.text or ""
        end
    end
    -- 0 or less: the door's own side; 1 or more: across the wall
    local s = tile and ((tile.x - d.x) * n[1] + (tile.z - d.z) * n[2]) or nil
    local on = s ~= nil and ((s <= 0) and "own" or "far") or "?"
    return on, table.concat(text, " // "), tile
end

return {
    id = "door_sides",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::god 1" },

    run = function(t)
        t.ticks(2)
        for _, d in ipairs(DOORS) do
            local outside = d.inside == "own" and "far" or "own"
            local ended, text = press(t, d, outside)
            t.check(d.id .. ".refusedFromOutside", ended == outside and string.find(text, d.refuses, 1, true) ~= nil,
                "from outside ended on the " .. ended .. " side: " .. text)
            ended, text = press(t, d, d.inside)
            t.check(d.id .. ".outFromInside", ended == outside,
                "from inside ended on the " .. ended .. " side: " .. text)
        end

        -- Shantay's cell (not jailed): the door is the cell's east wall and
        -- its own tile the cell's last; from the cell the player steps out.
        local jail = { loc = "shantay_prisondoor", x = 3297, z = 3124, angle = 2 }
        local ended = press(t, jail, "own")
        t.check("shantayJail.outFromCell", ended == "far", "from the cell ended on the " .. ended .. " side")
        t.chat.close()
        t.finish(0)
    end,
}
