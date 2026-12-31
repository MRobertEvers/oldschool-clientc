-- Jungle Potion, every branch test/quests/junglepotion.lua does not take: the
-- "What does Bwana mean?" tree, both refusals, the missing requirement, each
-- herb asked for empty-handed, grimy, not picked and wrong, the four other
-- clues, a full pack, the sources before their stage, "No thanks" at the cave,
-- the journal with each cleaned herb, a finished account's villagers and herb
-- sale, and the Tai Bwo Wannai scroll's gate (RSProx index 4443 [335]).
-- Unless a line cites a recording the words are the OSRS wiki's
-- (Transcript:Jungle Potion, its Journal page); docs/rsprox-analysis/quests/jungle_potion.md.
local HI = "npc:Greetings Bwana! I am Trufitus Shakaya of the Tai Bwo Wannai village."
local WELCOME = "npc:Welcome to our humble village."
local BWANA = "npc:It means friend, and friends come in peace. I assume that you come in peace?"
local FAREWELL = { "npc:Very well then, may your journeys bring you much joy.",
    "npc:Maybe you will pass this way again and you then take up my proposal?",
    "npc:But for now, fare thee well.", "end" }
local OFFER = { "npc:I need to make a special brew!", "npc:I can only guide you so far", "npc:In return for this great favour" }
local WARN = "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 20."
local SPOKE = { "I spoke to Trufitus, he needs to commune with the", "gods, he's asked me to help him by collecting herbs." }

local HERBS = {
    { stage = 1, name = "Snake Weed", herb = "snake_weed", ask = "npc:Hello Bwana, do you have the Snake Weed?",
      fresh = "npc:That's not fresh snake weed, did you pick it yourself? Go get me some fresh snake weed and remember to pick it yourself.",
      box = "You give the Snake Weed to Trufitus.",
      clue = { "npc:It grows near vines in an area to the south west where the ground turns soft and the water kisses your feet." },
      need = "npc:I really need that Snake Weed if I am to make this potion.",
      journal = { "", "I picked some fresh Snakeweed for Trufitus.", "", "I need to give the Snake Weed to Trufitus." } },
    { stage = 3, name = "Ardrigal", herb = "ardrigal", ask = "npc:Hello Bwana, have you been able to get the Ardrigal?",
      fresh = "npc:That's not fresh ardrigal, did you pick it yourself? Go get me some fresh ardrigal and remember to pick it yourself.",
      box = "You give the Ardrigal to Trufitus.",
      clue = { "npc:You are looking for Ardrigal. It is related to the palm",
          "npc:To the east you will find a small peninsula" },
      need = "npc:I really need that Ardrigal if I am to make this potion.",
      journal = { "", "I've given Snakeweed to Trufitus.", "", "I picked some fresh Ardrigal for Trufitus.", "",
          "I need to give the Ardrigal to Trufitus." } },
    { stage = 5, name = "Sito Foil", herb = "sito_foil", ask = "npc:Greetings Bwana, have you been successful in getting the Sito Foil?",
      fresh = "npc:That's not fresh sito foil, did you pick it yourself? Go get me some fresh sito foil and remember to pick it yourself.",
      box = "You give the Sito Foil to Trufitus.",
      clue = { "npc:You are looking for Sito Foil, and it grows best where the ground has been blackened by the living flame." },
      need = "npc:I really need that Sito Foil if I am to make this potion.",
      journal = { "", "I've given Snakeweed and Ardrigal to Trufitus.", "", "I picked some fresh Sito Foil for Trufitus.", "",
          "I need to give the Sito Foil to Trufitus." } },
    { stage = 7, name = "Volencia Moss", herb = "volencia_moss", ask = "npc:Greetings Bwana, have you been successful in getting the Volencia Moss?",
      fresh = "npc:That's not fresh volencia moss, did you pick it yourself? Go get me some fresh volencia moss and remember to pick it yourself.",
      box = "You give the Volencia Moss to Trufitus.",
      clue = { "npc:You are looking for Volencia Moss. It clings to rocks for its existence.", "npc:It prefers rocks of high metal content" },
      need = "npc:I really need that Volencia Moss if I am to make this potion.",
      deceive = "npc:Please don't try to deceive me! I really need that Volencia Moss if I am to make this potion.",
      journal = { "", "I've given Snakeweed, Ardrigal and Sito Foil", "to Trufitus.", "", "I picked some fresh Volencia Moss for Trufitus.", "",
          "I need to give the Volencia Moss to Trufitus." } },
    { stage = 9, name = "Rogue's Purse", herb = "rogues_purse", ask = "npc:Greetings Bwana, have you been successful in getting the Rogue's Purse?",
      fresh = "npc:That's not fresh rogue's purse, did you pick it yourself? Go get me some fresh rogue's purse and remember to pick it yourself.",
      box = "You give the Rogue's Pursee to Trufitus.",
      clue = { "npc:You are looking for Rogues Purse.", "npc:It inhabits the darkness of the underground" },
      need = "npc:I really need that Rogues Purse if I am to make this potion.",
      deceive = "npc:Please don't try to deceive me, I really need that Rogue's Purse if I am to make this potion.",
      journal = { "", "I've given Snakeweed, Ardrigal, Sito Foil", "and Volencia Moss to Trufitus.", "",
          "I picked some fresh Rogues Purse for Trufitus.", "", "I need to give the Rogue Purse to Trufitus." } },
}

