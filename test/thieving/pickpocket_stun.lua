-- pickpocket_stun: the pickpocket's cadence, coin pouch and stun, against
-- RSProx (skill_thieving/scripts/thieving.rs2 [proc,thieving_stun]).
--
--   * cadence: clicked every tick, attempts are never one tick apart
--     (4543/4541: 1,000+ attempts, every click on A+1 ran on A+2);
--   * pouch: a man pays pickpocket_coin_pouch_citizen, not coins (4444 [801]);
--   * stun, S = the "You've been stunned!" tick: clicked every tick, the next
--     attempt is on S+7 (334 [145]->[152]); walked every tick, the first step
--     is on S+8 (4536 [4083]->[4091]) and "You're stunned!" comes before it.
--
-- Clicks go through api_drive.world_op / move_to (t.drive.api()) once a
-- tick, never the fenced t.player helpers, which wait out the delay this test
-- measures.

local api_drive

local function server_tick(t)
    local _, n = t.tick()
    return n
end

-- Lines newer than `since`, oldest first, and the new floor.
local function new_lines(since)
    local result, rows = api_drive.messages()
    local out, top = {}, since
    if result == "ok" then
        for i = #rows, 1, -1 do
            if rows[i].serial > since then
                out[#out + 1] = rows[i].text
                if rows[i].serial > top then
                    top = rows[i].serial
                end
            end
        end
    end
    return out, top
end

-- Run `act` once a tick for up to `ticks` ticks, logging {tick, text}. Stop
-- after the tick on which `stop(text)` holds; true when it did.
local function each_tick(t, ticks, log, act, stop)
    local _, since = api_drive.message_serial()
    for _ = 1, ticks do
        act()
        t.ticks(1)
        local lines
        lines, since = new_lines(since)
        local now = server_tick(t)
        local hit = false
        for _, text in ipairs(lines) do
            log[#log + 1] = { tick = now, text = text }
            if stop and stop(text) then
                hit = true
            end
        end
        if hit then
            return true, now
        end
    end
    return false, nil
end

local function first_after(log, tick, text)
    for _, row in ipairs(log) do
        if row.tick > tick and string.find(row.text, text, 1, true) then
            return row.tick
        end
    end
    return nil
end

return {
    id = "pickpocket_stun",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {
        "::clearinv",
        "::setlevel thieving 99",
        "::setlevel hitpoints 99",
        "::goto 1741 3615 0",
    },
    run = function(t)
        api_drive = t.drive.api()
        t.ticks(3)
        local man = t.player.by_symbol("npc", "zeah_man")
        t.check("man.symbol", man ~= nil, "zeah_man resolves")
        if man == nil then
            return
        end
        local function pick()
            api_drive.world_op("npc", man.id, 3)
        end
        local function stunned(text)
            return text == "You've been stunned!"
        end

        -- Cadence and pouch, at 99 (a failure resets the pair, see below).
        local log = {}
        each_tick(t, 24, log, pick, nil)
        local attempts, gaps, ones = 0, {}, 0
        local last = nil
        for _, row in ipairs(log) do
            if string.find(row.text, "You attempt to pick", 1, true) then
                attempts = attempts + 1
                if last then
                    gaps[#gaps + 1] = row.tick - last
                    if row.tick - last < 2 then
                        ones = ones + 1
                    end
                end
                last = row.tick
            elseif string.find(row.text, "You fail to pick", 1, true) then
                last = nil
            end
        end
        t.check("cadence.attempts", attempts >= 6, "attempts in 24 clicked ticks: " .. attempts)
        t.check("cadence.two_ticks", ones == 0,
            "attempt gaps " .. table.concat(gaps, ",") .. " (none may be under 2)")
        local _, pouches = t.inv.count("pickpocket_coin_pouch_citizen")
        local _, coins = t.inv.count("coins")
        t.check("pouch.citizen", (pouches or 0) > 0, "citizen pouches " .. tostring(pouches))
        t.check("pouch.no_coins", (coins or 0) == 0, "coins " .. tostring(coins))

        -- Stun, clicked through: the next attempt lands on S+7.
        t.cheat("::setlevel thieving 1")
        t.ticks(2)
        log = {}
        local got, s = each_tick(t, 300, log, pick, stunned)
        t.check("stun.seen", got, "a failure within 300 clicked ticks")
        if not got then
            return
        end
        each_tick(t, 12, log, pick, nil)
        local again = first_after(log, s, "You attempt to pick")
        t.check("stun.repick_s7", again == s + 7,
            string.format("stunned on %d, next attempt on %s (want %d)", s, tostring(again), s + 7))

        -- Stun, walked through: no step before S+8, "You're stunned!" first.
        log = {}
        got, s = each_tick(t, 300, log, pick, stunned)
        t.check("stun2.seen", got, "a second failure within 300 clicked ticks")
        if not got then
            return
        end
        local _, here = api_drive.player_tile()
        local moved_on = nil
        local walk_log = {}
        local _, since = api_drive.message_serial()
        for _ = 1, 12 do
            api_drive.move_to(here.x + 4, here.z)
            t.ticks(1)
            local lines
            lines, since = new_lines(since)
            local now = server_tick(t)
            for _, text in ipairs(lines) do
                walk_log[#walk_log + 1] = { tick = now, text = text }
            end
            local _, tile = api_drive.player_tile()
            if moved_on == nil and (tile.x ~= here.x or tile.z ~= here.z) then
                moved_on = now
            end
        end
        t.check("stun.walk_s8", moved_on == s + 8,
            string.format("stunned on %d, first step on %s (want %d)", s, tostring(moved_on), s + 8))
        local said = first_after(walk_log, s - 1, "You're stunned!")
        t.check("stun.walk_line", said ~= nil and moved_on ~= nil and said < moved_on,
            string.format("\"You're stunned!\" on %s, step on %s", tostring(said), tostring(moved_on)))
    end,
}
