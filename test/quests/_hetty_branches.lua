-- Witch's Potion, every branch test/quests/hetty.lua does not take: "Goodbye.", "No.",
-- the cauldron before its time, Hetty with none and with some of the ingredients (all
-- fourteen mixes), Hetty before and after the drink, and the journal at each stage.
-- No recording takes any of them: the pages are the OSRS wiki's (Transcript:Witch's
-- Potion and its /Journal, Transcript:Hetty, Cauldron (Witch's Potion)).

local HELLO = "npc:What could you want with an old woman like me?"
local TAIL = { "I don't have a rat's tail, ", "I have the rat's tail (ewww), " }
local MEAT = { "I don't have any burnt meat, ", "I have the burnt meat, " }
local ONION = { "I don't have an onion, and ", "I have an onion, and " }
local NEWT = { "I don't have an eye of newt.", "I have the eye of newt, yum!" }

return {
    id = "hetty_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varp_hetty",
            constants = { complete = 3, not_started = 0, objects_given = 2, questpoints = 1, started = 1 },
            row = "quest_witchspotion",
            display = "Witch's Potion",
            points = 1,
        })
        t.ticks(3)

        local function stage(n)
            t.cheat("setvar varp_hetty " .. n)
            t.ticks(2)
        end
        local function talk(name, pages)
            t.exec(name .. ".talk", t.player.talk_to, "hetty", 1)
            t.exec(name, t.chat.play, pages)
        end
        local function cauldron(name)
            t.exec(name .. ".click", t.player.click_loc, "hettycauldron", 1)
            t.exec(name, t.chat.play, { "player:As nice as that looks, I think I'll give it a miss for now.", "end" })
        end
        -- The rows read as one line, their colours dropped by the reader.
        local function journal(name, want)
            local r, j = t.ui.journal_open("Witch's Potion")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            t.check(name, r == "ok" and got == want, tostring(r) .. " " .. got)
        end

        t.exec("goto-hetty", t.player.goto_tile, 2962, 3206, 0)
        t.exec("hetty.enterHouse", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 2964, 3206, 0 }, near = { 2964, 3206 }, far = { 2966, 3206 } })

        cauldron("notStarted.cauldron")
        talk("notStarted.goodbye", { HELLO, "options", "choose:I've heard that you are a witch.",
            "player:I've heard that you are a witch.",
            "npc:Yes it does seem to be getting fairly common knowledge.",
            "npc:I fear I may get a visit from the witch hunters of Falador before long.",
            "options", "choose:Goodbye.", "player:Goodbye.", "end" })
        talk("notStarted.no", { HELLO, "options", "choose:I am in search of a quest.",
            "player:I am in search of a quest.",
            "npc:Hmmm... Maybe I can think of something for you.",
            "npc:Would you like to become more proficient in the dark arts?",
            "options", "choose:No.", "player:No, I have my principles and honour.",
            "npc:Suit yourself, but you're missing out.", "end" })
        t.expect("notStarted.stage", t.quest.expect_stage("not_started"))

        stage(1)
        cauldron("started.cauldron")
        talk("started.none", { "player:I've been looking for those ingredients.", "npc:So what have you found so far?",
            "player:I'm afraid I don't have any of them yet.",
            "npc:Well I can't make the potion without them! Remember... You need an eye of newt, a rat's tail, an onion, and a piece of burnt meat. Off you go dear!",
            "end" })
        local STARTED = "I spoke to Hetty in her house at Rimmington. Hetty told me she could increase my magic power if I can bring her certain ingredients for a potion. Hetty needs me to bring her the following: "
        journal("journal.started_none", STARTED
            .. "An onion, I could find one at Fred the Farmers farm. A rat's tail, I could get one from a small rat. "
            .. "A piece of burnt meat, I could thoroughly cook a piece of raw beef. "
            .. "An eye of newt, maybe the Magic shop in Port Sarim would sell me this?")
        for mask = 1, 14 do
            local bit = function(n) return math.floor(mask / n) % 2 + 1 end
            t.cheat("clearinv")
            if bit(1) == 2 then t.cheat("give rats_tail 1") end
            if bit(2) == 2 then t.cheat("give burnt_meat 1") end
            if bit(4) == 2 then t.cheat("give onion 1") end
            if bit(8) == 2 then t.cheat("give eye_of_newt 1") end
            t.ticks(2)
            talk("started.some" .. mask, { "player:I've been looking for those ingredients.",
                "npc:So what have you found so far?",
                "player:" .. TAIL[bit(1)] .. MEAT[bit(2)] .. ONION[bit(4)] .. NEWT[bit(8)],
                "npc:Great, but I'll need the other ingredients as well.", "end" })
        end
        t.expect("started.stage", t.quest.expect_stage("started"))
        t.cheat("give rats_tail 1") -- mask 14 left the other three
        t.ticks(2)
        journal("journal.started_all", STARTED
            .. "I have an onion with me. I have a rat's tail with me. I have a piece of burnt meat with me. "
            .. "I have an eye of newt with me. I should take these ingredients to Hetty.")
        t.cheat("clearinv")

        stage(2)
        talk("given.hetty", { "npc:Well are you going to drink the potion or not?", "player:Yes, I will.", "end" })
        local GIVEN = "I brought her an onion, a rat's tail, a piece of burnt meat and an eye of newt which she used to make a potion. "
        journal("journal.given", GIVEN .. "I should drink from the cauldron and improve my magic!")

        stage(3)
        talk("complete.hetty", { "npc:How's your magic coming along?",
            "player:I'm practicing and slowly getting better.", "npc:Good, good.", "end" })
        cauldron("complete.cauldron")
        journal("journal.complete", GIVEN .. "I drank from the cauldron and my magic power increased! QUEST COMPLETE!")

        t.finish(0)
    end,
}
