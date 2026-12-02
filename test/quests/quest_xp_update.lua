-- The quest XP rewards of 3 November 2026 (newspost "Quest Month Kick Off,
-- TFA Tweaks & More"), for a character that finished the quests before them:
-- Perdu's back pay as RSProx index 4465 [57..79] plays it, Aris's two Demon
-- Slayer lamps with a full and then a freer pack (4465 [177], [192..221]) and
-- King Roald's Shield of Arrav lamp (index 4635 [7510..7876]).
--
-- ::questmark writes a quest's completed state with no reward, which is what a
-- completion from before the update looks like: done, and nothing paid.
-- docs/rsprox-analysis/quests/quest_xp_update_2026_11.md is the checklist.
return {
    id = "quest_xp_update",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::questmark quest_piratestreasure", -- 800 Cooking
        "::questmark quest_merlinscrystal", -- 1,000 Firemaking
        "::questmark quest_trollstronghold", -- 2,000 Agility
        "::questmark quest_demonslayer",
        "::questmark quest_shieldofarrav",
        "::questmark quest_romeoandjuliet",
        "::questmark quest_blackknightsfortress",
        "::questmark quest_ernestthechicken",
        "::questmark quest_ghostsahoy", -- the Ectophial, on Perdu's list
        "::tele 0_50_50_29_15", -- beside Perdu, 4465 [57]
    },

    run = function(t)
        -- ---- Perdu: the offer, the box, the claim ----
        local before = select(2, t.skill.snapshot())
        t.exec("perdu.talk", t.player.talk_to, "lost_property_merchant_standard", 1)
        t.exec("perdu.claim", t.chat.play, {
            "npc:It seems you're missing out on some valuable experience",
            "mesbox:You are owed the following:",
            "options", "choose:Yes please.",
            "player:Yes please",
            "npc:There you go",
        })
        -- The list as 4465 [64] spells it: "N Skill XP. " per skill, a trailing space.
        t.exec("perdu.box", t.msg.expect, "You are owed the following: 800 Cooking XP. 1,000 Firemaking XP. 2,000 Agility XP. ")
        t.chat.close()
        t.ticks(2)
        t.exec("perdu.cooking", t.skill.expect_gain, "cooking", 800, before)
        t.exec("perdu.firemaking", t.skill.expect_gain, "firemaking", 1000, before)
        t.exec("perdu.agility", t.skill.expect_gain, "agility", 2000, before)

        -- Paid once: the second talk is his greeting and menu (RSProx index 3161
        -- [6093..6636]), and nothing moves.
        local paid = select(2, t.skill.snapshot())
        t.exec("perdu.again", t.player.talk_to, "lost_property_merchant_standard", 1)
        t.exec("perdu.why", t.chat.play, {
            "npc:Hello. I've found some stuff",
            "options", "choose:Why do you charge for returning lost items?",
            "player:Why do you charge for returning lost items?",
            "npc:You could get your stuff back elsewhere",
            "npc:So I'm earning my fee by saving you a trip",
            "options", "choose:Show me what you've found.",
            "player:Show me what you've found.",
        })
        t.exec("perdu.shop", t.ui.await_open, "lost_property", 10)
        t.exec("perdu.nothing_twice", t.skill.expect_gain, "cooking", 0, paid)

        -- The Ectophial (slot 0, list child 0): 4,600 coins, the shop again, and
        -- the slot gone from the list once it is held (3161 [7955]).
        t.exec("perdu.coins", t.cheat, "::give coins 5000")
        t.ticks(1)
        local drive = t.drive.api()
        local lr, list0 = drive.component("lost_property:list", 0)
        t.check("perdu.list", lr == "ok", tostring(lr))
        t.exec("perdu.buy", drive.if_click, list0, 1)
        t.ticks(2)
        t.exec("perdu.ectophial", t.inv.expect_has, "ectophial", 1)
        local _, coins_left = t.inv.count("coins")
        t.check("perdu.paid", coins_left == 400, "coins left " .. tostring(coins_left) .. " (want 5000 - 4600)")
        t.exec("perdu.shop_again", t.ui.await_open, "lost_property", 5)
        local lr2, list0b = drive.component("lost_property:list", 0)
        if lr2 == "ok" then
            drive.if_click(list0b, 1)
        end
        t.ticks(2)
        local _, ectos = t.inv.count("ectophial")
        t.check("perdu.no_second", ectos == 1, "ectophials " .. tostring(ectos) .. " (one-copy item: off the list once held)")
        -- The Chronicle (slot 47, child 94; 500 coins, offered to all): a
        -- multiple-copy item, so the quantity panel first (3161 [9654]). With
        -- 400 coins: "That costs 500 coins." and the shop shut (3161 [8310]).
        local function buy_chronicle(name)
            t.exec(name .. ".shop", t.ui.await_open, "lost_property", 5)
            local cr, chron = drive.component("lost_property:list", 94)
            t.check(name .. ".row", cr == "ok", tostring(cr))
            t.exec(name .. ".buy", drive.if_click, chron, 1)
            t.exec(name .. ".quantity", t.ui.await_open, "skillmulti", 10)
            -- One copy, as 3161 [9656] resumes it (sub = the quantity).
            t.exec(name .. ".pick", t.ui.press_pause, "skillmulti:a", 1, "skillmulti:a")
            t.ticks(3)
        end
        buy_chronicle("perdu.poor")
        t.check("perdu.poor.line", t.msg.expect("That costs 500 coins.") == "ok", "the line")
        t.exec("perdu.poor.none", t.inv.expect_absent, "chronicle")
        t.exec("perdu.trade", t.player.talk_to, "lost_property_merchant_standard", 3)
        t.exec("perdu.coins2", t.cheat, "::give coins 600")
        t.ticks(1)
        buy_chronicle("perdu.rich")
        t.exec("perdu.chronicle", t.inv.expect_has, "chronicle", 1)
        local _, coins_after = t.inv.count("coins")
        t.check("perdu.rich.paid", coins_after == 500, "coins left " .. tostring(coins_after) .. " (want 1000 - 500)")
        t.ui.close_modal()
        t.ticks(1)

        -- ---- the Lumbridge Guide: the same offer; "No thanks." keeps it owed ----
        t.exec("guide.owe", t.cheat, "::questmark quest_runemysteries") -- 500 Runecraft
        t.exec("guide.tele", t.cheat, "::tele 0_50_50_37_20")
        t.ticks(2)
        -- The first talk is his introduction, owed XP or not (the wiki's
        -- Transcript:Lumbridge Guide, "First time").
        t.exec("guide.first", t.player.talk_to, "lumbridge_guide", 1)
        t.exec("guide.first.menu", t.chat.play, {
            "npc:Greetings, adventurer! I see that you're new here",
            "options", "choose:More options...",
            "options", "choose:I'd better be off.",
            "player:I'd better be off.",
            "npc:Until next time, adventurer,",
        })
        t.chat.close()
        t.ticks(1)
        local guide = select(2, t.skill.snapshot())
        t.exec("guide.talk", t.player.talk_to, "lumbridge_guide", 1)
        t.exec("guide.refuse", t.chat.play, {
            "npc:It seems you're missing out on some valuable experience",
            "mesbox:You are owed the following:",
            "options", "choose:No thanks.",
            "player:No thanks",
            "npc:Fair enough",
        })
        t.chat.close()
        t.ticks(2)
        t.exec("guide.refused_nothing", t.skill.expect_gain, "runecraft", 0, guide)
        t.exec("guide.talk2", t.player.talk_to, "lumbridge_guide", 1)
        t.exec("guide.claim", t.chat.play, {
            "npc:It seems you're missing out on some valuable experience",
            "mesbox:You are owed the following:",
            "options", "choose:Yes please.",
            "player:Yes please",
            "npc:There you go",
        })
        t.exec("guide.box", t.msg.expect, "You are owed the following: 500 Runecraft XP. ")
        t.chat.close()
        t.ticks(2)
        t.exec("guide.runecraft", t.skill.expect_gain, "runecraft", 500, guide)

        -- His menu (4523 [3744]) and two answers; the quest one names the first
        -- starter quest not done (Cook's Assistant here).
        t.exec("guide.talk3", t.player.talk_to, "lumbridge_guide", 1)
        t.exec("guide.answers", t.chat.play, {
            "npc:Hello there, adventurer! Is there anything I can help you with?",
            "options", "choose:What's the best way to get better at combat?",
            "player:What's the best way to get better at combat?",
            "npc:For that, I'd suggest you talk to Captain Harlan",
            "options", "choose:I'm looking for a quest to go on.",
            "player:I'm looking for a quest to go on.",
            "npc:Well, I've heard my friend the cook is in need of a spot of help",
            "mesbox:The minimap in the top right corner",
            "npc:Is there anything else you need help with?",
            "options", "choose:No thank you.",
            "player:No thank you.",
        })
        t.chat.close()
        t.ticks(1)

        -- ---- Aris: no room for two lamps, then room ----
        t.exec("aris.tele", t.cheat, "::tele 0_50_53_3_32")
        t.ticks(2)
        t.exec("aris.fill", t.cheat, "::give logs 27")
        t.ticks(1)
        t.exec("aris.full_talk", t.player.talk_to, "aris", 1)
        t.exec("aris.full_menu", t.chat.play, { "npc:Greetings young one" })
        t.chat.close()
        t.exec("aris.full_no_lamp", t.inv.expect_absent, "demon_slayer_lamp")
        t.exec("aris.clear", t.cheat, "::clearinv")
        t.ticks(1)
        t.exec("aris.talk", t.player.talk_to, "aris", 1)
        t.exec("aris.gift", t.chat.play, {
            "npc:I have a little something here for you, young one",
            "player:How do you know I killed it",
            "npc:You forget. I'm good at knowing things",
        })
        t.chat.close()
        t.exec("aris.lamps", t.inv.expect_has, "demon_slayer_lamp", 2)

        local lamp = select(2, t.skill.snapshot())
        t.exec("aris.rub1", t.player.inv_op, "demon_slayer_lamp", 1)
        t.exec("aris.rub1.pick", t.chat.play, { "options", "choose:Ranged.", "mesbox:Your wish has been granted" })
        t.chat.close()
        t.exec("aris.rub1.box", t.msg.expect, "<col=0000ff>Your wish has been granted!</col> You have been awarded 1,000 Ranged experience!")
        t.exec("aris.rub1.var", t.var.await, "varb16777_demon_slayer_lamps", 1, 5)
        t.exec("aris.rub2", t.player.inv_op, "demon_slayer_lamp", 1)
        t.exec("aris.rub2.pick", t.chat.play, { "options", "choose:More options...", "options", "choose:Prayer", "mesbox:Your wish has been granted" })
        t.chat.close()
        t.exec("aris.rub2.var", t.var.await, "varb16777_demon_slayer_lamps", 2, 5)
        t.ticks(2)
        t.exec("aris.ranged", t.skill.expect_gain, "ranged", 1000, lamp)
        t.exec("aris.prayer", t.skill.expect_gain, "prayer", 1000, lamp)
        t.exec("aris.used_up", t.inv.expect_absent, "demon_slayer_lamp")

        -- Both used: Aris is back to her own talk.
        t.exec("aris.after", t.player.talk_to, "aris", 1)
        t.exec("aris.after.menu", t.chat.play, { "npc:Greetings young one" })
        t.chat.close()
        t.exec("aris.after.no_lamp", t.inv.expect_absent, "demon_slayer_lamp")

        -- ---- King Roald: the lamp before the greeting, the picker ----
        t.exec("roald.tele", t.cheat, "::tele 0_50_54_22_18")
        t.ticks(2)
        t.exec("roald.talk", t.player.talk_to, "king_roald", 1)
        t.exec("roald.gift", t.chat.play, {
            "npc:Here, citizen. I have this lamp for you",
            "player:Thanks",
        })
        t.chat.close()
        t.exec("roald.lamp", t.inv.expect_has, "soa_lamp", 1)
        local soa = select(2, t.skill.snapshot())
        t.exec("roald.rub", t.player.inv_op, "soa_lamp", 1)
        t.exec("roald.picker", t.ui.await_open, "xpreward", 10)
        -- 4635 [7876]: sub 7 is Agility.
        t.exec("roald.agility", t.ui.press_pause, "xpreward:universe", 7)
        t.ticks(3)
        t.exec("roald.box", t.msg.expect, "<col=0000ff>Your wish has been granted!</col> You have been awarded 500 Agility experience!")
        t.exec("roald.var", t.var.await, "varb16795_soa_lamp_used", 1, 5)
        t.chat.close()
        t.exec("roald.xp", t.skill.expect_gain, "agility", 500, soa)
        t.exec("roald.used_up", t.inv.expect_absent, "soa_lamp")

        -- ---- Romeo, Sir Amik and Veronica: the wiki's lines, the cache's lamps ----
        t.exec("romeo.tele", t.cheat, "::tele 0_50_53_11_33")
        t.ticks(2)
        t.exec("romeo.talk", t.player.talk_to, "romeo", 1)
        t.exec("romeo.gift", t.chat.play, { "npc:I heard Juliet had died. Terrible business. Her cousin" })
        t.chat.close()
        t.exec("romeo.lamp", t.inv.expect_has, "randj_lamp", 1)
        t.exec("romeo.rub", t.player.inv_op, "randj_lamp", 1)
        t.exec("romeo.picker", t.ui.await_open, "xpreward", 10)
        t.exec("romeo.agility", t.ui.press_pause, "xpreward:universe", 7)
        t.ticks(3)
        t.exec("romeo.var", t.var.await, "varb16794_randj_lamp_used", 1, 5)
        t.chat.close()
        t.exec("romeo.used_up", t.inv.expect_absent, "randj_lamp")

        t.exec("amik.tele", t.cheat, "::tele 2_46_52_16_8")
        t.ticks(2)
        t.exec("amik.talk", t.player.talk_to, "sir_amik_varze", 1)
        t.exec("amik.gift", t.chat.play, { "npc:I have a reward here for you, friend", "player:Thanks" })
        t.chat.close()
        t.exec("amik.lamps", t.inv.expect_has, "bkf_lamp", 2)
        local amik = select(2, t.skill.snapshot())
        t.exec("amik.rub", t.player.inv_op, "bkf_lamp", 1)
        t.exec("amik.rub.pick", t.chat.play, { "options", "choose:Attack.", "mesbox:Your wish has been granted" })
        t.chat.close()
        t.exec("amik.rub.var", t.var.await, "varb16776_bkf_lamps", 1, 5)
        t.ticks(2)
        t.exec("amik.attack", t.skill.expect_gain, "attack", 1000, amik)
        -- One used, one held: nothing more is owed.
        t.exec("amik.again", t.player.talk_to, "sir_amik_varze", 1)
        t.ticks(2)
        t.chat.close()
        t.exec("amik.one_left", t.inv.expect_has, "bkf_lamp", 1)

        t.exec("veronica.tele", t.cheat, "::tele 0_48_52_39_2")
        t.ticks(2)
        t.exec("veronica.talk", t.player.talk_to, "veronica", 1)
        t.exec("veronica.gift", t.chat.play, { "npc:Thank you for rescuing Ernest. He left this lamp for you", "player:Thanks" })
        t.chat.close()
        t.exec("veronica.lamp", t.inv.expect_has, "ernest_chicken_lamp", 1)
        t.finish()
    end,
}
