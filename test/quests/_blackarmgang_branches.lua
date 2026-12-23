-- Shield of Arrav: what neither recorded route shows (blackarmgang.lua,
-- blackarmgang_phoenix.lua). The answers other sessions recorded (index 3201 a
-- Black Arm member at Straven's and the store's locked door, 3202 the empty
-- cupboard, 1689 Katrine's other questions, 1647 Baraek's furs and Charlie's
-- small talk) and the OSRS wiki's pages for the rest (UNVERIFIED);
-- docs/rsprox-analysis/quests/shield_of_arrav.md says which is which.
-- Stages are staged with ::setvar; each row's page is pressed for real.

-- The journal's paragraphs (Transcript:Shield of Arrav/Journal), tags stripped.
local S_RELDO = "I spoke to Reldo in the Varrock Palace Library. At his suggestion, I read a book called The Shield of Arrav. The book detailed the theft of the legendary Shield of Arrav and the reward on offer to anyone able to recover it."
local S_GANGS = "I spoke to Reldo about the missing Shield of Arrav. He gave me details on the Phoenix Gang and the Black Arm Gang, the two groups suspected of being in possession of the Shield."
local S_CHARLIE = "Following advice from Reldo, I spoke to Charlie the Tramp near the Varrock South Gate about the Black Arm Gang. He directed me to speak to Katrine in the Gang Headquarters to the west of the Varrock South Gate."
local S_BARAEK = "Following advice from Reldo, I spoke to Baraek in Varrock Square about the Phoenix Gang. He told me I'd find the Gang Headquarters in the VTAM Building south east of the Blue Moon Inn."

