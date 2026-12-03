-- mining_3tick: the mining click's frame and 3-tick granite, against RSProx
-- index 4714, 4719, 4724..4727 (rev 243, 2026-12-01..02;
-- docs/rsprox-analysis/skilling/mining_2026-12-03.md):
--   * every mining line is spam (type 105): "You swing your pick at the
--     rock.", "You manage to mine some iron.", "You manage to quarry some
--     granite.";
--   * the swing line goes out ONCE per click (4665: 159 lines for 626
--     pay-dirt), never again on the attempts that follow;
--   * standing beside an iron rock (4714 [817..822]): the swing on the op
--     tick O, the line on O+1, the first attempt on O+2;
--   * herb on swamp tar on T with a click on a rock one step away: the line,
--     the swing and the attempt together on T+2 (1,315 of 1,471 rolls);
--   * a depleted rock: "There is currently no ore available in this rock."
--     (a game message) with synth prospect (4725 [1536]; 74 of 74).
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/skills/mining_3tick.lua --bots 1 \
--       --name mine3t --ticks 900 --session /tmp/mine3t --fixture test/raids/fixtures/fresh_lumbridge.ini

local SPAM = 105
local SWING = "You swing your pick at the rock."
local SEQ_GRIND = 5249

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function tick(t)
    local _, n = t.tick()
    return n
end

local function join(list)
    local s = {}
    for i, v in ipairs(list) do s[i] = tostring(v) end
    return table.concat(s, ",")
end

