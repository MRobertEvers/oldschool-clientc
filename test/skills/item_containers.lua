-- item_containers: the item-on-item families the 2026-11-29 audit left
-- (docs/rsprox-analysis/item_on_item_audit.md): runes into the rune pouches,
-- ammo and splinters into Dizana's quiver, seeds into the seed box, Evil
-- Dave's spices, blessed bones into shards, the max cape's combinations, and
-- the looting bag. Each row's RSProx sessions are named in the content file
-- it exercises.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/item_containers.lua \
--       --bots 1 --name containers0 --ticks 4000 --fixture test/raids/fixtures/fresh_lumbridge.ini
local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function var(t, name)
    local _, v = t.var.server(name)
    return v
end

local function lines_since(t, since)
    local text = {}
    local lr, rows = t.chat.lines(since)
    if lr == "ok" then
        for _, m in ipairs(rows) do
            text[#text + 1] = m.text or ""
        end
    end
    return table.concat(text, " // ")
end

local function fresh(t, give)
    t.chat.close()
    t.cheat("::clearinv")
    for _, g in ipairs(give) do
        t.cheat("::give " .. g[1] .. " " .. g[2])
    end
    t.ticks(2)
end

local function use(t, id, a, b, ticks, declined)
    local since = t.player._message_serial() or 0
    if declined then
        t.player.use_item_on_item(a, b)
    else
        t.exec(id .. ".use", t.player.use_item_on_item, a, b)
    end
    t.ticks(ticks or 2)
    return lines_since(t, since)
end

local function has(text, needle)
    return string.find(text, needle, 1, true) ~= nil
end

local function expect_counts(t, id, want)
    local ok, got = true, {}
    for _, e in ipairs(want) do
        local n = count(t, e[1])
        got[#got + 1] = e[1] .. "=" .. n
        if n ~= e[2] then ok = false end
    end
    t.check(id, ok, table.concat(got, " "))
end

-- The bag's inv is never sent to the client, so it is read back through the
-- `::lootingbagtotal` cheat's line.
local function bag_total(t, name)
    local since = t.player._message_serial() or 0
    t.cheat("::lootingbagtotal " .. name)
    t.ticks(1)
    return string.match(lines_since(t, since), "looting bag: (%d+)")
end

local NOTHING = "Nothing interesting happens."

return {
    id = "item_containers",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::god 1" },

    run = function(t)
        t.ticks(2)

        -- Rune pouch (index 4574 [354]): 18,000 dust runes, 16,000 go in.
        fresh(t, { { "bh_rune_pouch", 1 }, { "dustrune", 18000 }, { "lawrune", 300 }, { "steamrune", 4879 } })
        use(t, "pouchDust", "dustrune", "bh_rune_pouch")
        t.check("pouchDust.slot1", var(t, "varb29_rune_pouch_type_1") == 17 and var(t, "varb1624_rune_pouch_quantity_1") == 16000
            and count(t, "dustrune") == 2000,
            tostring(var(t, "varb29_rune_pouch_type_1")) .. " x" .. tostring(var(t, "varb1624_rune_pouch_quantity_1")) .. ", left " .. count(t, "dustrune"))
        use(t, "pouchSteam", "steamrune", "bh_rune_pouch")
        use(t, "pouchLaw", "bh_rune_pouch", "lawrune")
        t.check("pouchLaw.slots", var(t, "varb1622_rune_pouch_type_2") == 19 and var(t, "varb1625_rune_pouch_quantity_2") == 4879
            and var(t, "varb1623_rune_pouch_type_3") == 11 and var(t, "varb1626_rune_pouch_quantity_3") == 300 and count(t, "lawrune") == 0,
            tostring(var(t, "varb1622_rune_pouch_type_2")) .. "/" .. tostring(var(t, "varb1623_rune_pouch_type_3")))
        t.cheat("::give steamrune 5121")
        t.ticks(1)
        use(t, "pouchTopUp", "steamrune", "bh_rune_pouch")
        t.check("pouchTopUp.slot2", var(t, "varb1625_rune_pouch_quantity_2") == 10000 and count(t, "steamrune") == 0,
            tostring(var(t, "varb1625_rune_pouch_quantity_2")))
        t.cheat("::give coins 10")
        t.ticks(1)
        local text = use(t, "pouchCoins", "coins", "bh_rune_pouch", 2, true)
        t.check("pouchCoins.declined", has(text, NOTHING) and count(t, "coins") == 10, text)

        -- The divine pouch's fourth slot (index 4498 [7811]).
        t.cheat("::give divine_rune_pouch 1")
        t.cheat("::give soulrune 964")
        t.ticks(1)
        use(t, "divineSoul", "soulrune", "divine_rune_pouch")
        t.check("divineSoul.slot4", var(t, "varb14285_rune_pouch_type_4") == 13 and var(t, "varb14286_rune_pouch_quantity_4") == 964,
            tostring(var(t, "varb14285_rune_pouch_type_4")) .. " x" .. tostring(var(t, "varb14286_rune_pouch_quantity_4")))

        -- Dizana's quiver (index 4120 [357] [1636] [1749], 4123 [178] [187]).
        fresh(t, { { "dizanas_quiver_uncharged", 1 }, { "rune_arrow", 1545 }, { "dragon_arrow", 1214 }, { "tbwt_cooked_karambwan", 1 } })
        text = use(t, "quiverRune", "rune_arrow", "dizanas_quiver_uncharged")
        t.check("quiverRune.stored", has(text, "You put the ammo into Dizana's Quiver.") and count(t, "rune_arrow") == 0
            and var(t, "varp4141_dizanas_quiver_temp_ammo_amount") == 1545, text)
        text = use(t, "quiverSwap", "dragon_arrow", "dizanas_quiver_uncharged")
        t.check("quiverSwap.swapped", has(text, "You swap some ammo into Dizana's Quiver.") and count(t, "rune_arrow") == 1545
            and count(t, "dragon_arrow") == 0 and var(t, "varp4141_dizanas_quiver_temp_ammo_amount") == 1214, text)
        text = use(t, "quiverFood", "tbwt_cooked_karambwan", "dizanas_quiver_uncharged", 2, true)
        t.check("quiverFood.declined", has(text, NOTHING), text)
        t.cheat("::give sunfiresplinter 23233")
        t.ticks(1)
        use(t, "quiverCharge", "sunfiresplinter", "dizanas_quiver_uncharged", 1)
        local cr = t.chat.count(20000)
        t.ticks(2)
        t.check("quiverCharge.charged", count(t, "dizanas_quiver_charged") == 1 and count(t, "sunfiresplinter") == 3233,
            tostring(cr) .. " charged=" .. count(t, "dizanas_quiver_charged") .. " splinters=" .. count(t, "sunfiresplinter"))
        t.chat.close()
        t.ticks(1)
        text = use(t, "quiverFull", "sunfiresplinter", "dizanas_quiver_charged")
        t.check("quiverFull.line", has(text, "Dizana's quiver is already fully charged."), text)
        t.chat.close()

        -- Seed box (index 3885 [1660], 4269 [14650]).
        fresh(t, { { "seed_box_open", 1 }, { "snapdragon_seed", 5 }, { "logs", 1 } })
        text = use(t, "seedBox", "snapdragon_seed", "seed_box_open")
        t.check("seedBox.stored", has(text, "Stored 5 x Snapdragon seed in your seed box.") and count(t, "snapdragon_seed") == 0, text)
        t.player.inv_op("seed_box_open", 2)
        t.ticks(2)
        t.check("seedBox.emptied", count(t, "snapdragon_seed") == 5, "back " .. count(t, "snapdragon_seed"))
        text = use(t, "seedBoxLogs", "logs", "seed_box_open", 2, true)
        t.check("seedBoxLogs.declined", has(text, NOTHING) and count(t, "logs") == 1, text)

        -- Evil Dave's spices (index 3199, 4651).
        fresh(t, { { "stew", 2 }, { "hundred_dave_spice_red_2", 1 }, { "hundred_dave_spice_red_3", 1 }, { "hundred_dave_spice_brown_1", 1 } })
        text = use(t, "spiceCombine", "hundred_dave_spice_red_2", "hundred_dave_spice_red_3")
        t.check("spiceCombine.doses", has(text, "You have combined the red spice into four doses.")
            and count(t, "hundred_dave_spice_red_4") == 1 and count(t, "hundred_dave_spice_red_1") == 1, text)
        text = use(t, "spiceStew", "hundred_dave_spice_red_4", "stew")
        t.check("spiceStew.seasoned", has(text, "You add some red spice to the stew.") and count(t, "hundred_dave_stew") == 1
            and count(t, "hundred_dave_spice_red_3") == 1 and var(t, "varb1879_hundred_dave_red") == 1, text)
        use(t, "spiceStew2", "hundred_dave_spice_red_3", "hundred_dave_stew")
        use(t, "spiceStew3", "hundred_dave_stew", "hundred_dave_spice_red_2")
        t.check("spiceStew3.level", var(t, "varb1879_hundred_dave_red") == 3 and count(t, "hundred_dave_spice_red_1") == 2,
            tostring(var(t, "varb1879_hundred_dave_red")))
        text = use(t, "spiceSpoil", "hundred_dave_spice_red_1", "hundred_dave_stew")
        t.check("spiceSpoil.line", has(text, "If you add any more red spice to the stew you'll spoil it.")
            and var(t, "varb1879_hundred_dave_red") == 3, text)
        text = use(t, "spiceOther", "hundred_dave_spice_brown_1", "stew")
        t.check("spiceOther.line", has(text, "You have already seasoned a different stew. You should use that one.")
            and count(t, "stew") == 1, text)

        -- Blessed bone shards (index 1101 [29892..29901], 4031 [3462]).
        fresh(t, { { "chisel", 1 }, { "blessed_dagannoth_bones", 3 }, { "sun_kissed_bone", 1 } })
        use(t, "shards", "chisel", "blessed_dagannoth_bones", 12)
        expect_counts(t, "shards.dagannoth", { { "blessed_dagannoth_bones", 0 }, { "blessed_bone_shard", 300 } })
        use(t, "shardsSun", "sun_kissed_bone", "chisel", 3)
        expect_counts(t, "shardsSun.bones", { { "sun_kissed_bone", 0 }, { "blessed_bone_shard", 345 } })
        -- A walk ends the batch (a weak queue).
        t.cheat("::give blessed_dagannoth_bones 4")
        t.ticks(1)
        use(t, "shardsWalk", "chisel", "blessed_dagannoth_bones", 1)
        local _, here = t.world.tile()
        t.exec("shardsWalk.walk", t.player.goto_tile, here.x + 2, here.z, here.level)
        t.ticks(14)
        t.check("shardsWalk.stopped", count(t, "blessed_dagannoth_bones") == 3, "bones left " .. count(t, "blessed_dagannoth_bones"))

        -- Max cape (index 821, 1014, 4240, 3326, 842, 3430).
        fresh(t, { { "skillcape_max", 1 }, { "infernal_cape", 1 }, { "dizanas_quiver_charged", 1 } })
        text = use(t, "maxNoHood", "infernal_cape", "skillcape_max")
        t.check("maxNoHood.line", has(text, "You need your max cape hood to be able to combine those."), text)
        text = use(t, "maxQuiver", "dizanas_quiver_charged", "skillcape_max")
        t.check("maxQuiver.line", has(text, "You can only combine a Blessed dizana's quiver with a max cape."), text)
        t.cheat("::give skillcape_max_hood 1")
        t.ticks(1)
        use(t, "maxInfernal", "infernal_cape", "skillcape_max")
        t.exec("maxInfernal.yes", t.chat.choose, "Yes - combine this item with your max cape and lose it.")
        t.ticks(2)
        expect_counts(t, "maxInfernal.items", { { "skillcape_max_infernalcape", 1 }, { "skillcape_max_hood_infernalcape", 1 },
            { "skillcape_max", 0 }, { "skillcape_max_hood", 0 }, { "infernal_cape", 0 } })
        t.chat.close()
        fresh(t, { { "skillcape_max_assembler_trouver", 1 }, { "knife", 1 } })
        use(t, "maxApart", "knife", "skillcape_max_assembler_trouver")
        t.exec("maxApart.c1", t.chat.continue_, true)
        t.ticks(1)
        t.exec("maxApart.c2", t.chat.continue_, true)
        t.ticks(1)
        t.exec("maxApart.yes", t.chat.choose, "Yes, disassemble it.")
        t.ticks(5)
        expect_counts(t, "maxApart.items", { { "skillcape_max", 1 }, { "avas_assembler_trouver", 1 },
            { "skillcape_max_assembler_trouver", 0 } })
        t.chat.close()

        -- Looting bag (index 820 [15613..15637], [539663]).
        fresh(t, { { "looting_bag", 1 }, { "coins", 5000 }, { "dragon_arrowheads", 50 } })
        text = use(t, "bagOutside", "coins", "looting_bag")
        t.check("bagOutside.line", has(text, "You can't put items in the looting bag unless you're in the Wilderness.")
            and count(t, "coins") == 5000, text)
        t.cheat("::tele 0_47_61_10_51")
        t.ticks(3)
        use(t, "bagWarn", "coins", "looting_bag")
        t.check("bagWarn.box", t.chat.kind() ~= "none", tostring(t.chat.kind()))
        t.exec("bagWarn.c1", t.chat.continue_, true)
        t.ticks(1)
        t.exec("bagWarn.yes", t.chat.choose, "Yes, I understand how it works.")
        t.ticks(1)
        t.exec("bagWarn.all", t.chat.choose, "All")
        t.ticks(2)
        local bagged = bag_total(t, "coins")
        t.check("bagWarn.stored", count(t, "coins") == 0 and bagged == "5000", "bag coins " .. tostring(bagged))
        t.chat.close()
        t.exec("bagSettings.op", t.player.inv_op, "looting_bag", 4)
        t.ticks(1)
        local since = t.player._message_serial() or 0
        t.exec("bagSettings.all", t.chat.choose, "Store everything when using items on the bag.")
        t.ticks(1)
        text = lines_since(t, since)
        t.check("bagSettings.set", var(t, "varb6068_lootingbag_useallitems") == 1, text)
        use(t, "bagQuick", "dragon_arrowheads", "looting_bag")
        local heads = bag_total(t, "dragon_arrowheads")
        t.check("bagQuick.stored", count(t, "dragon_arrowheads") == 0 and heads == "50", "bag heads " .. tostring(heads))

        -- The god books' pages (index 4517 [2928..2990]).
        fresh(t, { { "unfinished_zamorakbook", 1 }, { "holy_book_z_page1", 1 }, { "holy_book_z_page2", 1 },
            { "holy_book_z_page3", 1 }, { "holy_book_z_page4", 1 } })
        text = use(t, "zamPage1", "holy_book_z_page1", "unfinished_zamorakbook")
        t.check("zamPage1.line", has(text, "You add the page to the book.") and count(t, "holy_book_z_page1") == 0, text)
        use(t, "zamPage2", "holy_book_z_page2", "unfinished_zamorakbook")
        use(t, "zamPage3", "holy_book_z_page3", "unfinished_zamorakbook")
        t.check("zamPage3.notyet", count(t, "unfinished_zamorakbook") == 1, "book " .. count(t, "unfinished_zamorakbook"))
        text = use(t, "zamPage4", "holy_book_z_page4", "unfinished_zamorakbook")
        t.check("zamPage4.complete", has(text, "The book is now complete! You can now use it to bless unholy symbols.")
            and count(t, "zamorakbook_complete") == 1 and count(t, "unfinished_zamorakbook") == 0, text)
        fresh(t, { { "tinderbox", 1 }, { "tog_sapphire_lantern_empty", 1 } })
        text = use(t, "sapphireNoOil", "tinderbox", "tog_sapphire_lantern_empty")
        t.check("sapphireNoOil.line", has(text, "You'll need to add some oil before you can light it."), text)

        t.chat.close()
        t.finish(0)
    end,
}