return {
    id = "blackarmgang_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::give coins 200" },

    run = function(t)
        t.quest.bind({
            varp = "varp_phoenixgang",
            constants = { not_started = 0, started = 1, read_book = 2, spoken_reldo = 3, spoken_baraek = 4,
                spoken_straven = 8, joined = 9, complete = 10 },
            row = "quest_shieldofarrav",
            display = "Shield of Arrav",
            points = 1,
        })
        t.ticklog.start()
        t.ticks(3)

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function var(name)
            local r, v = t.var.server(name)
            return r == "ok" and v or nil
        end
        -- phoenixgang, blackarmgang, then any varbits.
        local function stage(phoenix, blackarm, bits)
            t.cheat("setvar varp_phoenixgang " .. phoenix)
            t.cheat("setvar varp_blackarmgang " .. blackarm)
            t.cheat("setvar varbit_shieldofarrav " .. ((phoenix == 10 or blackarm == 4) and 2 or (phoenix > 0 and 1 or 0)))
            for _, bit in ipairs({ "soa_charlie_met", "soa_charlie_paid", "soa_charlie_hint", "soa_weaponmaster_dead", "soa_shield_given" }) do
                t.cheat("setvar varbit_" .. bit .. " " .. (bits and bits[bit] or 0))
            end
            t.ticks(1)
        end
        local function give(item, n)
            t.cheat("give " .. item .. " " .. (n or 1))
            t.ticks(1)
        end
        local function kit(items)
            t.cheat("clearinv")
            t.cheat("give coins 200")
            for _, item in ipairs(items or {}) do t.cheat("give " .. item) end
            t.ticks(2)
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end
        local function press(name, loc, pages)
            t.exec(name .. ".press", t.player.click_loc, loc, 1)
            pages[#pages + 1] = "end"
            t.exec(name, t.chat.play, pages)
        end
        local function door(name, leaf, x, z, nx, nz, fx, fz)
            t.exec(name, t.player.pass_door, { closed = leaf, open = leaf .. "_open", at = { x, z, 0 },
                near = { nx, nz }, far = { fx, fz } })
        end

        -- ---- Reldo ----
        t.exec("goto-palace", t.player.goto_tile, 3212, 3466, 0)
        door("hallDoor", "fai_varrock_castle_door", 3215, 3477, 3215, 3476, 3215, 3478)
        door("corridorDoor", "fai_varrock_castle_door", 3214, 3486, 3214, 3486, 3214, 3488)
        door("libraryDoor", "fai_varrock_castle_door", 3210, 3490, 3210, 3489, 3210, 3491)
        t.cheat("setvar varbit_reldo_met 1")
        -- A new character is under combat level 10: the warning, and "No.".
        talk("reldo.no", "reldo", { "npc:Hello there, ", "choose:I'm in search of a quest.", "player:I'm in search of a quest.",
            "npc:Hmm...", "npc:Let me think actually...", "npc:Ah, yes.", "mesbox:Before starting this quest, be aware that your combat level is lower",
            "choose:No.", "player:Actually, I don't think I am. Goodbye." })
        t.check("reldo.no.stage", var("varp_phoenixgang") == 0 and var("varbit_shieldofarrav") == 0, "phoenixgang " .. tostring(var("varp_phoenixgang")))
        stage(1, 0)
        talk("reldo.where", "reldo", { "npc:Hello there, ", "choose:About that book... Where is it again?", "player:About that book... Where is it again?",
            "npc:I'm not sure exactly... but I'm sure it's around here somewhere." })
        give("the_shield_of_arrav")
        talk("reldo.found", "reldo", { "npc:Hello there, ", "choose:I found that book.", "player:I found that book.",
            "npc:Very good. I suggest you give it a read." })
        stage(3, 3)
        kit({ "arravshield2" })
        talk("reldo.halfBlackArm", "reldo", { "npc:Hello there, ", "choose:I've found half of the Shield of Arrav!",
            "player:I've found half of the Shield of Arrav!", "npc:Half?", "player:Yes. It seems it was split in two.",
            "npc:I see... Where did you find this half?", "player:The Black Arm Gang had it.", "npc:A split gang and a split shield.",
            "player:Well, I did have a member of the Phoenix Gang help me...", "npc:Let's hope so." })
        stage(9, 1)
        kit({ "arravshield1" })
        talk("reldo.halfPhoenix", "reldo", { "npc:Hello there, ", "choose:I've found half of the Shield of Arrav!",
            "player:I've found half of the Shield of Arrav!", "npc:Half?", "player:Yes.", "npc:I see...", "player:The Phoenix Gang had it.",
            "npc:A split gang and a split shield.", "player:Well, I don't think I'll have much luck infiltrating the Black Arm Gang", "npc:Let's hope so." })
        door("libraryDoorOut", "fai_varrock_castle_door", 3210, 3490, 3210, 3490, 3210, 3488)
        door("corridorDoorOut", "fai_varrock_castle_door", 3214, 3486, 3214, 3487, 3214, 3485)
        door("hallDoorOut", "fai_varrock_castle_door", 3215, 3477, 3215, 3477, 3215, 3475)

        -- ---- King Roald ----
        door("throneDoor", "fai_varrock_castle_door", 3218, 3472, 3218, 3472, 3220, 3472)
        talk("king.shieldHalf", "king_roald", { "player:Greetings, your majesty.", "npc:Yes, citizen. Do you need something?",
            "choose:I'm here about the Shield of Arrav.", "player:I'm here about the Shield of Arrav.",
            "npc:The Shield of Arrav? Yes, I do recall my father put a reward out for that.", "player:Well, I've managed to find half the shield!",
            "npc:You have?", "player:Okay. I'll head over there." })
        kit({ "arravcertificate_lft" })
        talk("king.certificateHalf", "king_roald", { "player:Greetings, your majesty.", "npc:Yes, citizen. Do you need something?",
            "choose:I'm here about the Shield of Arrav.", "player:I'm here about the Shield of Arrav.",
            "objbox:You show the certificate half to the king.", "npc:I'm afraid that's only half the reward certificate." })
        stage(3, 1)
        kit({ "arravcertificate" })
        talk("king.notYours", "king_roald", { "player:Greetings, your majesty.", "npc:Yes, citizen. Do you need something?",
            "choose:I'm here about the Shield of Arrav.", "player:I'm here about the Shield of Arrav.",
            "npc:The name on this certificate isn't yours! I can't give you the reward unless you do the quest yourself!" })
        t.check("king.notYours.kept", count("arravcertificate") == 1 and var("varbit_shieldofarrav") ~= 2, "certificate " .. tostring(count("arravcertificate")))
        -- His other row, under this one, still goes where it went.
        t.exec("king.priestInPeril.talk", t.player.talk_to, "king_roald", 1)
        t.exec("king.priestInPeril", t.chat.play, { "player:Greetings, your majesty.", "npc:Yes, citizen. Do you need something?",
            "choose:I'm looking for a quest!", "player:I'm looking for a quest!", "npc:A quest you say?", "npc:Are you aware of Paterdomus?",
            "choose:Yes, I think I've heard of it.", "player:Yes, I think I've heard of it." })
        t.chat.close()
        t.ticks(2)
        kit()
        talk("king.without", "king_roald", { "player:Greetings, your majesty.", "npc:Yes, citizen. Do you need something?",
            "choose:Not really.", "player:Not really.", "npc:You will have to excuse me then." })
        door("throneDoorOut", "fai_varrock_castle_door", 3218, 3472, 3219, 3472, 3217, 3472)

        -- ---- The curator, again ----
        stage(9, 1, { soa_shield_given = 1 })
        t.exec("goto-curator", t.player.goto_tile, 3257, 3447, 0)
        talk("curator.more", "curator", { "npc:Welcome to the museum of Varrock.", "player:Hello there. I'm here about the Shield of Arrav.",
            "npc:I gave you two half-", "npc:The two of you can then swap one of the half-", "player:Would it be okay to get more half-",
            "npc:I suppose so. It's not like you can do anything with them without the other half.", "objbox:The curator gives you two half-certificates." })
        t.check("curator.more.items", count("arravcertificate_lft") == 2, "arravcertificate_lft " .. tostring(count("arravcertificate_lft")))
        -- "No." to the question, and one half used on the other.
        give("arravcertificate_rht")
        t.exec("combine.no", t.player.inv_op, "arravcertificate_rht", 1)
        t.exec("combine.no.menu", t.chat.play, { "choose:No.", "end" })
        t.check("combine.no.items", count("arravcertificate") == 0 and count("arravcertificate_lft") == 2, "certificate " .. tostring(count("arravcertificate")))
        t.exec("combine.use", t.player.use_item_on_item, "arravcertificate_lft", "arravcertificate_rht")
        t.exec("combine.use.menu", t.chat.play, { "choose:Yes.", "objbox:You combine the two halves to make a complete certificate.", "end" })
        t.check("combine.use.items", count("arravcertificate") == 1 and count("arravcertificate_lft") == 1, "certificate " .. tostring(count("arravcertificate")))

        -- ---- Baraek ----
        kit()
        stage(3, 1)
        t.exec("goto-baraek", t.player.goto_tile, 3214, 3431, 0)
        local HIDEOUT = { "choose:Can you tell me where I can find the Phoenix Gang?", "player:Can you tell me where I can find the Phoenix Gang?",
            "npc:Shh, shh, shh!", "player:So I take it that you do know where they are.", "npc:I may do..." }
        local function hideout(rest)
            local pages = { table.unpack(HIDEOUT) }
            for _, p in ipairs(rest) do pages[#pages + 1] = p end
            return pages
        end
        talk("baraek.bribery", "baraek", hideout({ "choose:No, I don't do things like bribery.", "player:No, I don't do things like bribery.",
            "npc:If you wanna deal with the Phoenix Gang" }))
        talk("baraek.richer", "baraek", hideout({ "choose:Yes, I'd like to be 20 coins richer too.", "player:Yes, I'd like to be 20 coins richer too." }))
        t.cheat("clearinv")
        t.ticks(1)
        talk("baraek.poor", "baraek", hideout({ "choose:Okay, here's 20 coins.", "player:Okay, here's 20 coins.",
            "player:Uh... oops. I don't actually have 20 coins. Silly me." }))
        t.check("baraek.poor.stage", var("varp_phoenixgang") == 3, "phoenixgang " .. tostring(var("varp_phoenixgang")))
        kit()
        talk("baraek.sells", "baraek", { "choose:Can you sell me some furs?", "player:Can you sell me some furs?",
            "npc:Yeah, sure. They're 20 gold coins each.", "choose:Yeah, okay, here you go.", "player:Yeah, OK, here you go.", "objbox:Baraek sells you a fur." })
        -- He looks at it with the chatbox shut (1647 [845..850]).
        local function offer(name, rest)
            talk(name .. ".offer", "baraek", { "choose:Would you like to buy my fur?", "player:Would you like to buy my fur?", "npc:Let's have a look at it.",
                "objbox:You hand Baraek your fur to look at." })
            t.ticks(5)
            rest[#rest + 1] = "end"
            t.exec(name, t.chat.play, rest)
        end
        offer("baraek.keeps", { "npc:It's not in the best condition. I guess I could give you 12 coins for it.",
            "choose:I think I'll keep hold of it actually.", "player:I think I'll keep hold of it actually!", "npc:Oh ok. Didn't want it anyway!" })
        offer("baraek.buys", { "npc:It's not in the best condition.", "choose:Yeah, that'll do.", "player:Yeah, that'll do." })
        t.ticks(3)
        t.exec("baraek.buys.thanks", t.chat.play, { "player:Thanks!", "end" })
        t.check("baraek.buys.items", count("fur") == 0 and count("coins") == 192, "fur " .. tostring(count("fur")) .. ", coins " .. tostring(count("coins")))
        talk("baraek.quest", "baraek", { "choose:Hello! I'm in search of a quest.", "player:Hello! I'm in search of a quest.",
            "npc:Sorry kiddo, I'm a fur trader not a damsel in distress." })

        -- ---- Charlie ----
        kit()
        t.exec("goto-charlie", t.player.goto_tile, 3208, 3391, 0)
        talk("charlie.who", "tramppg", { "npc:Spare some change, guv?", "choose:Who are you?", "player:Who are you?",
            "npc:Charles. Charles E. Trampin' at your service.", "choose:Sorry, I haven't got any.", "player:Sorry, I haven't got any.", "npc:Thanks anyway." })
        talk("charlie.job", "tramppg", { "npc:Spare some change, guv?", "choose:Go get a job!", "player:Go get a job!",
            "npc:You startin? I hope your nose falls off!" })
        talk("charlie.coin", "tramppg", { "npc:Spare some change, guv?", "choose:Okay, here you go.", "player:Okay, here you go.", "npc:Hey, thanks a lot!",
            "choose:Don't I get some sort of quest hint or something now?", "player:So...don't I get some sort of quest hint or something now?",
            "npc:Huh? What do you mean?", "npc:I just need to eat..." })
        t.check("charlie.coin.spent", count("coins") == 199, "coins " .. tostring(count("coins")))
        stage(3, 1, { soa_charlie_met = 1 })
        talk("charlie.again", "tramppg", { "npc:Spare some change, guv?", "choose:I'm looking for the Black Arm Gang.", "player:I'm looking for the Black Arm Gang.",
            "npc:Like I told you, the rumour is that they have their headquarters right down this alleyway.", "player:Do you think they would let me join?",
            "npc:You never know." })
        stage(3, 2, { soa_charlie_met = 1 })
        local BASED = { "npc:Spare some change, guv?", "choose:Any idea where the Phoenix Gang are based?", "player:Any idea where the Phoenix Gang are based?" }
        local TOLD = { "npc:Their main hideout is in that building", "player:Without being a member of their gang? That might be problematic.",
            "npc:Well, your best bet would probably be to find someone", "player:Someone? Like who?", "npc:There's plenty of other adventurers about besides yourself.", "player:I see..." }
        local function based(mid, told)
            local pages = { table.unpack(BASED) }
            for _, p in ipairs(mid) do pages[#pages + 1] = p end
            if told then for _, p in ipairs(TOLD) do pages[#pages + 1] = p end end
            return pages
        end
        local OFFER = "npc:Sure, I know everything there is to know about this city. I'd be happy to tell you for ten coins."
        talk("charlie.neverMind", "tramppg", based({ OFFER, "choose:Never mind. I'll find it myself.", "player:Never mind. I'll find it myself.",
            "npc:Well, you know where to find me if you get lost!" }))
        talk("charlie.five", "tramppg", based({ OFFER, "choose:Ten coins? That's too much! I'll give you five.", "player:Ten coins? That's too much! I'll give you five.",
            "npc:I guess that'll have to do then.", "objbox:You give five coins to Charlie.", "npc:Great, thanks.", "player:So where can I find the Phoenix Gang then?",
            "npc:If you pay me five more coins, I'll tell you.", "choose:You thieving gutter-scum! You'd better watch your back!",
            "player:You thieving gutter-scum! You'd better watch your back!", "npc:Yeah, sure, whatever. You don't frighten me, pal." }))
        talk("charlie.ten", "tramppg", based({ OFFER, "choose:Okay, that sounds fair.", "player:Okay, that sounds fair.", "objbox:You give ten coins to Charlie.",
            "npc:Perfect! Now listen closely." }, true))
        t.check("charlie.ten.state", count("coins") == 184 and var("varbit_soa_charlie_paid") == 1 and var("varbit_soa_charlie_hint") == 1,
            "coins " .. tostring(count("coins")) .. " paid " .. tostring(var("varbit_soa_charlie_paid")) .. " hint " .. tostring(var("varbit_soa_charlie_hint")))
        talk("charlie.remind", "tramppg", based({ "npc:Well, given you paid up, I guess I can remind you." }, true))
        stage(9, 1)
        talk("charlie.phoenix", "tramppg", { "npc:Spare some change, guv?", "choose:I'm looking for the Black Arm Gang.", "player:I'm looking for the Black Arm Gang.",
            "npc:Like I told you", "player:Do you think they would let me join?", "npc:No. You're a collaborator with the Phoenix Gang. There's no way they'll let you join.",
            "choose:How did you know I was in the Phoenix Gang?", "player:How did you know I was in the Phoenix Gang?", "npc:I've been known to have dealings with the Phoenix Gang.",
            "player:I see. So, any ideas how I could get in there?", "npc:Your best bet would probably be to find someone", "player:Someone? Like who?",
            "npc:There's plenty of other adventurers", "player:I see..." })

        -- ---- Katrine and her door ----
        t.exec("goto-alley", t.player.goto_tile, 3198, 3384, 0)
        door("alleyDoor", "fai_varrock_poor_door", 3196, 3384, 3196, 3384, 3194, 3384)
        door("houseDoor", "fai_varrock_poor_door", 3190, 3384, 3190, 3384, 3188, 3384)
        talk("katrine.phoenix", "katrine", { "npc:You've got some guts coming here, Phoenix scum! Get lost, or I'll make sure you haven't got those guts anymore!" })
        press("gangDoor.phoenix", "blackarmdoor", { "mesbox:The door is securely locked." })
        stage(0, 0)
        t.exec("gangDoor.stranger.press", t.player.click_loc, "blackarmdoor", 1)
        t.exec("gangDoor.stranger", t.msg.expect, "This door seems to be locked from the inside.")
        talk("katrine.fame", "katrine", { "player:What is this place?", "npc:It's a private business. Can I help you at all?",
            "choose:I'm looking for fame and riches.", "player:I'm looking for fame and riches.", "npc:And you expect to find that up the back streets of Varrock? Keep dreaming." })
        stage(3, 1, { soa_charlie_met = 1 })
        local HEARD = { "player:What is this place?", "npc:It's a private business. Can I help you at all?", "choose:I've heard you're the Black Arm Gang.",
            "player:I've heard you're the Black Arm Gang.", "npc:Who told you that?" }
        local function heard(rest)
            local pages = { table.unpack(HEARD) }
            for _, p in ipairs(rest) do pages[#pages + 1] = p end
            return pages
        end
        talk("katrine.door", "katrine", heard({ "choose:Everyone knows. It's no great secret.", "player:Everyone knows. It's no great secret.", "npc:What?! You must be joking!",
            "player:Oh no, not at all... It's so obvious!", "npc:I see... Well... say we were the Black Arm Gang", "choose:I'm looking for the door out of here.",
            "player:I'm looking for the door out of here.", "npc:Try... the one you just came through?" }))
        -- 1689 [3088..3099] to the honest face, then the wiki's.
        local JOIN = { "choose:I'd rather not reveal my sources.", "player:I'd rather not reveal my sources.", "npc:Hmm... I suppose I can understand that.",
            "choose:I want to become a member of your gang.", "player:I want to become a member of your gang.", "npc:How unusual... Okay, let's say we are who you believe we are.",
            "player:I don't know. What would be the alternative?", "npc:Watching local thugs and thieves in action, perhaps?",
            "choose:Well, people tell me I have an honest face.", "player:Well, people tell me I have an honest face.", "npc:Someone honest wanting to join a gang of thieves?",
            "npc:Thinking about it...", "npc:We're fresh out of crossbows", "player:Sounds simple enough.", "npc:Let's just say", "player:So you're planning to murder him?",
            "npc:Him? No.", "npc:I also hear", "npc:Now, are you going to keep asking questions", "choose:Sounds a little tricky. Got anything easier?",
            "player:Sounds a little tricky. Got anything easier?", "npc:If you're not up for a little bit of danger" }
        local function join(rest)
            local pages = heard(JOIN)
            for _, p in ipairs(rest) do pages[#pages + 1] = p end
            return pages
        end
        talk("katrine.refuse", "katrine", join({ "choose:It's a no from me then.", "player:It's a no from me then.", "npc:Then get lost!" }))
        t.check("katrine.refuse.stage", var("varp_blackarmgang") == 1, "blackarmgang " .. tostring(var("varp_blackarmgang")))
        talk("katrine.accept", "katrine", join({ "choose:Okay, I'll do it.", "player:Okay, I'll do it.", "npc:Great! Apparently the Phoenix Gang's weapons stash" }))
        t.check("katrine.accept.stage", var("varp_blackarmgang") == 2, "blackarmgang " .. tostring(var("varp_blackarmgang")))
        talk("katrine.none", "katrine", { "npc:Have you got those crossbows for me yet?", "player:No, I haven't found them yet.", "npc:Apparently the Phoenix Gang's weapons stash" })
        give("phoenix_crossbow")
        talk("katrine.one", "katrine", { "npc:Have you got those crossbows for me yet?", "player:I have one...", "npc:Well, I need two. Come back when you have them." })
        t.exec("inspectCrossbow", t.player.inv_op, "phoenix_crossbow", 4)
        t.exec("inspectCrossbow.box", t.chat.play, { "objbox:If you need to give this item to a player who's restricted from trading", "end" })
        stage(3, 3, { soa_charlie_met = 1 })
        talk("katrine.member", "katrine", { "player:Hey.", "npc:Hey.", "choose:So I'm part of the gang now?", "player:So I'm part of the gang now?",
            "npc:You are. Feel free to familiarise yourself with the rest of the ganghouse.", "player:Will do! Thanks!" })
        door("houseDoorOut", "fai_varrock_poor_door", 3190, 3384, 3189, 3384, 3191, 3384)
        door("alleyDoorOut", "fai_varrock_poor_door", 3196, 3384, 3195, 3384, 3197, 3384)

        -- ---- Straven, his door, the store's door ----
        t.exec("goto-hideout", t.player.goto_tile, 3246, 3388, 0)
        door("yardDoor", "fai_varrock_poor_door", 3246, 3386, 3246, 3386, 3246, 3384)
        door("shedDoor", "fai_varrock_poor_door", 3241, 3382, 3241, 3382, 3243, 3382)
        t.exec("hideoutLadder", t.player.climb, { loc = "fai_varrock_ladder_deep", at = { 3244, 3383, 0 }, src = { 3243, 3383 }, dest = { 3243, 9783, 0 } })
        press("hideoutDoor.blackArm", "phoenixdoor", { "npc:Stay away from here! Black Arm dog!" }) -- 3201 [332]
        stage(3, 1)
        press("hideoutDoor.stranger", "phoenixdoor", { "player:What's through that door?", "npc:You can't go in there.", "choose:Fair enough.", "player:Fair enough." })
        stage(4, 1)
        talk("straven.nothing", "straven", { "player:What's through that door?", "npc:You can't go in there.", "choose:I know who you are!", "player:I know who you are!",
            "npc:Really? Well? Who are we then?", "player:This is the headquarters", "npc:No, this is a legitimate business",
            "choose:I want nothing. I was just making sure you were them.", "player:I want nothing. I was just making sure you were them.", "npc:Well then get lost and stop wasting my time." })
        stage(8, 1)
        talk("straven.noReport", "straven", { "npc:How's your little mission going?", "player:I don't have it yet...", "npc:Jonny the Beard is the person who has it." })
        stage(9, 1)
        kit()
        talk("straven.lostKey", "straven", { "npc:Greetings, fellow gang member.", "player:I'm afraid I lost that key you gave me...",
            "npc:You really need to be more careful.", "objbox:Straven hands you a key." })
        t.exec("inspectKey", t.player.inv_op, "phoenixkey2", 4)
        t.exec("inspectKey.box", t.chat.play, { "objbox:It's the key to the Phoenix Gang's weapons store.", "end" })
        talk("straven.member", "straven", { "npc:Greetings, fellow gang member.", "choose:I've heard you've got some cool treasures in this place.",
            "player:I've heard you've got some cool treasures in this place.", "npc:Oh yeah, we've all stolen some stuff in our time.", "player:And the Shield of Arrav?",
            "npc:Woah... that's a blast from the past!", "npc:Truth be told", "npc:After the fight", "player:This other group? The Black Arm Gang?", "npc:Indeed.",
            "choose:Where's the Black Arm Gang hideout?", "player:Where's the Black Arm Gang hideout?", "npc:Interested in spying on the enemy, are you?",
            "npc:Still, if you really want to go there", "player:I see. Thanks for the help!", "choose:Any suggestions for where I can go thieving?",
            "player:Any suggestions for where I can go thieving?", "npc:You could always try the marketplace over in Ardougne.", "choose:I'd better get going.", "player:I'd better get going." })
        stage(10, 1, { soa_shield_given = 1 })
        talk("straven.after", "straven", { "npc:Greetings, fellow gang member.", "choose:I've heard you've got some cool treasures in this place.",
            "player:I've heard you've got some cool treasures in this place.", "npc:Oh yeah", "player:And the Shield of Arrav?", "npc:Once one of our most prized possessions.",
            "player:Once?", "npc:It seems the Black Arm Gang weren't content with having one half.", "player:Oh no!", "choose:I'd better get going.", "player:I'd better get going." })
        t.exec("hideoutLadderUp", t.player.climb, { loc = "phoenixladder", at = { 3244, 9783, 0 }, src = { 3243, 9783 }, dest = { 3243, 3383, 0 } })
        door("shedDoorOut", "fai_varrock_poor_door", 3241, 3382, 3242, 3382, 3240, 3382)
        door("yardDoorOut", "fai_varrock_poor_door", 3246, 3386, 3246, 3385, 3246, 3387)
        kit()
        t.exec("goto-store", t.player.goto_tile, 3251, 3389, 0)
        press("storeDoor.noKey", "phoenixdoor2", { "mesbox:The door is securely locked." }) -- 3201 [1367]

        -- ---- The Weaponsmaster ----
        stage(9, 1)
        kit({ "phoenixkey2" })
        t.exec("storeDoor", t.player.cross_gate, { loc = "phoenixdoor2", at = { 3251, 3386, 0 }, near = { 3251, 3386 },
            far_ok = function(tile) return tile.z <= 3385 end, far_desc = "in the store, z <= 3385" })
        t.exec("storeLadder", t.player.climb, { loc = "fai_varrock_ladder", at = { 3252, 3384, 0 }, src = { 3252, 3385 }, dest = { 3252, 3385, 1 } })
        talk("weaponsmaster.phoenix", "weaponsmaster", { "player:Hello.", "npc:Hello fellow Phoenix! What are you after?", "choose:I'm looking for treasure.",
            "player:I'm looking for treasure.", "npc:Aren't we all? We've not got any up here." })
        t.player.click_obj("phoenix_crossbow", 3) -- his page answers it, not the pack
        t.exec("crossbow.phoenix", t.chat.play, { "npc:Hey! That's Straven's! He won't like you messing with that!", "end" })
        t.check("crossbow.phoenix.none", count("phoenix_crossbow") == 0, "phoenix_crossbow " .. tostring(count("phoenix_crossbow")))
        t.cheat("setlevel hitpoints 99")
        t.cheat("setlevel defence 99")
        stage(3, 2, { soa_charlie_met = 1 })
        t.player.click_obj("phoenix_crossbow", 3)
        t.exec("crossbow.thief", t.chat.play, { "npc:Stop! Thief!", "end" })
        t.ticks(12)
        local _, swings = t.ticklog.rows({ kind = "hit_player" })
        t.check("crossbow.thief.attacked", #(swings or {}) >= 1 and count("phoenix_crossbow") == 0,
            #(swings or {}) .. " hits on the player, crossbows " .. tostring(count("phoenix_crossbow")))

        -- ---- The journal ----
        local function journal(name, want)
            local r, j = t.ui.journal_open("Shield of Arrav")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " "):gsub("^ ", ""):gsub(" $", "")
            t.check("journal." .. name, r == "ok" and got == want, tostring(r) .. " " .. (r == "ok" and got or tostring(j)))
        end
        kit()
        t.exec("goto-journal", t.player.goto_tile, 3222, 3218, 0)
        stage(1, 0)
        journal("started", "I spoke to Reldo in the Varrock Palace Library and asked him if he had any quests for me. He suggested I read a book called The Shield of Arrav. The book should be somewhere in the Library.")
        stage(2, 0)
        journal("read", S_RELDO .. " I should discuss this with Reldo.")
        stage(3, 1)
        journal("reldo", S_RELDO .. " I spoke to Reldo about the missing Shield of Arrav. He gave me details on how I can find the Phoenix Gang and the Black Arm Gang, the two groups suspected of being in possession of the Shield. Apparently, Baraek in Varrock Square can give me details on the Phoenix Gang and Charlie the Tramp near the Varrock South Gate can do the same for the Black Arm Gang.")
        stage(3, 1, { soa_charlie_met = 1 })
        journal("charlie", S_RELDO .. " " .. S_GANGS .. " " .. S_CHARLIE .. " According to Reldo, Baraek in Varrock Square can give me details on the Phoenix Gang.")
        stage(4, 1)
        journal("baraek", S_RELDO .. " " .. S_GANGS .. " " .. S_BARAEK .. " According to Reldo, Charlie the Tramp near the Varrock South Gate can give me details on the Black Arm Gang.")
        stage(4, 1, { soa_charlie_met = 1 })
        journal("both", S_RELDO .. " " .. S_GANGS .. " " .. S_BARAEK .. " " .. S_CHARLIE)
        stage(3, 2, { soa_charlie_met = 1 })
        journal("katrine", S_RELDO .. " " .. S_GANGS .. " " .. S_CHARLIE .. " I spoke to Katrine in the Black Arm Gang Headquarters to the west of the Varrock South Gate. She offered to let me join the Gang in return for stealing two Phoenix Crossbows from the Phoenix Gang. She suggested I speak to Charlie the Tramp about where to find these Crossbows.")
        stage(8, 1)
        journal("straven", S_RELDO .. " " .. S_GANGS .. " " .. S_BARAEK .. " I spoke to Straven in the Phoenix Gang Headquarters south east of the Blue Moon Inn. He offered to let me join the Gang in return for killing Jonny the Beard and recovering an Intelligence Report from him. I can find Jonny in the Blue Moon Inn.")
        stage(3, 3, { soa_charlie_met = 1 })
        local BLACKARM = S_RELDO .. " " .. S_GANGS .. " " .. S_CHARLIE .. " I spoke to Katrine in the Black Arm Gang Headquarters to the west of the Varrock South Gate. She offered to let me join the Gang in return for stealing two Phoenix Crossbows from the Phoenix Gang. "
        journal("joinedBlackArm", BLACKARM .. "With the help of a Fellow Adventurer, I was able to obtain two Phoenix Crossbows. I gave them to Katrine and she allowed me to join the Black Arm Gang. I can now search the Gang Headquarters for the Shield of Arrav.")
        stage(9, 1)
        local PHOENIX = S_RELDO .. " " .. S_GANGS .. " " .. S_BARAEK .. " I spoke to Straven in the Phoenix Gang Headquarters south east of the Blue Moon Inn. He offered to let me join the Gang in return for killing Jonny the Beard and recovering an Intelligence Report from him. I confronted and killed Jonny the Beard in the Blue Moon Inn and took an Intelligence Report from him. I gave this Report to Straven and he allowed me to join the Phoenix Gang. "
        journal("joinedPhoenix", PHOENIX .. "I can now search the Gang Headquarters for the Shield of Arrav.")
        kit({ "arravshield1" })
        journal("half", PHOENIX .. "I searched the Phoenix Gang Headquarters and found what seems to be half of the Shield of Arrav. I should take this Shield Half to the Varrock Museum to see if it's genuine.")
        kit({ "arravcertificate" })
        stage(9, 1, { soa_shield_given = 1 })
        journal("certificate", PHOENIX .. "I searched the Phoenix Gang Headquarters and found half of the Shield of Arrav. I took this Shield Half to the Varrock Museum and Curator Haig Halen confirmed it to be genuine. He then gave me two Half-Certificates. Meanwhile, a Fellow Adventurer was able to recover the other Shield Half and obtain two Half-Certificates for themselves. We swapped these Half-Certificates, allowing us to make a Full Certificate each. I should now take my Certificate to King Roald in Varrock Palace to collect my reward.")

        -- ---- Jonny comes back 49 ticks after he goes (4384 [487], [536]) ----
        stage(8, 1)
        kit()
        t.cheat("setlevel attack 99")
        t.cheat("setlevel strength 99")
        t.exec("goto-jonny", t.player.goto_tile, 3220, 3393, 0)
        t.exec("jonny.attack", t.player.attack, "jonny_the_beard")
        t.expect("jonny.dead", t.npc.await_dead("jonny_the_beard", 100, 10, 20))
        t.ticks(60)
        local _, frees = t.ticklog.rows({ kind = "npc_free" })
        local gone, back, slot
        for _, r in ipairs(frees or {}) do if r.type == 5213 then gone, slot = r.tick, r.slot end end
        local _, tiles = t.ticklog.rows({ kind = "npc_tile", slot = slot })
        for _, r in ipairs(tiles or {}) do if gone and r.slot == slot and r.tick > gone then back = back or r.tick end end
        t.check("jonny.respawn", gone and back and back - gone == 49, "gone " .. tostring(gone) .. ", back " .. tostring(back) .. " (want 49 ticks)")
        t.finish(0)
    end,
}
