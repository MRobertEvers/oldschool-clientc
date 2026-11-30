-- One row per fix from docs/rsprox-analysis/missing_content_audit (2026-11-28):
-- each was an op that did nothing (or a monster that never hunted) and is now
-- answered as its recording / the wiki says.
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack dir> TORIRSSERVER_PACK_DIR=<servpack> \
--     ./src/build_<you>_opt/torirsserver --scriptrun test/wilderness/missing_content_smoke.lua \
--       --name mc1 --ticks 3000 --session $S/run --fixture test/quests/fixtures/fresh_lumbridge.ini

local function tile(t)
    local r, p = t.world.tile()
    if r ~= "ok" then
        return nil, nil, "tile " .. tostring(r)
    end
    return p.x, p.z, string.format("%d,%d,%d", p.x, p.z, p.level)
end

local function go(t, x, z, level)
    t.cheat(string.format("::goto %d %d %d", x, z, level or 0), false)
    t.ticks(2)
end

local function opens(t, label, sym, op, at, iface)
    local r, d = t.player.click_loc(sym, op, { at = at })
    local o, od = t.ui.await_open(iface, 10)
    t.check(label, o == "ok", tostring(r) .. " " .. tostring(d) .. " / " .. tostring(o) .. " " .. tostring(od))
    t.ui.close_modal()
    t.ticks(1)
end

return {
    id = "missing_content_smoke",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = { "::clearinv", "::setlevel hitpoints 99", "::setlevel defence 99" },
    run = function(t)
        -- Bank chest (Woodcutting Guild) and deposit boxes (Port Sarim, Fortis).
        go(t, 1592, 3476)
        opens(t, "bank_chest.wcguild", "wcguild_bankchest", 1, { 1592, 3475, 0 }, "bankmain")
        go(t, 3045, 3235, 0)
        -- A bridged square: the loc is on map level 1, the player walks plane 0.
        opens(t, "deposit_box.sarim", "sarim_deposit_box", 1, { 3045, 3234, 1 }, "bank_depositbox")
        go(t, 1782, 3137)
        opens(t, "deposit_box.fortis", "bank_deposit_box_2", 1, { 1782, 3136, 0 }, "bank_depositbox")

        -- A searched box answers Jagex's line, not "Nothing interesting happens."
        go(t, 3285, 3486, 1)
        local r, d = t.player.click_loc("fai_varrock_boxes", 1, { at = { 3286, 3486, 1 } })
        t.ticks(2)
        t.check("search.boxes", type(d) == "string" and d:find("nothing interesting in these boxes", 1, true) ~= nil,
            tostring(r) .. " " .. tostring(d))

        -- Aldarin's gem store: spawned from RSProx, and its shop generated.
        go(t, 1428, 2976)
        r, d = t.player.talk_to("aldarin_gem_store", 3)
        local o, od = t.ui.await_open("shopmain", 10)
        t.check("shop.aldarin_gems", o == "ok", tostring(r) .. " " .. tostring(d) .. " / " .. tostring(o) .. " " .. tostring(od))
        t.ui.close_modal()

        -- A Prifddinas elf can be pickpocketed.
        t.cheat("::setlevel thieving 99", false)
        go(t, 3301, 6075)
        r, d = t.player.talk_to("prif_citizen_saeros", 3)
        t.ticks(4)
        t.check("pickpocket.elf", type(d) == "string" and d:find("elf's pocket", 1, true) ~= nil,
            tostring(r) .. " " .. tostring(d))

        -- A dwarven gold vein (Dondakan's mine) can be mined.
        t.cheat("::give rune_pickaxe", false)
        t.cheat("::setlevel mining 99", false)
        go(t, 2497, 4955)
        r, d = t.player.click_loc("dwarf_gold_mine", 1, { at = { 2497, 4954, 0 }, stand_on_square = true })
        local got = false
        for _ = 1, 40 do
            t.ticks(1)
            local _, n = t.inv.count("gold_ore")
            if (tonumber(n) or 0) > 0 then
                got = true
                break
            end
        end
        t.check("mine.dwarf_gold_vein", got, tostring(r) .. " " .. tostring(d))

        -- Burgh de Rott's fence: one tile across.
        go(t, 3475, 3221)
        r, d = t.player.click_loc("burgh_agility_shortcut_fence", 1, { at = { 3474, 3221, 0 } })
        t.ticks(4)
        local x, z, text = tile(t)
        t.check("shortcut.burgh_fence", x == 3474 or x == 3473, text .. " " .. tostring(r) .. " " .. tostring(d))

        -- Prifddinas's Iorwerth Dungeon entrance.
        go(t, 3226, 6046)
        r, d = t.player.click_loc("prif_slayer_dungeon_entrance", 1, { at = { 3224, 6043, 0 } })
        t.ticks(8)
        x, z, text = tile(t)
        t.check("enter.iorwerth_dungeon", x == 3225 and z == 12445, text .. " " .. tostring(r) .. " " .. tostring(d))

        -- The rural zombies north of Ferox hunt a combat-126 player (they were
        -- huntmode=none; aggression_world_npcs.tsv).
        for _, s in ipairs({ "attack", "strength", "ranged", "magic", "prayer" }) do
            t.cheat("::setlevel " .. s .. " 99", false)
        end
        t.cheat("setvar varp172_option_nodef 1", false)
        go(t, 3151, 3674)
        local taken, last = false, ""
        for _ = 1, 30 do
            t.ticks(1)
            local sr, row = t.npc.state("zombie2_rural1")
            if sr == "ok" then
                last = t.npc.state_text(row)
                if row.facing ~= nil and row.facing >= 32768 then
                    taken = true
                    break
                end
            end
        end
        t.check("aggression.rural_zombie", taken, last)
    end,
}
