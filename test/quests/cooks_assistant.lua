-- Cook's Assistant as it was recorded (docs/rsprox-analysis/quests/cooks_assistant.md):
--   gather  the general store, the egg, the wheat, Mill Lane Mill (RSProx index
--           3164 [1623..1642], [1796..1800], [1961], [3351]) and the dairy cow
--           (index 3162 [11607..11611]).
--   talk    index 4339 [143..178]: the three already in the backpack, "Yes.",
--           the hand-over on the spot, the scroll, the level-up behind it.
-- The branches (no ingredients, one at a time, the other rows, the refusals of
-- the mill and the cow, the journal, the range) are test/quests/_cook_branches.lua.

local MESS = "npc:Oh dear, oh dear, oh dear, I'm in a terrible terrible mess! It's the Duke's birthday today, and I should be making him a lovely big birthday cake."
local HELP = "npc:I've forgotten to buy the ingredients. I'll never get them in time now. He'll sack me! What will I do? I have four children and a goat to look after. Would you help me? Please?"
local NEED = "Oh thank you, thank you. I need milk, an egg and flour. I'd be very grateful if you can get them for me."

local function count(t, item)
    local r, n = t.inv.count(item)
    return r == "ok" and n or nil
end

local function gate(t, name, closed, open, at, near, far)
    t.exec(name, t.player.pass_door, { closed = closed, open = open, at = at, near = near, far = far })
end

-- One ladder of the mill: climbed by its own op, graded on the level read after it.
local function climb(t, name, sym, op, want)
    local cr, cd = t.player.click_loc(sym, op)
    local ar = t.await({
        level = function()
            local r, v = t.world.level()
            return r == "ok" and v == want
        end,
        note = name,
    }, 12)
    t.check(name, ar == "ok", sym .. " op " .. op .. " -> " .. tostring(cr) .. " " .. tostring(cd)
        .. "; level " .. want .. " " .. tostring(ar))
    t.ticks(1)
end

