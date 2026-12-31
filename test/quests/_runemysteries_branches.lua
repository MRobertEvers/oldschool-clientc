-- Rune Mysteries, every branch test/quests/runemysteries.lua does not take: the
-- refusals, the lost talisman, package and notes, a talk left half way, Sedridor's
-- story and his three topics, Aubury's other rows, the tablet's Grand Exchange row and
-- the journal at each stage. Stages are set here (::setvar). No recording takes the
-- quest's own branches: their pages are the OSRS wiki's (Transcript:Rune_Mysteries and
-- its /Journal, Transcript:Archmage_Sedridor).

local OK_HERE = "Okay, here you are."
local MINE = "Can you teleport me to the Rune Essence Mine?"
local OTHERS = "Who else knows the teleport to the Rune Essence Mine?"
local TOWER = "Could you tell me about the old Wizards' Tower?"
local STUDY = "npc:Hmm... Doesn't seem to be anything too special."

return {
    id = "_runemysteries_branches",
    fixture = "fresh_lumbridge.ini",
    max_frames = 240000,
    setup = { "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varp_runemysteries",
            constants = { not_started = 0, started = 1, given_talisman = 2, received_package = 3,
                given_package = 4, received_notes = 5, complete = 6 },
            row = "quest_runemysteries", display = "Rune Mysteries", points = 1,
        })
        t.ticks(3)

        local BITS = { "talisman", "talisman_give", "backstory", "package", "knowname", "notes", "notes_given" }
        -- A stage with the first `n` of the quest's bits on, then the named exceptions.
        local function set(stage, on, items)
            t.cheat("clearinv")
            t.cheat("setvar varp_runemysteries " .. stage)
            local want = {}
            for _, b in ipairs(on or {}) do want[b] = 1 end
            for _, b in ipairs(BITS) do t.cheat("setvar varbit_runemysteries_" .. b .. " " .. (want[b] or 0)) end
            for _, i in ipairs(items or {}) do t.cheat("give " .. i .. " 1") end
            t.ticks(2)
        end
        local who
        local function talk(name, pages)
            t.exec(name .. ".talk", t.player.talk_to, who, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function bit(name, b, want) t.expect(name, t.var.expect("varbit_runemysteries_" .. b, want)) end
        local function held(name, item, want)
            local _, n = t.inv.count(item)
            t.check(name, n == want, item .. " " .. tostring(n) .. " (want " .. want .. ")")
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Rune Mysteries")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            t.check(name, r == "ok" and got == want, tostring(r) .. " " .. got)
        end

        local TOLD = "I spoke to Duke Horacio in Lumbridge Castle. He told me that he'd found a Strange Talisman in the Castle which might be of use to the Order of Wizards at the Wizards' Tower. He asked me to take it there and give it to a wizard called Sedridor."
        local WHERE = " I can find the Wizards' Tower south west of Lumbridge, across the bridge from Draynor Village."
        local GAVE = " I delivered the Strange Talisman to Sedridor in the Wizards' Tower. He believed it might be key to discovering a Teleportation Incantation to the lost Rune Essence Mine. He asked me to help confirm this by delivering a Package to Aubury, an expert on Runecrafting."

        -- ------------------------------------------------------------ Duke Horacio
        who = "duke_of_lumbridge"
        t.exec("goto-duke", t.player.goto_tile, 3209, 3222, 1)
        set(0)
        talk("duke.no", { "npc:Greetings. Welcome to my castle.", "options", "choose:Have you any quests for me?",
            "player:Have you any quests for me?", "npc:Well, I wouldn't describe it as a quest", "player:What is it?",
            "npc:We were recently sorting", "objbox:The Duke shows you a talisman.", "npc:The Order of Wizards",
            "npc:Would you be willing to take it to them for me?", "options", "choose:No.", "player:Not right now.",
            "npc:As you wish. Hopefully I can find someone else to help.", "end" })
        t.expect("duke.no.stage", t.quest.expect_stage("not_started"))
        -- Left before the hand-over.
        set(1)
        local AGAIN = "What did you want me to do again?"
        talk("duke.unhanded", { "npc:Greetings.", "options", "choose:" .. AGAIN, "player:" .. AGAIN,
            "npc:Thank you very much. You'll find the Wizards' Tower", "objbox:The Duke hands you the talisman.", "end" })
        held("duke.unhanded.talisman", "air_talisman", 1)
        bit("duke.unhanded.bit", "talisman", 1)
        talk("duke.has", { "npc:Greetings.", "options", "choose:" .. AGAIN, "player:" .. AGAIN,
            "npc:Take that talisman I gave you to Sedridor at the Wizards' Tower. You'll find it south west of here, across the bridge from Draynor Village.",
            "player:Okay, will do.", "end" })
        journal("journal.started", TOLD .. WHERE)
        set(1, { "talisman" })
        journal("journal.started_lost", TOLD .. WHERE .. " If I lose the Strange Talisman, I'll need to ask Duke Horacio for another.")
        talk("duke.lost", { "npc:Greetings.", "options", "choose:" .. AGAIN, "player:" .. AGAIN,
            "npc:Did you take that talisman to Sedridor?", "player:No, I lost it.",
            "npc:Ah, well that explains things. One of my servants found it outside, and it seemed too much of a coincidence that another would suddenly show up.",
            "npc:Here, take it to the Wizards' Tower, south west of here. Please try not to lose it this time.",
            "objbox:The Duke hands you the talisman.", "end" })
        held("duke.lost.talisman", "air_talisman", 1)
        set(3, { "talisman", "talisman_give", "backstory", "package", "knowname" })
        talk("duke.later", { "npc:Greetings.", "options", "choose:Have you any quests for me?", "player:Have you any quests for me?",
            "npc:The only job I had was the delivery of that talisman, so I'm afraid not.", "end" })

        -- ------------------------------------------------------------ Sedridor
        who = "head_wizard"
        t.exec("goto-sedridor", t.player.goto_tile, 3104, 9571, 0)
        set(0)
        talk("sedridor.0", { "npc:Welcome adventurer, to the world renowned Wizards' Tower, home to the Order of Wizards. How may I help you?",
            "player:I'm just looking around.", "npc:Well, take care adventurer. You stand on the ruins of the old destroyed", "end" })
        local GREET = { "npc:Welcome adventurer", "player:Are you Sedridor?", "npc:Sedridor? What is it you want with him?",
            "player:The Duke of Lumbridge sent me", "npc:Did he now?", "options" }
        local function greet(...)
            local out = {}
            for _, p in ipairs(GREET) do out[#out + 1] = p end
            for _, p in ipairs({ ... }) do out[#out + 1] = p end
            return out
        end
        set(1, { "talisman" })
        talk("sedridor.without", greet("choose:" .. OK_HERE, "player:" .. OK_HERE, "npc:...", "player:...", "npc:Well?",
            "player:I don't seem to have it with me.",
            "npc:Hmm? You are a very odd person. Come back again when you have it.", "end"))
        t.expect("sedridor.without.stage", t.quest.expect_stage("started"))
        bit("sedridor.without.bit", "talisman_give", 1)
        talk("sedridor.still_without", { "npc:Welcome back, adventurer. Do you have that talisman now?", "player:Not yet.",
            "npc:Well come back when you have it.", "end" })
        t.cheat("give air_talisman 1")
        t.ticks(2)
        talk("sedridor.back", { "npc:Welcome back, adventurer. Do you have that talisman now?", "player:Here you go.",
            "objbox:You hand the talisman to Sedridor.", STUDY, "objbox:Sedridor murmurs", "npc:How interesting..." })
        t.expect("sedridor.back.stage", t.quest.expect_stage("given_talisman"))
        journal("journal.talisman", TOLD .. " I delivered the Strange Talisman to Sedridor in the basement of the Wizards' Tower. I should see what he can tell me about it.")
        -- Left during the study: it starts over. His story, then "No, I'm busy."
        talk("sedridor.story", { "player:So is that talisman of any use to you?", STUDY, "objbox:Sedridor murmurs",
            "npc:How interesting...", "player:Puzzle?", "npc:Indeed!", "player:First tower?", "npc:Ah, my apologies, adventurer.",
            "options", "choose:Go ahead.", "player:Go ahead.", "npc:As you are likely aware", "npc:These runes are crafted",
            "npc:The process of imbuing runes", "npc:The rediscovery of runecrafting", "player:If it was the first tower",
            "npc:It was burnt down by traitorous members", "npc:When the tower burnt down", "player:The essence mine you mentioned",
            "npc:Precisely.", "npc:Since the incantation was lost", "npc:There are seemingly those", "player:I'm starting to see",
            "npc:I do! All magic leaves traces", "npc:It would have been taken", "player:So what happens now?",
            "npc:It is critical I share this discovery", "npc:Would you be willing to visit him for me?", "options",
            "choose:No, I'm busy.", "player:No, I'm busy.",
            "npc:As you wish adventurer. I will continue to study this talisman you have brought me.", "end" })
        t.expect("sedridor.story.stage", t.quest.expect_stage("given_talisman"))
        t.expect("sedridor.story.bit", t.var.expect("varbit_tower_burning_sara_story", 1))
        talk("sedridor.agreed_later", { "player:So is that talisman of any use to you?", "npc:Would you be willing to visit him for me?",
            "options", "choose:Yes, certainly.", "player:Yes, certainly.", "npc:He runs a rune shop in the south east of Varrock." })
        t.expect("sedridor.agreed_later.stage", t.quest.expect_stage("received_package"))
        -- Doubting him twice: he says the name there, so the farewell is one line.
        set(1, { "talisman" }, { "air_talisman" })
        talk("sedridor.doubt", greet("choose:No, I'll only give it to Sedridor.", "player:No, I'll only give it to Sedridor.",
            "npc:Well good news, for I am Sedridor!", "options", "choose:No, I don't think you are Sedridor.",
            "player:No, I don't think you are Sedridor.", "npc:Hmm... Well, I admire your caution adventurer.",
            "npc:Your name is... ", "player:You're right! How did you know that?", "npc:Well I am the Archmage you know!",
            "npc:So now that I have proved myself to you", "player:" .. OK_HERE, "objbox:You hand the talisman to Sedridor.", STUDY))
        bit("sedridor.doubt.knowname", "knowname", 1)
        t.expect("sedridor.doubt.stage", t.quest.expect_stage("given_talisman"))
        set(1, { "talisman" }, { "air_talisman" })
        talk("sedridor.doubt_once", greet("choose:No, I'll only give it to Sedridor.", "player:No, I'll only give it to Sedridor.",
            "npc:Well good news", "options", "choose:" .. OK_HERE, "player:" .. OK_HERE, "objbox:You hand the talisman to Sedridor."))
        bit("sedridor.doubt_once.knowname", "knowname", 0)
        -- The package.
        local AGREED = { "talisman", "talisman_give", "backstory", "knowname" }
        set(3, AGREED)
        local MINE_AT = " I delivered the Strange Talisman to Sedridor in the basement of the Wizards' Tower. He believes it might be key to discovering a Teleportation Incantation to the lost Rune Essence Mine. He asked me to help confirm this by delivering a Package to Aubury, an expert on Runecrafting. I can find him in his Rune Shop in south east Varrock."
        journal("journal.package_lost", TOLD .. MINE_AT .. " If I lose the Package, I'll need to ask Sedridor for another.")
        talk("sedridor.unhanded", { "npc:Hello again, adventurer. Please, take this package of research notes to Aubury in Varrock. He runs a rune shop in the south east of the city.",
            "objbox:Sedridor hands you a package.", "npc:Best of luck, ", "end" })
        held("sedridor.unhanded.package", "research_package", 1)
        journal("journal.package", TOLD .. MINE_AT)
        talk("sedridor.not_yet", { "npc:Hello again, adventurer. Did you take that package to Aubury?", "player:Not yet.",
            "npc:He runs a rune shop in the south east of Varrock. Please deliver it to him soon.", "end" })
        t.cheat("clearinv")
        t.ticks(2)
        talk("sedridor.lost", { "npc:Hello again, adventurer. Did you take that package to Aubury?", "player:I lost it. Could I have another?",
            "npc:Well it's a good job I have copies of everything.", "objbox:Sedridor hands you a package.", "npc:Best of luck, ", "end" })
        held("sedridor.lost.package", "research_package", 1)
        -- The notes.
        local NOTES = { "talisman", "talisman_give", "backstory", "package", "knowname", "notes" }
        set(5, NOTES)
        talk("sedridor.no_notes", { "npc:How goes your quest?", "player:Yes, I have. He gave me some notes to give to you.",
            "npc:Wonderful! Let's have a look then.", "player:Err, you're not going to believe this...", "npc:What?",
            "player:I don't have them.", "npc:Right... You're rather careless aren't you. I suggest you go and speak to Aubury once more. With luck he will have made copies.", "end" })
        local AT_SHOP = " I delivered the Package to Aubury at his Rune Shop in south east Varrock."
        local CONFIRMED = " He confirmed Sedridor's suspicions and asked me to take some Research Notes back to him."
        journal("journal.notes_lost", TOLD .. GAVE .. AT_SHOP .. CONFIRMED
            .. " I can find Sedridor in the basement of the Wizards' Tower. If I lose the Research Notes, I'll need to ask Aubury for some more.")
        set(5, NOTES, { "research_notes" })
        journal("journal.notes", TOLD .. GAVE .. AT_SHOP .. CONFIRMED .. " I can find Sedridor in the basement of the Wizards' Tower.")
        talk("sedridor.notes_left", { "npc:How goes your quest?", "player:Yes, I have.", "npc:Wonderful!", "objbox:You hand the notes to Sedridor." })
        journal("journal.notes_given", TOLD .. GAVE .. " I delivered the Package to Aubury in Varrock. He confirmed Sedridor's suspicions and asked me to take some Research Notes back to him, which I did. I should see what Sedridor has learnt from them.")
        talk("sedridor.notes_resumed", { "npc:Alright, let's see what Aubury has for us...", "npc:Yes, this is it!" })
        set(4, AGREED)
        journal("journal.given_package", TOLD .. GAVE .. AT_SHOP .. " I should see what he can tell me about the Teleportation Incantation.")
        -- After the quest.
        set(6)
        journal("journal.complete", TOLD .. GAVE .. " I delivered the Package to Aubury in Varrock. He confirmed Sedridor's suspicions and asked me to take some Research Notes back to him. I did so, and Sedridor used them to discover the Teleportation Incantation to the lost Rune Essence Mine. As a thank you for my help, he granted me permission to use the Rune Essence Mine whenever I please. QUEST COMPLETE!")
        talk("after.looking", { "player:Hello there.", "npc:Hello again, ", "options", "choose:Nothing thanks, I'm just looking around.",
            "player:Nothing thanks, I'm just looking around.", "npc:Well, take care. You stand on the ruins", "end" })
        talk("after.topics", { "player:Hello there.", "npc:Hello again, ", "options", "choose:" .. OTHERS, "player:" .. OTHERS,
            "npc:Apart from myself, there's also Aubury in Varrock, Wizard Cromperty in East Ardougne, Brimstail in the Tree Gnome Stronghold and Wizard Distentor in Yanille's Wizards' Guild.",
            "options", "choose:" .. TOWER, "player:" .. TOWER, "npc:Of course. The first Wizards' Tower", "npc:For years, the tower was a hub",
            "npc:Alas, that openness", "npc:They failed", "npc:The tower was soon rebuilt", "npc:That's why I spend my time down here",
            "npc:Of course, one secret", "options", "choose:Thanks for the information.", "player:Thanks for the information.", "npc:My pleasure.", "end" })
        t.cheat("setvar varbit_tower_burning_zam_story 1")
        t.ticks(1)
        talk("after.hearsay", { "player:Hello there.", "npc:Hello again, ", "options", "choose:" .. TOWER, "player:" .. TOWER,
            "npc:Of course.", "npc:For years", "npc:Alas", "npc:They failed", "npc:The tower was soon", "npc:That's why", "npc:Of course, one secret",
            "player:I've heard a different take on how the tower burnt down. Something about a ritual gone wrong?",
            "npc:Nothing more than Zamorakian hearsay!", "player:Fair enough.", "options", "choose:" .. MINE, "player:" .. MINE })
        t.ticks(8)
        local _, at = t.world.tile()
        t.check("after.mine", at.x >= 2880 and at.x < 2944 and at.z >= 4800 and at.z < 4864, at.x .. "," .. at.z)

        -- ------------------------------------------------------------ Aubury
        who = "aubury"
        t.exec("goto-aubury", t.player.goto_tile, 3253, 3401, 0)
        local BUY = "npc:Do you want to buy some runes?"
        local BYE = "npc:Well, if you find someone who does want runes, please send them my way."
        set(0)
        talk("aubury.no", { BUY, "options", "choose:Oh, it's a rune shop. No thank you, then.",
            "player:Oh, it's a rune shop. No thank you, then.", BYE, "end" })
        set(3, AGREED)
        talk("aubury.without", { BUY, "options", "choose:I've been sent here with a package for you.",
            "player:I've been sent here with a package for you.", "npc:A package? From who?",
            "player:From Sedridor at the Wizards' Tower.", "npc:From Sedridor?",
            "player:Uh... yeah... about that... I kind of don't have it with me...",
            "npc:What kind of person says they have a delivery for me, but not with them? Honestly.",
            "npc:Come back when you have it.", "end" })
        t.expect("aubury.without.stage", t.quest.expect_stage("received_package"))
        set(4, AGREED)
        talk("aubury.useful_no", { BUY, "options", "choose:No thank you.", "player:No thank you.", BYE, "end" })
        talk("aubury.useful", { BUY, "options", "choose:Anything useful in that package I gave you?",
            "player:Anything useful in that package I gave you?", "npc:Well, let's have a look...",
            "objbox:Aubury goes through the package of research notes.", "npc:This... this is incredible.", "npc:My gratitude",
            "player:You mean the incantation?", "npc:Well when we combine", "npc:No, no, I'm getting ahead of myself." })
        t.expect("aubury.useful.stage", t.quest.expect_stage("received_notes"))
        talk("aubury.unhanded", { "npc:Here, take these notes back to Sedridor.", "player:Okay.",
            "objbox:Aubury hands you some research notes.", "npc:Before you leave, why not have a cup of tea?",
            "options", "choose:No, thank you.", "player:No, thank you.", "end" })
        held("aubury.unhanded.notes", "research_notes", 1)
        talk("aubury.working", { "npc:Hello. Did you take those notes back to Sedridor?", "player:I'm still working on it.",
            "npc:Don't take too long. He'll be eager to see if this is indeed the breakthrough we were hoping for.",
            "npc:Now, did you want to buy some runes?", "options", "choose:No thank you.", "player:No thank you.", BYE, "end" })
        t.cheat("clearinv")
        t.ticks(2)
        talk("aubury.lost", { "npc:Hello. Did you take those notes back to Sedridor?", "player:Sorry, but I lost them.",
            "npc:Well, luckily I have duplicates.", "objbox:Aubury hands you some research notes.", "end" })
        held("aubury.lost.notes", "research_notes", 1)
        set(6)
        talk("aubury.cape", { BUY, "options", "choose:Can you tell me about your cape?", "npc:Certainly! Skillcapes",
            "npc:The Cape of Runecrafting has been upgraded", "options", "choose:No thank you.", "player:No thank you.", BYE, "end" })

        -- ------------------------------------------------------------ the tablet's third op
        t.cheat("give poh_tablet_varrockteleport 1")
        t.ticks(2)
        t.player.inv_op("poh_tablet_varrockteleport", 3)
        t.expect("tablet.ge_refused", t.msg.expect("You must complete the medium, hard or elite tier of the Varrock achievement diary to use that option."))
        held("tablet.kept", "poh_tablet_varrockteleport", 1)
        t.cheat("setvar varbit_varrock_medium_reward 1")
        t.ticks(1)
        t.exec("tablet.ge", t.player.inv_op, "poh_tablet_varrockteleport", 3)
        t.ticks(8)
        _, at = t.world.tile()
        t.check("tablet.ge_landed", at.x >= 3162 and at.x <= 3164 and at.z >= 3477 and at.z <= 3479, at.x .. "," .. at.z)

        t.finish(0)
    end,
}
