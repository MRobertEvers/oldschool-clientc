-- Pirate's Treasure, every branch test/quests/hunt.lua does not take:
-- docs/rsprox-analysis/quests/pirates_treasure.md. Luthas's other options, the crate's
-- counts and Wydin's other crates are recorded (index 4261, 464); Frank's two later options
-- are index 4557; the broken rum is 4573, 1637, 213. The rest are the OSRS wiki's pages.

local CUSTOMS = "npc:The Customs office has been clampin' down on the export of spirits. You seem like a resourceful young lad, I'm sure ye'll be able to find a way to slip the stuff past them."
local GREET = "npc:Arr, Matey!"
local BRING = "npc:Have ye brought some rum for yer ol' mate Frank?"
local HELLO = "npc:Hello I'm Luthas, I run the banana plantation here."
local TASK = "npc:Have you completed your task yet?"
local OFFICER = {
    "player:That customs officer is annoying isn't she?",
    "npc:Well I know her pretty well. She doesn't cause me any trouble any more.",
    "npc:She doesn't even search my export crates any more. She knows they only contain bananas.",
    "player:Really? How interesting. Whereabouts do you send those to?",
    "npc:There is a little shop over in Port Sarim that buys them up by the crate. I believe it is run by a man called Wydin.",
    "end",
}
local WHERE = {
    "player:So where are these bananas going to be delivered to?",
    "npc:I sell them to Wydin who runs a grocery store in Port Sarim.",
    "end",
}
local STAFF_ONLY = "npc:Hey, you can't go in there. Only employees of the grocery store can go in."
local JOB = "npc:Well, you're keen, I'll give you that. Okay, I'll give you a go. Have you got your own white apron?"