return {
    id = "cooks_assistant",
    fixture = "fresh_lumbridge.ini",
    -- coins: the store's bucket and pot.
    setup = { "::cook", "::clearinv", "::give coins 5" },

    bind = {
        varp = "varp_cookquest",
        constants = { not_started = 0, started = 1, complete = 2 },
        row = "quest_cooksassistant",
        display = "Cook's Assistant",
        points = 1,
    },

    legs = {
        {
            name = "gather",
            run = function(t)
                t.ticks(3)
                t.ticklog.start()
                t.ticklog.mark("leg.gather")
                t.expect("cook.reset", t.quest.expect_stage("not_started"))
                -- The kitchen opens on the halls through doorways with no door.
                t.player.walk_to(3222, 3218, 40)

                -- ------------------------------------------------ bucket and pot
                t.exec("goto-store", t.player.goto_tile, 3217, 3244, 0)
                gate(t, "store.in", "poshdoor", "poshdooropen", { 3214, 3245, 0 }, { 3215, 3245 }, { 3212, 3246 })
                t.exec("store.open", t.shop.open, "generalshopkeeper1", 3, "generalshop1")
                t.exec("store.bucket", t.shop.buy, "bucket_empty", 1)
                t.exec("store.pot", t.shop.buy, "pot_empty", 1)
                local sr, sd = t.shop.close()
                t.check("store.close", sr == "ok", tostring(sr) .. " " .. tostring(sd))
                gate(t, "store.out", "poshdoor", "poshdooropen", { 3214, 3245, 0 }, { 3213, 3245 }, { 3216, 3245 })

                -- ------------------------------------------------ the egg
                t.exec("goto-pen", t.player.goto_tile, 3183, 3286, 0)
                gate(t, "pen.in", "fencegate_l", "openfencegate_l", { 3181, 3289, 0 }, { 3181, 3288 }, { 3180, 3291 })
                t.player.walk_to(3173, 3302, 30)
                t.exec("egg.take", t.player.click_obj, "egg")
                t.inv.await("egg", 1, 10)
                t.check("egg.held", count(t, "egg") == 1, "egg " .. tostring(count(t, "egg")))
                gate(t, "pen.out", "fencegate_l", "openfencegate_l", { 3181, 3289, 0 }, { 3181, 3290 }, { 3181, 3287 })

                -- ------------------------------------------------ the wheat
                gate(t, "field.in", "fencegate_l", "openfencegate_l", { 3163, 3290, 0 }, { 3163, 3289 }, { 3162, 3291 })
                t.exec("wheat.pick", t.player.click_loc, "fai_varrock_wheat_corner", 2, { at = { 3161, 3292 } })
                t.exec("wheat.grain", t.inv.await, "grain", 1, 10)
                t.expect("wheat.line", t.msg.expect("You pick some grain."))
                gate(t, "field.out", "fencegate_l", "openfencegate_l", { 3163, 3290, 0 }, { 3162, 3291 }, { 3163, 3288 })

                -- ------------------------------------------------ the mill
                t.ticklog.mark("leg.mill")
                gate(t, "mill.in", "castledoubledoorl", "opencastledoubledoorl", { 3166, 3302, 0 }, { 3166, 3301 }, { 3166, 3304 })
                climb(t, "mill.up1", "qip_cook_ladder", 1, 1)
                climb(t, "mill.up2", "qip_cook_ladder_middle", 2, 2)
                t.exec("hopper.fill", t.player.click_loc, "hopper1", 1)
                t.expect("hopper.line", t.msg.await("You put the grain in the hopper. You should now pull the lever nearby to operate the hopper.", 10))
                t.check("hopper.grain_gone", count(t, "grain") == 0, "grain " .. tostring(count(t, "grain")))
                t.expect("bin.before", t.var.expect("varbit_mill_flour", 0))
                t.exec("lever.pull", t.player.click_loc, "hopperlevers1", 1)
                t.expect("lever.line", t.msg.await("You operate the hopper. The grain slides down the chute.", 10))
                -- Both words reach the client: 3164 [1961].
                t.expect("lever.mill_flour", t.var.await("varbit_mill_flour", 1, 5))
                t.expect("lever.mill_showflour", t.var.await("varbit_mill_showflour", 1, 5))
                t.ticks(3)
                climb(t, "mill.down1", "qip_cook_ladder_top", 1, 1)
                climb(t, "mill.down2", "qip_cook_ladder_middle", 3, 0)
                -- The multiloc's shell: the server resolves it to this player's rung.
                t.exec("bin.empty", t.player.click_loc, "millbase", 1)
                t.exec("bin.flour", t.inv.await, "pot_flour", 1, 10)
                t.expect("bin.line", t.msg.expect("You fill a pot with the last of the flour in the bin."))
                t.expect("bin.mill_flour", t.var.await("varbit_mill_flour", 0, 5))
                t.expect("bin.mill_showflour", t.var.await("varbit_mill_showflour", 0, 5))
                gate(t, "mill.out", "castledoubledoorl", "opencastledoubledoorl", { 3166, 3302, 0 }, { 3166, 3303 }, { 3166, 3300 })

                -- ------------------------------------------------ the dairy cow
                t.ticklog.mark("leg.cow")
                gate(t, "cows.in", "rustic_fencegate_l", "rustic_openfencegate_l", { 3176, 3315, 0 }, { 3176, 3314 }, { 3175, 3317 })
                t.exec("cow.milk", t.player.click_loc, "fat_cow", 1)
                t.exec("cow.bucket", t.inv.await, "bucket_milk", 1, 10)
                t.expect("cow.line", t.msg.expect("You milk the cow."))
                gate(t, "cows.out", "rustic_fencegate_l", "rustic_openfencegate_l", { 3176, 3315, 0 }, { 3176, 3316 }, { 3176, 3313 })
                t.check("gathered", count(t, "egg") == 1 and count(t, "bucket_milk") == 1 and count(t, "pot_flour") == 1,
                    "egg " .. tostring(count(t, "egg")) .. ", bucket_milk " .. tostring(count(t, "bucket_milk"))
                        .. ", pot_flour " .. tostring(count(t, "pot_flour")))
            end,
        },
        {
            name = "talk",
            run = function(t)
                t.exec("goto-castle", t.player.goto_tile, 3222, 3218, 0)
                t.player.walk_to(3209, 3214, 40)

                -- [143..152] the recorder clicked the Cook again on his second
                -- page: the talk starts over from the greeting.
                t.ticklog.mark("leg.talk")
                t.exec("cook.first", t.player.talk_to, "cook")
                t.check("cook.head", t.chat.expect_head("cook"))
                t.exec("cook.first.pages", t.chat.play, {
                    "npc:What am I to do?", "options", "choose:What's wrong?", "player:What's wrong?",
                })
                t.exec("cook.first.mess", t.chat.expect_text, MESS:sub(5))

                -- [154..161]
                t.exec("cook.talk", t.player.talk_to, "cook")
                t.exec("cook.greeting", t.chat.play, { "npc:What am I to do?", "options" })
                local rr, rows = t.chat.options()
                local got = {}
                for _, row in ipairs(rr == "ok" and rows or {}) do got[#got + 1] = type(row) == "table" and row.text or tostring(row) end
                t.check("cook.menu", table.concat(got, "|") == "What's wrong?|You're a cook, why don't you bake me a cake?|You don't look very happy.|Nice hat!",
                    table.concat(got, "|"))
                t.exec("cook.pages", t.chat.play, {
                    "choose:What's wrong?", "player:What's wrong?", MESS, HELP,
                    "options", "choose:Yes.",
                })
                t.exec("cook.yes_page", t.chat.expect_text, "Yes, I'll help you.")
                t.expect("cook.not_started_yet", t.quest.expect_stage("not_started"))
                t.exec("cook.yes", t.chat.play, { "player:Yes, I'll help you." })
                -- [162] the stage and the line with his page.
                t.exec("cook.need_page", t.chat.expect_text, NEED)
                t.expect("cook.started", t.quest.expect_stage("started"))
                t.expect("cook.started_line", t.msg.expect("You've started a new quest: "))

                -- [163..167]
                t.ticklog.mark("leg.handin")
                t.exec("cook.ready", t.chat.play, {
                    "npc:" .. NEED,
                    "player:I have all of those ingredients on me already!",
                    "npc:That's an odd coincidence... Were you planning on making a cake too?",
                    "player:Not exactly. I just had an odd feeling you might be needing these ingredients. If I see a cook, I presume there's food of some kind! Lucky guess I suppose.",
                    "npc:Well thank you! Hand them over, please.",
                })
                t.exec("cook.box", t.chat.expect_text, "You hand the cook all of the ingredients.")
                t.check("cook.box.nothing_taken", count(t, "egg") == 1 and count(t, "bucket_milk") == 1 and count(t, "pot_flour") == 1,
                    "the three are still held while the box is up")
                -- [168] the box's click takes them, with his page.
                t.exec("cook.box_click", t.chat.play, { "objbox:You hand the cook all of the ingredients." })
                t.exec("cook.saved_page", t.chat.expect_text, "You've brought me everything I need! I am saved! Thank you!")
                t.check("cook.taken", count(t, "egg") == 0 and count(t, "bucket_milk") == 0 and count(t, "pot_flour") == 0,
                    "egg " .. tostring(count(t, "egg")) .. ", bucket_milk " .. tostring(count(t, "bucket_milk"))
                        .. ", pot_flour " .. tostring(count(t, "pot_flour")))
                local _, xp = t.skill.snapshot()
                t.exec("cook.thanks", t.chat.play, {
                    "npc:You've brought me everything I need! I am saved! Thank you!",
                    "player:So do I get to go to the Duke's Party?",
                    "npc:I'm afraid not, only the big cheeses get to dine with the Duke.",
                    "player:Well, maybe one day I'll be important enough to sit on the Duke's table.",
                })
                t.expect("cook.still_started", t.quest.expect_stage("started"))
                -- [173] the last page's click: everything at once.
                t.exec("cook.last", t.chat.play, { "npc:Maybe, but I won't be holding my breath." })
                t.ticks(2)
                local lines = {}
                for i = 1, 4 do
                    local r, text = t.ui.text("questscroll:quest_reward" .. i)
                    lines[i] = r == "ok" and text or ("<" .. tostring(r) .. ">")
                end
                local scroll = table.concat(lines, "|")
                t.check("reward.scroll_rows", scroll == "1 Quest Point|300 Cooking XP||", scroll)
                t.quest.expect_complete()
                t.expect("reward.cooking_xp", t.skill.expect_gain("cooking", 300, xp))
                t.expect("reward.line", t.msg.expect("Congratulations, you've completed a quest: "))
                t.finish(0)
            end,
        },
    },
}
