-- Pirate's Treasure as RSProx index 4378 plays it (rev 241.1, world 631):
-- docs/rsprox-analysis/quests/pirates_treasure.md. Bracketed ticks are the recording's.
--   [47..66]   Redbeard Frank, the quest accepted; [74] the journal
--   [90..98]   Seaman Lorris's Pay-fare to Musa Point
--   [120..124] a bottle of rum off Zembo
--   [128..165] ten bananas
--   [177..223] hired by Luthas, the crate filled, paid, hired again
--   [235..243] the customs officer's Pay-fare back
--   [250..266] Gerrant's apron, taken and worn
--   [276..306] Wydin's back door, the job, the bottle out of the banana crate
--   [335..353] the rum to Frank, the key back
--   [355..417] the Varrock tablet, the Blue Moon Inn, Hector's chest and message
--   [419..537] the Falador tablet, the dig, the gardener, the dig again, the casket
-- Every other branch is test/quests/_hunt_branches.lua.

local HELLO_LUTHAS = "npc:Hello I'm Luthas, I run the banana plantation here."
local HIRED = {
    HELLO_LUTHAS,
    "options", "choose:Could you offer me employment on your plantation?",
    "player:Could you offer me employment on your plantation?",
    "npc:Yes, I can sort something out. There's a crate ready to be loaded onto the ship.",
    "npc:You wouldn't believe the demand for bananas from Wydin's shop over in Port Sarim. I think this is the third crate I've shipped him this month..",
    "npc:If you could fill it up with bananas, I'll pay you 30 gold.",
    "end",
}

