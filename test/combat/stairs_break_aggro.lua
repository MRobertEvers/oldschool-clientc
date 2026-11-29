-- stairs_break_aggro: a fight is broken by changing floor for more than one
-- of the npc's turns, and kept through a round trip inside one tick
-- (ToriRSServer_CombatNpcTick, torirs_server_combat.c).
--
-- The recording is the owner's blackjacking session at Pollnivneach, RSProx
-- index 4543: the bandit swings at the recorder, the recorder climbs the
-- house's ladder (feud_ladder 3364,3003) and comes back 6 to 14 ticks later
-- ([1432..1438], [2220..2226], [768..782], ...), and every time the bandit is
-- re-added with no facing, does not swing, and the knock-out is allowed. The
-- shortest recorded break is two turns: the renegade knight of index 4433
-- [1310..1312] squares up under the player's tile on the first and is re-added
-- without a face on the second. No recording has a one-tick round trip; it is
-- kept by the same count (the npc's next turn finds the player home).
--
-- A man stands in for the bandit: he swings only back (not aggressive), so a
-- hit after a return is the old fight still running, never a new one.
--   TORIRSSERVER_DEV=1 ./src/build_<you>_opt/torirsserver --scriptrun \
--       test/combat/stairs_break_aggro.lua --bots 1 --name sba1 --ticks 600 \
--       --fixture test/raids/fixtures/fresh_lumbridge.ini

local LADDER = { 3364, 3003 }
local FOOT = { 3364, 3002 }

local function now(t)
    local _, tick = t.tick()
    return tick or 0
end

local function man_slot(t)
    local result, detail, rows = t.npc.tiles("man", 20)
    if result ~= "ok" then
        return nil, detail
    end
    for i = 1, #rows do
        if math.abs(rows[i].x - FOOT[1]) <= 3 and math.abs(rows[i].z - FOOT[2]) <= 3 then
            return rows[i].slot, detail
        end
    end
    return nil, detail
end

-- Hits on the player on ticks >= since.
local function hits_since(t, since)
    local _, rows = t.ticklog.rows({ kind = "hit_player" })
    local n = 0
    for _, row in ipairs(rows or {}) do
        if row.tick >= since then
            n = n + 1
        end
    end
    return n
end

-- The man swinging at the player: the player hits him once, and his
-- retaliation is waited for. Auto-retaliate is off, so from then on the man's
-- swings are the only fight there is.
-- The man is found again each time: a return from upstairs re-adds him under
-- a new client slot.
local function engage(t, label)
    local since = now(t)
    local slot, slot_text = man_slot(t)
    t.check(label .. ".man", slot ~= nil, tostring(slot_text))
    local r, d = t.player.attack("man", 2, 6, { slot = slot })
    t.note(label .. ".attack: " .. tostring(r) .. " " .. tostring(d))
    for _ = 1, 16 do
        if hits_since(t, since) > 0 then
            break
        end
        t.ticks(1)
    end
    t.check(label .. ".engaged", hits_since(t, since) > 0, "the man never swung back")
end

-- Ticks the player spent on level 1 since `since`: from the first player_tile
-- row on level 1 to the first one back on level 0.
local function ticks_upstairs(t, since)
    local _, rows = t.ticklog.rows({ kind = "player_tile" })
    local up, down
    for _, row in ipairs(rows or {}) do
        if row.tick >= since then
            if up == nil and row.level == 1 then
                up = row.tick
            elseif up ~= nil and down == nil and row.level == 0 then
                down = row.tick
            end
        end
    end
    if up == nil or down == nil then
        return -1
    end
    return down - up
end

-- The man's client row (nil when he is not in view).
local function man_row(t)
    local slot = man_slot(t)
    if slot == nil then
        return nil
    end
    local r, row = t.npc.state({ slot = slot })
    if r ~= "ok" then
        return nil
    end
    return row
end

-- The house's floor, the tiles the recorder stood on (4543).
local FLOOR = { { 3363, 3000 }, { 3363, 3001 }, { 3363, 3002 }, { 3364, 3000 }, { 3364, 3001 }, { 3364, 3002 } }

-- After the player is home again, judged over 10 ticks (the man's attackrate
-- 4, twice over). `left` is the tick before the player went up; `kept` says
-- whether the fight must still be on.
--
-- A man left standing in the player's square cannot swing and does not step
-- out, Jagex's or ours: the recorder steps off him (index 4536 [4039..4042]).
-- So the player steps to a square beside him first, and a fight that is still
-- on swings from there.
local function judge(t, label, left, kept)
    local row = man_row(t)
    local _, here = t.world.tile()
    if row ~= nil and here ~= nil and row.x == here.x and row.z == here.z then
        for _, tile in ipairs(FLOOR) do
            if math.abs(tile[1] - row.x) + math.abs(tile[2] - row.z) == 1 then
                t.player.walk_to(tile[1], tile[2], 4)
                break
            end
        end
    end
    local since = now(t)
    t.ticks(10)
    local hits = hits_since(t, since)
    row = man_row(t)
    local facing = row ~= nil and row.facing or nil
    local faced = facing ~= nil and facing >= 32768
    -- On the wire: the face reset the drop sends, while the player is away.
    local resets = 0
    local world_result, world_slot = t.ticklog.slot(man_slot(t))
    if world_result == "ok" then
        local _, faces = t.ticklog.rows({ kind = "npc_face", slot = world_slot })
        for _, face in ipairs(faces or {}) do
            if face.tick > left and face.tick < since and face.x == -1 and face.z == -1 then
                resets = resets + 1
            end
        end
    end
    local text = string.format("%d hits in 10 ticks after the return, facing %s, %d face resets while away",
        hits, tostring(facing), resets)
    if kept then
        t.check(label .. ".still_fighting", hits > 0 and faced and resets == 0, text)
    else
        t.check(label .. ".fight_broken", hits == 0 and not faced and resets == 1, text)
    end
end

-- A round trip by cheat: `away` ticks on level 1, then home.
local function round_trip(t, label, away)
    local left = now(t)
    t.cheat(string.format("::goto %d %d 1", FOOT[1], FOOT[2]), false)
    t.ticks(away)
    t.cheat(string.format("::goto %d %d 0", FOOT[1], FOOT[2]), false)
    t.ticks(1)
    local up = ticks_upstairs(t, left)
    t.check(label .. ".away_ticks", up == away, string.format("%d ticks on level 1, want %d", up, away))
    return left
end

return {
    id = "stairs_break_aggro",
    fixture = "fresh_lumbridge.ini",
    max_frames = 30000,
    setup = {
        "::clearinv", "::setlevel hitpoints 99", "::setlevel defence 99",
        "::setlevel attack 1", "::setlevel strength 1", "::goto 3363 3001 0",
    },
    run = function(t)
        t.ticklog.start()
        t.cheat("setvar varp172_option_nodef 1", false)
        t.cheat("::spawn man", false)
        t.ticks(2)
        local man, man_text = man_slot(t)
        t.check("setup.man", man ~= nil, tostring(man_text))
        if not man then
            return
        end

        -- 1. The recorded flow: up the ladder mid-fight, back down after the
        --    recorder's shortest stay (4543 [1432..1438]: 6 ticks up).
        engage(t, "ladder")
        local left = now(t)
        local r, d = t.player.climb({ loc = "feud_ladder", at = { LADDER[1], LADDER[2], 0 },
            dest = { FOOT[1], FOOT[2], 1 }, slack = 1, ticks = 20 })
        t.check("ladder.up", r == "ok", tostring(d))
        t.ticks(4)
        r, d = t.player.climb({ loc = "feud_laddertop_norim", at = { LADDER[1], LADDER[2], 1 },
            dest = { FOOT[1], FOOT[2], 0 }, slack = 1, ticks = 20 })
        t.check("ladder.down", r == "ok", tostring(d))
        judge(t, "ladder", left, false)

        -- 2. Away for two ticks: more than one turn, the fight is over.
        engage(t, "two_ticks")
        judge(t, "two_ticks", round_trip(t, "two_ticks", 2), false)

        -- 3. Away for one tick: the npc's next turn finds the player home and
        --    the fight goes on.
        engage(t, "one_tick")
        judge(t, "one_tick", round_trip(t, "one_tick", 1), true)
    end,
}
