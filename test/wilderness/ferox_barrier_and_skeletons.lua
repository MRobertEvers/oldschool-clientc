-- Ferox Enclave's barriers (areas/area_wilderness/scripts/ferox_barrier.rs2)
-- and the aggressive Wilderness skeletons by the Mage of Zamorak.
--
-- Barrier (RSProx 3909 [622..627] in, 4145 [205..209] out, 4144 [87..95] the
-- warning, 434 [1505..1507] teleblocked): the east barrier at 3154,3634 has its
-- wall on the tile's east edge, so 3155 -> 3154 is in and 3154 -> 3155 out.
--
-- Skeletons (1620 [7122]: a level-22 skeleton_unarmed3 takes a combat-126
-- player in Wilderness 2): a maxed player stood next to one is taken.
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack dir> TORIRSSERVER_PACK_DIR=<servpack> \
--     ./src/build_<you>_opt/torirsserver --scriptrun test/wilderness/ferox_barrier_and_skeletons.lua \
--       --name fb1 --ticks 400 --session $S/run --fixture test/quests/fixtures/fresh_lumbridge.ini

local function tile(t)
    local r, p = t.world.tile()
    if r ~= "ok" then
        return nil, nil, "tile " .. tostring(r)
    end
    return p.x, p.z, string.format("%d,%d,%d", p.x, p.z, p.level)
end

-- Pass-Through from wherever the driver stands next to the east barrier (it
-- may step to 3154,3635 first: from there the far tile is 3155,3635, as in
-- RSProx 4145 [207..209]). Returns the tile before the walk.
local function pass(t)
    local bx, bz = tile(t)
    local r, d = t.player.click_loc("wildy_hub_entry_barrier", 1, { at = { 3154, 3634, 0 } })
    t.note("click: " .. tostring(r) .. " " .. tostring(d))
    return bx, bz
end

local function across(x)
    if x == 3154 then
        return 3155
    end
    return 3154
end

local function settle(t, n)
    for _ = 1, n do
        t.ticks(1)
    end
end

return {
    id = "ferox_barrier_and_skeletons",
    fixture = "fresh_lumbridge.ini",
    max_frames = 30000,
    setup = { "::clearinv", "::setlevel hitpoints 99", "::setlevel defence 99" },
    run = function(t)
        -- 1. In, from outside: one tile west across the edge.
        t.cheat("::goto 3156 3634 0", false)
        settle(t, 2)
        local r, d = t.player.click_loc("wildy_hub_entry_barrier", 1, { at = { 3154, 3634, 0 } })
        t.note("click in: " .. tostring(r) .. " " .. tostring(d))
        settle(t, 5)
        local x, z, text = tile(t)
        t.check("in.inside", x == 3154 and (z == 3634 or z == 3635), text)

        -- 2. Out, warning unset: the mesbox, then the menu; "Yes, and don't
        --    ask again." crosses and sets the varbit.
        local bx, bz = pass(t)
        settle(t, 2)
        t.note("page: " .. tostring(t.chat.text()))
        t.chat.continue_()
        settle(t, 2)
        r, d = t.chat.choose("Yes, and don't ask again.")
        t.check("out.menu", r == "ok", tostring(r) .. " " .. tostring(d))
        settle(t, 4)
        x, z, text = tile(t)
        t.check("out.across", x == 3155 and (z == 3634 or z == 3635), tostring(bx) .. "," .. tostring(bz) .. " -> " .. text)
        local vr, v = t.var.varbit("varbit_wildy_hub_warning")
        t.check("out.dont_ask_again", vr == "ok" and v == 1, tostring(vr) .. " " .. tostring(v))

        -- 3. Teleblocked: refused, stays outside.
        t.cheat("setvar varp_torirs_teleblock 99999999", false)
        bx, bz = pass(t)
        settle(t, 4)
        x, z, text = tile(t)
        t.check("teleblocked.refused", x == 3155, tostring(bx) .. "," .. tostring(bz) .. " -> " .. text)
        t.cheat("setvar varp_torirs_teleblock 0", false)

        -- 4. In again, then out with the warning off: straight across, no page.
        bx, bz = pass(t)
        settle(t, 5)
        x, z, text = tile(t)
        t.check("in.again", x == 3154 and (z == 3634 or z == 3635), tostring(bx) .. "," .. tostring(bz) .. " -> " .. text)
        bx, bz = pass(t)
        settle(t, 5)
        x, z, text = tile(t)
        t.check("out.no_warning", x == 3155 and (z == 3634 or z == 3635), tostring(bx) .. "," .. tostring(bz) .. " -> " .. text)

        -- 5. A combat-126 player beside a skeleton by the Mage of Zamorak
        --    (Wilderness 5) is taken. Auto-retaliate off.
        for _, s in ipairs({ "attack", "strength", "ranged", "magic", "prayer" }) do
            t.cheat("::setlevel " .. s .. " 99", false)
        end
        t.cheat("setvar varp_option_nodef 1", false)
        t.cheat("::goto 3104 3552 0", false)
        settle(t, 2)
        local px, pz, ptext = tile(t)
        t.check("skeleton.at_mage", px == 3104 and pz == 3552, ptext)
        t.cheat("::spawn skeleton_unarmed3", false)
        local taken = false
        local last = ""
        for _ = 1, 20 do
            t.ticks(1)
            local sr, row = t.npc.state("skeleton_unarmed3")
            if sr == "ok" then
                last = t.npc.state_text(row)
                if row.seq_id == 5485 and math.abs(row.x - px) <= 1 and math.abs(row.z - pz) <= 1 then
                    taken = true
                    break
                end
            end
        end
        t.check("skeleton.aggressive_to_126", taken, last)
    end,
}
