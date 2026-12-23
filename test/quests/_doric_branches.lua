-- Doric's Quest, every branch test/quests/doric.lua does not take: the other
-- menu options, accepting without the materials, his anvil and whetstone, the
-- materials mined and brought back, the journal at each stage.
-- The pages are the OSRS wiki's (Transcript:Doric's Quest, Transcript:Doric);
-- the whetstone's second line is RSProx index 3226 [3071] and the finished
-- journal index 4451 [6].

local HELLO = "npc:Hello traveller, what brings you to my humble smithy?"
local OFFER = "npc:My anvils get enough work with my own use. I make pickaxes, and it takes a lot of hard work. If you could get me some more materials, then I could let you use them."
local WHERE = "npc:You'll be able to find all those ores in the rocks just inside the Dwarven Mine. Head east from here and you'll find the entrance in the side of Ice Mountain."
local CLAY = "npc:Clay is what I use more than anything, to make casts."

return {
    id = "doric_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varp_doricquest",
            constants = { complete = 100, not_started = 0, started = 10 },
            row = "quest_doricsquest",
            display = "Doric's Quest",
            points = 1,
        })
        t.ticks(3)

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or 0
        end
        local function door_in(name)
            t.exec(name, t.player.goto_tile, 2946, 3450, 0)
            t.exec(name .. ".door", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
                at = { 2949, 3450, 0 }, near = { 2949, 3450 }, far = { 2950, 3450 } })
        end
        local function door_out(name)
            t.exec(name, t.player.pass_door, { closed = "poordoor", open = "poordooropen",
                at = { 2949, 3450, 0 }, near = { 2950, 3450 }, far = { 2948, 3450 } })
        end
        local function talk(name, pages)
            t.exec(name .. ".talk", t.player.talk_to, "doric")
            t.exec(name, t.chat.play, pages)
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Doric's Quest")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got == table.concat(want, "/"), tostring(r) .. " " .. got)
        end

        door_in("goto-doric")

        -- ------------------------------------------- the options that only talk
        talk("menu.shortstuff", { HELLO, "options", "choose:Mind your own business, shortstuff!",
            "player:Mind your own business, shortstuff!",
            "npc:How nice to meet someone with such pleasant manners. Do come again when you need to shout at someone smaller than you!", "end" })
        local LANDSCAPE = "npc:Hope you like it. I do enjoy the solitude of my little home. If you get time, please say hi to my friends in the Dwarven Mine."
        talk("menu.landscape.mine", { HELLO, "options", "choose:I was just checking out the landscape.",
            "player:I was just checking out the landscape.", LANDSCAPE, "options", "choose:Dwarven Mine?",
            "player:Dwarven Mine?",
            "npc:Yep, the entrance is in the side of Ice Mountain just to the east of here. They're a friendly bunch. Stop in at Nurmof's store and buy one of my pickaxes!", "end" })
        talk("menu.landscape.will_do", { HELLO, "options", "choose:I was just checking out the landscape.",
            "player:I was just checking out the landscape.", LANDSCAPE, "options", "choose:Will do!", "player:Will do!", "end" })
        local function make(name, answer, rest)
            local pages = { HELLO, "options", "choose:What do you make here?", "player:What do you make here?",
                "npc:I make pickaxes. I am the best maker of pickaxes in the whole of Gielinor.",
                "player:Do you have any to sell?", "npc:Sorry, but I've got a running order with Nurmof.",
                "options", "choose:" .. answer, "player:" .. answer }
            for _, p in ipairs(rest) do pages[#pages + 1] = p end
            talk(name, pages)
        end
        make("menu.make.nurmof", "Who's Nurmof?", {
            "npc:Nurmof has a store over in the Dwarven Mine. You can find the entrance on the side of Ice Mountain to the east of here.", "end" })
        make("menu.make.fair", "Ah, fair enough.", { "end" })
        talk("menu.whetstone", { HELLO, "options", "choose:I want to use your whetstone.",
            "player:I wanted to use your whetstone.",
            "npc:The whetstone is for more advanced smithing, but I could let you use it as well as my anvils if you could get me some more materials.",
            "options", "choose:No.", "player:No, hitting rocks is for the boring people, sorry.",
            "npc:That is your choice. Nice to meet you anyway.", "end" })

        -- ------------------------------------------- his whetstone and his anvil
        t.exec("whetstone.before", t.player.click_loc, "devious_whetstone", 1)
        t.exec("whetstone.before.box", t.chat.play, { "mesbox:You should probably ask before using that.", "end" })
        local HEY = "npc:Hey, who said you could use that? My anvils get enough work with my own use. I make pickaxes, and it takes a lot of hard work."
        t.exec("anvil.leave", t.player.click_loc, "dorics_anvil", 1)
        t.exec("anvil.leave.dialogue", t.chat.play, { HEY, "options", "choose:I didn't want to use your anvils anyway.",
            "player:I didn't want to use your anvils anyway.", "npc:That is your choice.", "end" })
        t.expect("anvil.not_started", t.quest.expect_stage("not_started"))
        t.exec("anvil.accept", t.player.click_loc, "dorics_anvil", 1)
        t.exec("anvil.accept.dialogue", t.chat.play, { HEY, "options", "choose:Sorry, would it be OK if I used your anvils?",
            "player:Sorry, would it be OK if I used your anvils?",
            "npc:If you could get me some more materials then I could let you use them.",
            "options", "choose:Yes, I will get you materials.", "player:Yes, I will get you the materials.", CLAY,
            "options", "choose:Where can I find those?", "player:Where can I find those?", WHERE,
            -- Mining 1
            "player:But I'm not a good enough miner to get iron ore.",
            "npc:Oh well, you could practice mining until you can. Can't beat a bit of mining - it's a useful skill. Failing that, you might be able to find a more experienced adventurer to buy the iron ore off.",
            "end" })
        t.expect("anvil.started", t.quest.expect_stage("started"))
        t.check("anvil.pickaxe", count("bronze_pickaxe") == 1, "bronze_pickaxe " .. count("bronze_pickaxe"))

        -- ------------------------------------------- under way, nothing in hand
        t.cheat("::setlevel mining 15", false)
        t.ticks(2)
        local MISSING = { "npc:Have you got my materials yet, traveller?", "player:Sorry, I don't have them all yet.",
            "npc:Not to worry, stick at it. Remember, I need 6 clay, 4 copper ore, and 2 iron ore.", "options" }
        local function missing(name, rest)
            local pages = {}
            for _, p in ipairs(MISSING) do pages[#pages + 1] = p end
            for _, p in ipairs(rest) do pages[#pages + 1] = p end
            talk(name, pages)
        end
        missing("missing.where", { "choose:Where can I find those?", "player:Where can I find those?", WHERE, "end" })
        missing("missing.bye", { "choose:Certainly, I'll be right back!", "player:Certainly, I'll be right back!", "end" })
        journal("journal.started", { "I have spoken to Doric.", "", "I need to collect some items and bring them to Doric.",
            "6 Clay", "4 Copper Ore", "2 Iron Ore" })
        door_out("leave")

        -- ------------------------------------------- the materials, mined with his pickaxe
        -- The Rimmington mine: one-ore rocks, pressed in turn until the count is reached.
        t.exec("goto-mine", t.player.goto_tile, 2980, 3243, 0)
        local function mine(name, ore, stand, rocks, want)
            t.exec(name .. ".walk", t.player.walk_to, stand[1], stand[2], 30)
            local presses = 0
            while count(ore) < want and presses < 60 do
                local rock = rocks[presses % #rocks + 1]
                presses = presses + 1
                t.player.click_loc(rock.sym, 1, { at = { rock.x, rock.z } })
                t.inv.await(ore, count(ore) + 1, 20)
            end
            t.check(name, count(ore) >= want, ore .. " " .. count(ore) .. " (want " .. want .. ") after " .. presses .. " press(es)")
        end
        mine("gather.clay", "clay", { 2986, 3240 }, {
            { sym = "clayrock1", x = 2987, z = 3240 },
            { sym = "clayrock2", x = 2986, z = 3239 },
        }, 6)
        mine("gather.copper", "copper_ore", { 2977, 3246 }, {
            { sym = "copperrock1", x = 2977, z = 3247 },
            { sym = "copperrock2", x = 2977, z = 3245 },
            { sym = "copperrock2", x = 2976, z = 3247 },
        }, 4)
        mine("gather.iron", "iron_ore", { 2982, 3235 }, {
            { sym = "ironrock1", x = 2982, z = 3234 },
            { sym = "ironrock2", x = 2981, z = 3233 },
        }, 2)

        -- ------------------------------------------- brought back
        door_in("goto-doric.return")
        local coins = count("coins")
        talk("return", { "npc:Have you got my materials yet, traveller?", "player:I have everything you need!",
            "npc:Many thanks! Pass them here, please. I can spare you some coins for your trouble, and please use my anvils any time you want.",
            "objbox:You hand the clay, copper, and iron to Doric." })
        t.ticks(2)
        t.quest.expect_complete()
        t.check("return.coins", count("coins") - coins == 180, "coins " .. coins .. " -> " .. count("coins"))

        -- ------------------------------------------- afterwards
        t.ticks(3)
        if t.chat.kind() ~= "none" then t.chat.drain({ stop_at = "none" }) end
        journal("journal.complete", { "I have spoken to Doric.", "", "I have collected some Clay, Copper Ore, and Iron Ore.", "",
            "Doric rewarded me for all my hard work.", "I can now use Doric's Anvils whenever I want.", "QUEST COMPLETE!" })
        talk("after", { "npc:Hello traveller, how is your metalworking coming along?", "player:Not too bad, Doric.",
            "npc:Good, the love of metal is a thing close to my heart.", "end" })
        t.exec("whetstone.after", t.player.click_loc, "devious_whetstone", 1)
        t.exec("whetstone.after.box", t.chat.play, { "mesbox:You don't have anything suitable to use with the whetstone.", "end" })
        t.finish(0)
    end,
}
