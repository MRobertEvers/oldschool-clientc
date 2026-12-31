-- tamayu_talk_shop: after Tai Bwo Wannai Trio, Tamayu in his house sells his
-- spears through Talk-to, and has no Trade op. The house npc
-- (tbwt_tamayu_multinpc_house) resolves at varp_tbwt_main 6 to tbwt_tamayu, which
-- the cache gives Talk-to only; RSProx index 3013 (rev 231): "Stranger, why you
-- have returned?" ... "Would you like to buy some?", then the shop. Our content
-- used to point that slot at tbwt_tamayu_final (Talk-to, Trade).
--
--   ./src/build_opt/torirsserver --scriptrun test/skills/tamayu_talk_shop.lua --bots 1 \
--       --name tamayu0 --ticks 600 --session /tmp/tamayu --fixture test/quests/fixtures/fresh_lumbridge.ini
return {
    id = "tamayu_talk_shop",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setvar varp_tbwt_main ^tbwt_complete",
        "::setvar varp_torirs_tbwt_tamayu ^tbwt_tamayu_claimed_final_reward",
    },

    run = function(t)
        t.exec("goto", t.player.goto_tile, 2801, 3058, 0)
        t.ticks(3)
        local trade = t.player.talk_to("tbwt_tamayu_multinpc_house", 3)
        t.check("no.trade", trade ~= "ok", "Trade on Tamayu answered " .. tostring(trade))
        t.ticks(2)
        t.exec("tamayu.talk", t.player.talk_to, "tbwt_tamayu_multinpc_house", 1)
        t.exec("tamayu.dialog", t.chat.play, {
            "player:Hello, Tamayu, first son of Timfraku.",
            "npc:Stranger, why you have returned?",
            "player:I'm just passing through.",
            "npc:Using your new found poison I have been creating spears.",
            "options", "choose:Yes.",
            "player:Yes.",
        })
        t.expect("tamayu.shop", t.ui.await_open("shopmain", 5))
        t.finish(0)
    end,
}
