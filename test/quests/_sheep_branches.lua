-- Sheep Shearer, everything test/quests/sheep.lua does not take: Fred's other
-- answers, the quest accepted without the wool, shearing by the menu and with
-- the shears in hand, The Thing, the wheel, part deliveries, the journal, and
-- Fred afterwards.
-- Recorded: shearing RSProx index 1603, 1604 and 1605; The Thing 1604; "I'm
-- lost." and "I've seen The Thing!" 3159. The other pages are the OSRS wiki's
-- (Transcript:Sheep Shearer): docs/rsprox-analysis/quests/sheep_shearer.md.

local HELLO = "npc:What are you doing on my land? You're not the one who keeps leaving all my gates open and letting out all my sheep, are you?"
local LAND = "npc:What are you doing on my land?"
local SHEAR = "player:I need to talk to you about shearing these sheep!"
local HOW = "npc:Oh. How are you doing getting those balls of wool?"
local ASK = {
    HELLO, "options", "choose:I'm looking for a quest.", "player:I'm looking for a quest.",
    "npc:You're after a quest, you say? Actually, I could do with a bit of help.",
    "npc:My sheep are getting mighty woolly.", "npc:Yes, that's it. Bring me 20 balls of wool.",
    "player:What do you mean, The Thing?", "npc:Well now, no one has ever seen The Thing.",
    "npc:Some say it's a black hearted shapeshifter", "npc:Well I don't have all day to stand around and gossip.",
    "options",
}
local WHEEL = {
    "npc:The nearest Spinning Wheel can be found on the first floor of Lumbridge Castle.",
    "npc:To get to Lumbridge Castle just follow the road east.",
    "objbox:This icon denotes a Spinning Wheel on the world map.",
    "player:Thank you!", "end",
}
local NOSHEARS = {
    "npc:Well, first things first, you need a pair of shears. I've got some here you can use.",
    "objbox:Fred gives you a set of sharp shears.",
    "npc:You just need to go and use them on the sheep out in my field.",
    "player:Sounds easy!", "npc:That's what they all say!",
    "npc:Some of the sheep don't like it too much... Persistence is the key.",
    "npc:Once you've collected some wool you can spin it into balls.",
}
local HAVESHEARS = {
    "npc:Well, you're half way there already! You have a set of shears in your inventory. Just use those on a Sheep to shear it.",
    "player:That's all I have to do?",
    "npc:Well once you've collected some wool you'll need to spin it into balls.",
}
local SEEN = {
    "player:Fred! Fred! I've seen The Thing!", "npc:You ... you actually saw it?",
    "npc:Run for the hills! ", "player:Fred!",
    "npc:... flee! Oh, woe is me! The shapeshifter is coming! We're all", "player:FRED!",
    "npc:... doomed. What!", "player:It's not a shapeshifter or any other kind of monster!",
    "npc:Well then what is it?", "player:Well ... it's just two Penguins; Penguins disguised as a sheep.",
    "npc:...", "npc:Have you been out in the sun too long?", "end",
}

