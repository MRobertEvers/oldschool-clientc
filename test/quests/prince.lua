-- Prince Ali Rescue as RSProx index 4380 plays it (rev 241.1, world 631):
-- docs/rsprox-analysis/quests/prince_ali_rescue.md. Bracketed ticks are the recording's.
--   [292..304] Hassan, accepted          [313..342] Osman, left at his menu
--   [356..369] Ned's shop, then the wig asked for with too little wool
--   [398..416] the wig                   [418] dyed
--   [459..472] Aggie's paste             [500..556] Lady Keli, twice; the imprint
--   [618..623] the key at a furnace      [638..644] Leela
--   [667..707] Joe                       [712..719] the rope
--   [720..725] the cell                  [726..737] the prince
--   [748..755] Hassan and the scroll
-- The recorder travelled by glory and tablet; the driver walks. Every other branch is
-- test/quests/_prince_branches.lua.

local FURNACE = { 3226, 3256, 0 }

return {
    id = "prince",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- What the recorder bought on the Grand Exchange [109..263], and his own water and coins.
        "::give softclay 1", "::give ball_of_wool 3", "::give yellowdye 1", "::give redberries 1",
        "::give pot_flour 1", "::give bucket_water 1", "::give ashes 1", "::give bronze_bar 1",
        "::give pink_skirt 1", "::give beer 3", "::give rope 1", "::give coins 100",
        -- The jail guards are level 26 and hunt; the recorder was combat 31 with 24 hitpoints. This is
        -- over the quest's recommended 10, so no advisory box, as recorded.
        "::setlevel hitpoints 60", "::setlevel defence 40", "::give lobster 6",
    },

    run = function(t)
        t.quest.bind({
            varp = "varp_princequest",
            constants = { not_started = 0, started = 10, spoken_osman = 20, prep_finished = 30, one_beer = 31,
                guard_drunk = 40, tied_keli = 50, saved = 100, complete = 110, questpoints = 3 },
            row = "quest_princealirescue",
            display = "Prince Ali Rescue",
            points = 3,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("prince.reset", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function holds(name, want)
            local bad = {}
            for item, n in pairs(want) do
                local have = count(item)
                if have ~= n then bad[#bad + 1] = item .. "=" .. tostring(have) .. " want " .. n end
            end
            t.check(name, #bad == 0, #bad == 0 and "as recorded" or table.concat(bad, ", "))
        end
        -- The menu on screen, row for row and in order, then the pick.
        local function menu(name, want, pick)
            t.exec(name .. ".open", t.chat.play, { "options" })
            local r, rows = t.chat.options()
            local got = {}
            for i, row in ipairs(r == "ok" and rows or {}) do
                got[i] = type(row) == "table" and tostring(row.text or row[1]) or tostring(row)
            end
            got = table.concat(got, "|")
            t.check(name, got == want, got)
            if pick then t.exec(name .. ".pick", t.chat.play, { "choose:" .. pick }) end
        end
        local function eat()
            local r, hp = t.skill.read("hitpoints")
            if r == "ok" and hp.level < 30 and (count("lobster") or 0) > 0 then
                t.player.inv_op("lobster", 1)
                t.ticks(1)
            end
        end
        local function door(name, loc, open, at, near, far)
            t.exec(name, t.player.pass_door, { closed = loc, open = open, at = at, near = near, far = far })
        end
        local function jail(name, inside)
            eat()
            local out, into = { 3128, 3247 }, { 3128, 3246 }
            door(name, "elfdoor", "elfdooropen", { 3128, 3246, 0 }, inside and out or into, inside and into or out)
            if inside then
                -- [499], [665] shut behind him: the guard who followed cannot reach the talk.
                t.exec(name .. ".shut", t.player.click_loc, "elfdooropen", 1)
                t.ticks(2)
            end
            eat()
        end

        -- [292..304] Hassan.
        t.ticklog.mark("leg.hassan")
        t.exec("goto-palace", t.player.goto_tile, 3293, 3168, 0)
        -- Pressed for the first time in this world, so only the closed leaf is known to the client.
        t.exec("hassan.doorIn", t.player.pass_door, { closed = "bankdoor_l", at = { 3293, 3167, 0 },
            near = { 3293, 3168 }, far = { 3293, 3165 },
            far_ok = function(tile) return tile.z <= 3166 end, far_desc = "in Hassan's hall" })
        t.exec("hassan.talk", t.player.talk_to, "hassan", 1)
        t.check("hassan.head", t.chat.expect_head("hassan"))
        t.exec("hassan.hello", t.chat.play, { "npc:Greetings! I am Hassan, Chancellor to the Emir of Al Kharid." })
        menu("hassan.menu", "Is there anything I can help you with?|It's just too hot here. How can you stand it?|"
            .. "Do you mind if I just kill your warriors?|I'd better be off.", "Is there anything I can help you with?")
        t.exec("hassan.issue", t.chat.play, { "player:Is there anything I can help you with?",
            "npc:Well... we do currently have a very urgent issue we need to resolve, and I suppose you look like someone who knows how to get a job done. Are you definitely interested in helping?" })
        local _, title = t.chat.options_title()
        t.check("hassan.confirm_title", title == "Start the Prince Ali Rescue quest?", tostring(title))
        menu("hassan.confirm", "Yes.|No.", "Yes.")
        t.expect("hassan.not_started_yet", t.quest.expect_stage("not_started"))
        t.exec("hassan.ofcourse", t.chat.play, { "player:Of course." })
        t.exec("hassan.accepted", t.chat.expect_text, "You'll find our Spymaster, Osman, just outside the palace. Go to him and tell him I sent you. He will fill you in on the details of our problem.")
        t.expect("hassan.started", t.quest.expect_stage("started"))
        t.expect("hassan.started_line", t.msg.expect("You've started a new quest: "))
        t.exec("hassan.end", t.chat.play, { "npc:You'll find our Spymaster, Osman", "player:Alright, I'll get to it.", "end" })

        -- [313..342] Osman; the stage goes out before "Sounds like I should...".
        t.ticklog.mark("leg.osman")
        door("hassan.doorOut", "bankdoor_l", "openbankdoor_l", { 3293, 3167, 0 }, { 3293, 3166 }, { 3293, 3168 })
        t.exec("goto-osman", t.player.walk_to, 3290, 3179)
        t.exec("osman.talk", t.player.talk_to, "osman", 1)
        t.exec("osman.briefing", t.chat.play, {
            "player:Osman? I was told by the Chancellor to come and speak to you. Apparently you have an issue that I can help with.",
            "npc:That would be an apt description. However, I find you to be an interesting choice by the Chancellor. Why has he chosen to trust you with this task over one of our own?",
            "player:Er... I just asked if he needed help and he said yes.",
            "npc:That man is far too trusting at a time when we must take extra care. However, if he has made his decision, I will not question it. Still, you should know that I will be keeping a close eye on you.",
            "player:Fair enough. So what is this issue?",
            "npc:Prince Ali, heir to the Emir of Al Kharid, has been taken. My spies have already discovered where he is being held, but we need someone to make the rescue.",
            "player:Well I'm sure I can manage that. How do I go about rescuing him?",
            "npc:The Prince has been taken by a group of bandits led by the self-proclaimed 'Lady' Keli. They are holding him in the abandoned jail just east of Draynor Village.",
            "npc:According to our information, Keli is the only one able to freely move around the area. For you to get the Prince out, you will need to disguise him as her. She will of course need dealing with first.",
            "player:Why can't I just go in and kill her and her bandits?",
            "npc:And endanger the life of the Prince in the process? No. There will be no unnecessary risks. We need to do this with as little bloodshed as possible.",
            "player:You make a fair point. Do you know what Keli looks like?",
            "npc:She has blonde hair and wears pink clothes. My daughter, Leela, one of my spies, is currently in Draynor Village keeping an eye on the jail. I'm sure she can help you with the specifics.",
            "npc:Before you go, there is one more thing. You'll need a key to get the Prince out of his cell. Keli has the only one. You could steal it, but that seems like a risk we should avoid.",
            "player:But if she has the only copy, and I can't just steal it, how do I get the key?",
            "npc:If you bring me an imprint of the key along with a bronze bar, I can show you how to make a copy. You should be able to make an imprint of the key using some soft clay.",
        })
        t.expect("osman.still_started", t.quest.expect_stage("started"))
        t.exec("osman.keli_key", t.chat.play, { "npc:Of course, you'll need to find a way to get Keli to show you the key without causing suspicion. I'm sure Leela can help you with that." })
        t.expect("osman.spoken", t.quest.expect_stage("spoken_osman"))
        t.exec("osman.end", t.chat.play, { "player:Sounds like I should head on over to Draynor Village and see Leela then.",
            "npc:Indeed. Do you have any further questions before you go?" })
        menu("osman.menu", "Do you know why they've taken the Prince?|Where abouts in Draynor is Leela?|No. I think I know everything I need to.")
        -- [341] the recorder walked off.
        t.exec("osman.walkAway", t.player.walk_to, 3286, 3182)

        -- [351..369] Ned: the shop looked at, then the wig asked for with two balls of wool.
        t.ticklog.mark("leg.ned")
        t.exec("goto-ned", t.player.goto_tile, 3102, 3258, 0)
        t.player.inv_op("ball_of_wool", 5)
        t.ticks(2)
        holds("ned.woolDropped", { ball_of_wool = 2 })
        door("ned.doorIn", "poordoor", "poordooropen", { 3101, 3258, 0 }, { 3102, 3258 }, { 3100, 3258 })
        t.exec("ned.talk", t.player.talk_to, "ned", 1)
        t.exec("ned.hello", t.chat.play, { "npc:Why, hello there, lad. Me friends call me Ned. I was a man of the sea, but it's past me now. Could I be making or selling you some rope?" })
        local NED = "Could you make other things apart from rope?|Yes, I would like some rope.|No thanks, Ned. I don't need any."
        local OTHER = "Could you knit me a sweater?|How about some sort of wig?|Could you repair the arrow holes in the back of my shirt?|Actually, I don't need anything."
        menu("ned.menu", NED, "Could you make other things apart from rope?")
        t.exec("ned.other", t.chat.play, { "player:Could you make other things apart from rope?", "npc:I'm sure I can. What are you thinking of?" })
        menu("ned.otherMenu", OTHER, "How about some sort of wig?")
        t.exec("ned.wigNoWool", t.chat.play, { "player:How about some sort of wig?",
            "npc:Well... that's an interesting thought. Yes, I think I could do something. Give me three balls of wool and I might be able to do it.",
            "player:Great, I will get some. I think a wig would be useful.", "end" })

        -- [398..416] back with the third ball.
        door("ned.doorOut", "poordoor", "poordooropen", { 3101, 3258, 0 }, { 3101, 3258 }, { 3102, 3258 })
        t.exec("ned.takeWool", t.player.click_obj, "ball_of_wool")
        t.inv.await("ball_of_wool", 3, 10)
        door("ned.doorIn2", "poordoor", "poordooropen", { 3101, 3258, 0 }, { 3102, 3258 }, { 3100, 3258 })
        t.exec("ned.talk2", t.player.talk_to, "ned", 1)
        t.exec("ned.hello2", t.chat.play, { "npc:Hello again, lad. Something I can help you with? Want to buy some rope perhaps?",
            "choose:Could you make other things apart from rope?", "player:Could you make other things apart from rope?",
            "npc:I'm sure I can. What are you thinking of?", "choose:How about some sort of wig?",
            "player:How about some sort of wig?", "npc:Give me three balls of wool" })
        menu("ned.wigMenu", "I have them here. Please make me a wig.|Actually, I don't need one right now.", "I have them here. Please make me a wig.")
        t.exec("ned.make", t.chat.play, { "player:I have them here. Please make me a wig.", "npc:Okay, I'll have a go." })
        t.exec("ned.wigBox", t.chat.expect_text, "Ned gives you a pretty good wig.")
        holds("ned.wig", { plainwig = 1, ball_of_wool = 0 })
        t.exec("ned.end", t.chat.play, { "*",
            "npc:Here you go. How's that for a quick effort? Not bad I think!",
            "player:Thanks Ned. There's more to you than meets the eye.", "end" })
        door("ned.doorOut2", "poordoor", "poordooropen", { 3101, 3258, 0 }, { 3101, 3258 }, { 3102, 3258 })

        -- [418] the dye on the wig.
        t.exec("wig.dye", t.player.use_item_on_item, "yellowdye", "plainwig")
        t.inv.await("blondwig", 1, 5)
        holds("wig.dyed", { blondwig = 1, plainwig = 0, yellowdye = 0 })

        -- [459..472] Aggie.
        t.ticklog.mark("leg.aggie")
        t.exec("goto-aggie", t.player.goto_tile, 3089, 3258, 0)
        door("aggie.doorIn", "poordoor", "poordooropen", { 3088, 3258, 0 }, { 3089, 3258 }, { 3087, 3258 })
        t.exec("aggie.talk", t.player.talk_to, "aggie", 1)
        t.exec("aggie.hello", t.chat.play, { "npc:What can I help you with?" })
        menu("aggie.menu", "Cool, do you turn people into frogs?|What could you make for me?|Can you make skin paste?|You mad old witch, you can't help me.|I'm okay, thanks.", "Can you make skin paste?")
        t.exec("aggie.paste", t.chat.play, { "player:Can you make skin paste?",
            "npc:Yes, I can. I see you already have the ingredients - the water, flour, ashes and redberries. Would you like me to mix some for you now?" })
        menu("aggie.confirm", "Yes please. Mix me some skin paste.|No thank you. I don't need any skin paste right now.", "Yes please. Mix me some skin paste.")
        t.exec("aggie.mix", t.chat.play, { "player:Yes please. Mix me some skin paste.",
            "npc:That should be simple. Hand the things to Aggie then." })
        t.exec("aggie.handBox", t.chat.expect_text, "You hand the ash, flour, water and redberries to Aggie. She tips the ingredients into a cauldron and mutters some words.")
        t.exec("aggie.handBox.click", t.chat.play, { "*" })
        t.exec("aggie.words", t.chat.expect_text, "Tourniquet, Fenderbaum, Tottenham, Marshmallow, Marblearch.")
        holds("aggie.not_taken_yet", { skinpaste = 0, ashes = 1, redberries = 1, pot_flour = 1, bucket_water = 1 })
        t.exec("aggie.chant", t.chat.play, { "npc:Tourniquet, Fenderbaum" })
        t.exec("aggie.box", t.chat.expect_text, "Aggie hands you the skin paste.")
        holds("aggie.paste_made", { skinpaste = 1, ashes = 0, redberries = 0, pot_flour = 0, bucket_water = 0 })
        t.exec("aggie.end", t.chat.play, { "*",
            "npc:There you go dearie. That will make you look good at the Varrock dances.", "end" })
        door("aggie.doorOut", "poordoor", "poordooropen", { 3088, 3258, 0 }, { 3088, 3258 }, { 3089, 3258 })

        -- [500..515] Keli, the rumours and the training first.
        t.ticklog.mark("leg.keli")
        t.exec("goto-jail", t.player.goto_tile, 3128, 3247, 0)
        jail("keli.doorIn", true)
        t.exec("keli.talk", t.player.talk_to, "lady_keli", 1)
        t.exec("keli.hello", t.chat.play, { "player:Are you the famous Lady Keli? Leader of the toughest gang of bandits around?",
            "npc:Yes, I am Keli. You've heard of me then?" })
        menu("keli.menu", "Heard of you? You're famous in Gielinor!|I've heard rumours that you kill people.|No, I've never really heard of you.", "I've heard rumours that you kill people.")
        t.exec("keli.rumours", t.chat.play, { "player:I've heard rumours that you kill people.",
            "npc:There's always someone ready to spread rumours. I hear all sort of ridiculous things these days." })
        local PLAN = "What's your latest plan then?|You must have trained a lot for this work.|I shouldn't disturb someone as tough as you."
        menu("keli.rumoursMenu", PLAN, "You must have trained a lot for this work.")
        t.exec("keli.trained", t.chat.play, { "player:You must have trained a lot for this work.",
            "npc:I have used a sword since I was a girl. My first kill was before I was even six years old." })
        menu("keli.trainedMenu", "What's your latest plan then?|I shouldn't disturb someone as tough as you.", "I shouldn't disturb someone as tough as you.")
        t.exec("keli.goodbye", t.chat.play, { "player:I shouldn't disturb someone as tough as you.", "npc:Yes, I am very busy. Goodbye.", "end" })

        -- [518..556] again, to the imprint.
        eat()
        t.exec("keli.talk2", t.player.talk_to, "lady_keli", 1)
        t.exec("keli.famous", t.chat.play, { "player:Are you the famous Lady Keli?", "npc:Yes, I am Keli.",
            "choose:Heard of you? You're famous in Gielinor!", "player:Heard of you? You're famous in Gielinor!",
            "npc:That's very kind of you to say. Reputations are not easily earned. I have managed to succeed where many fail." })
        menu("keli.famousMenu", PLAN, "What's your latest plan then?")
        t.exec("keli.plan", t.chat.play, { "player:What's your latest plan then?", "npc:Why do you want to know?",
            "player:Well I was actually hoping to join your group.",
            "npc:Join us? Interesting... I suppose you do look the type.",
            "npc:You'll of course need to properly prove yourself before we let you join us. However, what I can tell you is that we currently have a very valuable prisoner. If all goes well, he will make us very rich." })
        menu("keli.prisonerMenu", "Ah, I see. You must have been very skillful.|How do you know someone won't try to free him?|Well good luck with it.", "Ah, I see. You must have been very skillful.")
        t.exec("keli.skillful", t.chat.play, { "player:Ah, I see. You must have been very skillful.",
            "npc:To catch him? Oh yes. We had to grab him without his bodyguards noticing. It was a stroke of genius. Mostly my doing, of course." })
        menu("keli.skillfulMenu", "How do you know someone won't try to free him?|Well good luck with it.", "How do you know someone won't try to free him?")
        t.exec("keli.key", t.chat.play, { "player:How do you know someone won't try to free him?",
            "npc:There is no way to release him. The only key to his cell is on a chain around my neck, and the locksmith who made it died very suddenly.",
            "npc:There isn't another key like this in the world." })
        menu("keli.keyMenu", "Could I see the key please?|That is a good way to keep secrets.|Well I'll be off. Good luck.", "Could I see the key please?")
        t.exec("keli.see", t.chat.play, { "player:Could I see the key please?", "npc:Why?",
            "player:It will be something I can tell my grandchildren, when you are even more famous than you are now.",
            "npc:Well I suppose there's no harm in letting you see it. After all, you have no hope of stealing it." })
        t.exec("keli.keyBox", t.chat.expect_text, "Keli shows you a small key on a strong looking chain.")
        t.exec("keli.keyBox.click", t.chat.play, { "*" })
        menu("keli.touchMenu", "Could I touch the key for a moment please?|Thank you. I'd better go now.", "Could I touch the key for a moment please?")
        t.exec("keli.touch", t.chat.play, { "player:Could I touch the key for a moment please?", "npc:Well... only for a moment then." })
        t.exec("keli.printBox", t.chat.expect_text, "As you touch the key, you take an imprint of it using your soft clay.")
        holds("keli.print", { keyprint = 1, softclay = 0 })
        t.exec("keli.end", t.chat.play, { "*", "player:Thank you so much! You are too kind.",
            "npc:You are welcome, but run along now. I will need some time to consider your request to join us.", "end" })
        jail("keli.doorOut", false)

        -- [618..623] the furnace: the question, then the key a tick after the sequence.
        t.ticklog.mark("leg.furnace")
        t.exec("goto-furnace", t.player.goto_tile, 3223, 3254, 0)
        local _, xp = t.skill.snapshot()
        t.exec("furnace.use", t.player.use_on, "keyprint", t.player.by_symbol("loc", "fai_falador_furnace"), { at = FURNACE })
        t.await({ level = function() return t.chat.kind() == "options" end, note = "the furnace's question" }, 10)
        local _, ask = t.chat.options_title()
        t.check("furnace.title", ask == "Create a key using the key print?", tostring(ask))
        menu("furnace.menu", "Yes|No", "Yes")
        t.inv.await("princeskey", 1, 10)
        holds("furnace.key", { princeskey = 1, keyprint = 0, bronze_bar = 0 })
        t.expect("furnace.crafting", t.skill.expect_gain("crafting", 2, xp))

        -- [638..644] Leela, with everything: stage 30 on "Good work.".
        t.ticklog.mark("leg.leela")
        t.exec("goto-leela", t.player.goto_tile, 3112, 3259, 0)
        t.exec("leela.talk", t.player.talk_to, "leela", 1)
        t.exec("leela.hello", t.chat.play, { "player:You must be Leela. Your father sent me to help rescue Prince Ali.",
            "npc:Yes, he sent word ahead that you'd be coming. Are you aware of the plan?",
            "player:Yes. In fact, I already have everything we need." })
        t.exec("leela.good", t.chat.expect_text, "Good work. Now, before breaking the Prince out, you'll need to find a way to deal with his personal guard. He's talkative, so try to find a weakness. Remember, we don't want any unneeded violence.")
        t.expect("leela.prep_finished", t.quest.expect_stage("prep_finished"))
        t.exec("leela.end", t.chat.play, { "npc:Good work.", "player:Alright. I'll go have a chat to this guard.", "end" })

        -- [667..707] Joe: his life, his boyhood, his wages, three beers.
        t.ticklog.mark("leg.joe")
        t.exec("goto-jail2", t.player.goto_tile, 3128, 3247, 0)
        jail("joe.doorIn", true)
        t.exec("joe.talk", t.player.talk_to, "joe", 1)
        t.exec("joe.hello", t.chat.play, { "player:Hi there.", "npc:What do you want?" })
        local JOE = "I have some beer here. Fancy one?|Tell me about the life of a guard.|What did you want to be when you were a boy?|I'd better go."
        menu("joe.menu", JOE, "Tell me about the life of a guard.")
        t.exec("joe.life", t.chat.play, { "player:Tell me about the life of a guard.",
            "npc:Well, the hours are good, but most of those hours are a drag.",
            "npc:Sometimes I wonder if I should have spent more time learning when I was a young boy. Maybe I wouldn't be here now, scared of Keli." })
        menu("joe.lifeMenu", "What did you want to be when you were a boy?|I'd better go.", "What did you want to be when you were a boy?")
        t.exec("joe.boy", t.chat.play, { "player:What did you want to be when you were a boy?",
            "npc:Well, I loved to sit by the lake, with my toes in the water. I'd shoot the fish with my bow and arrow.",
            "player:That's a strange hobby for a boy.", "npc:It kept us from goblin hunting, which was what most boys did.",
            "npc:Hang on... Why do you ask? What do you want?" })
        menu("joe.boyMenu", "Hey, chill out. I won't cause you trouble.|Tell me about the life of a guard.|I'd better go.", "Hey, chill out. I won't cause you trouble.")
        t.exec("joe.chill", t.chat.play, { "player:Hey, chill out. I won't cause you trouble.",
            "npc:Sorry, it's hard to relax when I'm on duty. Stress of the job, and all.", "player:So why do you do it?",
            "npc:There's good money in it, and some of the shouting I rather like.", "npc:RESISTANCE IS USELESS!" })
        menu("joe.chillMenu", "So what do you buy with your great wages?|Tell me about the life of a guard.|Would you be interested in making a little more money?|I'd better go.", "So what do you buy with your great wages?")
        t.exec("joe.wages", t.chat.play, { "player:So what do you buy with your great wages?",
            "npc:Really, after working here, there's only time for a drink or three. All us guards go to the same pub and drink ourselves stupid.",
            "npc:It's what I enjoy these days. I can't resist the sight of a really cold beer." })
        menu("joe.wagesMenu", JOE, "I have some beer here. Fancy one?")
        t.exec("joe.offer", t.chat.play, { "player:I have some beer here. Fancy one?",
            "npc:Ah, that would be lovely. Only one though, just to wet my throat.",
            "player:Of course. It must be tough being here without a drink." })
        t.exec("joe.oneBox", t.chat.expect_text, "You hand a beer to the guard. He drinks it in seconds.")
        t.expect("joe.one_beer", t.quest.expect_stage("one_beer"))
        holds("joe.one_gone", { beer = 2 })
        t.exec("joe.more", t.chat.play, { "*",
            "npc:That was perfect! I can't thank you enough.", "player:Would you care for another beer, my friend?",
            "npc:I'd better not. I don't want to be drunk on duty.",
            "player:Here, just keep these for later. I hate to see a thirsty guard." })
        t.exec("joe.twoBox", t.chat.expect_text, "You hand two more beers to the guard. He takes a sip of one, and then he quickly drinks them both.")
        t.expect("joe.drunk", t.quest.expect_stage("guard_drunk"))
        holds("joe.two_gone", { beer = 0 })
        t.exec("joe.end", t.chat.play, { "*",
            "npc:Franksh! That wash jusht what I need to shtay on guard. No more beersh, I don't want to get drunk.", "end" })

        -- [712..719] the rope: a box with nothing to click while the screen goes black, the stage and
        -- the rope three ticks on, the same box with its continue on the fourth.
        t.ticklog.mark("leg.rope")
        eat()
        t.exec("rope.use", t.player.use_on, "rope", t.player.by_symbol("npc", "lady_keli"))
        t.await({ level = function() return t.quest.expect_stage("tied_keli") == "ok" end, note = "the stage under the black screen" }, 15)
        t.expect("rope.tied", t.quest.expect_stage("tied_keli"))
        t.ticks(2)
        t.exec("rope.box", t.chat.play, { "mesbox:You overpower Keli, tie her up, and put her in a cupboard.", "end" })
        holds("rope.gone", { rope = 0 })

        -- [720..725] the cell door by hand, the key in the pack: walked through, never left open.
        t.ticklog.mark("leg.cell")
        t.exec("cell.door", t.player.cross_gate, { loc = "alidoor", at = { 3123, 3243, 0 }, near = { 3123, 3244 },
            far_ok = function(tile) return tile.x == 3123 and tile.z == 3243 end, far_desc = "in the cell, 3123,3243" })
        holds("cell.key_kept", { princeskey = 1 })

        -- [726..737] the prince: the same frame; the key stays.
        t.ticklog.mark("leg.prince")
        t.exec("prince.talk", t.player.talk_to, "prince_ali_prison", 1)
        t.exec("prince.pages", t.chat.play, { "player:Prince Ali? I'm here to rescue you.",
            "npc:Oh thank goodness! What's your plan?",
            "player:Take this disguise. You can use it to get past the guards outside.",
            "npc:Thank you, my friend. I must leave you now, but my father will pay you well for this." })
        t.expect("prince.not_saved_yet", t.quest.expect_stage("tied_keli"))
        t.await({ level = function() return t.quest.expect_stage("saved") == "ok" end, note = "the stage under the black screen" }, 15)
        t.expect("prince.saved", t.quest.expect_stage("saved"))
        t.ticks(2)
        t.exec("prince.box", t.chat.play, { "mesbox:Prince Ali puts on the disguise and uses it to escape.", "end" })
        holds("prince.disguise", { blondwig = 0, pink_skirt = 0, skinpaste = 0, princeskey = 1 })

        -- [748..755] Hassan: everything on the click of his page. The recorder left by glory; the way
        -- out by hand is unrecorded.
        t.exec("cell.out", t.player.cross_gate, { loc = "alidoor", at = { 3123, 3243, 0 }, near = { 3123, 3243 },
            far_ok = function(tile) return tile.z >= 3244 end, far_desc = "in the guard room, z >= 3244" })
        t.player.walk_to(3127, 3245)
        jail("jail.doorOut", false)
        t.check("jail.margin", (count("lobster") or 0) >= 1, "lobsters left " .. tostring(count("lobster")) .. " of 6")
        t.ticklog.mark("leg.reward")
        t.exec("goto-palace2", t.player.goto_tile, 3293, 3168, 0)
        door("reward.doorIn", "bankdoor_l", "openbankdoor_l", { 3293, 3167, 0 }, { 3293, 3168 }, { 3293, 3165 })
        local coins = count("coins")
        local _, xp2 = t.skill.snapshot()
        t.exec("reward.talk", t.player.talk_to, "hassan", 1)
        t.exec("reward.page", t.chat.expect_text, "Prince Ali is home safe. You have the eternal gratitude of the Emir for rescuing his son. Please, take this payment as a thank you.")
        t.expect("reward.not_complete_yet", t.quest.expect_stage("saved"))
        t.exec("reward.click", t.chat.play, { "npc:Prince Ali is home safe." })
        t.ticks(2)
        local rows = {}
        for i = 1, 7 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = r == "ok" and text or ("<" .. tostring(r) .. ">")
        end
        local got = table.concat(rows, "|")
        -- [752] sent the quest points, the coins and the gate; the two xp rows came with 3 November 2026.
        t.check("reward.scroll_rows", got == "3 Quest Points|500 Smithing XP|500 Crafting XP|700 Coins|Free use of the|Al Kharid Toll Gate|", got)
        t.quest.expect_complete()
        holds("reward.items", { coins = (coins or 0) + 700, princeskey = 0 })
        t.expect("reward.smithing", t.skill.expect_gain("smithing", 500, xp2))
        t.expect("reward.crafting", t.skill.expect_gain("crafting", 500, xp2))

        t.finish(0)
    end,
}
