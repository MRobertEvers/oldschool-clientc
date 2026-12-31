-- Murder Mystery, what murder.lua does not walk through: the house before the quest, every answer
-- of the staff, the family, Gossip and the salesman, the guard's accusations, and the quest solved
-- for ALL SIX culprits. RSProx index 4441 recorded one culprit, Anna (murdersus = 1); the rule is
-- the same six-way table for each, so each one is set here (::setvar) and taken to the scroll.
return {
    id = "_murder_branches",
    fixture = "fresh_lumbridge.ini",
    max_frames = 400000,
    setup = { "::clearinv", "::setlevel crafting 99" },
    run = function(t)
        t.quest.bind({ varp = "varp_murderquest", constants = { not_started = 0, started = 1, complete = 2 }, display = "Murder Mystery", points = 3 })
        t.ticklog.start()
        local function cheat(line)
            t.check("cheat " .. line, t.cheat(line) == "ok", line)
            t.ticks(1)
        end
        local function tele(x, z, level)
            cheat(string.format("::tele %d_42_55_%d_%d", level or 0, x - 2688, z - 3520))
            t.ticks(2)
        end
        -- Onto the npc's own tile: the staff wander, and every room has a door.
        local function beside(name, sym, x, z, level)
            tele(x, z, level)
            local r, row = t.npc.nearest(sym, 14)
            if r == "ok" and row.x then tele(row.x, row.z, level) end
        end
        local function talk(name, sym, pages)
            t.exec(name .. ".talk", t.player.talk_to, sym, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function loc(name, sym, op, pages)
            t.exec(name .. ".op", t.player.click_loc, sym, op)
            t.exec(name, t.chat.play, pages)
        end
        local function said(name, press, line)
            press[1](press[2], press[3])
            t.ticks(4)
            local _, lines = t.chat.lines(0)
            local hit = false
            for i = math.max(1, #(lines or {}) - 5), #(lines or {}) do
                local text = type(lines[i]) == "table" and lines[i].text or tostring(lines[i])
                if text:find(line, 1, true) then hit = true end
            end
            t.check(name, hit, line)
        end
        local function var(name, want)
            local r, v = t.var.server(name)
            t.check(name .. "=" .. want, r == "ok" and v == want, tostring(r) .. " " .. tostring(v))
        end
        local function has(name, want)
            local parts, ok = {}, true
            for sym, n in pairs(want) do
                local r, c = t.inv.count(sym)
                ok = ok and r == "ok" and c == n
                parts[#parts + 1] = sym .. "=" .. tostring(c) .. "/" .. n
            end
            t.check(name, ok, table.concat(parts, " "))
        end
        local function set(sus, progress, evidence)
            cheat("::setvar varp_murderquest 1")
            cheat("::setvar varp_murdersus " .. sus)
            cheat("::setvar varp_torirs_murder_poisonproof_progress " .. progress)
            cheat("::setvar varp_torirs_murder_evidence " .. evidence)
        end
        local HERE = "player:I'm here to help the guards with their investigation."

        -- ---------------------------------------------- before the quest [141..269]
        cheat("::setvar varp_murderquest 0")
        beside("gossip.0", "gossipy_man", 2741, 3553)
        talk("gossip.0", "gossipy_man", { "npc:There's some kind of commotion up at the Sinclair place I hear.", "end" })
        beside("hobbes.0", "hobbes_the_butler", 2738, 3575)
        talk("hobbes.0", "hobbes_the_butler", { "npc:This is private property! Please leave!", "end" })
        beside("louisa.0", "louisa_the_cook", 2734, 3581)
        talk("louisa.0", "louisa_the_cook", { "npc:I'm far too upset to talk to random people right now.", "end" })
        beside("donovan.0", "donovan_the_family_handyman", 2744, 3577, 1)
        talk("donovan.0", "donovan_the_family_handyman", { "npc:I have no interest in talking to gawkers.", "end" })
        beside("pierre.0", "pierre_the_family_dog_handler", 2750, 3575)
        talk("pierre.0", "pierre_the_family_dog_handler", { "npc:The guards told me not to talk to anyone.", "end" })
        beside("stanford.0", "stanford_the_gardener", 2731, 3577)
        talk("stanford.0", "stanford_the_gardener", { "npc:Have you no shame? We are all grieving at the moment.", "end" })
        beside("mary.0", "mary_the_maid", 2737, 3575, 1)
        said("mary.0", { t.player.talk_to, "mary_the_maid", 1 }, "She is ignoring you.")
        tele(2734, 3576)
        said("anna.0", { t.player.talk_to, "kr_anna_sinclair_multi", 1 }, "She is ignoring you.")
        said("barrel.0", { t.player.click_loc, "murderbarrela", 2 }, "I need the guards' permission to do that.")
        tele(2742, 3578)
        said("frank.0", { t.player.talk_to, "kr_frank_sinclair_multi", 1 }, "He is ignoring you.")
        talk("guard.no", "kr_murderguard_house_multi", { "player:What's going on here?", "npc:Oh, it's terrible!", "npc:If you can help us", "options", "choose:No.",
            "player:You should do your own dirty work.", "npc:Get lost then, this is private property!", "end" })
        t.expect("guard.no.stage", t.quest.expect_stage("not_started"))
        tele(2748, 3576)
        said("window.0", { t.player.click_loc, "kr_mansion_window_multi_01", 2 }, "You need the guards' permission to do that.")

        -- ---------------------------------------------- the guard's accusations
        set(1, 0, 0)
        tele(2739, 3578)
        local WHO = { "options", "choose:I know who did it!", "player:I know who did it!", "npc:Really? That was quick work! Who?", "options" }
        local ACCUSED = { "mesbox:You tell the guard who you suspect of the crime.", "npc:Great work. Show me the evidence", "npc:You DO have evidence of their crime, right?",
            "player:Uh....", "npc:Tch. You wouldn't last a day in the guards", "end" }
        local function accuse(name, path, tail)
            local pages = {}
            for _, list in ipairs({ WHO, path, tail }) do for _, p in ipairs(list) do pages[#pages + 1] = p end end
            talk("guard." .. name, "kr_murderguard_house_multi", pages)
        end
        accuse("intruder", { "choose:It was an intruder!", "player:It was an intruder!" }, { "npc:That's what we were thinking too.", "npc:It's odd that apparently nothing was stolen", "npc:and the case is closed", "end" })
        local BUTLER = { "player:The butler did it!", "npc:I hope you have proof to that effect." }
        accuse("butler", { "choose:The butler did it!" }, BUTLER)
        t.ticks(6)
        t.exec("guard.butler.shifty", t.chat.play, { "npc:Although having said that the butler is kind of shifty looking...", "end" })
        local SERVANT = { "choose:It was one of the servants!", "player:It was one of the servants!", "npc:Oh really? Which one?", "options" }
        local FAMILY = { "choose:It was one of his family!", "player:It was one of his family!", "npc:Oh really? Which one?", "options" }
        local function pick(head, sex, line, who)
            local path = {}
            for _, p in ipairs(head) do path[#path + 1] = p end
            for _, p in ipairs({ "choose:It was one of the " .. sex .. "...", line, "npc:Oh really? Which one?", "options", "choose:" .. who }) do path[#path + 1] = p end
            return path
        end
        for i, a in ipairs({
            { SERVANT, "women", "player:It was one of the women", "It was SO obviously Louisa the cook." },
            { SERVANT, "women", "player:It was one of the women", "It MUST have been Mary the maid." },
            { SERVANT, "men", "player:It was one of the men...", "It can ONLY be Donovan the handyman." },
            { SERVANT, "men", "player:It was one of the men...", "Pierre the dog handler. No question." },
            { SERVANT, "men", "player:It was one of the men...", "You MUST know it was Stanford The Gardener..." },
            { FAMILY, "women", "player:It was one of the women...", "I KNOW it was Anna." },
            { FAMILY, "women", "player:It was one of the women...", "I am SO sure it was Carol." },
            { FAMILY, "women", "player:It was one of the women...", "I'll bet you ANYTHING it was Elizabeth." },
            { FAMILY, "men", "player:It was one of the men...", "I'm certain it was Bob." },
            { FAMILY, "men", "player:It was one of the men...", "It was David. No doubt about it." },
            { FAMILY, "men", "player:It was one of the men...", "If it wasn't Frank I'll eat my shoes!" },
        }) do accuse("accuse" .. i, pick(a[1], a[2], a[3], a[4]), ACCUSED) end

        -- ---------------------------------------------- the staff, all four answers
        set(1, 1, 0)
        local STAFF = {
            { "hobbes", "hobbes_the_butler", 2738, 3575, 0, "npc:How can I help?",
                { "npc:Well, in my considered opinion it must be David.", "npc:room about the way he treats the staff", "npc:'I am going to kill you!' as well." },
                { "npc:I was assisting the cook with the evening meal." },
                { "npc:How do you mean 'suspicious'?", "player:Any sounds of a struggle with Lord Sinclair?", "npc:No, I definitely", "player:How about the guard dog barking at all?", "npc:You know, now you come to mention it" },
                { "npc:Well, I do know that Elizabeth", "npc:enough to get rid of it.", "player:Yeah, so do I.", "npc:You'd really have to ask her though." } },
            { "louisa", "louisa_the_cook", 2734, 3581, 0, "npc:How can I help?",
                { "npc:Elizabeth.", "npc:Her father confronted her", "npc:You could hear their argument from Lumbridge!" },
                { "npc:I was right here with Hobbes and Mary." },
                { "npc:suspicious? what do you mean suspicious?", "player:Any sounds of a struggle with an intruder", "npc:No, I'm sure", "player:How about the guard dog", "npc:No, I didn't." },
                { "npc:I told Carol to buy some from that strange poison salesman", "npc:of beans that she bought for some reason." } },
            { "mary", "mary_the_maid", 2737, 3575, 1, "npc:How can I help?",
                { "npc:Oh I don't know... Frank was acting kind of funny...", "npc:I guess maybe him..." },
                { "npc:I was with Hobbes and Louisa in the Kitchen", "mesbox:She seems to be on the verge of crying." },
                { "npc:I don't really remember hearing", "player:No sounds of a struggle then?", "npc:No, I don't", "player:How about the guard dog barking?", "npc:Oh that horrible dog" },
                { "npc:I overheard Anna saying to Stanford", "npc:She really doesn't get on well with Stanford." } },
            { "donovan", "donovan_the_family_handyman", 2744, 3577, 1, "npc:How can I help?",
                { "npc:Oh... I really couldn't say.", "npc:I saw him arguing with Lord Sinclair" },
                { "npc:Me? I was sound asleep" },
                { "npc:Hmmm..... No, I didn't", "player:So you didn't hear any sounds", "npc:Now you mention it, no." },
                { "npc:Well, I do know Frank bought some poison", "npc:It's very old and rusty", "npc:You'd really have to ask him though." } },
            { "pierre", "pierre_the_family_dog_handler", 2750, 3575, 0, "npc:How can I help?",
                { "npc:Honestly? I think it was Carol.", "npc:I saw her in a huge argument" },
                { "npc:I was in town at the Inn." },
                { "npc:Well, like what?", "player:Any sounds of a struggle", "npc:No, I don't remember", "player:How about the guard dog barking at all?", "npc:I hear him bark all the time." },
                { "npc:Well, I know David said", "npc:He made a big deal about it to Mary the Maid" } },
            { "stanford", "stanford_the_gardener", 2731, 3577, 0, "npc:How can I help?",
                { "npc:It was Anna. She is seriously unbalanced.", "npc:She really hates me" },
                { "npc:Right here, by my little shed." },
                { "npc:Not that I remember.", "player:So no sounds of a struggle", "npc:Not to the best of my recollection.", "player:How about the guard dog barking?", "npc:Not that I can recall." },
                { "npc:Well, Bob mentioned to me the other day", "npc:from that poison salesman the other day." } },
        }
        local ASK = { "Who do you think is responsible?", "Where were you at the time of the murder?", "Did you hear any suspicious noises at all?", "Do you know why so much poison was bought recently?" }
        for _, s in ipairs(STAFF) do
            for q = 1, 4 do
                beside(s[1], s[2], s[3], s[4], s[5])
                local pages = { HERE, s[6], "options", "choose:" .. ASK[q], "player:" .. ASK[q] }
                for _, p in ipairs(s[6 + q]) do pages[#pages + 1] = p end
                pages[#pages + 1] = "end"
                talk(s[1] .. ".q" .. q, s[2], pages)
            end
        end

        -- ---------------------------------------------- Gossip's tree
        local INTRO = { "player:I'm investigating the murder up at the Sinclair place.", "npc:Murder is it?", "options" }
        local function gossip(name, pages)
            beside("gossip", "gossipy_man", 2741, 3553)
            local all = {}
            for _, list in ipairs({ INTRO, pages, { "end" } }) do for _, p in ipairs(list) do all[#all + 1] = p end end
            talk("gossip." .. name, "gossipy_man", all)
        end
        gossip("butler", { "choose:I think the butler did it.", "player:I think the butler did it.", "npc:And I think you've been reading too many cheap detective novels." })
        gossip("who", { "choose:Who do you think was responsible?", "player:Who do you think was responsible?", "npc:Well, I guess it could have been an intruder", "npc:Especially as I heard" })
        local TELL = { "choose:What can you tell me about the Sinclairs?", "player:What can you tell me about the Sinclairs?", "npc:Well, what do you want to know?", "options" }
        local function tell(name, more)
            local all = {}
            for _, list in ipairs({ TELL, more }) do for _, p in ipairs(list) do all[#all + 1] = p end end
            gossip(name, all)
        end
        tell("lord", { "choose:Tell me about Lord Sinclair.", "player:Tell me about Lord Sinclair.", "npc:Old Lord Sinclair was a great man", "player:His children?", "npc:Yes. You could say that." })
        tell("far", { "choose:Why do the Sinclairs live so far from town?", "player:Why do the Sinclairs", "npc:Well, they used to live in the big castle", "npc:It's more cramped" })
        local SONS = { "choose:What can you tell me about his sons?", "player:What can you tell me about his sons?", "npc:His sons eh?", "options" }
        local DAUS = { "choose:What can you tell me about his daughters?", "player:What can you tell me about his daughters?", "npc:His daughters eh?", "options" }
        for _, k in ipairs({
            { "Bob", SONS, "npc:Bob is an odd character indeed", "npc:it through the day", "npc:You might not think", "npc:At one point he stole", "npc:If his father ever found out" },
            { "David", SONS, "npc:David... oh David", "npc:at the household servants", "npc:to talk to his father", "npc:kick him out of the house" },
            { "Frank", SONS, "npc:I'm not one to talk ill", "npc:He has already squandered", "npc:people a lot of money." },
            { "Anna", DAUS, "npc:Anna... ah yes...", "npc:Sewing and gardening.", "npc:by killing all of the flowers" },
            { "Carol", DAUS, "npc:Oh Carol...", "npc:of beans by telling her", "npc:her father would be incredibly annoyed" },
            { "Elizabeth", DAUS, "npc:Elizabeth? Elizabeth has a strange problem", "npc:Now, I don't want to spread stories", "npc:He was devastated", "npc:If he ever found out" },
        }) do
            local more = {}
            for _, p in ipairs(k[2]) do more[#more + 1] = p end
            more[#more + 1] = "choose:Tell me about " .. k[1] .. "."
            more[#more + 1] = "player:Tell me about " .. k[1] .. "."
            for i = 3, #k do more[#more + 1] = k[i] end
            tell(k[1]:lower(), more)
        end

        -- ---------------------------------------------- props: flour, the pot, the sacks, the gate, the form
        cheat("::clearinv")
        tele(2733, 3581)
        said("flour.nopot", { t.player.click_loc, "flourbarrel", 2 }, "You need something to put the flour in.")
        cheat("::give pot_empty 1")
        cheat("::give murderpot2 1")
        said("flour.take", { t.player.click_loc, "flourbarrel", 2 }, "There's still plenty of flour left.")
        has("flour.have", { pot_flour = 1, pot_empty = 0 })
        said("flour.pungent", { t.player.use_item_on_item, "pot_flour", "murderpot2" }, "The surface isn't shiny enough to take a fingerprint from.")
        has("flour.kept", { pot_flour = 1, murderpot2 = 1 })
        t.exec("flour.evidence.op", t.player.use_on, "murderpot2", t.player.by_symbol("loc", "flourbarrel"))
        t.exec("flour.evidence", t.chat.play, { "mesbox:You probably shouldn't use evidence from a crime scene to keep flour in...", "end" })
        said("range.nothing", { t.player.click_loc, "kr_sin_range", 1 }, "You haven't got anything to cook.")
        t.exec("range.close", t.chat.drain, { stop_at = "none" })
        tele(2731, 3581)
        loc("sacks.no", "murdersacks", 2, { "mesbox:There's some flypaper in there. Should I take it?", "options", "choose:No, I don't see any need for it.", "end" })
        has("sacks.none", { murderpaper = 0 })
        tele(2751, 3577)
        loc("doggate", "murderdoggatel", 1, { "mesbox:As you approach the gate the guard dog starts barking loudly at you.", "end" })
        tele(2739, 3580, 1)
        t.player.click_obj("kr_clue_form") -- read where it lies: nothing to pick up
        t.exec("form", t.chat.play, { "mesbox:The form says: Apply now for great savings! Don't let this great deal pass you by...", "end" })
        has("form.left", { kr_clue_form = 0 })
        tele(2748, 3576)
        said("window.break", { t.player.click_loc, "kr_mansion_window_multi_01", 3 }, "You don't want to damage evidence!")

        -- ---------------------------------------------- each of the six
        local G, R, B = "murderthreadg", "murderthreadr", "murderthreadb"
        local SUS = {
            { "Anna", "her", "her", G, "kr_anna_sinclair_multi", 2734, 3576, 0, "murderbarrela", 2734, 3576, 0, "Silver Necklace", "murdernecklace", "a", "compost heap", "murdercompost", 2731, 3571, 0,
                "Oh really? What do you want to know then?", { "mesbox:You show Anna the thread from the study.", "npc:It's some Green thread." }, "npc:Not really, no. Thread is fairly common.",
                { "npc:That useless Gardener Stanford" }, "The compost is teeming with maggots.", "There is a faint smell of poison behind the smell of the compost." },
            { "Bob", "him", "his", R, "kr_bob_sinclair_multi", 2748, 3560, 0, "murderbarrelb", 2735, 3578, 0, "silver cup", "murdercup", "b", "beehive", "murderhive", nil, nil, 0,
                "I suppose I had better talk to you then.", { "mesbox:You show him the thread you discovered.", "npc:It's some red thread." }, "npc:It's some thread. great clue. No, really.",
                { "npc:What's it to you anyway?", "npc:If you absolutely must know" }, "The beehive buzzes with activity.", "The hive is empty." },
            { "Carol", "her", "her", R, "kr_carol_sinclair_multi", 2734, 3580, 1, "murderbarrelc", 2734, 3580, 1, "silver bottle", "murderbottle", "c", "drain", "murderdrain", 2736, 3572, 0,
                "Well, ask what you want to know then.", { "mesbox:You show Carol the thread found at the crime scene.", "npc:It's some red thread... it kind of looks like the Same material" }, "npc:It's some thread. Sorry, do you have a point here?",
                { "npc:I don't see what on earth", "npc:blocked, and as nobody else here" }, "The drain is totally blocked.", "The drain seems to have been recently cleaned." },
            { "David", "him", "his", G, "kr_david_sinclair_multi", 2739, 3580, 0, "murderbarreld", 2734, 3577, 1, "silver book", "murderbook", "d", "spiders nest", "murderweb", 2740, 3575, 1,
                "And? Make this quick", { "mesbox:You show him the thread you found on the study window", "npc:It's some Green thread, like my trousers are made of." }, "npc:No. Can I go yet? Your face irritates me.",
                { "npc:There was a nest of spiders upstairs", "npc:Honestly, it's like they expect" }, "There is a spiders' nest here.", "A faint smell of poison and a few dead spiders" },
            { "Elizabeth", "her", "her", B, "kr_elizabeth_sinclair_multi", 2745, 3581, 1, "murderbarrele", 2746, 3581, 1, "silver needle", "murderneedle", "e", "fountain", "murderfountain", nil, nil, 0,
                "What's so important you need to bother me with then?", { "mesbox:You show her the thread from the study window.", "npc:Looks like Blue thread to me.", "player:It looks a lot like the material", "npc:I suppose it does. So what?" }, "npc:It's some thread. You're not very good",
                { "npc:There was a nest of mosquitos under the fountain", "player:I hate mosquitos!", "npc:Doesn't everyone?" }, "The fountain is swarming with mosquitos.", "There are a lot of dead mosquitos" },
            { "Frank", "him", "his", B, "kr_frank_sinclair_multi", 2742, 3578, 0, "murderbarrelf", 2746, 3577, 1, "silver pot", "murderpot", "f", "Sinclair Crest", "murdersign", nil, nil, 0,
                "Good for you. Now what do you want?", { "mesbox:Frank examines the thread from the crime scene.", "npc:It kind of looks like the same material" }, "npc:It looks like thread to me",
                { "npc:Would you like to buy some?", "npc:I just used a bit to clean that family crest" }, "It looks like the Sinclair family crest but it is very dirty.", "The Sinclair family crest. It's shiny" },
        }
        -- The three scene pieces outside the walls: found on the map once, by symbol.
        local function to_loc(name, sym, x, z, level)
            if x then tele(x, z, level) return end
            for _, at in ipairs({ { 2747, 3565 }, { 2733, 3565 }, { 2747, 3571 }, { 2731, 3557 }, { 2750, 3563 } }) do
                tele(at[1], at[2], 0)
                if t.world.loc_near(sym, 14) == "ok" then return end
            end
            t.check(name .. ".found", false, sym .. " near none of the tiles tried")
        end
        local function ask_poison(s)
            beside(s[1], s[5], s[6], s[7], s[8])
            local pages = { HERE, "npc:" .. s[21] }
            if s[1] == "Frank" then pages[#pages + 1] = "npc:...And can you spare me any money?" end
            for _, p in ipairs({ "options", "choose:Why'd you buy poison the other day?", "player:Why'd you buy poison the other day?" }) do pages[#pages + 1] = p end
            for _, p in ipairs(s[24]) do pages[#pages + 1] = p end
            pages[#pages + 1] = "end"
            return pages
        end
        for n, s in ipairs(SUS) do
            local tag = s[1]:lower()
            cheat("::clearinv")
            set(n, 0, 0)
            -- the thread in the colour of the culprit's trousers; a lost one, found again
            tele(2748, 3576)
            local NAIL = "mesbox:Some thread seems to have been caught on a loose nail on the window."
            loc(tag .. ".window", "kr_mansion_window_multi_01", 2, { NAIL, "end" })
            t.ticks(1)
            has(tag .. ".thread", { [G] = s[4] == G and 1 or 0, [R] = s[4] == R and 1 or 0, [B] = s[4] == B and 1 or 0 })
            loc(tag .. ".window.again", "kr_mansion_window_multi_01", 2, { NAIL, "mesbox:You have already taken the thread.", "end" })
            -- the thread shown to all six: the two whose colour it is know it
            for _, o in ipairs(SUS) do
                beside(o[1], o[5], o[6], o[7], o[8])
                local pages = { HERE, "npc:" .. o[21] }
                if o[1] == "Frank" then pages[#pages + 1] = "npc:...And can you spare me any money?" end
                for _, p in ipairs({ "options", "choose:Do you recognise this thread?", "player:Do you recognise this thread?", o[22][1] }) do pages[#pages + 1] = p end
                if o[4] == s[4] then
                    for i = 2, #o[22] do pages[#pages + 1] = o[22][i] end
                else
                    pages[#pages + 1] = o[23]
                end
                pages[#pages + 1] = "end"
                talk(tag .. ".thread." .. o[1]:lower(), o[5], pages)
            end
            -- thread alone
            tele(2739, 3578)
            talk(tag .. ".guard.thread", "kr_murderguard_house_multi", { "options", "choose:I know who did it!", "player:I know who did it!", "player:I have proof that it wasn't any of the servants!",
                "mesbox:You show the guard the thread you found on the window.", "player:All the servants dress in black", "npc:That's some good work there.", "end" })
            -- the dagger's print, then all six silver items': five cleared, one matched
            cheat("::give murderweapon 1")
            cheat("::give pot_flour 1")
            cheat("::give murderpaper 7")
            t.exec(tag .. ".dagger.flour", t.player.use_item_on_item, "pot_flour", "murderweapon")
            t.ticks(2)
            has(tag .. ".dagger.dusted", { murderweapondust = 1, murderweapon = 0, pot_flour = 0, pot_empty = 1 })
            t.exec(tag .. ".dagger.paper", t.player.use_item_on_item, "murderpaper", "murderweapondust")
            t.ticks(2)
            has(tag .. ".dagger.print", { murderweapon = 1, murderfingerprint1 = 1, murderpaper = 6 })
            -- the culprit's last, so the unknown print is there for the other five
            local order = {}
            for i, o in ipairs(SUS) do if i ~= n then order[#order + 1] = o end end
            order[#order + 1] = s
            for _, o in ipairs(order) do
                local who = tag .. ".print." .. o[1]:lower()
                tele(o[10], o[11], o[12])
                loc(who .. ".barrel", o[9], 2, { "mesbox:There's something shiny hidden at the bottom. You take " .. o[1] .. "'s " .. o[13] .. ".", "end" })
                t.ticks(1)
                cheat("::give pot_flour 1")
                t.exec(who .. ".flour", t.player.use_item_on_item, "pot_flour", o[14])
                t.ticks(2)
                t.exec(who .. ".paper", t.player.use_item_on_item, "murderpaper", o[14] .. "dust")
                t.ticks(2)
                has(who .. ".lifted", { [o[14]] = 1, ["murderfingerprint" .. o[15]] = 1 })
                if o == s then
                    said(who .. ".match", { t.player.use_item_on_item, "murderfingerprint" .. o[15], "murderfingerprint1" }, "The finger prints are an exact match to " .. o[1] .. "'s.")
                    has(who .. ".swapped", { murderfingerprint1 = 0, murderfingerprint = 1, ["murderfingerprint" .. o[15]] = 1 })
                else
                    t.exec(who .. ".compare", t.player.use_item_on_item, "murderfingerprint" .. o[15], "murderfingerprint1")
                    t.exec(who .. ".cleared", t.chat.play, { "mesbox:They don't seem to be the same. I guess that clears " .. o[1] .. " of the crime. You destroy the useless fingerprint.", "end" })
                    t.ticks(1)
                    has(who .. ".destroyed", { murderfingerprint1 = 1, ["murderfingerprint" .. o[15]] = 0 })
                end
            end
            -- thread and prints: the guard offers both proofs
            tele(2739, 3578)
            talk(tag .. ".guard.prints", "kr_murderguard_house_multi", { "options", "choose:I know who did it!", "player:I know who did it!", "options", "choose:I have the finger prints of the culprit.",
                "player:I have the finger prints of the culprit!", "player:I have " .. s[1] .. "'s finger prints here.", "mesbox:You show the guard the finger prints evidence.",
                "npc:... I'm impressed.", "npc:This will come in very handy in the future", "end" })
            -- the poison: only the culprit's own answer opens the six places, and only theirs is untouched
            cheat("::setvar varp_torirs_murder_poisonproof_progress 1")
            local innocent = SUS[n % 6 + 1]
            talk(tag .. ".poison.innocent", innocent[5], ask_poison(innocent))
            var("varp_torirs_murder_poisonproof_progress", 1)
            talk(tag .. ".poison.culprit", s[5], ask_poison(s))
            var("varp_torirs_murder_poisonproof_progress", 2)
            for _, o in ipairs(SUS) do
                if o ~= s then
                    to_loc(tag .. "." .. o[17], o[17], o[18], o[19], o[20])
                    loc(tag .. "." .. o[17], o[17], 2, { "mesbox:" .. o[26], "end" })
                end
            end
            var("varp_torirs_murder_poisonproof_progress", 2)
            to_loc(tag .. ".proof", s[17], s[18], s[19], s[20])
            local proof = { "mesbox:" .. s[25] }
            if s[1] == "Elizabeth" then proof = { proof[1], "player:I hate mosquitos, they're so annoying!", "mesbox:It's certainly clear nobody's used poison here." } end
            proof[#proof + 1] = "end"
            loc(tag .. ".proof", s[17], 2, proof)
            var("varp_torirs_murder_poisonproof_progress", 3)
            -- poison without the prints: the guard's other proof page
            cheat("::setvar varp_torirs_murder_evidence 0")
            local told = { Elizabeth = "mosquitos at the fountain", Frank = "tarnished Sinclair Crest" }
            tele(2739, 3578)
            talk(tag .. ".guard.poison", "kr_murderguard_house_multi", { "options", "choose:I know who did it!", "player:I know who did it!", "player:I have proof that " .. s[1] .. " is lying about the poison.",
                "npc:Oh really? How did you get that?", "mesbox:You tell the guard about the " .. (told[s[1]] or s[16]) .. ".", "npc:Hmm. That's some good detective work there.", "end" })
            -- everything: the case closed [2292..2308]
            cheat("::setvar varp_torirs_murder_evidence 6")
            local _, coins = t.inv.count("coins")
            t.exec(tag .. ".close.talk", t.player.talk_to, "kr_murderguard_house_multi", 1)
            t.exec(tag .. ".close", t.chat.play, { "options", "choose:I know who did it!", "player:I know who did it!", "player:I have conclusive proof who the killer was.", "npc:You do? That's excellent work.",
                "player:I don't think it was an intruder", "npc:Hmmm? Really? Why not?", "player:Nobody heard the guard dog barking", "player:Nobody heard any signs of a struggle either.",
                "npc:Yes, that makes sense.", "mesbox:You prove to the guard the thread matches " .. s[1] .. "'s clothes.", "npc:Yes, I'd have to agree",
                "mesbox:You prove to the guard " .. s[1] .. " did not use poison on the " .. s[16] .. ".", "npc:Excellent work - have you considered",
                "mesbox:You match " .. s[1] .. "'s finger prints with those on the dagger",
                "npc:Yes. There's no doubt about it. It must have been " .. s[1] .. " who killed " .. s[3] .. " father.",
                "npc:We don't have many murders here in Gielinor, and I'm afraid we wouldn't have been able to solve it by ourselves. We will hold " .. s[2] .. " here", "npc:You have our gratitude",
                "mesbox:You hand over all the evidence.", "npc:Please accept this reward from the family!" })
            t.ticks(2)
            t.expect(tag .. ".complete", t.quest.expect_stage("complete"))
            var("varp_murdersus", 0)
            t.expect(tag .. ".scroll", t.ui.expect_text("questscroll:quest_title", "You have solved the Murder Mystery!", 5))
            local _, close = t.ui.widget("questscroll:close_button")
            t.check(tag .. ".scroll.close", t.ui.invoke(close, 1) == "ok", tostring(close))
            t.ticks(3)
            has(tag .. ".evidence.gone", { murderweapon = 0, murdernecklace = 0, murdercup = 0, murderbottle = 0, murderbook = 0, murderneedle = 0, murderpot = 0, murderfingerprint = 0,
                ["murderfingerprint" .. s[15]] = 0, [s[4]] = 0, coins = (coins or 0) + 2000 })
        end

        -- ---------------------------------------------- afterwards
        beside("anna.2", "kr_anna_sinclair_multi", 2734, 3576)
        talk("anna.2", "kr_anna_sinclair_multi", { "npc:Apparently you aren't as stupid as you look.", "end" })
        beside("louisa.2", "louisa_the_cook", 2734, 3581)
        talk("louisa.2", "louisa_the_cook", { "npc:Thank you for all your help in solving the murder.", "end" })
        tele(2739, 3578)
        talk("guard.2", "kr_murderguard_house_multi", { "npc:Excellent work on solving the murder!", "player:Is there anything else I can do?", "npc:No, your work here is done.", "end" })
        t.finish(0)
    end,
}