local function join(...)
    local out = {}
    for _, list in ipairs({ ... }) do
        for _, page in ipairs(list) do out[#out + 1] = page end
    end
    return out
end

return {
    id = "sheep_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv", "::sheep" },

    run = function(t)
        t.quest.bind({
            varp = "varp_sheep",
            constants = { not_started = 0, started = 1, last_wool = 20, complete = 21, questpoints = 1 },
            row = "quest_sheepshearer",
            display = "Sheep Shearer",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or 0
        end
        local function yard_in(name)
            t.exec(name, t.player.goto_tile, 3188, 3280, 0)
            t.exec(name .. ".gate", t.player.pass_door, {
                closed = "qip_sheep_shearer_fencegate_l", open = "qip_sheep_shearer_openfencegate_l",
                at = { 3188, 3279, 0 }, near = { 3188, 3280 }, far = { 3188, 3277 } })
            t.exec(name .. ".door", t.player.pass_door, {
                closed = "qip_sheep_shearer_poordoor", open = "qip_sheep_shearer_poordooropen",
                at = { 3189, 3275, 0 }, near = { 3189, 3276 }, far = { 3189, 3273 } })
        end
        local function talk(name, pages)
            t.exec(name .. ".talk", t.player.talk_to, "fred_the_farmer")
            t.exec(name, t.chat.play, pages)
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Sheep Shearer")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got == table.concat(want, "/"), tostring(r) .. " " .. got)
        end
        local function stage(name, want)
            local r, n = t.quest.stage()
            t.check(name, r == "ok" and tostring(n) == tostring(want), "varp_sheep " .. tostring(n) .. " (want " .. want .. ")")
        end

        -- ------------------------------------------- Fred without the wool
        yard_in("goto-fred")
        talk("menu.lost", { HELLO, "options", "choose:I'm lost.", "player:I'm lost.",
            "npc:How can you be lost? Just follow the road east and south. You'll end up in Lumbridge fairly quickly.", "end" })
        talk("menu.no", join(ASK, { "choose:No.", "player:No, I'll give it a miss.", "npc:Suit yourself.", "end" }))
        t.expect("menu.no.not_started", t.quest.expect_stage("not_started"))
        talk("accept", join(ASK, { "choose:Yes.", "player:Yes, okay. I can do that.",
            "npc:Good! Now one more thing, do you actually know how to shear a sheep?", "player:Err. No, I don't know actually." },
            NOSHEARS, { "npc:Do you know how to spin wool?", "player:I don't know how to spin wool, sorry.",
            "npc:Don't worry, it's quite simple!" }, WHEEL))
        t.expect("accept.started", t.quest.expect_stage("started"))
        t.check("accept.shears", count("shears") == 1, "shears " .. count("shears"))
        journal("journal.started", { "I asked Farmer Fred, near Lumbridge, for a quest. Fred", "said he'd pay me for shearing his sheep for him!", "",
            "I need to collect 20 more balls of wool." })

        local NONE = { LAND, SHEAR, HOW, "player:How many more do I need to give you?",
            "npc:You need to collect 20 more balls of wool.", "player:I haven't got any at the moment.",
            "npc:Ah well at least you haven't been eaten. You know what you're doing, right?", "options" }
        talk("none.think_so", join(NONE, { "choose:Yeah, I think so.", "player:Yeah, I think so.", "npc:You can get to it, then!", "end" }))
        talk("none.spin", join(NONE, { "choose:Remind me how to spin wool.", "player:Remind me how to spin wool." }, WHEEL))
        talk("none.shear", join(NONE, { "choose:How do I shear sheep, again?", "player:How do I shear sheep, again?" }, HAVESHEARS,
            { "npc:Do you know how to spin wool?", "options", "choose:Yes, I know how to spin wool.",
            "player:Yes, I know how to spin wool.", "npc:Great!", "end" }))
        t.cheat("::clearinv", false)
        t.ticks(2)
        talk("none.shear.no_shears", join(NONE, { "choose:How do I shear sheep, again?", "player:How do I shear sheep, again?" }, NOSHEARS,
            { "npc:Do you know how to spin wool?", "options", "choose:I don't know how to spin wool, sorry.",
            "player:I don't know how to spin wool, sorry.", "npc:Don't worry, it's quite simple!" }, WHEEL))
        t.check("none.shear.shears", count("shears") == 1, "shears " .. count("shears"))

        -- ------------------------------------------- the pen
        t.exec("goto-pen", t.player.goto_tile, 3201, 3266, 0)
        t.ticklog.mark("leg.shear")
        for i, sym in ipairs({ "sheepunsheered", "sheepunsheeredg", "sheepunsheered3" }) do
            t.exec("shear." .. i, t.player.talk_to, sym, 1)
            t.exec("shear." .. i .. ".wool", t.inv.await, "wool", i, 25)
            t.expect("shear." .. i .. ".line", t.msg.expect("You get some wool."))
        end
        t.exec("shear.use", t.player.use_on, "shears", t.player.by_symbol("npc", "sheepunsheered3g"))
        t.exec("shear.use.wool", t.inv.await, "wool", 4, 25)
        t.exec("shear.again", t.player.use_on, "shears", t.player.by_symbol("npc", "sheepsheered3g"))
        t.ticks(6)
        t.expect("shear.again.line", t.msg.expect("This sheep has already been shorn."))
        t.check("shear.again.wool", count("wool") == 4, "wool " .. count("wool"))

        -- The Thing.
        t.ticklog.mark("leg.thing")
        t.exec("thing.shear", t.player.talk_to, "sheep_shearer_the_thing", 1)
        t.ticks(12)
        t.expect("thing.line", t.msg.expect("The... whatever it is... manages to get away from you!"))
        t.check("thing.no_wool", count("wool") == 4, "wool " .. count("wool"))

        -- The fleece is back after 50 ticks, and the sheep bleat.
        t.ticklog.mark("leg.regrow")
        t.ticks(60)

        -- ------------------------------------------- the wool, not yet spun
        yard_in("goto-fred.wool")
        local TOPIC = { LAND, "options", "choose:I need to talk to you about shearing these sheep!", SHEAR, HOW }
        talk("wool", join(TOPIC, { "player:How many more do I need to give you?",
            "npc:You need to collect 20 more balls of wool.",
            "player:I've got some wool. I've not managed to make it into a ball though.",
            "npc:Well go find a spinning wheel then. You can find one on the first floor of Lumbridge Castle, just walk east on the road outside my house and you'll find Lumbridge.", "end" }))
        talk("thing.fred", join({ LAND, "options", "choose:Fred! Fred! I've seen The Thing!" }, SEEN))

        -- ------------------------------------------- the castle's wheel
        t.exec("goto-wheel", t.player.goto_tile, 3209, 3213, 1)
        t.ticklog.mark("leg.spin")
        local _, spun_xp = t.skill.snapshot()
        t.player.click_loc("spinningwheel", 2)
        t.exec("spin.make", t.ui.make, "a", 3)
        t.exec("spin.balls", t.inv.await, "ball_of_wool", 3, 30)
        t.ticks(3)
        t.player.use_on("wool", t.player.by_symbol("loc", "spinningwheel"))
        t.exec("spin.use.make", t.ui.make, "a", 1)
        t.exec("spin.use.ball", t.inv.await, "ball_of_wool", 4, 30)
        t.expect("spin.xp", t.skill.expect_gain("crafting", 10, spun_xp))

        -- ------------------------------------------- part deliveries
        yard_in("goto-fred.balls")
        talk("part.four", join(TOPIC, { "player:I have some.", "npc:Give 'em here then.",
            "mesbox:You give Fred 4 balls of wool.", "player:That's all I've got so far.",
            "npc:I need 16 more before I can pay you.", "player:Ok I'll work on it.", "end" }))
        stage("part.four.stage", 5)
        t.check("part.four.taken", count("ball_of_wool") == 0, "ball_of_wool " .. count("ball_of_wool"))
        journal("journal.sixteen", { "I asked Farmer Fred, near Lumbridge, for a quest. Fred", "said he'd pay me for shearing his sheep for him!", "",
            "I need to collect 16 more balls of wool." })
        t.cheat("::give ball_of_wool 1", false)
        t.ticks(2)
        talk("part.one", join(TOPIC, { "player:I have some.", "npc:Give 'em here then.",
            "mesbox:You give Fred 1 ball of wool.", "player:That's all I've got so far.",
            "npc:I need 15 more before I can pay you.", "player:Ok I'll work on it.", "end" }))
        stage("part.one.stage", 6)
        -- Seventeen for the fifteen he still wants: two stay.
        t.cheat("::give ball_of_wool 17", false)
        t.ticks(2)
        local coins = count("coins")
        local _, xp = t.skill.snapshot()
        talk("last", join(TOPIC, { "player:I have some.", "npc:Give 'em here then.",
            "mesbox:You give Fred 15 balls of wool.", "player:That's the last of them.",
            "npc:I guess I'd better pay you then." }))
        t.ticks(2)
        t.quest.expect_complete()
        t.check("last.spare", count("ball_of_wool") == 2, "ball_of_wool " .. count("ball_of_wool"))
        t.check("last.coins", count("coins") - coins == 60, "coins " .. coins .. " -> " .. count("coins"))
        -- Four of the balls were spun by the player: still 150.
        t.expect("last.crafting", t.skill.expect_gain("crafting", 150, xp))

        -- ------------------------------------------- afterwards
        t.ticks(3)
        if t.chat.kind() ~= "none" then t.chat.drain({ stop_at = "none" }) end
        journal("journal.complete", { "I asked Farmer Fred, near Lumbridge, for a quest. Fred", "said he'd pay me for shearing his sheep for him!", "",
            "I brought Farmer Fred 20 balls of wool, and he paid me for", "it!", "", "QUEST COMPLETE!" })
        talk("after.kill", { LAND, "options", "choose:I'm looking for something to kill.", "player:I'm looking for something to kill.",
            "npc:What, on my land? Leave my livestock alone you scoundrel!", "end" })
        talk("after.thing", join({ LAND, "options", "choose:Fred! Fred! I've seen The Thing!" }, SEEN))
        t.finish(0)
    end,
}
