-- compost_bin: a compost bin filled, shut, rotted, opened and emptied, against
-- the one recording of a bin (RSProx index 1842, rev 227, Leagues V, the Port
-- Phasmatys bin 7838 at 3610,3522; docs/rsprox-analysis/skilling/farming.md
-- "Compost bins"):
--   fill  [14541..14572] one pineapple used, fifteen go in: L+1 the face, then
--         human_pickuptable + farming_putin every 2 ticks from L+2, each item
--         leaving and the bin's art rising (33..47) the tick after its anim;
--         no line, no xp.
--   close [14574..14577] L+2 "You close the compost bin." (spam), human_push,
--         compost_close; L+3 "The contents have begun to rot.", art 95.
--   ready the bin comes back shut and ready: 126.
--   open  [21814..21829] L+2 "You open the compost bin." (spam), human_push,
--         compost_open; L+3 art 62.
--   take  [21830..21889] Take: a bucket every 4 ticks, human_pickuptable +
--         farming_fillpot on one tick and the bucket filled, art 61..48 and
--         the xp on the next; the fifteenth empties it (art 0) with "The
--         compost bin is now empty." (spam).
-- And what the recording cannot show but the batch's kind decides: fewer
-- buckets than compost stops when the buckets run out; a walk mid-batch stops
-- it (each bucket is a weak queue step); a walk mid-fill stops the fill.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--     ./src/<objdir>/torirsserver --scriptrun test/farming/compost_bin.lua --bots 1 \
--     --name cb0 --ticks 1500 --fixture test/raids/fixtures/fresh_lumbridge.ini
local BIN = "farming_compost_bin_3"
local ART = "varbit_farming_transmit_e"
local SEQ_PUTIN, SEQ_PUSH = 832, 810            -- human_pickuptable, human_push
local SND_PUTIN, SND_FILLPOT = 2441, 2436       -- farming_putin, farming_fillpot
local SND_CLOSE, SND_OPEN = 2428, 2429          -- compost_close, compost_open

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function art(t)
    local _, v = t.var.varbit(ART)
    return v
end

local function tick(t)
    local _, n = t.tick()
    return n
end

local function messages(t)
    local _, list = t.msg.last()
    return list or {}
end

local function last_serial(t)
    local top = 0
    for _, m in ipairs(messages(t)) do
        if m.serial > top then top = m.serial end
    end
    return top
end