local function join(...)
    local out = {}
    for _, part in ipairs({ ... }) do
        if type(part) == "string" then
            out[#out + 1] = part
        else
            for _, page in ipairs(part) do out[#out + 1] = page end
        end
    end
    return out
end

return {
    id = "hunt_branches",
    fixture = "fresh_lumbridge.ini",
    max_frames = 160000,
    setup = { "::clearinv", "::setvar varp_option_nodef 1" },

    run = function(t)
        t.quest.bind({
            varp = "varp_hunt",
            constants = { not_started = 0, fetch_rum = 1, received_key = 2, read_note = 3, complete = 4, questpoints = 2 },
            row = "quest_piratestreasure",
            display = "Pirate's Treasure",
            points = 2,
        })
        t.ticks(3)
        t.ticklog.start()

        local function cheat(...)
            for _, line in ipairs({ ... }) do t.cheat(line) end
            t.ticks(2)
        end
        local function set(stage, jobs, bananas, rum)
            cheat("setvar varp_hunt " .. stage, "setvar varp_torirs_hunt_store_employed " .. jobs,
                "setvar varp_torirs_crate_bananas " .. bananas, "setvar varp_torirs_crate_rum " .. rum)
        end
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function holds(name, item, want)
            local n = count(item)
            t.check(name, n == want, item .. " " .. tostring(n) .. " (want " .. want .. ")")
        end
        local function said(name, line)
            local r = t.await({ level = function() return (t.msg.expect(line)) == "ok" end, note = name }, 8)
            t.check(name, r == "ok", line)
        end
        local function chat_opens()
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = "a page" }, 12)
        end
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function use(name, item, target, pages)
            t.player.use_on(item, target)
            chat_opens()
            t.exec(name, t.chat.play, pages)
        end
        local function loc(sym) return t.player.by_symbol("loc", sym) end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Pirate's Treasure")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " "):gsub("^ ", "")
            t.check(name, r == "ok" and got == want, tostring(r) .. " " .. got)
        end

        -- ------------------------------------------------ Redbeard Frank
        t.exec("goto-redbeard", t.player.goto_tile, 3047, 3253, 0)
        talk("frank.arr_then_trade", "redbeard_frank", { GREET, "options", "choose:Arr!", "player:Arr!", "npc:Arr!",
            "options", "choose:Do you have anything for trade?", "player:Do you have anything for trade?",
            "npc:Nothin' at the moment, but then again the Customs Agents are on the warpath right now.", "end" })
        local OFFER = { GREET, "options", "choose:I'm in search of treasure.", "player:I'm in search of treasure.",
            "npc:Arr, treasure you be after eh? Well I might be able to tell you where to find some... For a price...",
            "player:What sort of price?",
            "npc:Well for example if you can get me a bottle of rum... Not just any rum mind...",
            "npc:I'd like some rum made on Karamja Island. There's no rum like Karamja Rum!" }
        local NO = { "options", "choose:No.", "player:Not right now.",
            "npc:Fair enough. I'll still be here and thirsty whenever you feel like helpin' out.", "end" }
        talk("frank.no", "redbeard_frank", join(OFFER, NO))
        cheat("setvar varp_deal_quest 19")
        talk("frank.rum_deal", "redbeard_frank", join(OFFER, "player:Would some Braindeath 'Rum' do?",
            "npc:Gadzooks, that swill! Not a chance!", "npc:It's Karamja Rum or no deal.", NO))
        cheat("setvar varp_deal_quest 0")
        t.expect("frank.not_started", t.quest.expect_stage("not_started"))

        set(1, 0, 0, 0)
        talk("frank.no_rum", "redbeard_frank", { GREET, BRING, "player:No, not yet.",
            "npc:Not surprising, tis no easy task to get it off Karamja.", "player:What do you mean?", CUSTOMS,
            "player:Well I'll give it another shot.", "end" })
        for item, line in pairs({ tbwt_banana_in_karamja_rum = "npc:Arr - this here rum's got a banana stuck in it!",
            tbwt_sliced_banana_in_karamja_rum = "npc:Arr - I don't likes banana in me rum!" }) do
            cheat("clearinv", "give " .. item .. " 1")
            t.exec("frank." .. item .. ".talk", t.player.talk_to, "redbeard_frank", 1)
            t.exec("frank." .. item .. ".offer", t.chat.play, { GREET, BRING, "player:Yes, I've got some." })
            chat_opens()
            t.exec("frank." .. item, t.chat.play, { line, "end" })
            holds("frank." .. item .. ".kept", item, 1)
        end
        cheat("clearinv", "give karamja_rum 1")
        use("frank.use_rum", "karamja_rum", t.player.by_symbol("npc", "redbeard_frank"), {
            "player:Frank, I have some Karamja Rum.",
            "npc:Now a deal's a deal, I'll tell ye about the treasure. I used to serve under a pirate captain called One-Eyed Hector.",
            "npc:Hector were very successful and became very rich. But about a year ago we were boarded by the Customs and Excise Agents.",
            "npc:Hector were killed along with many of the crew, I were one of the few to escape and I escaped with this.",
            "objbox:Frank happily takes the rum... and hands you a key.",
            "npc:This be Hector's key. I believe it opens his chest in his old room in the Blue Moon Inn in Varrock.",
            "npc:With any luck his treasure will be in there.",
            "options", "choose:So why didn't you ever get it?", "player:So why didn't you ever get it?",
            "npc:I'm not allowed in the Blue Moon Inn. Apparently I'm a drunken trouble maker.", "end" })
        t.expect("frank.use_rum_stage", t.quest.expect_stage("received_key"))
        cheat("clearinv")
        talk("frank.lost_key", "redbeard_frank", { GREET, "player:I seem to have lost my chest key...",
            "npc:Arr, silly you. Fortunately I took the precaution to have another one made.",
            "objbox:Frank hands you a chest key.", "options", "choose:Arr!", "player:Arr!", "npc:Arr!",
            "options", "choose:Do you have anything for trade?", "player:Do you have anything for trade?",
            "npc:Nothin' at the moment, but then again the Customs Agents are on the warpath right now.", "end" })
        holds("frank.new_key", "chest_key", 1)
        set(4, 0, 0, 0)
        cheat("clearinv", "give karamja_rum 1", "give pirate_casket 1")
        use("frank.rum_after", "karamja_rum", t.player.by_symbol("npc", "redbeard_frank"),
            { "npc:Thanks fer the thought, but I still have to finish this bottle.", "end" })
        use("frank.casket", "pirate_casket", t.player.by_symbol("npc", "redbeard_frank"),
            { "player:I have the treasure, would you like a share?", "npc:No lad, you got it fair and square.",
              "npc:You enjoy it. It's what Hector would have wanted.", "end" })

        -- ------------------------------------------------ Luthas
        cheat("clearinv")
        set(1, 0, 0, 0)
        t.exec("goto-luthas", t.player.goto_tile, 2938, 3152, 0)
        talk("luthas.officer", "luthas", join(HELLO, "options", "choose:That customs officer is annoying isn't she?", OFFICER))
        set(1, 1, 3, 0)
        talk("luthas.what", "luthas", { TASK, "options", "choose:What did I have to do again?", "player:What did I have to do again?",
            "npc:There's a crate ready to be loaded onto the ship. If you could fill it up with bananas, I'll pay you 30 gold.", "end" })
        talk("luthas.not_full", "luthas", { TASK, "options", "choose:No, the crate isn't full yet.",
            "player:No, the crate isn't full yet...", "npc:Well come back when it is.", "end" })
        talk("luthas.where", "luthas", join(TASK, "options", "choose:So where are these bananas going to be delivered to?", WHERE))
        talk("luthas.officer_hired", "luthas", join(TASK, "options", "choose:That customs officer is annoying isn't she?", OFFICER))
        local function paid(name, pages)
            set(1, 1, 10, 0)
            talk(name .. ".paid", "luthas", { "player:I've filled a crate with bananas.", "npc:Well done, here's your payment.", "end" })
            chat_opens()
            t.exec(name, t.chat.play, pages)
        end
        paid("luthas.thanks", { "options", "choose:Thank you, I'll be on my way", "player:Thank you, I'll be on my way.", "end" })
        paid("luthas.paid_where", join("options", "choose:So where are these bananas going to be delivered to?", WHERE))
        paid("luthas.paid_officer", join("options", "choose:That customs officer is annoying isn't she?", OFFICER))
        paid("luthas.another", { "options", "choose:Will you pay me for another crate full?", "player:Will you pay me for another crate full?",
            "npc:Yes certainly.",
            "npc:If you go outside you should see the old crate has been loaded on to the ship, and there is another empty crate in its place.", "end" })
        talk("luthas.another_hired", "luthas", { TASK, "options", "choose:No, the crate isn't full yet.",
            "player:No, the crate isn't full yet...", "npc:Well come back when it is.", "end" })

        -- ------------------------------------------------ the export crate
        cheat("clearinv")
        set(1, 0, 0, 0)
        t.player.walk_to(2938, 3149, 20)
        t.player.click_loc("bananacrate", 1)
        said("crate.empty", "The crate is completely empty.")
        cheat("give banana 1")
        t.player.use_on("banana", loc("bananacrate"))
        said("crate.unemployed", "Why would I want to do that?")
        holds("crate.unemployed_kept", "banana", 1)
        set(1, 1, 0, 0)
        use("crate.one", "banana", loc("bananacrate"), { "mesbox:You pack a banana into the crate.", "end" })
        said("crate.one_after", "Nothing interesting happens.")
        t.player.click_loc("bananacrate", 1)
        said("crate.count_1", "The crate has 1 banana inside.")
        cheat("give banana 12")
        t.player.click_loc("bananacrate", 2)
        chat_opens()
        t.exec("crate.filled", t.chat.play, { "mesbox:You fill the crate with bananas.", "end" })
        holds("crate.filled_left", "banana", 3)
        t.player.use_on("banana", loc("bananacrate"))
        said("crate.already_full", "The crate is already full.")
        cheat("give karamja_rum 2")
        use("crate.rum", "karamja_rum", loc("bananacrate"), { "mesbox:You stash the rum in the crate.", "end" })
        t.player.use_on("karamja_rum", loc("bananacrate"))
        said("crate.rum_twice", "There's already some rum in here...")
        t.player.click_loc("bananacrate", 1)
        chat_opens()
        t.exec("crate.full_search", t.chat.play, { "mesbox:The crate is full of bananas.",
            "mesbox:There is also some rum stashed in here too.", "end" })
        set(1, 1, 4, 0)
        t.player.click_loc("bananacrate", 1)
        said("crate.count_4", "The crate has 4 bananas inside.")

        -- ------------------------------------------------ the customs officer
        t.exec("goto-customs", t.player.goto_tile, 2953, 3147, 0)
        local ASK = { "npc:Can I help you?", "options", "choose:Can I journey on this ship?", "player:Can I journey on this ship?" }
        local SEARCHED = "npc:You need to be searched before you can board."
        talk("customs.caught", "customs_officer", join(ASK, SEARCHED, "options", "choose:Why?", "player:Why?",
            "npc:Because Asgarnia has banned the import of intoxicating spirits.",
            "options", "choose:Search away, I have nothing to hide.", "player:Search away, I have nothing to hide.",
            "npc:Aha, trying to smuggle rum are we?", "player:Umm... it's for personal use?", "end"))
        said("customs.caught_line", "The customs officer confiscates your rum.")
        holds("customs.caught_rum", "karamja_rum", 0)
        talk("customs.hands_off", "customs_officer", join(ASK, SEARCHED, "options",
            "choose:You're not putting your hands on my things!", "player:You're not putting your hands on my things!",
            "npc:You're not getting on this ship then.", "end"))
        talk("customs.no_money", "customs_officer", join(ASK, SEARCHED, "options",
            "choose:Search away, I have nothing to hide.", "player:Search away, I have nothing to hide.",
            "npc:Well you've got some odd stuff, but it's all legal. Now you need to pay a boarding charge of 30 coins.",
            "options", "choose:Ok.", "player:Ok.", "player:Oh dear, I don't seem to have enough money.", "end"))

        -- The ring of charos(a): the rum dropped in the dance, then a free crossing.
        cheat("give karamja_rum 1", "give ring_of_charos_unlocked 1")
        t.exec("charos.wear", t.player.equip, "ring_of_charos_unlocked")
        talk("charos.rum", "customs_officer", join(ASK, SEARCHED, "options",
            "choose:Search away, I have nothing to hide.", "player:Search away, I have nothing to hide.",
            "npc:Aha, trying to smuggle rum are we?",
            "options", "choose:[Charm] This is not the Karamja rum you are looking for.",
            "player:This is not the Karamja rum you are looking for.", "npc:This is not the Karamja rum we are looking for.",
            "player:Well that was easy!"))
        chat_opens()
        t.exec("charos.drat", t.chat.play, { "player:Drat...", "end" })
        holds("charos.rum_dropped", "karamja_rum", 0)
        talk("charos.free", "customs_officer", join(ASK, SEARCHED, "options",
            "choose:Search away, I have nothing to hide.", "player:Search away, I have nothing to hide.",
            "npc:Well you've got some odd stuff, but it's all legal. Now you need to pay a boarding charge of 30 coins.",
            "options", "choose:[Charm] Or perhaps you could let me travel for free?",
            "player:Or perhaps you could let me travel for free?", "npc:Yes, perhaps I could. Okay, jump aboard then.", "end"))
        t.ticks(8)
        local _, quay = t.world.tile()
        t.check("charos.lands", quay.x == 3029 and quay.z == 3217, quay.x .. "," .. quay.z)
        t.ticks(4)

        -- ------------------------------------------------ rum and teleports
        cheat("clearinv", "give karamja_rum 1", "give tbwt_banana_in_karamja_rum 1", "give poh_tablet_lumbridgeteleport 1")
        t.player.inv_op("poh_tablet_lumbridgeteleport", 1)
        said("teleport.rum_breaks", "Your Karamjan rum gets broken and spilled.")
        holds("teleport.rum_gone", "karamja_rum", 0)
        holds("teleport.banana_rum_kept", "tbwt_banana_in_karamja_rum", 1)

        -- ------------------------------------------------ Wydin
        cheat("clearinv")
        set(0, 0, 0, 0)
        t.exec("goto-wydin", t.player.goto_tile, 3019, 3206, 0)
        t.exec("wydin.in", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 3017, 3206, 0 }, near = { 3018, 3206 }, far = { 3015, 3206 } })
        local function door(name, pages)
            t.player.walk_to(3012, 3204, 20)
            t.player.click_loc("wydindoor", 1, { at = { 3012, 3204, 0 } })
            chat_opens()
            t.exec(name, t.chat.play, pages)
        end
        door("door.no_quest", { STAFF_ONLY, "player:Sorry, I didn't realise.", "end" })
        set(1, 0, 0, 0)
        door("door.sorry", { STAFF_ONLY, "options", "choose:Sorry, I didn't realise.", "player:Sorry, I didn't realise.", "end" })
        door("door.no_apron", { STAFF_ONLY, "options", "choose:Well, can I get a job here?", "player:Can I get a job here?", JOB,
            "player:No, I haven't.",
            "npc:Well, you can't work here unless you have a white apron. Health and safety regulations, you understand.",
            "player:Where can I get one of those?",
            "npc:Well, I get all of mine over at the clothing shop in Varrock. They sell them cheap there.",
            "npc:Oh, and I'm sure that I've seen a spare one over in Gerrant's fish store somewhere. It's the little place just north of here.",
            "end" })
        cheat("give white_apron 1")
        talk("wydin.apron_unworn", "wydin", { "npc:Welcome to my food store! Would you like to buy anything?",
            "options", "choose:Can I get a job here?", "player:Can I get a job here?", JOB, "player:Yes, I have one right here.",
            "npc:Wow - you are well prepared! You're hired. Go through to the back and tidy up for me, please.",
            "npc:You need to put your white apron on first though.", "end" })
        door("door.apron_unworn", { "npc:Can you put your white apron on before going in there, please?", "end" })
        local TIDY = "npc:Is it nice and tidy round the back now?"
        talk("wydin.out_front", "wydin", { TIDY, "options", "choose:Yes, can I work out front now?",
            "player:Yes, can I work out front now?", "npc:No, I'm the one who works here.", "end" })
        talk("wydin.pay", "wydin", { TIDY, "options", "choose:Yes, are you going to pay me yet?",
            "player:Yes, are you going to pay me yet?", "npc:Umm... No, not yet.", "end" })
        talk("wydin.mess", "wydin", { TIDY, "options", "choose:No, it's a complete mess", "player:No, it's a complete mess.",
            "npc:Ah well, it'll give you something to do, won't it.", "end" })
        t.exec("wydin.wear", t.player.equip, "white_apron")
        t.player.walk_to(3012, 3204, 20)
        t.player.click_loc("wydindoor", 1, { at = { 3012, 3204, 0 } })
        t.ticks(4)
        local _, inside = t.world.tile()
        t.check("door.employee", inside.x == 3011 and inside.z == 3204, inside.x .. "," .. inside.z)
        for _, c in ipairs({ { "potato_crate", "potatoes", "potato", "potato" }, { "cabbage_crate", "cabbages", "cabbage", "cabbage" },
            { "chicken_crate", "raw chickens", "raw chicken", "raw_chicken" }, { "grocerycrate", "bananas", "banana", "banana" } }) do
            t.player.click_loc(c[1], 1)
            said(c[1] .. ".line", "There are a lot of " .. c[2] .. " in the crate.")
            chat_opens()
            t.exec(c[1] .. ".take", t.chat.play, { "options", "choose:Yes.", "end" })
            said(c[1] .. ".took", "You take a " .. c[3] .. ".")
            holds(c[1] .. ".held", c[4], 1)
        end

        -- ------------------------------------------------ the park
        cheat("clearinv", "give rune_scimitar 1")
        set(2, 0, 0, 0)
        t.exec("goto-moleHill", t.player.goto_tile, 2982, 3387, 0)
        t.player.click_loc("mole_hill_spade", 1)
        chat_opens()
        t.exec("mole.no_spade", t.chat.play, { "objbox:You need a spade to be able to enter the Giant Mole's lair.", "end" })
        cheat("give spade 1")
        t.exec("goto-dig", t.player.goto_tile, 2999, 3383, 0)
        t.player.inv_op("spade", 1)
        said("dig.unread", "It seems a shame to dig up these nice flowers for no reason.")
        t.ticks(3)
        set(3, 0, 0, 0)
        t.player.inv_op("spade", 1)
        t.ticks(1)
        t.expect("dig.gardener", t.npc.nearest("pirate_irate_gardener", 4))
        t.player.inv_op("spade", 1)
        said("dig.attacked", "I can't dig up anything with him attacking me!")
        t.exec("dig.run", t.player.goto_tile, 2966, 3380, 0)
        t.ticks(8)
        t.exec("dig.back", t.player.goto_tile, 2999, 3383, 0)
        t.ticks(2)
        t.expect("dig.gardener_left", t.npc.await_gone("pirate_irate_gardener", 20, 5))
        t.player.inv_op("spade", 1)
        t.ticks(1)
        t.expect("dig.gardener_again", t.npc.nearest("pirate_irate_gardener", 4))
        t.expect("dig.still_read_note", t.quest.expect_stage("read_note"))
        t.exec("dig.leave", t.player.goto_tile, 3047, 3253, 0)
        t.ticks(8)

        -- ------------------------------------------------ the journal
        cheat("clearinv")
        local SPOKEN = "I have spoken to Redbeard Frank. He has agreed to tell me the location of some treasure for some Karamja Rum. "
        local HIRED = "I have taken employment on the banana plantation, as the Customs Officers might not notice the rum if it is covered in bananas. "
        local HIDDEN = "I have hidden my rum in the crate. I should fill it with bananas and speak to Luthas to have it shipped over. "
        local JOBBED = "I have taken a job at Wydin's store. I now have access to the back room of his shop where the rum is hidden."
        local LOST = "I had some rum, but I seem to have lost it. I will need to smuggle some more off Karamja."
        local TAKE = "I have the Karamja Rum. I should take it to Redbeard Frank."
        for _, c in ipairs({
            { "start", 0, 0, 0, false, "I need to go to Karamja and buy some rum. I hope it is not too expensive." },
            { "bought", 0, 0, 0, true, "I have the rum, and now I need to find a way to get the rum off Karamja. This might be tricky, as the Customs Officers are searching people for it." },
            { "hired", 1, 0, 0, false, HIRED .. "Now all I need is some rum to hide in the next crate destined for Wydin's store." },
            { "hired_bought", 1, 0, 0, true, HIRED .. "I'm sure I will be able to hide my rum in the next crate destined for Wydin's store." },
            { "hidden", 1, 3, 1, false, HIRED .. "I have hidden my rum in the crate. I should fill it with bananas and speak to Luthas and have it shipped over." },
            { "filled", 1, 10, 1, false, HIRED .. "I have hidden my rum in the crate and filled it with bananas. I should speak to Luthas and have it shipped over." },
            { "shipped", 0, 0, 2, false, HIRED .. HIDDEN .. "I have spoken to Luthas, and the crate has been shipped to Wydin's store in Port Sarim. Now all I have to do is get to it." },
            { "jobbed", 2, 0, 2, false, HIRED .. HIDDEN .. "I have spoken to Luthas, and the crate has been shipped to to Wydin's store in Port Sarim. Now all I have to do is get to it. " .. JOBBED },
            { "both_jobs", 3, 0, 2, false, JOBBED },
            { "found", 2, 0, 0, true, TAKE },
            { "lost", 2, 0, 0, false, LOST },
        }) do
            set(1, c[2], c[3], c[4])
            cheat(c[5] and "give karamja_rum 1" or "clearinv")
            journal("journal." .. c[1], SPOKEN .. c[6])
            cheat("clearinv")
        end
        local SMUGGLED = SPOKEN .. "I have smuggled some rum off Karamja, and retrieved it from the back room of Wydin's shop. "
            .. "I have given the rum to Redbeard Frank. He has told me that the treasure is hidden in the chest in the upstairs room of the Blue Moon Inn in Varrock. "
        local OPENED = "I have opened the chest in the Blue Moon, and found a note inside. I think it will tell me where to dig."
        local NOTE = " The note reads 'Visit the city of the White Knights. In the park, Saradomin points to the X which marks the spot.'"
        set(2, 0, 0, 0)
        journal("journal.key_lost", SMUGGLED .. "I have lost the key that Redbeard Frank gave me. I should see if he has another.")
        cheat("give chest_key 1")
        journal("journal.key", SMUGGLED .. "I have a key that can be used to unlock the chest that hold the treasure.")
        cheat("give piratemessage 1")
        journal("journal.message", SMUGGLED .. OPENED)
        set(3, 0, 0, 0)
        journal("journal.read", SMUGGLED .. OPENED .. NOTE)
        set(4, 0, 0, 0)
        journal("journal.complete", SMUGGLED .. OPENED .. NOTE .. " QUEST COMPLETE!")

        t.finish(0)
    end,
}
