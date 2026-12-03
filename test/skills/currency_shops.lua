-- currency_shops: shopmain shops priced in something other than coins
-- (docs/rsprox-analysis/skilling/mining_2026-12-03.md "Non-coin shops"):
--   * Prospector Percy's Trade opens "Prospector Percy's Nugget Shop" on inv
--     187 (RSProx index 4721 [77..78]); a purchase takes golden nuggets at the
--     cache cost (prospector helmet 40, jacket 60) and never coins;
--   * too few: "You don't have enough golden nuggets." (the coin line's
--     shape; TokKul's is recorded 19 times, "You don't have enough TokKul.");
--   * TzHaar-Mej-Roh's Rune Store takes TokKul, not coins;
--   * a coin shop (Lumbridge general store) still takes coins.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/skills/currency_shops.lua --bots 1 \
--       --name cshop --ticks 600 --session /tmp/cshop --fixture test/raids/fixtures/fresh_lumbridge.ini

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

return {
    id = "currency_shops",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel hitpoints 99",
        "::give motherlode_nugget 100",
        "::give coins 5000",
        "::give tzhaar_token 5000",
        "::goto 3754 5666 0",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()

        -- Percy's nuggets.
        t.exec("percy.open", t.shop.open, "motherlode_percy", 3, "skill_guide_mining_ores")
        t.exec("percy.buy_helmet", t.shop.buy, "motherlode_reward_hat", 1)
        t.check("percy.helmet_paid", count(t, "motherlode_nugget") == 60 and count(t, "coins") == 5000,
            "nuggets " .. count(t, "motherlode_nugget") .. ", coins " .. count(t, "coins"))
        t.exec("percy.buy_jacket", t.shop.buy, "motherlode_reward_top", 1)
        t.check("percy.jacket_paid", count(t, "motherlode_nugget") == 0 and count(t, "coins") == 5000,
            "nuggets " .. count(t, "motherlode_nugget") .. ", coins " .. count(t, "coins"))
        local r = t.shop.buy("motherlode_reward_boots", 1)
        t.check("percy.short", r ~= "ok" and count(t, "motherlode_reward_boots") == 0
            and t.msg.expect("You don't have enough golden nuggets.") == "ok",
            "boots " .. count(t, "motherlode_reward_boots"))
        t.shop.close()
        t.ticks(2)

        -- TzHaar-Mej-Roh: TokKul.
        t.cheat("::goto 2462 5127 0")
        t.ticks(4)
        local tok0 = count(t, "tzhaar_token")
        t.exec("tzhaar.open", t.shop.open, "tzhaar_merchant_rune", 3, "tzhaar_shop_rune")
        t.exec("tzhaar.buy", t.shop.buy, "pack_firerune_tzhaar", 1)
        t.check("tzhaar.tokkul", count(t, "tzhaar_token") < tok0 and count(t, "coins") == 5000,
            "tokkul " .. tok0 .. " -> " .. count(t, "tzhaar_token") .. ", coins " .. count(t, "coins"))
        t.shop.close()
        t.ticks(2)

        -- A coin shop still takes coins (::shop opens the Lumbridge general store).
        t.cheat("::shop")
        t.ticks(2)
        t.exec("coins.attach", t.shop.attach, "generalshop1")
        local gp0, tok1 = count(t, "coins"), count(t, "tzhaar_token")
        t.exec("coins.buy", t.shop.buy, "pot_empty", 1)
        t.check("coins.paid", count(t, "coins") < gp0 and count(t, "tzhaar_token") == tok1,
            "coins " .. gp0 .. " -> " .. count(t, "coins") .. ", tokkul " .. count(t, "tzhaar_token"))
        t.shop.close()
        t.ticklog.mark("end")
    end,
}