-- Every message newer than state.serial, stamped with the tick the poll ran on.
local function poll(t, state)
    local _, list = t.msg.last(100)
    local now = tick(t)
    local top = state.serial
    local fresh = {}
    for _, m in ipairs(list or {}) do
        if m.serial > state.serial then
            fresh[#fresh + 1] = { serial = m.serial, tick = now, type = m.type, text = m.text }
        end
        if m.serial > top then top = m.serial end
    end
    table.sort(fresh, function(x, y) return x.serial < y.serial end)
    for _, m in ipairs(fresh) do state.lines[#state.lines + 1] = m end
    state.serial = top
end

local function serial_now(t)
    local _, list = t.msg.last(100)
    local top = 0
    for _, m in ipairs(list or {}) do
        if m.serial > top then top = m.serial end
    end
    return top
end

-- Tick `n` times, keeping every new line and the pack count of `obj` per tick.
local function watch(t, state, n, obj)
    for _ = 1, n do
        t.ticks(1)
        poll(t, state)
        if obj then
            state.inv[#state.inv + 1] = { tick = tick(t), n = count(t, obj) }
        end
    end
end

local function lines_of(state, text)
    local out = {}
    for _, m in ipairs(state.lines) do
        if m.text == text then out[#out + 1] = m end
    end
    return out
end

-- The first tick the pack held more of the watched obj than at `from`.
local function gained_at(state, from)
    local base = nil
    for _, r in ipairs(state.inv) do
        if r.tick <= from then base = r.n end
    end
    for _, r in ipairs(state.inv) do
        if r.tick > from and base ~= nil and r.n > base then return r.tick end
    end
    return nil
end

return {
    id = "mining_3tick",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel mining 99",
        "::setlevel herblore 57",
        "::setvar varp80_druidquest ^druid_complete",
        "::setlevel hitpoints 99",
        "::give rune_pickaxe 1",
        "::give pestle_and_mortar 1",
        "::give swamp_tar 300",
        "::give tarromin 1",
        "::give water_skin4 4",
    },
    run = function(t)
        t.ticks(2)
        t.ticklog.start()

        -- Iron, standing beside the rock (Prifddinas, mining_rocks.lua's copy:
        -- 3286,12464 from the tile north of it).
        t.cheat("::tele 0_51_194_22_49")
        t.ticks(3)
        local st = { serial = serial_now(t), lines = {}, inv = {} }
        local c0 = tick(t)
        st.inv[#st.inv + 1] = { tick = c0, n = count(t, "iron_ore") }
        t.exec("iron.click", t.player.click_loc, "prif_mine_ironrock1", 1, { at = { 3286, 12464, 0 }, from_here = true })
        watch(t, st, 4, "iron_ore")
        local sw = lines_of(st, SWING)
        local ore = lines_of(st, "You manage to mine some iron.")
        local got = gained_at(st, c0)
        t.check("iron.one_line", #sw == 1, "swing lines " .. #sw)
        t.check("iron.spam", #sw == 1 and sw[1].type == SPAM and #ore >= 1 and ore[1].type == SPAM,
            "swing type " .. tostring(sw[1] and sw[1].type) .. ", ore type " .. tostring(ore[1] and ore[1].type))
        -- O = c0 + 1 (the press goes in on the next tick); the line O+1, the ore O+2.
        t.check("iron.frame", sw[1] ~= nil and got ~= nil and sw[1].tick == c0 + 2 and got == c0 + 3,
            "press after " .. c0 .. ", line " .. tostring(sw[1] and sw[1].tick) .. ", ore " .. tostring(got))

        -- The depleted rock answers with the line and synth prospect: press the
        -- slot again while it is the empty rock.
        local d0 = tick(t)
        local empty_rock = t.player.by_symbol("loc", "prif_mine_rocks1_empty")
        t.drive.op(empty_rock, 1)
        watch(t, st, 3, nil)
        local empty = lines_of(st, "There is currently no ore available in this rock.")
        t.check("empty.line", #empty >= 1 and empty[1].type ~= SPAM, "lines " .. #empty)
        local _, snd = t.ticklog.rows({ kind = "sound", where = function(r) return r.tick > d0 end })
        local prospect = false
        for _, r in ipairs(snd or {}) do
            for _, v in pairs(r) do
                if v == "prospect" or v == 2661 or v == "2661" then prospect = true end
            end
        end
        t.check("empty.prospect", prospect, "sound rows " .. tostring(snd and #snd))

        -- 3-tick granite at the quarry, waterskins for the heat (all given in setup).
        t.cheat("::goto 3166 2909 0")
        t.ticks(3)
        t.ticklog.mark("3t4g")
        local gst = { serial = serial_now(t), lines = {}, inv = {} }
        -- 4725's rocks, west of 3166,2909..2910 and north of 3167,2910.
        -- Four rocks (granite respawns in 9 ticks: 4725 [1534] -> [1543]).
        local rocks = { { 3165, 2910 }, { 3167, 2911 }, { 3165, 2909 }, { 3165, 2908 },
            { 3165, 2910 }, { 3167, 2911 }, { 3165, 2909 }, { 3165, 2908 } }
        local cycles = {}
        for i, r in ipairs(rocks) do
            -- The recorder's rhythm (4725 [2340..2342]): tar and click on one
            -- tick, the next pair three ticks later.
            t.player.use_item_on_item("tarromin", "swamp_tar", { settle = false })
            t.player.click_loc("enakh_granite_rocks", 1, { at = { r[1], r[2], 0 }, from_here = true })
            local p = tick(t)
            watch(t, gst, 3, nil)
            cycles[#cycles + 1] = { press = p }
        end
        local q1 = tick(t)
        for _, m in ipairs(gst.lines) do t.note("3t line t" .. m.tick .. " type " .. m.type .. ": " .. m.text) end
        -- Grinds from the tick log; the line must follow each by exactly 2.
        local _, rows = t.ticklog.rows({ kind = "player_anim" })
        local grinds = {}
        for _, row in ipairs(rows or {}) do
            if row.seq == SEQ_GRIND and grinds[#grinds] ~= row.tick then grinds[#grinds + 1] = row.tick end
        end
        local swings = lines_of(gst, SWING)
        local at = {}
        for _, m in ipairs(swings) do at[m.tick] = (at[m.tick] or 0) + 1 end
        local hit, miss = 0, {}
        for _, g in ipairs(grinds) do
            if at[g + 2] then hit = hit + 1 else miss[#miss + 1] = g end
        end
        t.check("3t.line_on_T+2", #grinds >= 6 and hit == #grinds,
            "grinds " .. join(grinds) .. "; swing lines at " .. (function()
                local s = {} for _, m in ipairs(swings) do s[#s + 1] = m.tick end return join(s) end)()
            .. "; missed " .. join(miss))
        local quarried = lines_of(gst, "You manage to quarry some granite.")
        t.check("3t.quarry_line", #quarried >= 1 and quarried[1].type == SPAM,
            "lines " .. #quarried .. ", type " .. tostring(quarried[1] and quarried[1].type))
        t.check("3t.herb_kept", count(t, "tarromin") == 1, "tarromin " .. count(t, "tarromin"))
        local old = 0
        for _, m in ipairs(gst.lines) do
            if m.text == "You quarry some granite." then old = old + 1 end
        end
        t.check("3t.no_old_line", old == 0, "old lines " .. old)
        t.ticklog.mark("end")
    end,
}