-- Press, then sample every server tick for n ticks: rows[tick] = { art, a =
-- count(a), b = count(b), msgs = {...} }, and the art's changes in order. The
-- baseline (art, message serial) is taken BEFORE the press, so a change during
-- the press's own settle lands on the first sampled tick: every press here
-- walks two tiles, and the walk's arrival settles it before the bin answers.
local function watch(t, press, n, a, b)
    local rows, changes, order = {}, {}, {}
    local since = last_serial(t)
    local prev = art(t)
    local seen = -1
    if press then press() end
    for _ = 1, n do
        local now = tick(t)
        if now ~= seen then
            seen = now
            local row = { art = art(t), a = a and count(t, a), b = b and count(t, b), msgs = {} }
            for _, m in ipairs(messages(t)) do
                if m.serial > since then
                    row.msgs[#row.msgs + 1] = m.text
                    since = math.max(since, m.serial)
                end
            end
            rows[now] = row
            order[#order + 1] = now
            if row.art ~= prev then
                changes[#changes + 1] = { tick = now, from = prev, to = row.art }
                prev = row.art
            end
        end
        t.ticks(1)
    end
    return rows, changes, order
end

local function ticks_of(t, kind, field, value, from, to)
    local _, rows = t.ticklog.rows({ kind = kind })
    local out = {}
    for _, r in ipairs(rows or {}) do
        if (field == nil or r[field] == value) and r.tick >= from and r.tick <= to then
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

local function lines(rows, order)
    local out = {}
    for _, k in ipairs(order) do
        for _, m in ipairs(rows[k].msgs) do
            out[#out + 1] = { tick = k, text = m }
        end
    end
    return out
end

local function msg_tick(found, text)
    for _, m in ipairs(found) do
        if m.text == text then return m.tick end
    end
    return nil
end

-- Every gap in `list` equals `gap`.
local function cadence(list, gap)
    for i = 2, #list do
        if list[i] - list[i - 1] ~= gap then return false end
    end
    return true
end

-- The ticks each art change landed on, and the values.
local function change_ticks(changes)
    local ticks, values = {}, {}
    for i, c in ipairs(changes) do
        ticks[i] = c.tick
        values[i] = c.to
    end
    return ticks, values
end

-- The art values a run of k buckets taken from `from` passes through.
local function take_values(from, k)
    local out = {}
    for i = 1, k do
        out[i] = (from - i >= 48) and (from - i) or 0
    end
    return out
end

local function same(a, b)
    if #a ~= #b then return false end
    for i = 1, #a do
        if a[i] ~= b[i] then return false end
    end
    return true
end

-- Two tiles west of the recorded stand tile (3609,3522): every press walks to
-- the bin, as the recorded fill, close and open did.
local function step_back(t)
    t.cheat("::tele 0_56_55_23_2")
    t.ticks(2)
end

local function plus(list, n)
    local out = {}
    for i, v in ipairs(list) do out[i] = v + n end
    return out
end

-- The tick the press's walk ended on (the last player_tile row before `to`).
local function last_step(t, from, to)
    local _, rows = t.ticklog.rows({ kind = "player_tile" })
    local last, px, pz = nil, nil, nil
    for _, r in ipairs(rows or {}) do
        if r.tick <= to then
            if px ~= nil and (r.x ~= px or r.z ~= pz) and r.tick >= from then last = r.tick end
            px, pz = r.x, r.z
        end
    end
    return last
end

-- One Take batch, walked to: k buckets expected, from art `from`. Checks the
-- recorded per-bucket shape on whatever ran.
local function take_batch(t, id, from, k, ticks)
    step_back(t)
    local t0 = tick(t)
    local _, xp0 = t.skill.read("farming")
    local rows, changes, order = watch(t, function()
        t.exec(id .. ".click", t.player.click_loc, BIN, 1)
    end, ticks, "bucket_empty", "bucket_supercompost")
    local t1 = tick(t)
    local anims = ticks_of(t, "player_anim", "seq", SEQ_PUTIN, t0, t1)
    local sounds = ticks_of(t, "sound", "sound", SND_FILLPOT, t0, t1)
    local cticks, values = change_ticks(changes)
    t.check(id .. ".values", same(values, take_values(from, k)),
        "art " .. from .. " -> " .. join(values) .. " (want " .. join(take_values(from, k)) .. ")")
    t.check(id .. ".anims", #anims == k and cadence(anims, 4), "human_pickuptable on " .. join(anims))
    t.check(id .. ".sounds", same(sounds, anims), "farming_fillpot on " .. join(sounds))
    t.check(id .. ".bucket_tick", same(cticks, plus(anims, 1)),
        "art changes on " .. join(cticks) .. ", anims+1 " .. join(plus(anims, 1)))
    local L = last_step(t, t0, anims[1] or t1)
    t.check(id .. ".first", L ~= nil and anims[1] == L + 2,
        "last step " .. tostring(L) .. ", first anim " .. tostring(anims[1]) .. " (L+2, as the walked fill)")
    local ok = true
    for _, c in ipairs(changes) do
        local r, before = rows[c.tick], rows[c.tick - 1]
        if r and before and not (r.a == before.a - 1 and r.b == before.b + 1) then ok = false end
    end
    t.check(id .. ".bucket_per_tick", ok, "one bucket filled on each art tick, none between")
    local _, xp1 = t.skill.read("farming")
    return rows, changes, order, xp0, xp1
end

return {
    id = "compost_bin",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::setlevel farming 99", "::give pineapple 15" },

    run = function(t)
        t.ticks(2)
        t.chat.close()
        t.ticklog.start()
        step_back(t)
        t.ticks(1)
        t.check("start.empty", art(t) == 0, "art " .. tostring(art(t)))
        local bin = t.player.by_symbol("loc", BIN)

        -- ---- Fill: fifteen pineapples from one use ----
        local f0 = tick(t)
        local rows, changes, order = watch(t, function()
            t.exec("fill.use", t.player.use_on, "pineapple", bin)
        end, 40, "pineapple")
        local f1 = tick(t)
        local anims = ticks_of(t, "player_anim", "seq", SEQ_PUTIN, f0, f1)
        local sounds = ticks_of(t, "sound", "sound", SND_PUTIN, f0, f1)
        local cticks, values = change_ticks(changes)
        local want = {}
        for i = 1, 15 do want[i] = 32 + i end
        -- use_on walks to the bin and then presses, and its settle holds the
        -- script for up to 20 ticks of a silent fill: the art and backpack are
        -- sampled from then on (the first change seen covers the hold), the
        -- anims and sounds come from the server's tick log, whole.
        local n = #values
        t.check("fill.values", n >= 2 and same(values, { table.unpack(want, 16 - n, 15) }),
            "art " .. join(values) .. " (a tail of 33..47)")
        t.check("fill.anims", #anims == 15 and cadence(anims, 2), "human_pickuptable on " .. join(anims))
        t.check("fill.sounds", same(sounds, anims), "farming_putin on " .. join(sounds))
        local after1 = plus(anims, 1)
        t.check("fill.item_tick", n >= 2 and same({ table.unpack(cticks, 2, n) }, { table.unpack(after1, 17 - n, 15) }),
            "art changes on " .. join(cticks) .. ", anims+1 " .. join(after1))
        local ok = true
        for _, c in ipairs(changes) do
            local r, before = rows[c.tick], rows[c.tick - 1]
            if r and before and r.a ~= before.a - 1 then ok = false end
        end
        t.check("fill.item_per_tick", ok, "one pineapple gone on each art tick, none between")
        t.check("fill.all_in", count(t, "pineapple") == 0, "pineapples left " .. count(t, "pineapple"))
        t.check("fill.silent", #lines(rows, order) == 0, "lines " .. #lines(rows, order))
        local L = last_step(t, f0, anims[1] or f1)
        t.check("fill.first", L ~= nil and anims[1] == L + 2,
            "last step " .. tostring(L) .. ", first anim " .. tostring(anims[1]) .. " (recorded L+2)")

        -- ---- Close ----
        step_back(t)
        local c0 = tick(t)
        rows, changes, order = watch(t, function()
            t.exec("close.click", t.player.click_loc, BIN, 1)
        end, 8)
        local c1 = tick(t)
        local found = lines(rows, order)
        local close_t = msg_tick(found, "You close the compost bin.")
        local rot_t = msg_tick(found, "The contents have begun to rot.")
        local push = ticks_of(t, "player_anim", "seq", SEQ_PUSH, c0, c1)
        local snd = ticks_of(t, "sound", "sound", SND_CLOSE, c0, c1)
        L = last_step(t, c0, c1)
        t.check("close.line", close_t ~= nil and L ~= nil and close_t == L + 2,
            "close line on " .. tostring(close_t) .. ", last step " .. tostring(L) .. " (recorded L+2)")
        t.check("close.push", close_t ~= nil and same(push, { close_t }), "human_push on " .. join(push))
        t.check("close.sound", close_t ~= nil and same(snd, { close_t }), "compost_close on " .. join(snd))
        t.check("close.rot", close_t ~= nil and rot_t == close_t + 1, "rot line on " .. tostring(rot_t))
        t.check("close.art", #changes == 1 and changes[1].to == 95 and changes[1].tick == rot_t,
            "art " .. (changes[1] and (changes[1].to .. " on " .. changes[1].tick) or "unchanged"))

        -- ---- Rot finishes ----
        t.cheat("::setvar varp_torirs_farming_phas_compost_next 1")
        t.cheat("::farmtick")
        t.expect("ready.art", t.var.await(ART, 126, 5))

        -- ---- Open ----
        step_back(t)
        local o0 = tick(t)
        rows, changes, order = watch(t, function()
            t.exec("open.click", t.player.click_loc, BIN, 1)
        end, 8)
        local o1 = tick(t)
        found = lines(rows, order)
        local open_t = msg_tick(found, "You open the compost bin.")
        push = ticks_of(t, "player_anim", "seq", SEQ_PUSH, o0, o1)
        snd = ticks_of(t, "sound", "sound", SND_OPEN, o0, o1)
        L = last_step(t, o0, o1)
        t.check("open.line", open_t ~= nil and L ~= nil and open_t == L + 2,
            "open line on " .. tostring(open_t) .. ", last step " .. tostring(L) .. " (recorded L+2)")
        t.check("open.push", open_t ~= nil and same(push, { open_t }), "human_push on " .. join(push))
        t.check("open.sound", open_t ~= nil and same(snd, { open_t }), "compost_open on " .. join(snd))
        t.check("open.art", #changes == 1 and changes[1].to == 62 and open_t ~= nil and changes[1].tick == open_t + 1,
            "art " .. (changes[1] and (changes[1].to .. " on " .. changes[1].tick) or "unchanged"))

        -- ---- Take standing at the bin, as recorded, with fewer buckets
        -- than compost (4 of 15). The press blocks until its settle ends, so
        -- this row reads the server's own tick log: the anim one tick after
        -- the op, then every four ticks.
        t.cheat("::give bucket_empty 4")
        t.cheat("::tele 0_56_55_25_2")
        t.ticks(2)
        local s0 = tick(t)
        local _, xp0 = t.skill.read("farming")
        t.note("short: press from tick " .. tostring(s0))
        t.exec("short.click", t.player.click_loc, BIN, 1)
        t.ticks(20)
        local s1 = tick(t)
        anims = ticks_of(t, "player_anim", "seq", SEQ_PUTIN, s0, s1)
        sounds = ticks_of(t, "sound", "sound", SND_FILLPOT, s0, s1)
        t.check("short.anims", #anims == 4 and cadence(anims, 4), "human_pickuptable on " .. join(anims))
        t.check("short.sounds", same(sounds, anims), "farming_fillpot on " .. join(sounds))
        -- The op fires on the tick the server reads the press (s0 + 1: the
        -- client sends it in the frame after s0's boundary); recorded O+1.
        t.check("short.first", anims[1] == s0 + 2,
            "press after tick " .. s0 .. ", first anim " .. tostring(anims[1]) .. " (op on " .. (s0 + 1) .. ", recorded O+1)")
        t.check("short.stopped", count(t, "bucket_empty") == 0 and count(t, "bucket_supercompost") == 4 and art(t) == 58,
            "buckets " .. count(t, "bucket_empty") .. ", supercompost " .. count(t, "bucket_supercompost") .. ", art " .. tostring(art(t)))
        local _, xp1 = t.skill.read("farming")
        if type(xp0) == "table" and type(xp1) == "table" then
            t.check("short.xp", xp1.experience - xp0.experience == 34,
                "farming xp +" .. (xp1.experience - xp0.experience) .. " (want 4 x 8.5)")
        end

        -- ---- A walk mid-batch ends it ----
        t.cheat("::give bucket_empty 11")
        step_back(t)
        local w0 = count(t, "bucket_supercompost")
        local got = w0
        watch(t, function()
            t.exec("walk.click", t.player.click_loc, BIN, 1)
        end, 1)
        for _ = 1, 16 do
            got = count(t, "bucket_supercompost")
            if got >= w0 + 2 then break end
            t.ticks(1)
        end
        local _, here = t.world.tile()
        t.exec("walk.away", t.player.goto_tile, here.x - 2, here.z, here.level)
        t.ticks(12)
        local after = count(t, "bucket_supercompost")
        t.check("walk.started", got >= w0 + 2, "supercompost " .. got .. " when the walk began")
        t.check("walk.stopped", after <= got + 1 and after < 15,
            "supercompost " .. got .. " when the walk began, " .. after .. " after (the bin held " .. (15 - w0) .. ")")
        local left = 15 - after
        t.check("walk.art", art(t) == 47 + left, "art " .. tostring(art(t)) .. " for " .. left .. " left")

        -- ---- The rest, walked to, to the empty line ----
        rows, changes, order = take_batch(t, "rest", 47 + left, left, left * 4 + 8)
        found = lines(rows, order)
        local empty_t = msg_tick(found, "The compost bin is now empty.")
        t.check("rest.empty_line", empty_t ~= nil and changes[#changes] ~= nil and changes[#changes].to == 0
            and changes[#changes].tick == empty_t, "empty line on " .. tostring(empty_t))
        t.check("rest.all", count(t, "bucket_supercompost") == 15, "supercompost " .. count(t, "bucket_supercompost"))
        t.check("rest.lines", #found == 1, #found .. " line(s)")

        -- ---- A walk mid-fill ends the fill ----
        t.cheat("::clearinv")
        t.cheat("::give pineapple 15")
        step_back(t)
        watch(t, function()
            t.exec("fillwalk.use", t.player.use_on, "pineapple", bin)
        end, 1)
        for _ = 1, 12 do
            if count(t, "pineapple") <= 12 then break end
            t.ticks(1)
        end
        local at_walk = count(t, "pineapple")
        _, here = t.world.tile()
        t.exec("fillwalk.away", t.player.goto_tile, here.x - 2, here.z, here.level)
        t.ticks(10)
        local now = count(t, "pineapple")
        t.check("fillwalk.stopped", now >= at_walk - 1 and now > 0,
            "pineapples " .. at_walk .. " when the walk began, " .. now .. " after")
        local _, held = t.var.server("varp_torirs_farming_phas_compost_count")
        t.check("fillwalk.art", art(t) == 32 + (15 - now) and held == 15 - now,
            "art " .. tostring(art(t)) .. ", bin count " .. tostring(held) .. ", pineapples used " .. (15 - now))

        t.finish(0)
    end,
}