return {
    id = "junglepotion_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::setlevel herblore 99", "::passive slayer_harpiebugswarm" },
    run = function(t)
        t.quest.bind({ varp = "varp_junglepotion", constants = { not_started = 0, get_snake_weed = 1, complete = 12 },
            display = "Jungle Potion", points = 1 })
        t.ticks(3)
        local function set(cmd) t.cheat(cmd, false) t.ticks(1) end
        local function stage(n) set("::setvar varp_junglepotion " .. n) end
        local function talk(name, ...)
            local pages = {}
            for _, part in ipairs({ ... }) do
                if type(part) == "table" then
                    for _, p in ipairs(part) do pages[#pages + 1] = p end
                else
                    pages[#pages + 1] = part
                end
            end
            t.exec(name .. ".talk", t.player.talk_to, "trufitus", 1)
            t.exec(name, t.chat.play, pages)
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Jungle Potion")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            t.check(name, r == "ok" and table.concat(lines, "/") == table.concat(want, "/"), tostring(r) .. " " .. table.concat(lines, "/"))
        end

        -- The scroll before Tai Bwo Wannai Trio ([335]).
        set("::give teleportscroll_taibwo 1")
        t.exec("scroll.read", t.player.inv_op, "teleportscroll_taibwo", 1)
        t.ticks(4)
        t.expect("scroll.gate", t.msg.expect("You need to complete the Tai Bwo Wannai Trio quest before you can teleport to the jungle."))
        t.exec("scroll.kept", t.inv.expect_has, "teleportscroll_taibwo", 1)

        t.exec("goto-trufitus", t.player.goto_tile, 2809, 3085, 0)
        local ASK = { HI, WELCOME, "choose:What does Bwana mean?", "player:What does Bwana mean?", BWANA }
        talk("bwana.warrior", ASK, "choose:What does a warrior like me know about peace?", "player:What does a warrior like me know about peace?",
            "npc:When you grow weary of violence and seek a more enlightened path, please pay me a visit",
            "npc:as I may have a proposition for you. Now I need to attend to the plight of my people. Please excuse me...", "end")
        local PEACE = { "choose:Yes, of course I do.", "player:Yes, of course I do.",
            "npc:Well, that is good news, as I may have a proposition for you." }
        talk("bwana.busy", ASK, PEACE, "choose:I am sorry, but I am very busy.", "player:I am sorry, but I am very busy.", FAREWELL)
        local PROP = { "choose:A proposition eh? Sounds interesting!", "player:A proposition eh? Sounds interesting!",
            "npc:I hoped you would think so. My people are afraid to stay in the village.",
            "npc:They have returned to the jungle and I need to commune with the gods",
            "npc:to see what fate befalls us. You can help me by collecting some herbs that I need." }
        talk("bwana.notime", ASK, PEACE, PROP, "choose:I am very sorry, but I don't have time for that.",
            "player:I am very sorry, but I don't have any time for that.", FAREWELL)
        local HELP = { "choose:Me? How can I help?", "player:Me? How can I help?" }
        talk("requirement", ASK, PEACE, PROP, HELP, OFFER, "mesbox:You do not meet all of the requirements to start the Jungle Potion quest.", "end")
        t.exec("requirement.stage", t.quest.expect_stage, "not_started")
        set("::complete quest_druidicritual")
        local VILLAGE = { HI, WELCOME, "choose:It's a nice village, where is everyone?", "player:It's a nice village, where is everyone?",
            "npc:My people are afraid to stay in the village.", "npc:You may be able to help with this." }
        talk("village.busy", VILLAGE, "choose:I am sorry, but I am very busy.", "player:I am sorry, but I am very busy.", FAREWELL)
        talk("start.no", VILLAGE, HELP, OFFER, WARN, "choose:No.",
            "player:Hmmm, sounds difficult, I don't know if I am ready for the challenge.",
            "npc:Very well then Bwana, maybe you will return to me invigorated and ready to take up the challenge one day?", "end")
        t.exec("start.no.stage", t.quest.expect_stage, "not_started")

        for i, h in ipairs(HERBS) do
            local n = h.herb
            local ASKED = { h.ask, "choose:Of course!", "player:Of course!" }
            stage(h.stage)
            if h.deceive then
                talk(n .. ".none", ASKED, h.deceive, "end")
            else
                talk(n .. ".none", ASKED, "npc:Please don't try to deceive me.", h.need, "end")
            end
            talk(n .. ".clue", h.ask, "choose:Not yet, sorry, what's the clue again?", "player:Not yet, sorry, what's the clue again?", h.clue, h.need, "end")
            set("::give unidentified_" .. n .. " 1")
            talk(n .. ".grimy", ASKED, "npc:Sorry, Bwana, that herb is so dirty that I can't even tell whether it is fresh. Please clean it first.", "end")
            set("::clearinv")
            set("::give " .. n .. " 1")
            talk(n .. ".notpicked", ASKED, "objbox:" .. h.box, h.fresh, "end")
            local vr, v = t.var.varp("varp_junglepotion")
            t.check(n .. ".notpicked.stage", vr == "ok" and v == h.stage, tostring(vr) .. " " .. tostring(v) .. " (want " .. h.stage .. ")")
            stage(h.stage + 1)
            local rows = { SPOKE[1], SPOKE[2] }
            for _, l in ipairs(h.journal) do rows[#rows + 1] = l end
            journal(n .. ".journal", rows)
            -- Another quest herb used on him.
            local other = HERBS[(i % #HERBS) + 1].herb
            set("::give " .. other .. " 1")
            t.exec(n .. ".wrong.use", t.player.use_on, other, t.player.by_symbol("npc", "trufitus"))
            t.exec(n .. ".wrong", t.chat.play, { "npc:Many thanks Bwana, but I don't need that herb at the moment. Can you please get me the herb I asked for?", "end" })
            set("::clearinv")
        end

        -- A source before its stage, and with a full pack.
        t.exec("goto-soil", t.player.goto_tile, 2791, 3046, 0)
        stage(4)
        t.exec("soil.early", t.player.click_loc, "sito_soil_full", 2, { at = { 2791, 3047 } })
        t.ticks(3)
        t.expect("soil.early.line", t.msg.expect("You find nothing of significance."))
        t.exec("soil.early.none", t.inv.expect_absent, "unidentified_sito_foil")
        stage(5)
        set("::give bronze_dagger 28")
        t.exec("soil.full", t.player.click_loc, "sito_soil_full", 2, { at = { 2791, 3047 } })
        t.ticks(3)
        t.exec("soil.full.text", t.chat.expect_text, "You find a herb, but you have no place to store it in your inventory.")
        t.chat.continue_()
        set("::clearinv")

        t.exec("goto-cave", t.player.goto_tile, 2824, 3120, 0)
        t.exec("cave.no.search", t.player.click_loc, "pothole_cave_entrance", 2, { at = { 2824, 3118 } })
        t.ticks(2)
        t.exec("cave.no", t.chat.play, { "mesbox:You search the rocks... You find an entrance into some caves.",
            "choose:No thanks, I'll give it a miss.", "mesbox:You decide to stay where you are!", "end" })

        -- A finished account: villagers and the herb sale.
        stage(0)
        set("::complete quest_junglepotion")
        t.ticks(2)
        local r, v = t.var.varbit("varbit_chat_rion")
        t.check("complete.villagers", r == "ok" and v == 1, "varbit_chat_rion " .. tostring(r) .. " " .. tostring(v) .. " after ::complete")
        t.exec("goto-trufitus2", t.player.goto_tile, 2809, 3085, 0)
        set("::give ardrigal 1")
        t.exec("sale.use", t.player.use_on, "ardrigal", t.player.by_symbol("npc", "trufitus"))
        t.exec("sale", t.chat.play, { "npc:Many thanks for the herb Bwana. I'll add it to my collection.", "end" })
        local cr, coins = t.inv.count("coins")
        t.check("sale.coins", cr == "ok" and coins >= 1 and coins <= 4, "coins " .. tostring(coins) .. " (want 1..4)")
        t.finish(0)
    end,
}
