-- Hazeel Cult, what hazeelcult.lua does not walk through: the house before the quest as RSProx
-- index 4410 [122..298] goes through it, the refusals, the household at each stage on both sides,
-- a cut-off hand-in, full inventories, lost items and the journals. Stages are set here
-- (::setvar); the walk between them is hazeelcult.lua's.
return {
    id = "_hazeelcult_branches",
    fixture = "fresh_lumbridge.ini",
    max_frames = 240000,
    setup = { "::clearinv", "::setlevel attack 40", "::setlevel strength 40", "::setlevel hitpoints 40" },
    run = function(t)
        t.quest.bind({ varp = "varp_hazeelcultquest", constants = { not_started = 0, started = 2, spoken_clivet = 3, clivet_decision = 4,
            poured_poison = 5, finished_side_task = 6, given_armour_or_scroll = 7, complete = 9 }, display = "Hazeel Cult", points = 1 })
        t.ticklog.start()
        local function talk(name, sym, pages)
            t.exec(name .. ".talk", t.player.talk_to, sym, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function cheat(line)
            t.check("cheat " .. line, t.cheat(line) == "ok", line)
            t.ticks(1)
        end
        -- good: { stage, met, armour handed, jones arrested }; cult: { stage, dog, mark, scroll told }
        local function set(stage, bits)
            cheat("::hazeelcultreset")
            for _, b in ipairs(bits or {}) do cheat("::setvar " .. b[1] .. " " .. b[2]) end
            cheat("::setvar varp_hazeelcultquest " .. stage)
        end
        local GOOD = { "varbit_hazeelcult_clivet_location", 1 }
        local MET, DEAD = { "varbit_hazeelcult_alomone_met", 1 }, { "varbit_hazeelcult_alomone_vis", 2 }
        local HANDED = { "varbit_hazeelcult_given_armour", 1 }
        local CULT = { "varp_torirs_hazeelcult_side", 1 }
        local POISON = { "varbit_hazeelcult_given_poison", 1 }
        local function journal(name, want)
            local r, j = t.ui.journal_open("Hazeel Cult")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got:find(want, 1, true) ~= nil, tostring(r) .. " " .. got)
        end
        local function said(name, press, line)
            local mark = select(2, t.chat.lines(0))
            local since = type(mark) == "table" and #mark or 0
            t.exec(name .. ".press", press[1], press[2], press[3])
            t.ticks(6)
            local _, lines = t.chat.lines(0)
            local hit = false
            for i = since + 1, #(lines or {}) do
                local text = type(lines[i]) == "table" and lines[i].text or tostring(lines[i])
                if text:find(line, 1, true) then hit = true end
            end
            t.check(name, hit, line)
        end
        local function goto_tile(name, x, z, level) t.exec(name, t.player.goto_tile, x, z, level or 0) end
        cheat("::tele 0_40_51_9_11")
        t.ticks(3)

        -- ---------------------------------------------- before the quest [122..298]
        talk("guard.0", "guard_carnillean", { "player:Hello.", "npc:Hello there. I haven't seen you around here before.", "npc:Due to recent criminal activities",
            "npc:Anyone caught interfering with the person or possessions", "player:Well, I wasn't actually planning on doing anything like that...", "npc:Glad to hear it.", "end" })
        said("dog", { t.player.talk_to, "carnillean_dog", 1 }, "You pet the dog...")
        cheat("::tele 0_40_51_5_7")
        talk("ceril.deserve", "sir_ceril_carnillean", { "player:Hello there.", "npc:Blooming, thieving cultists!", "options", "choose:You probably deserve it.",
            "player:You probably deserve it.", "npc:And who are you to judge me?", "end" })
        talk("ceril.uptight", "sir_ceril_carnillean", { "player:Hello there.", "npc:Blooming, thieving cultists!", "options", "choose:You seem uptight. I'll leave you alone.",
            "player:You seem uptight. I'll leave you alone.", "npc:Yes, I doubt you could help anyway.", "end" })
        talk("ceril.no", "sir_ceril_carnillean", { "player:Hello there.", "npc:Blooming", "options", "choose:What's wrong?", "player:What's wrong?", "npc:It's those", "player:Have they", "npc:Well... no.",
            "player:I see.", "npc:You don't know me?", "player:Well I'm", "npc:Interesting...", "options", "choose:No.", "player:No thanks. I've got other plans.", "npc:Well no wonder I'm the one with the big house", "end" })
        t.expect("ceril.no.stage", t.quest.expect_stage("not_started"))
        talk("jones.0", "butler_jones_hazeel_cultist", { "player:Hello there.", "npc:Hello. How are you today?", "player:Good thank you, and yourself?", "npc:Very well, thank you.", "end" })
        cheat("::tele 0_40_51_10_6")
        talk("henryeta.0", "carnillean_wife", { "player:Hello.", "npc:Oh, hello. If you wish to look around the Carnillean family home", "player:Okay...", "end" })
        cheat("::tele 0_40_51_5_9")
        talk("philipe.0", "philipe_carnillean", { "player:Hello there.", "npc:What have you brought me? I want some more toys!", "player:I'm afraid I don't have any toys.", "npc:Toys! I want toys!", "end" })
        cheat("::tele 1_40_51_13_5")
        t.exec("cupboard.open", t.player.click_loc, "hazeelcbshut", 1)
        t.ticks(4)
        t.exec("cupboard.search", t.player.click_loc, "hazeelcbopen", 1)
        t.exec("cupboard.0", t.chat.play, { "mesbox:You search the cupboard, but find nothing of interest.", "end" })
        t.exec("wall.knock", t.player.click_loc, "carnilleanbookcase_knock", 1)
        t.exec("wall.0", t.chat.play, { "mesbox:You knock on the wall, but there doesn't seem to be anything out of the ordinary.", "end" })
        cheat("::tele 0_39_151_47_31")
        said("crate.0", { t.player.click_loc, "carnilleancrate", 1 }, "You search the crate, but find nothing of interest.")
        talk("claus.0", "claus_carnillean", { "player:Hello there.", "npc:Sorry, can't stop to chat!", "end" })
        t.exec("range.inspect", t.player.click_loc, "carnilleanrange", 1)
        t.exec("range.0", t.chat.play, { "mesbox:A pot of soup is bubbling away on the range.", "end" })
        cheat("::tele 0_40_151_9_18")
        talk("clivet.0", "clivet_hazeel_cultist", { "player:Hello there.", "npc:What do you want, adventurer?", "player:Just passing by.", "npc:You have no business here. Leave now.", "end" })

        -- ---------------------------------------------- started; spoken to Clivet
        set(2)
        journal("journal.2", "The Cultists are based in a Cave")
        cheat("::tele 0_40_51_5_7")
        talk("ceril.2", "sir_ceril_carnillean", { "player:Hello, Ceril.", "npc:That's Sir Ceril to you, you impudent scamp.", "player:Yeah yeah, I'm on it.", "npc:Good. I suggest you start with that cave", "end" })
        cheat("::tele 0_40_51_10_6")
        talk("henryeta.2", "carnillean_wife", { "player:Hello.", "npc:Oh, hello. I'm afraid I'm not very presentable", "player:Why? What's wrong?", "npc:It's those awful cultists!", "end" })
        cheat("::tele 0_40_51_5_9")
        talk("philipe.2", "philipe_carnillean", { "player:Hello there.", "npc:Mommy said you're here to kill all the nasty people", "player:Something like that.", "npc:Can I watch?", "player:No!", "end" })
        cheat("::tele 0_40_51_9_11")
        talk("guard.2", "guard_carnillean", { "player:Hello.", "npc:Hello there. I hear you're after that cult who broke in the other night.", "player:I'm just happy to be of help.", "end" })
        set(3)
        journal("journal.3", "has asked me to join them")
        cheat("::tele 0_40_151_9_18")
        talk("clivet.3.later", "clivet_hazeel_cultist", { "player:Hello.", "npc:So, you've returned.", "options", "choose:I need some time to think on this.", "player:I need some time to think on this.", "npc:Don't take too long.", "end" })
        talk("clivet.3.more", "clivet_hazeel_cultist", { "player:Hello.", "npc:So, you've returned.", "options", "choose:Alright, I've made my decision.", "player:Alright", "npc:And?", "options",
            "choose:Actually, I need more time to think on this.", "player:Actually, I need more time to think on this.", "npc:Don't take too long.", "end" })
        talk("clivet.3.noquestions", "clivet_hazeel_cultist", { "player:Hello.", "npc:So, you've returned.", "options", "choose:Before I decide, I have some questions for you.", "player:Before I decide", "npc:Very well.",
            "options", "choose:Actually, I have no questions.", "player:I have no more questions.", "npc:Then we have nothing more to discuss", "options", "choose:I need some time to think on this.", "player:I need some time", "npc:Don't take too long.", "end" })
        t.expect("clivet.3.stage", t.quest.expect_stage("spoken_clivet"))

        -- ---------------------------------------------- the first two islands and a valve left alone
        set(4, { GOOD })
        for n = 1, 2 do
            cheat("::setvar varp_torirs_hazeelcult_valves " .. (n == 1 and 1 or 3))
            cheat("::tele 0_40_151_8_17")
            t.exec("island" .. n .. ".board", t.player.click_loc, "hazeelsewerraft", 1)
            t.ticks(6)
            t.exec("island" .. n, t.chat.play, { "mesbox:The raft washes up the sewer and stops at the " .. (n == 1 and "first" or "second") .. " island.", "end" })
            t.exec("island" .. n .. ".back.board", t.player.click_loc, "hazeelsewerraft", 1)
            t.ticks(6)
            t.exec("island" .. n .. ".back", t.chat.play, { "mesbox:The raft flows back to the cave entrance.", "end" })
        end
        cheat("::tele 0_40_50_24_45")
        t.exec("valve3.look", t.player.click_loc, "sewervalve3", 1)
        t.exec("valve3.nothing", t.chat.play, { "options", "choose:Do nothing.", "mesbox:You leave the valve alone.", "end" })
        cheat("::tele 0_40_51_5_7")
        talk("ceril.4", "sir_ceril_carnillean", { "npc:You're back. Have you had any luck yet?", "player:I'm afraid not, Ceril.", "npc:That's Sir Ceril you blooming scoundrel!", "player:Yeah, well, just unlucky I guess.", "end" })

        -- ---------------------------------------------- Alomone dead: the chest, Jones, the hideout
        set(6, { GOOD, MET, DEAD })
        journal("journal.6", "I should recover the Stolen Armour")
        cheat("::tele 0_40_151_46_20")
        talk("cultist.6", "hazeel_cultist", { "player:Hello.", "npc:You have no place here!", "end" })
        talk("clivet.6", "clivet_hazeel_cultist_hideout", { "npc:You! Leave this place at once", "end" })
        cheat("::tele 0_40_151_49_10")
        cheat("::give bronze_dagger 28")
        t.exec("chest.full.search", t.player.click_loc, "hazeel_chest_closed", 1)
        t.exec("chest.full", t.chat.play, { "objbox:You find some armour in the chest, but you don't have enough room to take it.", "end" })
        cheat("::clearinv")
        cheat("::tele 0_40_51_5_7")
        talk("jones.6", "butler_jones_hazeel_cultist", { "player:Hello there.", "npc:Hello, adventurer. How are you doing with your quest?", "player:Drop the act, Jones.", "npc:Have you hit your head?",
            "player:Really? So you won't mind me telling Ceril then?", "npc:Oh, you think he'll take your word over mine?", "player:We'll see about that.", "end" })
        -- [1009]: the journal opened over Ceril's page; [1018]: he goes on from the armour.
        set(6, { GOOD, MET, DEAD, HANDED })
        talk("ceril.resume", "sir_ceril_carnillean", { "npc:Before we send you on your way", "player:I'd rather not", "npc:What? Right!" })
        journal("journal.1009", "before recovering the Stolen Armour./I returned the Stolen Armour to Ceril. I should now tell him/about Jones' treachery.")
        talk("ceril.resume.again", "sir_ceril_carnillean", { "npc:Before we send you on your way", "player:I'd rather not", "npc:What? Right!", "npc:Jones! This commoner", "npc:Nothing to do with me, sir.",
            "npc:Humph. Quite right too.", "npc:Right, I have made a decision.", "npc:Now take this and leave!", "npc:Don't worry, sir", "mesbox:Jones smirks at you.", "end" })
        t.expect("ceril.resume.stage", t.quest.expect_stage("given_armour_or_scroll"))
        t.ticks(2)
        local _, close = t.ui.widget("questscroll:close_button")
        t.check("scroll.close", t.ui.invoke(close, 1) == "ok", "questscroll:close_button")
        t.ticks(2)

        -- ---------------------------------------------- the household after the hand-in
        set(7, { GOOD, MET, DEAD, HANDED })
        journal("journal.7", "some proof")
        cheat("::tele 0_40_51_10_6")
        talk("henryeta.7", "carnillean_wife", { "player:Hello.", "npc:You! Don't think you can go around insulting our trusted staff", "player:Everything I said was the truth.", "npc:Ha! Don't be so ridiculous!", "end" })
        cheat("::tele 0_40_51_5_9")
        talk("philipe.7", "philipe_carnillean", { "player:Hello there.", "npc:Daddy says you don't like Mr Jones.", "player:Jones is a bad man.", "npc:Well if you think that, I don't like you!", "player:Well I'll do my best", "end" })
        cheat("::tele 0_40_51_9_11")
        talk("guard.7", "guard_carnillean", { "player:Hello there.", "npc:Hello, adventurer. I hear you accused Jones", "player:It is, but nobody believes me.", "npc:You have my utter faith", "npc:I always found it suspicious", "end" })
        cheat("::tele 0_39_151_47_31")
        talk("claus.7", "claus_carnillean", { "player:Hello there.", "npc:Hello. How are you today?", "player:Not bad, thanks.", "npc:Good good.", "end" })

        -- ---------------------------------------------- after the quest, the Carnillean side
        set(9, { GOOD, MET, DEAD, HANDED, { "varbit_hazeelcult_jones_cutscene", 1 }, { "varbit_hazeelcult_jones_location", 1 } })
        journal("journal.9", "QUEST COMPLETE!")
        cheat("::tele 0_40_51_5_7")
        t.check("jones.jailed", t.npc.nearest("butler_jones_hazeel_cultist_op", 6) ~= "ok", "no Jones in the house")
        talk("ceril.9", "sir_ceril_carnillean", { "player:Hello, Ceril.", "npc:Hello again, adventurer! It's good to see you!", "player:Don't worry about it!", "end" })
        cheat("::tele 0_40_51_10_6")
        talk("henryeta.9", "carnillean_wife", { "player:Hello.", "npc:Hello again, adventurer. Since you dealt with those horrible cultists", "player:I'm happy to have helped.", "end" })
        cheat("::tele 0_40_51_9_11")
        talk("guard.9", "guard_carnillean", { "player:Hello there.", "npc:Well look who it is!", "player:Thanks! So is everything all quiet around here now?", "npc:Indeed!", "end" })
        cheat("::tele 0_39_151_47_31")
        talk("claus.9", "claus_carnillean", { "player:Hey.", "npc:Well hello there, adventurer!", "player:Absolutely.", "npc:Glad to hear it.", "end" })

        -- ---------------------------------------------- the cult's side
        set(4, { CULT })
        cheat("::tele 0_40_151_9_18")
        cheat("::give bronze_dagger 28")
        talk("clivet.poison.full", "clivet_hazeel_cultist", { "player:Hello there.", "npc:Here's that poison you need.", "objbox:Clivet tries to give you some poison, but you don't have enough room to take it.", "end" })
        cheat("::clearinv")
        talk("clivet.poison", "clivet_hazeel_cultist", { "player:Hello there.", "npc:Here's that poison you need.", "objbox:Clivet gives you some poison.", "end" })
        talk("clivet.mission", "clivet_hazeel_cultist", { "player:Hello there.", "npc:You have a mission for us, adventurer.", "end" })
        cheat("::clearinv")
        talk("clivet.poison.lost", "clivet_hazeel_cultist", { "player:Hello there.", "npc:You have a mission for us, adventurer.", "player:I need some more poison.", "npc:Fool! Be more careful with it this time.", "objbox:Clivet gives you some poison.", "end" })
        journal("journal.cult.4", "To prove my loyalty, I need to pour some Poison")
        cheat("::tele 0_40_51_5_7")
        talk("jones.cult.4", "butler_jones_hazeel_cultist", { "player:Hello there.", "npc:Hello, adventurer. I hear your quest is going well.", "player:Really?", "npc:Oh yes. Do keep up the good work.", "end" })
        talk("ceril.cult.4", "sir_ceril_carnillean", { "npc:You're back.", "player:I'm afraid not, Ceril.", "npc:That's Sir Ceril you blooming scoundrel!", "player:Yeah, well", "end" })
        cheat("::tele 0_39_151_47_31")
        talk("claus.cult.4", "claus_carnillean", { "player:Hey.", "npc:You're that adventurer the family asked to help", "player:That's me.", "npc:Good luck with that!", "end" })
        t.exec("range.use", t.player.use_on, "poison", t.player.by_symbol("loc", "carnilleanrange"))
        t.exec("range.poison", t.chat.play, { "objbox:You pour the poison into the pot and it dissolves into the soup.", "end" })
        t.expect("range.poison.stage", t.quest.expect_stage("poured_poison"))
        cheat("::give poison 1")
        t.exec("range.again.use", t.player.use_on, "poison", t.player.by_symbol("loc", "carnilleanrange"))
        t.exec("range.again", t.chat.play, { "mesbox:You've already done enough poisoning.", "end" })
        cheat("::give bread 1")
        t.exec("range.bread.use", t.player.use_on, "bread", t.player.by_symbol("loc", "carnilleanrange"))
        t.exec("range.bread", t.chat.play, { "npc:Oi - I don't want people messing around with my range!", "end" })
        talk("claus.cult.5", "claus_carnillean", { "npc:Hello there. Caught any of those weird cultists yet?", "player:Afraid not.", "npc:Well, keep at it!", "end" })
        cheat("::tele 0_40_51_5_7")
        t.check("dog.gone", t.npc.nearest("carnillean_dog_vis", 12) ~= "ok", "no Scruffy")
        talk("ceril.cult.5", "sir_ceril_carnillean", { "player:Hello again.", "npc:Oh the inhumanity...", "npc:My son is a good boy, really", "player:Scruffy?", "npc:He's been with our family for twenty years...",
            "player:Your dog got poisoned?", "npc:I agree!", "player:Uh... yeah... me too.", "end" })
        talk("ceril.cult.5b", "sir_ceril_carnillean", { "player:Hello again.", "npc:Oh the misery...", "player:Uh... I'm sure they won't get away with it...", "end" })
        cheat("::tele 0_40_151_9_18")
        cheat("::clearinv")
        cheat("::give bronze_dagger 28")
        talk("clivet.mark.full", "clivet_hazeel_cultist", { "player:I poisoned the food as requested", "npc:Yes, we heard", "player:So what now?", "npc:I would like you", "npc:However", "player:But how", "npc:For that, you'll need this.",
            "objbox:Clivet tries to give you an amulet, but you don't have enough room to take it.", "end" })
        cheat("::clearinv")
        talk("clivet.mark", "clivet_hazeel_cultist", { "npc:Here, you'll need this.", "objbox:Clivet gives you an amulet.", "npc:Going from left to right", "end" })
        talk("clivet.mark.what", "clivet_hazeel_cultist", { "player:What am I meant to be doing?", "npc:Use the raft here", "npc:Be warned", "npc:Going from left to right", "end" })
        t.exec("mark.inspect.op", t.player.inv_op, "mark_of_hazeel", 1)
        t.exec("mark.inspect", t.chat.play, { "objbox:It's an amulet worn by members of the Hazeel Cult.", "end" })
        cheat("::clearinv")
        talk("clivet.mark.lost", "clivet_hazeel_cultist", { "player:I lost that amulet you gave me.", "npc:Careless!", "objbox:Clivet gives you an amulet.", "end" })
        set(6, { CULT, POISON, { "varbit_carnillean_dog_vis", 2 }, { "varbit_hazeelcult_sewer_chat", 1 }, { "varbit_hazeelcult_given_amulet", 1 } })
        journal("journal.cult.6", "I need to find the Scroll")
        cheat("::tele 0_40_151_47_12")
        talk("alomone.cult.6", "alomone_hazeel_cultist", { "player:Hello, Alomone.", "npc:Hazeel has already waited far too long", "player:Don't worry, I'm on it.", "end" })
        talk("cultist.cult.6", "hazeel_cultist", { "player:Hello.", "npc:I cannot talk right now.", "end" })
        cheat("::tele 0_40_51_5_7")
        talk("jones.cult.6", "butler_jones_hazeel_cultist", { "player:Hello there.", "npc:Hello, adventurer. I hear your quest is going well.", "player:I'm making progress.", "npc:Ah yes, the scroll.", "player:Hmm...", "end" })
        cheat("::tele 2_40_51_12_6")
        t.exec("scrollchest.locked.search", t.player.click_loc, "carnilleanshutchest", 1)
        t.exec("scrollchest.locked", t.chat.play, { "mesbox:The chest is locked. It looks like it needs a key.", "end" })
        set(7, { CULT, POISON, { "varbit_carnillean_dog_vis", 2 }, { "varbit_hazeelcult_sewer_chat", 1 }, { "varbit_hazeelcult_given_amulet", 1 } })
        cheat("::tele 0_40_151_47_12")
        talk("alomone.cult.noscroll", "alomone_hazeel_cultist", { "player:Hello, Alomone.", "npc:Have you brought the scroll of restoration?", "player:Nope, sorry.", "npc:You must find it and bring it to me!", "end" })
        cheat("::tele 0_40_51_9_11")
        talk("guard.cult.7", "guard_carnillean", { "player:Hello there.", "npc:Hello, adventurer. I hope you find the cult soon.", "player:That's worrying.", "npc:Yes, it is.", "end" })
        set(9, { CULT, POISON, { "varbit_carnillean_dog_vis", 2 }, { "varbit_hazeelcult_sewer_chat", 1 }, { "varbit_hazeelcult_given_amulet", 1 }, { "varbit_hazeelcult_given_scroll", 1 }, { "varbit_hazeelcult_hazeel_cutscene", 1 } })
        cheat("::tele 0_40_151_47_12")
        talk("alomone.cult.9", "alomone_hazeel_cultist", { "player:Hello, Alomone.", "npc:Welcome, adventurer.", "end" })
        cheat("::tele 0_40_151_9_18")
        talk("clivet.cult.9", "clivet_hazeel_cultist", { "player:Hello.", "npc:It is good to see you once more", "player:I lost that amulet you gave me.", "npc:You should be more careful.", "objbox:Clivet gives you an amulet.", "end" })
        cheat("::tele 0_40_51_5_7")
        talk("jones.cult.9", "butler_jones_hazeel_cultist", { "player:Hello there.", "npc:It's an honour", "player:Not bad", "npc:Unfortunately", "npc:Still", "player:I see.", "end" })
        talk("ceril.cult.9", "sir_ceril_carnillean", { "player:Hello, Ceril.", "npc:Oh... I may be wrong...", "npc:I think you'd better keep out of my way.", "end" })

        -- ---------------------------------------------- a save from before the varbits were kept
        cheat("::hazeelcultreset")
        cheat("::setvar varp_hazeelcultquest 7")
        cheat("::tele 0_40_50_27_37")
        cheat("::tele 0_40_51_5_7")
        t.expect("migrate.good.met", t.var.await_server("varbit_hazeelcult_alomone_vis", 2, 5))
        t.expect("migrate.good.clivet", t.var.await_server("varbit_hazeelcult_clivet_location", 1, 5))
        cheat("::hazeelcultreset")
        cheat("::setvar varp_torirs_hazeelcult_side 1")
        cheat("::setvar varp_hazeelcultquest 6")
        cheat("::tele 0_40_50_27_37")
        cheat("::tele 0_40_51_5_7")
        t.expect("migrate.cult.dog", t.var.await_server("varbit_carnillean_dog_vis", 2, 5))
        t.finish(0)
    end,
}
