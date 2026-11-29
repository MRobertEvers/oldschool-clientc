-- talk_opens_shop: a shopkeeper's Talk-to branch that asks for the stock opens
-- the shop. tools/gen_shop_scripts.py wired each generated shop into the
-- owner's Trade (op3) stub and left the Talk-to branches saying "<Name> has
-- nothing to trade with yet." (42 of them). Aemad (East Ardougne) is the one
-- reported on the live server: "Oh that sounds interesting." printed the stub
-- line while Trade opened Aemad's Adventuring Supplies.
--
--   TORIRSSERVER_DEV=1 ./src/build_opt/torirsserver --scriptrun test/skills/talk_opens_shop.lua \
--       --bots 1 --name shop0 --ticks 600 --fixture test/raids/fixtures/fresh_lumbridge.ini
return {
    id = "talk_opens_shop",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- Aemad's Adventuring Supplies, East Ardougne.
        "::tele 0_40_51_54_30",
    },

    run = function(t)
        t.ticks(3)
        t.exec("aemad.talk", t.player.talk_to, "aemad", 1)
        t.exec("aemad.dialog", t.chat.play, {
            "npc:Hello there. You've come to the right place",
            "options", "choose:Oh that sounds interesting.",
            "player:Oh that sounds interesting.",
        })
        t.expect("aemad.shop", t.ui.await_open("shopmain", 5))
        t.finish(0)
    end,
}
