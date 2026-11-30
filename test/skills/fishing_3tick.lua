-- fishing_3tick: fly fishing at Barbarian Village against RSProx index
-- 4690..4694 (rev 243, 2026-11-26..28; docs/rsprox-analysis/skilling/
-- skilling_2026-11-30.md "Fly fishing"):
--   * a click: human_fishing_casting (622) on its own tick and one spam line,
--     "You cast out your line...<br>You attempt to catch a fish."
--     (561 of 567 clicks in 4692); no sound;
--   * an expired clock rolls at click+4 (human_fish_onspot 623 on every
--     roll, caught or not), then every 5 ticks (843 gaps of 5);
--   * herb tar on swamp tar (human_salamander_tar_grind 5249) on T, a click
--     on T+1, the roll on T+2 (2,883 rolls); the click cuts the tar's mix
--     short, so the herb is never used.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/skills/fishing_3tick.lua --bots 1 \
--       --name fish3t --ticks 600 --session /tmp/fish3t --fixture test/raids/fixtures/fresh_lumbridge.ini

local SEQ_CAST, SEQ_ROLL, SEQ_GRIND = 622, 623, 5249
local SPOT = "0_48_53_freshfish"
local LINE = "You cast out your line...<br>You attempt to catch a fish."

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function tick(t)
    local _, n = t.tick()
    return n
end

local function ticks_of(t, seq, from, to)
    local _, rows = t.ticklog.rows({ kind = "player_anim" })
    local out = {}
    for _, r in ipairs(rows or {}) do
        if r.seq == seq and r.tick >= from and r.tick <= to and out[#out] ~= r.tick then
            out[#out + 1] = r.tick
        end
    end
    return out
end

local function join(list)
    local s = {}
    for i, v in ipairs(list) do s[i] = tostring(v) end
    return table.concat(s, ",")
end

return {
    id = "fishing_3tick",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel fishing 51",
        "::setlevel herblore 57",
        "::setvar varp80_druidquest ^druid_complete",
        "::setlevel hitpoints 99",
        "::goto 3109 3433 0",
        "::give fly_fishing_rod 1",
        "::give feather 2000",
        "::give pestle_and_mortar 1",
        "::give swamp_tar 300",
        "::give tarromin 1",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()

        -- Plain fishing: cast on the click, rolls at +4 and every 5 after.
        t.ticklog.mark("plain")
        local p0 = tick(t)
        t.player.talk_to(SPOT, 1)
        t.ticks(16)
        local p1 = tick(t)
        local casts = ticks_of(t, SEQ_CAST, p0, p1)
        local rolls = ticks_of(t, SEQ_ROLL, p0, p1)
        t.check("plain.cast", #casts >= 1, "casts " .. join(casts))
        local c = casts[#casts] or -100
        local ok = #rolls >= 3 and rolls[1] == c + 4 and rolls[2] == c + 9 and rolls[3] == c + 14
        t.check("plain.rolls", ok, "cast " .. tostring(c) .. ", rolls " .. join(rolls))
        t.check("plain.line", t.msg.expect(LINE))

        -- 3-tick: tar, click, roll; repeated. An empty pack first, so the catches of
        -- either phase cannot fill it (a full pack stops the rolls, as recorded).
        t.cheat("::clearinv")
        t.cheat("::give fly_fishing_rod 1")
        t.cheat("::give feather 2000")
        t.cheat("::give pestle_and_mortar 1")
        t.cheat("::give swamp_tar 300")
        t.cheat("::give tarromin 1")
        t.ticks(2)
        t.ticklog.mark("3tick")
        local q0 = tick(t)
        -- The settled verbs (use_item_on_item, talk_to) wait for an answer, and
        -- the tar's answer is the mix two ticks on: the rhythm needs the raw
        -- presses, one per tick, as the recorder's client sends them.
        local spot = t.player.by_symbol("npc", SPOT)
        for _ = 1, 10 do
            t.player.use_item_on_item("tarromin", "swamp_tar", { settle = false })
            t.ticks(1)
            t.drive.op(spot, 1)
            t.ticks(2)
        end
        t.ticks(3)
        local q1 = tick(t)
        local grinds = ticks_of(t, SEQ_GRIND, q0, q1)
        casts = ticks_of(t, SEQ_CAST, q0, q1)
        rolls = ticks_of(t, SEQ_ROLL, q0, q1)
        local roll_at = {}
        for _, r in ipairs(rolls) do roll_at[r] = true end
        local cast_at = {}
        for _, k in ipairs(casts) do cast_at[k] = true end
        -- Every grind with a cast on T or T+1 (a cast on T hides the grind's seq,
        -- one seq per tick; the tick log keeps both) must roll on T+2.
        local paired, hit, miss = 0, 0, {}
        for _, g in ipairs(grinds) do
            if cast_at[g] or cast_at[g + 1] then
                paired = paired + 1
                if roll_at[g + 2] then hit = hit + 1 else miss[#miss + 1] = g end
            end
        end
        t.check("3tick.rhythm", paired >= 5 and hit == paired,
            "grinds " .. join(grinds) .. "; casts " .. join(casts) .. "; rolls " .. join(rolls)
            .. "; paired " .. paired .. ", rolled on T+2 " .. hit .. ", missed " .. join(miss))
        t.check("3tick.herb_kept", count(t, "tarromin") == 1 and count(t, "salamander_tar_red") == 0,
            "tarromin " .. count(t, "tarromin") .. ", tarromin tar " .. count(t, "salamander_tar_red"))
        t.ticklog.mark("end")
    end,
}
