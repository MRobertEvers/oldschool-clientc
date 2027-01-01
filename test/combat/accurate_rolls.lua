-- A player's accurate hit never lands a 0: a rolled 0 becomes a 1, so 1 comes up twice as
-- often as any other number (RSProx, every style; ~player_npc_accurate_roll,
-- skill_combat/osrs243/player/player_magic.rs2). A target that takes nothing still takes 0.
return {
    id = "accurate_rolls",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {},
    run = function(t)
        local function rolls(max, n)
            t.chat.drain()
            t.cheat("::accurate_rolls " .. max .. " " .. n, false)
            t.ticks(1)
            local _, lines = t.msg.last(6)
            for _, l in ipairs(lines or {}) do
                local z, o, w, v = tostring(l.text):match("zeros=(%d+) ones=(%d+) twos=(%d+) over=(%d+)")
                if z then return tonumber(z), tonumber(o), tonumber(w), tonumber(v) end
            end
        end
        t.ticks(2)
        -- 0..9 over 3000 rolls: 600 ones and 300 twos expected, each within five deviations
        local z, o, w, v = rolls(9, 3000)
        t.check("ten.no_zero", z == 0, "zeros " .. tostring(z))
        t.check("ten.ones_double", o and o > 490 and o < 710, "ones " .. tostring(o))
        t.check("ten.twos_single", w and w > 218 and w < 382, "twos " .. tostring(w))
        t.check("ten.none_over", v == 0, "over the maximum " .. tostring(v))
        z = rolls(0, 50)
        t.check("nothing.all_zero", z == 50, "a maximum of 0 gives 0: " .. tostring(z))
    end,
}
