-- item_combinations: item-on-item uses the 2026-11-29 audit found answering
-- "Nothing interesting happens." where Jagex did something
-- (docs/rsprox-analysis/item_on_item_audit.md). Each row is one recorded use;
-- the RSProx index is in the content file the row names.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/item_combinations.lua \
--       --bots 1 --name combos0 --ticks 2000 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

-- { id, give = { {item, n}, ... }, use = { selected, target }|nil,
--   expect = { {item, n}, ... } }
local ROWS = {
    { id = "candle", give = { { "tinderbox", 1 }, { "unlit_candle", 1 } }, use = { "tinderbox", "unlit_candle" },
      expect = { { "lit_candle", 1 } } },
    { id = "torch", give = { { "tinderbox", 1 }, { "torch_unlit", 1 } }, use = { "torch_unlit", "tinderbox" },
      expect = { { "torch_lit", 1 } } },
    { id = "onyxAmulet", give = { { "ball_of_wool", 1 }, { "unstrung_onyx_amulet", 1 } },
      use = { "ball_of_wool", "unstrung_onyx_amulet" }, expect = { { "strung_onyx_amulet", 1 } } },
    { id = "butterPotato", give = { { "potato_baked", 1 }, { "pot_of_butter", 1 } },
      use = { "potato_baked", "pot_of_butter" }, expect = { { "potato_butter", 1 }, { "pot_of_butter", 0 } } },
    { id = "dragonRubyBolts", give = { { "xbows_bolt_tips_ruby", 10 }, { "dragon_bolts", 10 } },
      use = { "xbows_bolt_tips_ruby", "dragon_bolts" }, expect = { { "dragon_bolts_unenchanted_ruby", 10 } } },
    { id = "sucellusMushroom", give = { { "pestle_and_mortar", 1 }, { "duke_sucellus_mushroom_1", 1 } },
      use = { "pestle_and_mortar", "duke_sucellus_mushroom_1" }, expect = { { "duke_sucellus_mushroom_1_ground", 1 } } },
    { id = "jugFromBucket", give = { { "bucket_water", 1 }, { "jug_empty", 1 } }, use = { "bucket_water", "jug_empty" },
      expect = { { "jug_water", 1 }, { "bucket_empty", 1 } } },
    { id = "fishbowlNet", give = { { "fishbowl_empty", 1 }, { "big_net", 1 } }, use = { "fishbowl_empty", "big_net" },
      expect = { { "fishbowl_net", 1 } } },
    { id = "blessedSpiritShield", give = { { "holy_elixir", 1 }, { "spirit_shield", 1 } },
      use = { "holy_elixir", "spirit_shield" }, expect = { { "blessed_spirit_shield", 1 } } },
    { id = "sanfew4", give = { { "unicorn_horn_dust", 1 }, { "4dose2restore", 1 } },
      use = { "unicorn_horn_dust", "4dose2restore" }, expect = { { "sanfew_salve_step_1_4_dose", 1 } } },
    { id = "saradominBrew", give = { { "crushed_bird_nest", 1 }, { "toadflaxvial", 1 } },
      use = { "crushed_bird_nest", "toadflaxvial" }, expect = { { "3dosepotionofsaradomin", 1 } } },
    { id = "stamina4", give = { { "amylase", 4 }, { "4dose2energy", 1 } }, use = { "amylase", "4dose2energy" }, expect = { { "4dosestamina", 1 }, { "amylase", 0 } } },
    { id = "extSuperAntifire", give = { { "lava_shard", 4 }, { "4dose3antidragon", 1 } },
      use = { "lava_shard", "4dose3antidragon" }, expect = { { "4dose4antidragon", 1 } } },
    { id = "superCombat", give = { { "torstol", 1 }, { "4dose2attack", 1 }, { "4dose2strength", 1 }, { "4dose2defense", 1 } },
      use = { "torstol", "4dose2attack" }, expect = { { "4dose2combat", 1 }, { "vial_empty", 2 } } },
    -- Tears of Guthix's lantern (index 3290 [322]) and the bullseye lantern (4647 [3155]).
    { id = "sapphireLantern", give = { { "sapphire", 1 }, { "bullseye_lantern_nolens", 1 } },
      use = { "sapphire", "bullseye_lantern_nolens" }, expect = { { "tog_sapphire_lantern_empty", 1 }, { "bullseye_lantern_nolens", 0 } } },
    { id = "bullseyeLight", give = { { "tinderbox", 1 }, { "bullseye_lantern_unlit", 1 } },
      use = { "tinderbox", "bullseye_lantern_unlit" }, expect = { { "bullseye_lantern_lit", 1 } } },
    { id = "cadantineBlood", give = { { "cadantine", 1 }, { "vial_blood", 1 } }, use = { "cadantine", "vial_blood" }, expect = { { "cadantine_bloodvial", 1 } } },
}

return {
    id = "item_combinations",
    fixture = "fresh_lumbridge.ini",
    -- Druidic Ritual complete: the Herblore gate.
    setup = { "::clearinv", "::god 1", "::maxstats", "::setvar varp80_druidquest 4" },

    run = function(t)
        t.ticks(2)
        -- ::maxstats queues a level-up box per skill, and a batch (a weak
        -- queue) waits while one is open: clear them all first.
        for _ = 1, 40 do
            t.chat.close()
            t.ticks(1)
        end
        for _, r in ipairs(ROWS) do
            t.chat.close()
            t.cheat("::clearinv")
            for _, g in ipairs(r.give) do
                t.cheat("::give " .. g[1] .. " " .. g[2])
            end
            t.ticks(2)
            t.exec(r.id .. ".use", t.player.use_item_on_item, r.use[1], r.use[2])
            t.ticks(8)
            local ok, got = true, {}
            for _, e in ipairs(r.expect) do
                local n = count(t, e[1])
                got[#got + 1] = e[1] .. "=" .. n
                if n ~= e[2] then ok = false end
            end
            t.check(r.id .. ".result", ok, table.concat(got, " "))
        end
        t.chat.close()
        t.finish(0)
    end,
}
