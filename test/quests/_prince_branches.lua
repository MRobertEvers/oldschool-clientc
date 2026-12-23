-- Prince Ali Rescue, every branch test/quests/prince.lua does not take. None is in RSProx index 4380:
-- the pages are the OSRS wiki's (Transcript:Prince Ali Rescue and the npcs' own), except Aggie's dye
-- talk (index 3181, 1678) and Ned's rope (index 1702). docs/rsprox-analysis/quests/prince_ali_rescue.md.

return {
    id = "prince_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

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

        local function set(var, n)
            t.cheat("setvar " .. var .. " " .. n)
            t.ticks(2)
        end
        local function stage(n) set("varp_princequest", n) end
        local function memory(n) set("varp_torirs_prince_keystatus", n) end -- the talks' own bits
        local function pack(...)
            t.cheat("clearinv")
            for _, give in ipairs({ ... }) do t.cheat("give " .. give) end
            t.ticks(2)
        end
        local function holds(name, want)
            local bad = {}
            for item, n in pairs(want) do
                local r, have = t.inv.count(item)
                if r ~= "ok" or have ~= n then bad[#bad + 1] = item .. "=" .. tostring(have) .. " want " .. n end
            end
            t.check(name, #bad == 0, #bad == 0 and "ok" or table.concat(bad, ", "))
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            t.exec(name, t.chat.play, pages)
        end
        -- One item box: its text, then its click.
        local function box(name, text)
            t.exec(name .. ".box", t.chat.expect_text, text)
            t.exec(name .. ".click", t.chat.play, { "*" })
        end
        local function menu(name, want)
            t.exec(name .. ".open", t.chat.play, { "options" })
            local r, rows = t.chat.options()
            local got = {}
            for i, row in ipairs(r == "ok" and rows or {}) do
                got[i] = type(row) == "table" and tostring(row.text or row[1]) or tostring(row)
            end
            got = table.concat(got, "|")
            t.check(name, got == want, got)
        end
        local function journal(name, ...)
            local r, j = t.ui.journal_open("Prince Ali Rescue")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            local bad
            for _, want in ipairs({ ... }) do
                if not got:find(want, 1, true) then bad = want end
            end
            t.check(name, r == "ok" and not bad, bad and ("no '" .. bad .. "' in: " .. got) or got)
        end

        -- ------------------------------------------------------------- Hassan
        t.exec("goto-palace", t.player.goto_tile, 3300, 3164, 0)
        local HI = "npc:Greetings! I am Hassan, Chancellor to the Emir of Al Kharid."
        t.exec("hassan.talk", t.player.talk_to, "hassan", 1)
        t.exec("hassan.hot", t.chat.play, { HI, "choose:It's just too hot here. How can you stand it?",
            "player:It's just too hot here. How can you stand it?",
            "npc:We manage, in our humble way. We are a wealthy town and we have water. It cures many thirsts." })
        box("hassan.water", "The chancellor hands you some water.")
        holds("hassan.jug", { jug_water = 1 })
        t.exec("hassan.warriors", t.chat.play, { "choose:Do you mind if I just kill your warriors?",
            "player:Do you mind if I just kill your warriors?",
            "npc:Kill our warriors? I assume this is some sort of joke?",
            "player:I'll take that as a no. Forget I asked.",
            "choose:I'd better be off.", "player:I'd better be off.", "end" })
        talk("hassan.no", "hassan", { HI, "choose:Is there anything I can help you with?",
            "player:Is there anything I can help you with?", "npc:Well... we do currently have a very urgent issue",
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 10.",
            "choose:No.", "player:Actually, I've changed my mind.",
            "npc:I see. Well you know where to find me if you do wish to help us.", "end" })
        t.expect("hassan.no.stage", t.quest.expect_stage("not_started"))
        stage(10)
        talk("hassan.started", "hassan", { "npc:Hello again. Have you spoken to Osman yet? He should be just outside the palace.",
            "player:Not yet. I'll go and see him.", "end" })
        stage(20)
        talk("hassan.hired", "hassan", { "npc:Hello again. I hear you have agreed to help rescue Prince Ali. On behalf of the Emir, I will have a reward ready for you upon your success.", "end" })

        -- ------------------------------------------------------------- Osman
        for _, l in ipairs({ "hitpoints", "attack", "strength", "defence" }) do t.cheat("setlevel " .. l .. " 99") end
        stage(0)
        t.exec("goto-osman", t.player.goto_tile, 3290, 3179, 0)
        talk("osman.who", "osman", { "npc:Hello. I am Osman. What can I assist you with?",
            "choose:You don't seem very tough. Who are you?", "player:You don't seem very tough. Who are you?",
            "npc:I work for Al Kharid's Emir. That is all you need to know.", "end" })
        talk("osman.nosy", "osman", { "npc:Hello. I am Osman.", "choose:Nothing. I'm just being nosy.",
            "player:Nothing. I'm just being nosy.",
            "npc:That bothers me not. The secrets of Al Kharid protect themselves.", "end" })
        stage(10)
        t.exec("osman.brief.talk", t.player.talk_to, "osman", 1)
        t.exec("osman.brief", t.chat.drain, { stop_at = "options" })
        t.exec("osman.questions", t.chat.play, { "choose:Do you know why they've taken the Prince?",
            "player:Do you know why they've taken the Prince?", "npc:No, but we have our theories.",
            "player:Care to share them?",
            "npc:No. You have not yet proven yourself enough to be trusted with that information.",
            "npc:Now, do you have any further questions?", "choose:Where abouts in Draynor is Leela?",
            "player:Where abouts in Draynor is Leela?",
            "npc:She will be somewhere near the abandoned jail that the bandits are using. It's just east of the village.",
            "npc:Do you have any further questions?", "choose:No. I think I know everything I need to.",
            "player:No. I think I know everything I need to.", "npc:Then you should get going.", "end" })
        t.expect("osman.brief.stage", t.quest.expect_stage("spoken_osman"))
        pack()
        talk("osman.again", "osman", { "npc:You again. How are things going in Draynor?",
            "player:I'm still working on gathering all the items I need.", "npc:Well if you need help, just talk to Leela.",
            "choose:I'll get going.", "player:I'll get going.", "end" })
        pack("keyprint 1")
        talk("osman.print", "osman", { "npc:You again.", "player:I have an imprint of the key.",
            "npc:Good. Bring me a bronze bar, and I'll get a copy made.", "choose:I'll get going.", "player:I'll get going.", "end" })
        pack("keyprint 1", "bronze_bar 1")
        talk("osman.printBar", "osman", { "npc:You again.", "player:I have an imprint of the key.",
            "npc:Use the imprint on any furnace, along with your bronze bar", "choose:I'll get going.", "player:I'll get going.", "end" })
        holds("osman.keeps", { keyprint = 1, bronze_bar = 1 })
        stage(100)
        talk("osman.saved", "osman", { "npc:Prince Ali is safe once more. Chancellor Hassan has your payment.", "end" })

        -- ------------------------------------------------------------- Ned
        stage(20)
        pack("coins 15", "ball_of_wool 3")
        t.exec("goto-ned", t.player.goto_tile, 3100, 3257, 0)
        local HELLO, AGAIN = "npc:Why, hello there, lad.", "npc:Hello again, lad."
        local function ned(name, first, pages)
            local all = { first, "choose:Could you make other things apart from rope?",
                "player:Could you make other things apart from rope?", "npc:I'm sure I can. What are you thinking of?" }
            for _, p in ipairs(pages) do all[#all + 1] = p end
            all[#all + 1] = "end"
            talk(name, "ned", all)
        end
        ned("ned.sweater", HELLO, { "choose:Could you knit me a sweater?", "player:Could you knit me a sweater?",
            "npc:Do I look like a member of a sewing circle? Be off wi' you. I have fought monsters that would turn your hair blue.",
            "npc:I don't need to be laughed at just 'cos I'm getting a bit old." })
        ned("ned.shirt", AGAIN, { "choose:Could you repair the arrow holes in the back of my shirt?",
            "player:Could you repair the arrow holes in the back of my shirt?",
            "npc:Ah yes, it's a tough world these days. There's a few brave enough to attack from ten metres away.",
            "mesbox:Ned pulls out a needle and attacks your shirt.", "npc:There you go, good as new.",
            "player:Thanks Ned. Maybe next time they will attack me face to face." })
        ned("ned.nothing", AGAIN, { "choose:Actually, I don't need anything.", "player:Actually, I don't need anything." })
        ned("ned.notNow", AGAIN, { "choose:How about some sort of wig?", "player:How about some sort of wig?",
            "npc:Give me three balls of wool", "choose:Actually, I don't need one right now.",
            "player:Actually, I don't need one right now.", "npc:Fair enough." })
        holds("ned.woolKept", { ball_of_wool = 3, plainwig = 0 })
        local ROPE = { AGAIN, "choose:Yes, I would like some rope.", "player:Yes, I would like some rope.",
            "npc:Well, I can sell you some rope for 15 coins. Or I can be making you some if you gets me four balls of wool. I strands them together I does, makes em strong.",
            "player:You make rope from wool?", "npc:Of course you can!", "player:I thought you needed hemp or jute.",
            "npc:Do you want some rope or not?" }
        local function rope(name, want, pages)
            talk(name .. ".ask", "ned", ROPE)
            menu(name .. ".menu", want)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end
        local SHORT = "Okay, please sell me some rope.|That's a little more than I want to pay.|I will go and get some wool."
        rope("ned.tooMuch", SHORT, { "choose:That's a little more than I want to pay.", "player:That's a little more than I want to pay.",
            "npc:Well, if you ever need rope that's the price. Sorry. An old sailor needs money for a little drop o' rum." })
        rope("ned.getWool", SHORT, { "choose:I will go and get some wool.", "player:I will go and get some wool.",
            "npc:Aye, you do that. Remember, it takes 4 balls of wool to make strong rope." })
        rope("ned.buy", SHORT, { "choose:Okay, please sell me some rope.", "player:Okay, please sell me some rope.",
            "npc:There you go, finest rope in Gielinor.", "mesbox:You hand Ned 15 coins. Ned gives you a coil of rope." })
        holds("ned.bought", { rope = 1, coins = 0 })
        rope("ned.broke", SHORT, { "choose:Okay, please sell me some rope.", "mesbox:You don't have enough coins to buy any rope!" })
        pack("ball_of_wool 4")
        rope("ned.make", "Okay, please sell me some rope.|I have some balls of wool. Could you make me some rope?|That's a little more than I want to pay.",
            { "choose:I have some balls of wool. Could you make me some rope?", "player:Could you make me some rope?",
                "npc:Sure I can.", "mesbox:You hand over four balls of wool. Ned gives you a coil of rope." })
        holds("ned.made", { rope = 1, ball_of_wool = 0 })
        talk("ned.decline", "ned", { AGAIN, "choose:No thanks, Ned. I don't need any.", "player:No thanks Ned, I don't need any.",
            "npc:Well, old Neddy is always here if you do. Tell your friends. I can always be using the business.", "end" })
        stage(0)
        talk("ned.noQuest.ask", "ned", { AGAIN })
        menu("ned.noQuest", "Yes, I would like some rope.|No thanks, Ned. I don't need any.")

        -- ------------------------------------------------------------- Aggie
        stage(20)
        pack()
        t.exec("goto-aggie", t.player.goto_tile, 3086, 3258, 0)
        local HELP = "npc:What can I help you with?"
        talk("aggie.pasteShort", "aggie", { HELP, "choose:Can you make skin paste?", "player:Can you make skin paste?",
            "npc:Why, it's one of my most popular potions! Lots of people around here like to pretty their faces up a bit. I can make it for you if you get me what's needed.",
            "player:What do you need?",
            "npc:Well dearie, you need a base for the paste. That's a mix of ash, flour and water. Then you need redberries to colour it as you want. Bring me those four items and I will make you some.", "end" })
        pack("redberries 1", "ashes 1", "pot_flour 1", "jug_water 1")
        talk("aggie.pasteNo", "aggie", { HELP, "choose:Can you make skin paste?", "player:Can you make skin paste?",
            "npc:Yes, I can. I see you already have the ingredients", "choose:No thank you. I don't need any skin paste right now.",
            "player:No thank you. I don't need any skin paste right now.", "npc:Okay dearie, that's always your choice.", "end" })
        talk("aggie.pasteJug", "aggie", { HELP, "choose:Can you make skin paste?", "player:Can you make skin paste?",
            "npc:Yes, I can.", "choose:Yes please. Mix me some skin paste.", "player:Yes please.", "npc:That should be simple.",
            "*", "npc:Tourniquet", "*", "npc:There you go dearie.", "end" })
        holds("aggie.jug", { skinpaste = 1, jug_water = 0, redberries = 0, ashes = 0, pot_flour = 0 })
        stage(0)
        talk("aggie.frogs", "aggie", { HELP, "choose:Cool, do you turn people into frogs?", "player:Cool, do you turn people into frogs?",
            "npc:Oh, not for years, but if you meet a talking chicken, you have probably met the professor in the manor north of here. A few years ago it was flying fish. That machine is a menace.", "end" })
        talk("aggie.okay", "aggie", { HELP, "choose:I'm okay, thanks.", "player:I'm okay, thanks.", "end" })
        pack()
        talk("aggie.make", "aggie", { HELP, "choose:What could you make for me?", "player:What could you make for me?",
            "npc:I mostly just make what I find pretty. I sometimes make dye for the women's clothes to brighten the place up. I can make red, yellow and blue dyes. If you'd like some, just bring me the appropriate ingredients." })
        menu("aggie.dyeMenu", "What do you need to make red dye?|What do you need to make yellow dye?|What do you need to make blue dye?|Can you make black or white dye?|Actually, I am happy the colour I am.")
        t.exec("aggie.redShort", t.chat.play, { "choose:What do you need to make red dye?", "player:What do you need to make red dye?",
            "npc:Three lots of redberries and five coins to you." })
        menu("aggie.redShortMenu", "I don't think I have all the ingredients yet.|Where do I get redberries?|What other colours can you make?|Thanks.")
        t.exec("aggie.where", t.chat.play, { "choose:Where do I get redberries?", "player:Where do I get redberries?",
            "npc:I pick mine from the woods south of Varrock. The food shop in Port Sarim sometimes has some as well.",
            "choose:What other colours can you make?", "player:What other colours can you make?",
            "npc:Red, yellow and blue. Which one would you like?", "choose:What do you need to make yellow dye?",
            "player:What do you need to make yellow dye?", "npc:Two onions and five coins to you.",
            "choose:Where do I get onions?", "player:Where do I get onions?",
            "npc:There are some onions growing on a farm to the East of here, next to the sheep field.",
            "choose:Thanks.", "player:Thanks.", "npc:You're welcome!", "end" })
        local DYES = { HELP, "choose:Can you make dyes for me, please?", "player:Can you make dyes for me, please?",
            "npc:What sort of dye would you like? Red, yellow or blue?" }
        local function dyes(name, pages)
            talk(name .. ".ask", "aggie", DYES)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end
        dyes("aggie.blueShort", { "choose:What do you need to make blue dye?", "player:What do you need to make blue dye?",
            "npc:Two woad leaves and five coins to you.", "choose:Where do I get woad leaves?", "player:Where do I get woad leaves?",
            "npc:Woad leaves are fairly hard to find. My other customers tell me the chief gardener in Falador grows them.",
            "choose:Thanks.", "player:Thanks.", "npc:You're welcome!" })
        dyes("aggie.notYet", { "choose:What do you need to make red dye?", "player:What do you need to make red dye?",
            "npc:Three lots of redberries", "choose:I don't think I have all the ingredients yet.",
            "player:I don't think I have all the ingredients yet.",
            "npc:You know what you need to get, so come back when you have them. Goodbye for now." })
        dyes("aggie.happy", { "choose:Actually, I am happy the colour I am.", "player:Actually, I am happy the colour I am.",
            "npc:You are easily pleased with yourself then. When you need dyes, come to me." })
        dyes("aggie.white", { "choose:Can you make black or white dye?", "player:Can you make black or white dye?",
            "npc:Black dye can be made by grinding up black mushrooms. That's dead easy. The mushrooms grow in some old caves and ruins.",
            "npc:But white dye? There's no such thing!", "player:Then how can you colour clothes white?",
            "npc:Usually you can't, but with poorly-made clothes, it's possible to remove the dye. Even then, it's a very tricky process involving a special ingredient found in the gut of the Hemenster Whitefish.",
            "player:Hemenster Whitefish?", "npc:Yes, found only at Hemenster, oddly enough. It's the place where they have those fishing contests.",
            "npc:If you fancy catching some, you should know that very specific bait is needed. Only slimy eels will work. I hear you can catch those in the caves below Lumbridge Swamp.",
            "npc:Anyway, if you do have something you want the dye removing from, just bring me a Hemenster Whitefish and five coins.",
            "choose:Thanks.", "player:Thanks.", "npc:You're welcome!" })
        pack("onion 2", "coins 5")
        dyes("aggie.price", { "choose:What do you need to make yellow dye?", "player:What do you need to make yellow dye?",
            "npc:Two onions and five coins to you.", "choose:I can do without dye at that price.",
            "player:I can do without dye at that price.", "npc:That's your choice, but I would think you have killed for less. I can see it in your eyes." })
        talk("aggie.readyAsk", "aggie", DYES)
        t.exec("aggie.ready", t.chat.play, { "choose:What do you need to make yellow dye?", "player:What do you need to make yellow dye?", "npc:Two onions" })
        menu("aggie.readyMenu", "Okay, make me some yellow dye please.|What do you need to make red dye?|What do you need to make blue dye?|Can you make black or white dye?|I can do without dye at that price.")
        t.exec("aggie.readyMake", t.chat.play, { "choose:Okay, make me some yellow dye please.", "player:Okay, make me some yellow dye, please." })
        t.exec("aggie.leave", t.player.walk_to, 3085, 3259)
        local INSULT = { HELP, "choose:You mad old witch, you can't help me.", "player:You mad old witch, you can't help me." }
        local function insult(name, text, last)
            talk(name .. ".say", "aggie", INSULT)
            t.await({ level = function() return t.chat.kind() == "objbox" end, note = "Aggie's wave" }, 10)
            box(name, text)
            t.exec(name .. ".end", t.chat.play, { last, "end" })
        end
        pack("coins 200")
        insult("aggie.fine20", "Aggie waves her hands about, and you seem to be 20 coins poorer.", "npc:That's a fine for insulting a witch. You should learn some respect.")
        holds("aggie.took20", { coins = 180 })
        pack("coins 100")
        insult("aggie.fine5", "Aggie waves her hands about, and you seem to be five coins poorer.", "npc:That's a fine for insulting a witch.")
        holds("aggie.took5", { coins = 95 })
        pack("pot_flour 1")
        insult("aggie.fineFlour", "Aggie waves her hands about, and you seem to have a pot of flour less.", "npc:Thank you for your kind present of some flour. I am sure you never meant to insult me.")
        holds("aggie.tookFlour", { pot_flour = 0 })
        talk("aggie.warn", "aggie", { INSULT[1], INSULT[2], INSULT[3],
            "npc:You should be careful about insulting a witch. You never know what shape you could wake up in.", "end" })

        -- ------------------------------------------------------------- Lady Keli
        stage(20)
        memory(0)
        t.exec("goto-jail", t.player.goto_tile, 3127, 3245, 0)
        local FAMOUS = { "player:Are you the famous Lady Keli?", "npc:Yes, I am Keli. You've heard of me then?" }
        local function keli(name, pages)
            talk(name .. ".hello", "lady_keli", FAMOUS)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end
        local NEVER = { "choose:No, I've never really heard of you.", "player:No, I've never really heard of you.",
            "npc:You must be new around here then. Everyone knows of Lady Keli and her prowess with a sword." }
        keli("keli.hoodlums", { NEVER[1], NEVER[2], NEVER[3], "choose:No, still doesn't ring a bell.", "player:No, still doesn't ring a bell.",
            "npc:Well, you know of me now. You should also know that I will wring your neck if you don't show some respect.",
            "choose:I don't show respect to killers and hoodlums.", "player:I don't show respect to killers and hoodlums.",
            "npc:You should, you really should. I am wealthy enough to place a bounty on your head, or I could just remove your head myself. Luckily, I am too busy to deal with the likes of you, so clear off!" })
        keli("keli.actually", { NEVER[1], NEVER[2], NEVER[3], "choose:Actually, I have heard of you. You're famous in Gielinor!",
            "player:Actually, I have heard of you. You're famous in Gielinor!", "npc:That's very kind of you to say.",
            "choose:I shouldn't disturb someone as tough as you.", "player:I shouldn't disturb someone as tough as you.",
            "npc:Yes, I am very busy. Goodbye." })
        set("varbit_shieldofarrav", 2)
        keli("keli.katrine", { "choose:I've heard a little, but I think Katrine is tougher.", "player:I've heard a little, but I think Katrine is tougher.",
            "npc:Well you can think that all you like! Those cowards dare not leave Varrock." })
        keli("keli.katrineStill", { "choose:I've heard rumours that you kill people.", "player:I've heard rumours that you kill people.",
            "npc:There's always someone ready to spread rumours.", "choose:I think Katrine is still tougher.", "player:I think Katrine is still tougher.",
            "npc:Well you can think that all you like! Those cowards dare not leave Varrock. Out here, I'm toughest. You can tell them that! Now get out of my sight, before I call my guards." })
        set("varbit_shieldofarrav", 0)
        pack()
        keli("keli.luck", { "choose:Heard of you? You're famous in Gielinor!", "player:Heard of you?", "npc:That's very kind of you to say.",
            "choose:What's your latest plan then?", "player:What's your latest plan then?", "npc:Why do you want to know?",
            "player:Well I was actually hoping to join your group.", "npc:Join us?", "npc:You'll of course need to properly prove yourself",
            "choose:Well good luck with it.", "player:Well good luck with it." })
        local function keli2(name, pages)
            local all = { "player:Hello again!", "npc:Oh, it's you. What do you want?", "player:I was hoping we could talk more about your prisoner.",
                "npc:Until you join us, I can say little. What I can tell you is that he is very valuable. If all goes well, he will make us very rich.",
                "choose:How do you know someone won't try to free him?", "player:How do you know someone won't try to free him?",
                "npc:There is no way to release him.", "npc:There isn't another key like this in the world." }
            for _, p in ipairs(pages) do all[#all + 1] = p end
            talk(name, "lady_keli", all)
        end
        keli2("keli.secrets", { "choose:That is a good way to keep secrets.", "player:That is a good way to keep secrets.",
            "npc:It is the best way I know. Dead men tell no tales.", "choose:Well I'll be off. Good luck.",
            "player:Well I'll be off. Good luck.", "end" })
        keli2("keli.noClay", { "choose:Could I see the key please?", "player:Could I see the key please?", "npc:Why?",
            "player:It will be something I can tell my grandchildren", "npc:Well I suppose there's no harm in letting you see it.", "*",
            "player:Thank you. I'd better go now.", "end" })
        pack("softclay 1")
        keli2("keli.touchNo", { "choose:Could I see the key please?", "player:Could I see the key please?", "npc:Why?",
            "player:It will be something", "npc:Well I suppose", "*", "choose:Thank you. I'd better go now.",
            "player:Thank you. I'd better go now.", "end" })
        holds("keli.clayKept", { softclay = 1, keyprint = 0 })
        pack("rope 1")
        t.exec("keli.early.use", t.player.use_on, "rope", t.player.by_symbol("npc", "lady_keli"))
        t.exec("keli.early", t.chat.play, { "mesbox:You cannot tie Keli up until you have all equipment and disabled the guard!", "end" })
        stage(40)
        talk("keli.tieTalk", "lady_keli", { "player:Hello! I'm here to tie you up!", "npc:What?" })
        t.await({ level = function() return t.quest.expect_stage("tied_keli") == "ok" end, note = "the stage" }, 15)
        t.ticks(2)
        t.exec("keli.tieTalk.box", t.chat.play, { "mesbox:You overpower Keli, tie her up, and put her in a cupboard.", "end" })
        holds("keli.tieTalk.rope", { rope = 0 })
        t.expect("keli.tieTalk.stage", t.quest.expect_stage("tied_keli"))

        -- ------------------------------------------------------------- the cell
        t.exec("goto-cell", t.player.walk_to, 3123, 3244)
        local function cell(name, text)
            t.exec(name .. ".open", t.player.click_loc, "alidoor", 1)
            t.exec(name, t.chat.play, { "mesbox:" .. text, "end" })
        end
        cell("cell.locked", "The door is securely locked.")
        stage(40)
        cell("cell.keli", "You'll need to deal with Lady Keli before freeing the Prince.")
        stage(50)
        pack("princeskey 1")
        t.player.use_on("princeskey", t.player.by_symbol("loc", "alidoor")) -- graded by the tile below
        t.ticks(3)
        local _, tile = t.world.tile()
        t.check("cell.inside", tile and tile.x == 3123 and tile.z == 3243, tostring(tile and tile.x) .. "," .. tostring(tile and tile.z))
        talk("prince.noDisguise", "prince_ali_prison", { "player:Prince Ali? I'm here to rescue you.", "npc:Oh thank goodness! What's your plan?",
            "player:I've already dealt with Lady Keli and the guard. I'm going to get you a disguise so the guards outside don't spot you leaving. I'll be back once I have it.", "end" })
        t.expect("prince.noDisguise.stage", t.quest.expect_stage("tied_keli"))

        -- ------------------------------------------------------------- Joe
        t.exec("goto-joe", t.player.goto_tile, 3124, 3246, 0)
        stage(20)
        talk("joe.before", "joe", { "player:Hi. Who are you guarding here?",
            "npc:Can't say. It's all very secret. You should get out of here. I am not supposed to talk while I guard.", "end" })
        stage(30)
        pack()
        talk("joe.noBeer.ask", "joe", { "player:Hi there.", "npc:What do you want?" })
        menu("joe.noBeer", "Tell me about the life of a guard.|What did you want to be when you were a boy?|I'd better go.")
        t.exec("joe.bribe", t.chat.play, { "choose:What did you want to be when you were a boy?", "player:What did you want", "npc:Well, I loved to sit",
            "player:That's a strange hobby", "npc:It kept us", "npc:Hang on...", "choose:Hey, chill out. I won't cause you trouble.",
            "player:Hey, chill out.", "npc:Sorry", "player:So why do you do it?", "npc:There's good money in it", "npc:RESISTANCE IS USELESS!",
            "choose:Would you be interested in making a little more money?", "player:Would you be interested in making a little more money?",
            "npc:What? Are you trying to bribe me? I may not be a great guard, but I am loyal. How dare you try to bribe me!",
            "player:No, no, you've got the wrong idea, totally. I just wondered if you wanted some part-time bodyguard work.",
            "npc:Oh... sorry. No, I don't need money. As long as you were not offering me a bribe.",
            "choose:I'd better go.", "player:I'd better go.",
            "npc:Thanks, I appreciate that. Talking on duty can be punished by having your mouth stitched up. These are tough people, make no mistake.", "end" })
        pack("beer 1")
        t.exec("joe.useBeer", t.player.use_on, "beer", t.player.by_symbol("npc", "joe"))
        t.exec("joe.oneBeer", t.chat.play, { "player:I have some beer here. Fancy one?", "npc:Ah, that would be lovely.", "player:Of course.", "*",
            "npc:That was perfect! I can't thank you enough.", "player:How are you? Still okay? Not too drunk?",
            "npc:No, I don't get drunk from only one drink. I reckon I'd need at least two more for that. Still, thanks for the beer.", "end" })
        t.expect("joe.oneBeer.stage", t.quest.expect_stage("one_beer"))
        pack("beer 2")
        talk("joe.twoMore", "joe", { "player:Hi there.", "npc:What do you want?", "choose:I have some beer here. Fancy one?",
            "player:I have some beer here. Fancy one?", "npc:I'd better not.", "player:Here, just keep these for later.", "*", "npc:Franksh!", "end" })
        t.expect("joe.twoMore.stage", t.quest.expect_stage("guard_drunk"))
        holds("joe.twoMore.beer", { beer = 0 })
        talk("joe.drunk", "joe", { "npc:Halt! Who goes there?", "player:Hello friend. I'm just here to rescue the Prince, if thats okay?",
            "npc:Thatsh a funny joke. You are lucky I'm shober. Go in peace, friend.", "end" })
        stage(100)
        talk("joe.saved", "joe", { "npc:Did yoush say something about shome Prince?", "player:No.", "npc:Oh... okay.", "end" })

        -- ------------------------------------------------------------- Leela
        t.exec("goto-leela", t.player.goto_tile, 3112, 3259, 0)
        stage(0)
        talk("leela.before", "leela", { "player:What are you waiting here for?", "npc:That is no concern of yours, adventurer.", "end" })
        stage(20)
        memory(0)
        pack()
        talk("leela.plan", "leela", { "player:You must be Leela.", "npc:Yes, he sent word ahead that you'd be coming. Are you aware of the plan?",
            "player:I need to obtain a copy of the key to the Prince's cell, create a disguise for him that makes him look like Keli and then break him out of the jail.",
            "npc:I'd say that's a good summary. Now, do you have any questions for me about any part of the plan?",
            "choose:Any ideas for the key?", "player:Any ideas for the key?",
            "npc:Keli keeps it on her at all times, on a chain around her neck. If you can convince her to show it to you, you might be able to use some soft clay to take an imprint.",
            "player:That doesn't sound easy.",
            "npc:My suggestion is that you pretend to be interested in joining her bandits. From there, you should be able to steer the conversation towards the key.",
            "npc:Once you have the imprint, take it to my father along with a bronze bar. He'll then be able to make us a copy.",
            "npc:Do you have any other questions about the plan?", "choose:Any ideas for the disguise?", "player:Any ideas for the disguise?",
            "npc:To make the Prince look like Keli, you'll need a blonde wig and a pink skirt. You'll also want some skin paste to hide the black eye he got when they captured him.",
            "npc:There's an old sailor in the village who makes rope. Perhaps he could make you a wig. Don't forget to dye it once you have one.",
            "npc:For the skin paste, there's a local witch who's apparently an expert on all sorts of potions. I'm sure she could make you some. I hear she also sells dye, if you need some for the wig.",
            "npc:Finally there's the skirt. I imagine you could just buy one from any clothes shop. Thessalia's Fine Clothes in Varrock is probably the closest.",
            "npc:Do you have any other questions about the plan?", "choose:Don't think so. I'll go and prepare.",
            "player:Don't think so. I'll go and prepare.", "end" })
        pack("keyprint 1")
        talk("leela.print", "leela", { "npc:You're back. Do you have everything needed yet?", "choose:Any ideas for the key?", "player:Any ideas for the key?",
            "npc:Keli keeps it on her", "player:I already have the imprint!",
            "npc:Then you should take it to my father along with a bronze bar. He'll then be able to make us a copy.",
            "npc:Do you have any other questions about the plan?", "choose:Not yet. I'll go and prepare.", "player:Not yet. I'll go and prepare.", "end" })
        pack("princeskey 1", "blondwig 1", "pink_skirt 1", "skinpaste 1")
        talk("leela.ready", "leela", { "npc:You're back. Do you have everything needed yet?", "player:I do indeed.", "npc:Good work.",
            "player:Alright. I'll go have a chat to this guard.", "end" })
        t.expect("leela.ready.stage", t.quest.expect_stage("prep_finished"))
        local BACK = "npc:You're back. How are things going with that guard?"
        talk("leela.attack", "leela", { BACK, "choose:I could attack him.", "player:I could attack him.",
            "npc:I don't think that's a good idea. Any violence could put the Prince at risk.", "choose:I'll keep thinking.", "player:I'll keep thinking.", "end" })
        talk("leela.bribe", "leela", { BACK, "choose:Maybe I could bribe him to leave.", "player:Maybe I could bribe him to leave.",
            "npc:It would take a lot of gold to convince him to betray Keli. She's not known to be kind to those she believes to be traitors. Perhaps there's something else you could try.",
            "choose:I might be able to get him drunk.", "player:I might be able to get him drunk.",
            "npc:Yes, that could work. I'd imagine three beers would do it. Why don't you give it a try?", "end" })
        talk("leela.unsure", "leela", { BACK, "choose:I'm not sure yet.", "player:I'm not sure yet.",
            "npc:You should try talking to him. He might give away some sort of weakness.", "end" })
        pack()
        local LOST = { "npc:You're back. How are things going?", "player:I'm afraid I lost that key you gave me.",
            "npc:Well that was foolish. I can sort you out with another, but it will cost you 15 coins." }
        talk("leela.lostPoor", "leela", { LOST[1], LOST[2], LOST[3], "player:I haven't got that much.", "npc:Then come back to me when you do.", "end" })
        pack("coins 15")
        talk("leela.lost", "leela", { LOST[1], LOST[2], LOST[3], "player:Here, I have 15 coins." })
        box("leela.newKey", "Leela gives you a key.")
        t.exec("leela.lost.end", t.chat.play, { "npc:Now, how are things going with that guard?", "player:I haven't spoken to him yet.",
            "npc:Well you'd better get on it then. We need him out of the way.", "end" })
        holds("leela.lost.key", { princeskey = 1, coins = 0 })
        stage(40)
        talk("leela.dealt", "leela", { BACK, "player:He's been dealt with.",
            "npc:Great! I think that means we're ready. Go in and use some rope to tie Keli up. Once she's dealt with, use the key to free the Prince. Don't forget to give him his disguise so the guards outside don't spot him.", "end" })
        stage(100)
        talk("leela.saved", "leela", { "npc:You did it! Prince Ali is now safe again. You should head back to Al Kharid. I expect you will be well rewarded for your work.", "end" })
        stage(110)
        talk("leela.after", "leela", { "npc:Al Kharid will forever owe you for your help in saving Prince Ali. It's good to know that we have you as a friend.",
            "player:It's no problem. So how come you're still out here?",
            "npc:We still don't know why Keli and her bandits took the Prince. I'm hoping I can find out. The place where they imprisoned him seems a good starting point.",
            "player:Well if you need help, you know where I am. Good luck.", "end" })

        -- ------------------------------------------------------------- the furnace
        stage(20)
        pack("keyprint 1")
        t.exec("goto-furnace", t.player.goto_tile, 3223, 3254, 0)
        local furnace = { at = { 3226, 3256, 0 } }
        t.exec("furnace.noBar.use", t.player.use_on, "keyprint", t.player.by_symbol("loc", "fai_falador_furnace"), furnace)
        t.exec("furnace.noBar", t.chat.play, { "mesbox:You need a bronze bar to make a key using the key print.", "end" })
        t.cheat("give bronze_bar 1")
        t.ticks(2)
        t.exec("furnace.no.use", t.player.use_on, "keyprint", t.player.by_symbol("loc", "fai_falador_furnace"), furnace)
        t.await({ level = function() return t.chat.kind() == "options" end, note = "the furnace's question" }, 10)
        t.exec("furnace.no", t.chat.play, { "choose:No", "end" })
        holds("furnace.kept", { keyprint = 1, bronze_bar = 1, princeskey = 0 })

        -- ------------------------------------------------------------- the palace after it, the journal
        stage(110)
        pack()
        t.exec("goto-prince", t.player.goto_tile, 3286, 3163, 0)
        talk("prince.palace", "prince_ali_palace", { "npc:Good to see you, friend. I am forever in your debt for what you did, as is all of Al Kharid.",
            "npc:I know my father is very grateful as well. If he were in better health, he would have thanked you personally. However, at his age, it is best that he spends his time resting.",
            "player:I'm just happy to have helped. All the best.", "end" })
        journal("journal.110", "I returned to Chancellor Hassan", "QUEST COMPLETE!")
        stage(100)
        journal("journal.100", "he escaped from the jail", "I should return to Chancellor Hassan")
        stage(50)
        journal("journal.50", "I tied up Lady Keli", "give Prince Ali his disguise")
        stage(40)
        journal("journal.40", "drunk on beer", "tie up Lady Keli")
        stage(30)
        journal("journal.30", "a copy of the key to his cell", "deal with Joe")
        stage(20)
        journal("journal.20", "I agreed to rescue him", "take an imprint of Lady Keli's", "A blonde wig", "A pink skirt")
        pack("keyprint 1", "blondwig 1", "skinpaste 1", "pink_skirt 1")
        journal("journal.20items", "I have an imprint of it", "I have a blonde wig.", "I have some skin paste.", "I have a pink skirt.")
        stage(10)
        journal("journal.10", "I should speak to Osman, just outside the palace.")

        t.finish(0)
    end,
}
