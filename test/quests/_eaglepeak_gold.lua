-- Eagles' Peak's golden feather room, every leaf of the feeder rule (gold_room.rs2's header;
-- docs/rsprox-analysis/quests/eagles_peak.md "The gold room"). The main test
-- (test/quests/eaglepeak.lua) replays the recorded solve; this one drives each feeder from each
-- state that changes its answer: the drawn bird already there, free to fly, stopped by a shut
-- gate, or (feeder 2) its end taken by the other bird. Each leaf sets the nine bits
-- (puzzle1_reset), walks into a fresh copy, steps beside the feeder, feeds it and checks the
-- word against the rule below. Run: tools/quest_gate/run.py --script test/quests/_eaglepeak_gold.lua
return {
    id = "eaglepeak_gold",
    fixture = "fresh_lumbridge.ini",
    max_frames = 120000,
    setup = { "::clearinv", "::setlevel hunter 27", "::setvar varb2780_eaglepeak_quest 15", "::give eaglepeak_bird_seed 60" },
    run = function(t)
        t.ticks(3)
        local GATE1, GATE2, GATE3, GATE4 = 1, 2, 4, 8
        local BIRD = { 16, 32, 64, 128, 256 }
        local function bit(word, b) return math.floor(word / b) % 2 end
        local function gate_open(word, g)
            if g == "A" then return bit(word, GATE1) == 1 end
            if g == "C" then return bit(word, GATE1) == bit(word, GATE2) end
            return true
        end
        -- The rule: what a feed does to the word.
        local TRACK_GATE = { [2] = "C", [3] = "A" }
        local function plan(word, bird, to)
            if bit(word, BIRD[bird]) == to then return 0 end
            if to == 1 and bird == 2 and bit(word, BIRD[3]) == 1 then return 0 end
            if to == 1 and bird == 3 and bit(word, BIRD[2]) == 1 then return 0 end
            if TRACK_GATE[bird] and not gate_open(word, TRACK_GATE[bird]) then return 2 end
            return 1
        end
        local function set(word, bird, to)
            if bit(word, BIRD[bird]) == to then return word end
            if to == 1 then return word + BIRD[bird] end
            return word - BIRD[bird]
        end
        local FEEDERS = {
            -- name, the bird(s) it draws, the end, the recorded stand tile
            { "eaglepeak_bird_feeder1", { 1 }, 1, 1946, 4915 },
            { "eaglepeak_bird_feeder1a", { 1 }, 0, 1931, 4917 },
            { "eaglepeak_bird_feeder2", { 3, 2 }, 1, 1948, 4898 },
            { "eaglepeak_bird_feeder2a", { 2 }, 0, 1935, 4896 },
            { "eaglepeak_bird_feeder2b", { 3 }, 0, 1948, 4907 },
            { "eaglepeak_bird_feeder3", { 4 }, 1, 1961, 4894 },
            { "eaglepeak_bird_feeder3a", { 4 }, 0, 1961, 4901 },
            { "eaglepeak_bird_feeder4", { 5 }, 1, 1965, 4890 },
            { "eaglepeak_bird_feeder4a", { 5 }, 0, 1973, 4892 },
        }
        local function expect(word, feeder)
            local birds, to = feeder[2], feeder[3]
            local p1 = plan(word, birds[1], to)
            local after = word
            if p1 == 1 then after = set(after, birds[1], to) end
            if birds[2] and p1 ~= 1 then
                if plan(word, birds[2], to) == 1 then after = set(after, birds[2], to) end
            end
            return after
        end
        -- The states each feeder is tried from.
        local function cases(feeder)
            local birds, to = feeder[2], feeder[3]
            local b = birds[1]
            local out = {}
            if #birds == 2 then
                -- bird 3 home/away, gate A open/shut, bird 2 home/away, gate C open/shut
                for _, w in ipairs({ 0, GATE1, 0 + BIRD[2], GATE1 + BIRD[2], BIRD[3], GATE2, GATE1 + GATE2 + BIRD[3] }) do
                    out[#out + 1] = w
                end
                return out
            end
            local here = (to == 1) and BIRD[b] or 0
            local away = (to == 1) and 0 or BIRD[b]
            out[#out + 1] = here
            out[#out + 1] = away
            if TRACK_GATE[b] == "A" then out[#out + 1] = away + GATE1 end
            if TRACK_GATE[b] == "C" then out[#out + 1] = away + GATE2 end
            return out
        end
        local function tile()
            local r, tl = t.world.tile()
            if r ~= "ok" or type(tl) ~= "table" then return nil end
            return tl
        end
        local function coordstr(x, z, level)
            return string.format("%d_%d_%d_%d_%d", level, math.floor(x / 64), math.floor(z / 64), x % 64, z % 64)
        end
        local n = 0
        for _, feeder in ipairs(FEEDERS) do
            for _, word in ipairs(cases(feeder)) do
                n = n + 1
                local name = string.format("leaf%02d.%s.%d", n, feeder[1], word)
                t.cheat("::setvar varb3089_eaglepeak_puzzle1_reset " .. word)
                t.cheat("::tele 3_31_77_37_54")
                t.ticks(3)
                t.exec(name .. ".enter", t.player.click_loc, "eaglepeak_puzzle1_entrancemid", 1, { settle_edge = function()
                    local tl = tile()
                    if tl and tl.x > 6400 then return "in the copy" end
                end })
                t.ticks(2)
                local tl = tile()
                if tl and tl.x > 6400 then
                    local cx, cz = tl.x - 36, tl.z - 43
                    t.cheat("::tele " .. coordstr(cx + feeder[4] - 1920, cz + feeder[5] - 4864, 2))
                    t.ticks(2)
                    if feeder[1] == "eaglepeak_bird_feeder4a" and word == 0 then
                        -- Bird 5 at its east end covers feeder 4a's approach with its 2x2
                        -- (docs/rsprox-analysis/quests/eagles_peak.md): the maze refuses.
                        local r, d = t.player.use_on("eaglepeak_bird_seed", t.player.by_symbol("loc", feeder[1]))
                        t.check(name, r ~= "ok" and tostring(d):find("can't reach", 1, true) ~= nil,
                            "unreachable as the maze makes it: " .. tostring(r) .. " " .. tostring(d))
                    else
                        t.exec(name, t.player.use_on, "eaglepeak_bird_seed", t.player.by_symbol("loc", feeder[1]))
                    end
                    t.ticks(16)
                    t.expect(name .. ".word", t.var.expect("varb3089_eaglepeak_puzzle1_reset", expect(word, feeder)))
                else
                    t.check(name .. ".copy", false, "not in the copy")
                end
            end
        end
        -- The levers: each toggles its own bit.
        for i, lever in ipairs({ { "eaglepeak_puzzle1_lever1", 1936, 4902, GATE1 }, { "eaglepeak_puzzle1_lever2", 1926, 4915, GATE2 },
                { "eaglepeak_puzzle1_lever3", 1944, 4911, GATE3 }, { "eaglepeak_puzzle1_lever4", 1977, 4891, GATE4 } }) do
            local name = "lever" .. i
            t.cheat("::setvar varb3089_eaglepeak_puzzle1_reset 0")
            t.cheat("::tele 3_31_77_37_54")
            t.ticks(3)
            t.exec(name .. ".enter", t.player.click_loc, "eaglepeak_puzzle1_entrancemid", 1, { settle_edge = function()
                local tl = tile()
                if tl and tl.x > 6400 then return "in the copy" end
            end })
            t.ticks(2)
            local tl = tile()
            if tl and tl.x > 6400 then
                local cx, cz = tl.x - 36, tl.z - 43
                t.cheat("::tele " .. coordstr(cx + lever[2] - 1920, cz + lever[3] - 4864, 2))
                t.ticks(2)
                t.exec(name .. ".down", t.player.click_loc, lever[1], 1)
                t.ticks(3)
                t.expect(name .. ".on", t.var.expect("varb3089_eaglepeak_puzzle1_reset", lever[4]))
                t.exec(name .. ".up", t.player.click_loc, lever[1], 2)
                t.ticks(3)
                t.expect(name .. ".off", t.var.expect("varb3089_eaglepeak_puzzle1_reset", 0))
            end
        end
    end,
}