return {
    id = "hunt",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- The fares and the rum: 90 coins out, Luthas's 30 back in.
        "::give coins 100",
        "::give spade 1",
        "::give poh_tablet_varrockteleport 1",
        "::give poh_tablet_faladorteleport 1",
        -- The recorder's own fighting kit was an adamant scimitar at combat 31.
        "::give rune_scimitar 1",
        "::setlevel attack 40",
        "::setlevel strength 40",
        "::give lobster 2",
        -- [501..503] the recorder does not strike back until he clicks Attack.
        "::setvar varp_option_nodef 1",
    },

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
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function took(name, item, before, want)
            local after = count(item)
            t.check(name, before ~= nil and after ~= nil and after - before == want,
                item .. " " .. tostring(before) .. " -> " .. tostring(after) .. " (want " .. want .. ")")
        end
        local function tile()
            local r, tt = t.world.tile()
            if r == "ok" and type(tt) == "table" then
                return tt, tt.x .. "," .. tt.z .. "," .. tt.level
            end
            return nil, tostring(r)
        end
        local function landing(name, ticks, want, pred)
            t.await({ level = function() local tt = tile() return tt ~= nil and pred(tt) end, note = name }, ticks)
            local tt, text = tile()
            t.check(name, tt ~= nil and pred(tt), text .. " (want " .. want .. ")")
        end
        -- The chat pages of a talk whose npc may be a walk away.
        local function talk(name, npc, pages)
            t.exec(name .. ".talk", t.player.talk_to, npc, 1)
            t.exec(name, t.chat.play, pages)
        end
        -- A chat line that lands with the click's own settle or a few ticks after it.
        local function said(name, line, ticks)
            local r = t.await({ level = function() return (t.msg.expect(line)) == "ok" end, note = name }, ticks or 8)
            t.check(name, r == "ok", line)
        end
        local function menu_opens(name, ticks)
            local r = t.await({ level = function() return t.chat.kind() == "options" end, note = name }, ticks)
            t.check(name, r == "ok", tostring(r) .. ", chat " .. tostring(t.chat.kind()))
        end

        -- [47..66]
        t.ticklog.mark("leg.start")
        t.exec("goto-redbeard", t.player.goto_tile, 3047, 3253, 0)
        talk("redbeard.offer", "redbeard_frank", {
            "npc:Arr, Matey!",
            "options", "choose:I'm in search of treasure.",
            "player:I'm in search of treasure.",
            "npc:Arr, treasure you be after eh? Well I might be able to tell you where to find some... For a price...",
            "player:What sort of price?",
            "npc:Well for example if you can get me a bottle of rum... Not just any rum mind...",
            "npc:I'd like some rum made on Karamja Island. There's no rum like Karamja Rum!",
            "options",
        })
        t.expect("redbeard.not_started_yet", t.quest.expect_stage("not_started"))
        t.exec("redbeard.yes", t.chat.choose, "Yes.")
        t.exec("redbeard.accepted", t.chat.expect_text, "Ok, I will bring you some Karamja Rum.")
        t.expect("quest.stage.fetch_rum", t.quest.expect_stage("fetch_rum"))
        t.expect("redbeard.started_line", t.msg.expect("You've started a new quest: "))
        t.exec("redbeard.farewell", t.chat.play, {
            "player:Ok, I will bring you some Karamja Rum.",
            "npc:Yer a saint, although it'll take a miracle to get it off Karamja.",
            "player:What do you mean?",
            "npc:The Customs office has been clampin' down on the export of spirits. You seem like a resourceful young lad, I'm sure ye'll be able to find a way to slip the stuff past them.",
            "player:Well I'll give it a shot.",
            "npc:Arr, that's the spirit!",
            "end",
        })

        -- [90..98] Pay-fare, no conversation.
        t.ticklog.mark("leg.out")
        t.exec("goto-seaman", t.player.goto_tile, 3028, 3225, 0)
        local coins = count("coins")
        t.exec("seaman.payFare", t.player.talk_to, "seaman_lorris", 3)
        t.expect("seaman.paid", t.msg.expect("You pay the boarding charge of 30 coins."))
        t.expect("seaman.boards", t.msg.expect("You board the ship and sail to Musa Point."))
        landing("seaman.lands", 12, "2956,3146,0", function(tt) return tt.x == 2956 and tt.z == 3146 and tt.level == 0 end)
        took("seaman.fare", "coins", coins, -30)
        t.ticks(4)

        -- [120..125]
        t.ticklog.mark("leg.rum")
        t.exec("goto-zembo", t.player.goto_tile, 2925, 3147, 0)
        coins = count("coins")
        t.exec("zembo.trade", t.shop.open, "zembo", 3, "boozeshop")
        t.exec("zembo.buy", t.shop.buy, "karamja_rum", 1)
        t.expect("zembo.close", t.shop.close())
        t.inv.await("karamja_rum", 1, 10)
        took("zembo.price", "coins", coins, -30)

        -- [128..165] two trees picked bare: five each.
        t.ticklog.mark("leg.bananas")
        t.exec("goto-trees", t.player.goto_tile, 2919, 3157, 0)
        local STAGES = { "bananatreefull", "bananatreefour", "bananatreethree", "bananatreetwo", "bananatreeone" }
        for n, tree in ipairs({ { 2918, 3155 }, { 2921, 3158 } }) do
            for i, stage in ipairs(STAGES) do
                local before = count("banana")
                t.player.click_loc(stage, 1, { at = { tree[1], tree[2], 0 } })
                t.inv.await("banana", before + 1, 10)
                took("tree" .. n .. ".pick" .. i, "banana", before, 1)
            end
        end
        t.exec("tree2.bare", t.player.click_loc, "bananatreeempty", 1, { at = { 2921, 3158, 0 } })
        said("tree2.bare_line", "There are no bananas left on the tree.", 5)

        -- [177..204]
        t.ticklog.mark("leg.crate")
        t.exec("goto-luthas", t.player.goto_tile, 2937, 3151, 0)
        talk("luthas.hire", "luthas", HIRED)
        t.player.walk_to(2938, 3149, 20)
        local crate = t.player.by_symbol("loc", "bananacrate")
        t.exec("crate.rum", t.player.use_on, "karamja_rum", crate)
        t.exec("crate.rum_box", t.chat.play, { "mesbox:You stash the rum in the crate.", "end" })
        t.check("crate.rum_gone", count("karamja_rum") == 0, "karamja_rum " .. tostring(count("karamja_rum")))
        t.exec("crate.search", t.player.click_loc, "bananacrate", 1)
        said("crate.search_line", "There is some rum in here, although with no bananas to cover it. It is a little obvious.", 5)
        t.exec("crate.fill", t.player.click_loc, "bananacrate", 2)
        t.exec("crate.fill_box", t.chat.play, { "mesbox:You pack all your bananas into the crate.", "end" })
        t.check("crate.bananas_gone", count("banana") == 0, "banana " .. tostring(count("banana")))

        -- [207..223] paid with the chat closed, the menu four ticks on; walked away from, hired again.
        t.ticklog.mark("leg.paid")
        coins = count("coins")
        talk("luthas.paid", "luthas", { "player:I've filled a crate with bananas.", "npc:Well done, here's your payment.", "end" })
        t.expect("luthas.paid_line", t.msg.expect("Luthas hands you 30 coins."))
        took("luthas.paid_coins", "coins", coins, 30)
        menu_opens("luthas.paid_menu", 8)
        t.player.walk_to(2938, 3151, 10)
        talk("luthas.hire_again", "luthas", HIRED)

        -- [235..243]
        t.ticklog.mark("leg.back")
        t.exec("goto-customs", t.player.goto_tile, 2953, 3147, 0)
        coins = count("coins")
        t.exec("customs.payFare", t.player.talk_to, "customs_officer", 3)
        t.expect("customs.paid", t.msg.expect("You pay the boarding charge of 30 coins."))
        t.expect("customs.boards", t.msg.expect("You board the ship and sail to Port Sarim."))
        landing("customs.lands", 12, "3029,3217,0", function(tt) return tt.x == 3029 and tt.z == 3217 and tt.level == 0 end)
        took("customs.fare", "coins", coins, -30)
        t.ticks(4)

        -- [250..266]
        t.ticklog.mark("leg.apron")
        t.exec("goto-gerrant", t.player.goto_tile, 3014, 3218, 0)
        t.exec("gerrant.in", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 3014, 3220, 0 }, near = { 3014, 3219 }, far = { 3014, 3222 } })
        t.player.click_obj("piratetreasure_apron") -- another item comes of it, so its own answer is no row
        t.inv.await("white_apron", 1, 15)
        t.check("apron.held", count("white_apron") == 1, "white_apron " .. tostring(count("white_apron")))
        t.expect("apron.line", t.msg.expect("You take an apron. It feels freshly starched and smells of laundry."))
        t.exec("apron.wear", t.player.equip, "white_apron")
        t.exec("gerrant.out", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 3014, 3220, 0 }, near = { 3014, 3221 }, far = { 3014, 3218 } })

        -- [271..286] the door refuses, the job comes with it, and the last click walks the player in.
        t.ticklog.mark("leg.wydin")
        t.exec("wydin.in", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 3017, 3206, 0 }, near = { 3018, 3206 }, far = { 3015, 3206 } })
        local function in_back(tt) return tt.level == 0 and tt.x == 3011 and tt.z == 3204 end
        t.player.walk_to(3012, 3205, 20)
        t.player.click_loc("wydindoor", 1, { at = { 3012, 3204, 0 } })
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "Wydin stops the player" }, 10)
        t.exec("wydin.job", t.chat.play, {
            "npc:Hey, you can't go in there. Only employees of the grocery store can go in.",
            "options", "choose:Well, can I get a job here?",
            "player:Can I get a job here?",
            "npc:Well, you're keen, I'll give you that. Okay, I'll give you a go. Have you got your own white apron?",
            "player:Yes, I have one right here.",
            "npc:Wow - you are well prepared! You're hired. Go through to the back and tidy up for me, please.",
            "end",
        })
        landing("wydin.back_room", 5, "3011,3204,0", in_back)

        -- [288..300]
        t.exec("grocery.search", t.player.click_loc, "grocerycrate", 1)
        said("grocery.line", "There are a lot of bananas in the crate.", 8)
        said("grocery.rum_line", "You find your bottle of rum in amongst the bananas.", 8)
        t.check("grocery.rum", count("karamja_rum") == 1, "karamja_rum " .. tostring(count("karamja_rum")))
        menu_opens("grocery.menu", 8)
        t.exec("grocery.banana", t.chat.play, { "options", "choose:Yes.", "end" })
        t.expect("grocery.banana_line", t.msg.expect("You take a banana."))
        t.check("grocery.banana_held", count("banana") == 1, "banana " .. tostring(count("banana")))
        t.player.walk_to(3011, 3204, 10)
        t.player.click_loc("wydindoor", 1, { at = { 3012, 3204, 0 } })
        landing("wydin.leaves_back_room", 6, "3012,3204,0", function(tt) return tt.level == 0 and tt.x >= 3012 end)
        t.ticks(3)
        t.exec("wydin.out", t.player.pass_door, { closed = "poordoor", open = "poordooropen",
            at = { 3017, 3206, 0 }, near = { 3016, 3206 }, far = { 3018, 3206 } })

        -- [335..353]
        t.ticklog.mark("leg.key")
        t.exec("goto-redbeard-rum", t.player.goto_tile, 3047, 3253, 0)
        talk("redbeard.rum", "redbeard_frank", {
            "npc:Arr, Matey!",
            "npc:Have ye brought some rum for yer ol' mate Frank?",
            "player:Yes, I've got some.",
            "npc:Now a deal's a deal, I'll tell ye about the treasure. I used to serve under a pirate captain called One-Eyed Hector.",
            "npc:Hector were very successful and became very rich. But about a year ago we were boarded by the Customs and Excise Agents.",
        })
        t.expect("redbeard.still_fetch_rum", t.quest.expect_stage("fetch_rum"))
        t.exec("redbeard.hector", t.chat.play, {
            "npc:Hector were killed along with many of the crew, I were one of the few to escape and I escaped with this." })
        t.exec("redbeard.key_box", t.chat.expect_text, "Frank happily takes the rum... and hands you a key.")
        t.expect("quest.stage.received_key", t.quest.expect_stage("received_key"))
        t.check("redbeard.swap", count("karamja_rum") == 0 and count("chest_key") == 1,
            "karamja_rum " .. tostring(count("karamja_rum")) .. ", chest_key " .. tostring(count("chest_key")))
        t.exec("redbeard.key", t.chat.play, {
            "objbox:Frank happily takes the rum... and hands you a key.",
            "npc:This be Hector's key. I believe it opens his chest in his old room in the Blue Moon Inn in Varrock.",
            "npc:With any luck his treasure will be in there.",
            "options", "choose:Ok thanks, I'll go and get it.",
            "player:Ok thanks, I'll go and get it.",
            "end",
        })

        -- [355..417]
        t.ticklog.mark("leg.chest")
        t.exec("varrock.tablet", t.player.inv_op, "poh_tablet_varrockteleport", 1)
        landing("varrock.lands", 8, "3212..3214,3423..3425,0", function(tt)
            return tt.level == 0 and tt.x >= 3212 and tt.x <= 3214 and tt.z >= 3423 and tt.z <= 3425 end)
        local DOOR, OPEN = "fai_varrock_door", "fai_varrock_door_open"
        t.exec("goto-inn", t.player.goto_tile, 3213, 3395, 0)
        t.exec("inn.in", t.player.pass_door, { closed = DOOR, open = OPEN, at = { 3216, 3395, 0 }, near = { 3215, 3395 }, far = { 3217, 3395 } })
        t.player.walk_to(3226, 3394, 20)
        t.player.click_loc("fai_varrock_stairs", 1, { at = { 3227, 3393, 0 } })
        landing("inn.upstairs", 6, "3230,3394,1", function(tt) return tt.level == 1 and tt.x == 3230 and tt.z == 3394 end)
        t.exec("inn.room", t.player.pass_door, { closed = DOOR, open = OPEN, at = { 3222, 3395, 1 }, near = { 3223, 3395 }, far = { 3221, 3395 } })
        t.exec("chest.locked", t.player.click_loc, "piratechest", 1)
        said("chest.locked_line", "The chest is locked.", 6)
        t.exec("chest.unlock", t.player.use_on, "chest_key", t.player.by_symbol("loc", "piratechest"))
        said("chest.unlock_line", "You unlock the chest.", 6)
        t.expect("chest.only_line", t.msg.expect("All that's in the chest is a message..."))
        said("chest.take_line", "You take the message from the chest.", 8)
        t.check("chest.swap", count("chest_key") == 0 and count("piratemessage") == 1,
            "chest_key " .. tostring(count("chest_key")) .. ", piratemessage " .. tostring(count("piratemessage")))
        local function read_message(name)
            t.exec(name, t.player.inv_op, "piratemessage", 1)
            t.ticks(1)
            local a, one = t.ui.text("messagescroll_handwriting:messagescroll5_hw")
            local b, two = t.ui.text("messagescroll_handwriting:messagescroll6_hw")
            t.check(name .. ".rows", a == "ok" and b == "ok"
                and one == "Visit the city of the White Knights. In the park,"
                and two == "Saradomin points to the X which marks the spot.", tostring(one) .. " / " .. tostring(two))
        end
        read_message("message.read")
        t.expect("quest.stage.read_note", t.quest.expect_stage("read_note"))
        t.player.walk_to(3220, 3395, 10)

        -- [419..525]
        t.ticklog.mark("leg.dig")
        t.exec("falador.tablet", t.player.inv_op, "poh_tablet_faladorteleport", 1)
        landing("falador.lands", 8, "2964..2966,3378..3380,0", function(tt)
            return tt.level == 0 and tt.x >= 2963 and tt.x <= 2967 and tt.z >= 3377 and tt.z <= 3381 end)
        t.exec("goto-dig", t.player.goto_tile, 2999, 3383, 0)
        t.exec("dig.equip", t.player.equip, "rune_scimitar")
        t.player.inv_op("spade", 1) -- the fight keeps it from settling: graded by the gardener
        local gr, gardener = t.npc.nearest("pirate_irate_gardener", 4)
        t.check("dig.gardener", gr == "ok", tostring(gr) .. (gr == "ok" and (" at " .. tostring(gardener.x) .. "," .. tostring(gardener.z)
            .. " saying '" .. tostring(gardener.overhead) .. "'") or ""))
        t.expect("dig.not_complete", t.quest.expect_stage("read_note"))
        t.exec("gardener.attack", t.player.attack, "pirate_irate_gardener", 2, 20)
        local _, kill = t.exec("gardener.dead", t.npc.await_dead_engaged, 60, 6, { eat = { item = "lobster", below = 6 } })
        t.check("gardener.margin", count("lobster") == 2, tostring(kill) .. ", lobsters " .. tostring(count("lobster")))
        t.expect("gardener.gone", t.npc.await_gone("pirate_irate_gardener", 10, 20))
        t.player.walk_to(2999, 3383, 10)
        local _, xp = t.skill.snapshot()
        t.exec("dig.second", t.player.inv_op, "spade", 1)
        t.expect("dig.hole_line", t.msg.expect("You dig a hole in the ground..."))
        said("dig.chest_line", "and find a little chest of treasure.", 8)
        t.ticks(2)
        local rows = {}
        for i = 1, 4 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = r == "ok" and text or ("<" .. tostring(r) .. ">")
        end
        local got = table.concat(rows, "|")
        t.check("reward.scroll_rows", got == "2 Quest Points|800 Cooking XP|One-Eyed Hector's Treasure|", got)
        t.quest.expect_complete()
        t.expect("reward.cooking", t.skill.expect_gain("cooking", 800, xp))
        t.check("reward.pirate_casket", count("pirate_casket") == 1, "pirate_casket " .. tostring(count("pirate_casket")))

        -- [530..537]
        t.ticklog.mark("leg.after")
        t.ui.tab("inventory")
        t.ticks(2)
        read_message("message.read_again")
        t.player.walk_to(2999, 3382, 10)
        t.player.walk_to(2999, 3383, 10)
        t.exec("dig.third", t.player.inv_op, "spade", 1)
        said("dig.shame_line", "It seems a shame to dig up these nice flowers for no reason.", 5)
        t.ticks(3)
        local ring, gem = count("gold_ring"), count("emerald")
        coins = count("coins")
        t.exec("casket.open", t.player.inv_op, "pirate_casket", 1)
        said("casket.line", "You open the casket, and find One-Eyed Hector's treasure.", 5)
        took("reward.gold_ring", "gold_ring", ring, 1)
        took("reward.emerald", "emerald", gem, 1)
        took("reward.coins", "coins", coins, 450)
        t.check("casket.gone", count("pirate_casket") == 0, "pirate_casket " .. tostring(count("pirate_casket")))

        t.finish(0)
    end,
}
