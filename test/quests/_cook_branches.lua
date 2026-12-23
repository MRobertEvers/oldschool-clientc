-- Cook's Assistant, every branch test/quests/cooks_assistant.lua does not take:
-- the other opening rows, "No.", accepting with nothing, the directions, the
-- ingredients handed over one at a time, the journal at each stage, his range
-- before and after, the talk afterwards; the mill's refusals and its counts,
-- Millie Miller, and a Milk with no bucket.
-- Mill, Millie and cow: RSProx index 3164 and 3162. The Cook's pages here are
-- the OSRS wiki's (Transcript:Cook's Assistant, Transcript:Cook (Lumbridge));
-- the finished journal is index 4132 [32].

local HI = "npc:What am I to do?"
local WRONG = "player:What's wrong?"
local MESS = "npc:Oh dear, oh dear, oh dear, I'm in a terrible terrible mess! It's the Duke's birthday today, and I should be making him a lovely big birthday cake."
local HELP = "npc:I've forgotten to buy the ingredients. I'll never get them in time now. He'll sack me! What will I do? I have four children and a goat to look after. Would you help me? Please?"
local NO = "player:No, I don't feel like it. Maybe later."
local BEASTS = "npc:Fine. I always knew you Adventurer types were callous beasts. Go on your merry way!"
local WHERE = "player:So where do I find these ingredients then?"
local HOWS = "npc:How are you getting on with finding the ingredients?"
local DUKE = "The Duke will throw me into the streets!"

return {
    id = "cook_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::cook", "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varp_cookquest",
            constants = { not_started = 0, started = 1, complete = 2 },
            row = "quest_cooksassistant",
            display = "Cook's Assistant",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or 0
        end
        local function give(item, n)
            local before = count(item)
            t.cheat("::give " .. item .. " " .. (n or 1), false)
            t.inv.await(item, before + (n or 1), 10)
        end
        local function join(a, b)
            local out = {}
            for _, p in ipairs(a) do out[#out + 1] = p end
            for _, p in ipairs(b) do out[#out + 1] = p end
            return out
        end
        local function talk(name, pages, npc)
            t.exec(name .. ".talk", t.player.talk_to, npc or "cook")
            t.exec(name, t.chat.play, pages)
        end
        local function journal(name, want)
            local r, j = t.ui.journal_open("Cook's Assistant")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            t.check(name, r == "ok" and got == table.concat(want, "/"), tostring(r) .. " " .. got)
        end
        -- The line behind a click: the click's own settle may have eaten it already.
        local function line(name, text)
            t.await({ level = function() return t.msg.expect(text) == "ok" end, note = name }, 10)
            t.expect(name, t.msg.expect(text))
        end
        local function var(name, sym, want)
            t.expect(name, t.var.await(sym, want, 5))
        end

        t.player.walk_to(3209, 3214, 20)

        -- ------------------------------------------- his range, before
        t.exec("range.before", t.player.click_loc, "cooksquestrange", 1)
        t.exec("range.before.page", t.chat.play, { "npc:Hey, who said you could use that?", "end" })

        -- ------------------------------------------- the other rows, refused each time
        local refuse = { WRONG, MESS, HELP, "options", "choose:No.", NO, BEASTS, "end" }
        talk("open.cake", join({ HI, "options", "choose:You're a cook, why don't you bake me a cake?",
            "player:You're a cook, why don't you bake me a cake?", "npc:*sniff* Don't talk to me about cakes..." }, refuse))
        local GLOOM = "npc:No, I'm not. The world is caving in around me - I am overcome by dark feelings of impending doom."
        talk("open.unhappy", join({ HI, "options", "choose:You don't look very happy.",
            "player:You don't look very happy.", GLOOM, "options", "choose:What's wrong?" }, refuse))
        talk("open.day_off", join({ HI, "options", "choose:You don't look very happy.",
            "player:You don't look very happy.", GLOOM, "options", "choose:I'd take the rest of the day off if I were you.",
            "player:I'd take the rest of the day off if I were you.",
            "npc:No, that's the worst thing I could do. I'd get in terrible trouble.",
            "player:Well maybe you need to take a holiday...",
            "npc:That would be nice, but the Duke doesn't allow holidays for core staff.",
            "player:Hmm, why not run away to the sea and start a new life as a Pirate?",
            "npc:My wife gets sea sick, and I have an irrational fear of eyepatches. I don't see it working myself.",
            "player:I'm afraid I've run out of ideas.",
            "npc:I know I'm doomed." }, refuse))
        talk("open.hat", join({ HI, "options", "choose:Nice hat!", "player:Nice hat!",
            "npc:Err thank you. It's a pretty ordinary cooks hat really.",
            "player:Still, suits you. The trousers are pretty special too.",
            "npc:Its all standard cook's issue uniform...",
            "player:The whole hat, apron, stripey trousers ensemble - it works. It make you looks like a real cook.",
            "npc:I am a real cook! I haven't got time to be chatting about Culinary Fashion. I am in desperate need of help!" }, refuse))
        t.expect("open.refused", t.quest.expect_stage("not_started"))

        -- ------------------------------------------- accepted with nothing: the directions
        talk("accept", { HI, "options", "choose:What's wrong?", WRONG, MESS, HELP, "options", "choose:Yes.",
            "player:Yes, I'll help you.", "npc:Oh thank you, thank you.", WHERE,
            "options", "choose:Where do I find some flour?",
            "npc:There is a Mill fairly close, go North and then West.",
            "npc:Talk to Millie, she'll help, she's a lovely girl and a fine Miller. Make sure you take a pot with you for the flour though, there should be one on the table in here.",
            "options", "choose:How about milk?",
            "npc:There is a cattle field on the other side of the river, just across the road from the Groats' Farm.",
            "npc:Talk to Gillie Groats, she looks after the Dairy cows",
            "npc:You'll need an empty bucket for the milk itself. The general store just north of the castle will sell you one for a couple of coins.",
            "options", "choose:And eggs? Where are they found?",
            "npc:I normally get my eggs from the Groats' farm, on the other side of the river.",
            "npc:But any chicken should lay eggs.",
            "options", "choose:I've got all the information I need. Thanks.",
            "player:I've got all the information I need. Thanks.", "end" })
        t.expect("accept.started", t.quest.expect_stage("started"))

        -- ------------------------------------------- nothing yet
        local function owed(list) return "mesbox:You still need to get: " .. list end
        talk("none", { HOWS, "player:I haven't got any of them yet, I'm still looking.",
            "npc:Please get the ingredients quickly - I'm running out of time! " .. DUKE,
            owed("A bucket of milk A pot of flour An egg"), "options", "choose:I'll get right on it.", "end" })
        give("pot_empty")
        give("bucket_empty")
        talk("none.remind", { HOWS, "player:I haven't got any of them yet, I'm still looking.",
            "npc:Please get the ingredients quickly - I'm running out of time! " .. DUKE,
            owed("A bucket of milk A pot of flour An egg"), "options", "choose:Can you remind me how to find these things again?",
            WHERE, "options", "choose:Where do I find some flour?", "npc:There is a Mill fairly close",
            "npc:Talk to Millie, she'll help, she's a lovely girl and a fine Miller. Make sure you take a pot with you for the flour though, you've got one on you already.",
            "options", "choose:How about milk?", "npc:There is a cattle field", "npc:Talk to Gillie Groats",
            "npc:You'll need an empty bucket for the milk itself. I do see you've got a bucket with you already luckily!",
            "options", "choose:I've got all the information I need. Thanks.", "player:I've got all the information I need. Thanks.", "end" })

        -- ------------------------------------------- the journal under way
        local HEAD = { "It's the Duke of Lumbridge's birthday and I have to help his", "Cook make him a birthday cake. To do this I need to bring", "him the following ingredients:" }
        local function body(rows)
            local r, j = t.ui.journal_open("Cook's Assistant")
            local text = table.concat((r == "ok" and j and j.lines) or {}, " ")
            if r == "ok" then t.ui.journal_close() end
            for _, row in ipairs(rows) do
                if not text:find(row, 1, true) then return false, tostring(r) .. " lacks '" .. row .. "': " .. text end
            end
            return true, text
        end
        local INTRO = table.concat(HEAD, " ")
        local ok, text = body({ INTRO, "I need to find a bucket of milk. There's a cattle field east of Lumbridge, I should make sure I take an empty bucket with me.",
            "I need to find a pot of flour. There's a mill found north-west of Lumbridge, I should take an empty pot with me.",
            "I need to find an egg. The cook normally gets his eggs from the Groats' farm, found just to the west of the cattle field." })
        t.check("journal.none", ok, text)

        -- ------------------------------------------- one at a time
        give("egg")
        ok, text = body({ INTRO, "I need to find a bucket of milk.", "I need to find a pot of flour.", "I have found an egg to give to the cook." })
        t.check("journal.egg_held", ok, text)
        talk("part.egg", { HOWS, "player:Here's a fresh egg.",
            "npc:Thanks for the ingredients you have got so far. Please get the rest quickly - I'm running out of time! " .. DUKE,
            owed("A bucket of milk A pot of flour"), "options", "choose:I'll get right on it.", "end" })
        t.check("part.egg.taken", count("egg") == 0, "egg " .. count("egg"))
        ok, text = body({ "I need to find a bucket of milk.", "I need to find a pot of flour.", "I have given the cook an egg." })
        t.check("journal.egg_given", ok, text)
        -- A second egg is not wanted.
        give("egg")
        give("bucket_milk")
        talk("part.milk", { HOWS, "player:Here's a bucket of milk.", "npc:Thanks for the ingredients you have got so far.",
            owed("A pot of flour"), "options", "choose:I'll get right on it.", "end" })
        t.check("part.milk.taken", count("bucket_milk") == 0 and count("egg") == 1,
            "bucket_milk " .. count("bucket_milk") .. ", egg " .. count("egg"))
        t.expect("part.still_started", t.quest.expect_stage("started"))
        give("pot_flour")
        t.exec("last.talk", t.player.talk_to, "cook")
        t.exec("last", t.chat.play, { HOWS, "player:Here's a pot of flour.",
            "npc:You've brought me everything I need! I am saved! Thank you!",
            "player:So do I get to go to the Duke's Party?",
            "npc:I'm afraid not, only the big cheeses get to dine with the Duke.",
            "player:Well, maybe one day I'll be important enough to sit on the Duke's table.",
            "npc:Maybe, but I won't be holding my breath." })
        t.ticks(2)
        t.quest.expect_complete()
        t.ticks(3)
        if t.chat.kind() ~= "none" then t.chat.drain({ stop_at = "none" }) end

        -- ------------------------------------------- afterwards
        journal("journal.complete", {
            "It was the Duke of Lumbridge's birthday, but his cook had",
            "forgotten to buy the ingredients he needed to make him a",
            "cake. I brought the cook an egg, some flour and some milk and",
            "the cook made a delicious looking cake with them.",
            "",
            "As a reward he now lets me use his high quality range which",
            "lets me burn things less whenever I wish to cook there.",
            "",
            "QUEST COMPLETE!",
        })
        talk("after.dying", { "npc:How is the adventuring going, my friend?", "options", "choose:I keep on dying.",
            "player:I keep on dying.", "npc:Ah well, at least you keep coming back to life!", "end" })
        talk("after.range", { "npc:How is the adventuring going, my friend?", "options", "choose:Can I use your range?",
            "player:Can I use your range?", "npc:Go ahead - it's a very good range.", "npc:Its called the Cook-o-matic 100.",
            "player:Will it mean my food will burn less often?", "npc:Well, that's what the salesman told us anyway...", "player:Thanks?", "end" })
        give("raw_shrimp")
        t.exec("range.after", t.player.use_on, "raw_shrimp", t.player.by_symbol("loc", "cooksquestrange"))
        local cooked = t.await({ level = function() return count("raw_shrimp") == 0 end, note = "the shrimp on his range" }, 12)
        t.check("range.after.cooked", cooked == "ok", "raw_shrimp " .. count("raw_shrimp"))

        -- ------------------------------------------- the mill: Millie, the refusals, the counts
        t.cheat("::clearinv", false)
        t.ticks(2)
        t.exec("goto-mill", t.player.goto_tile, 3166, 3299, 0)
        t.exec("mill.in", t.player.pass_door, { closed = "castledoubledoorl", open = "opencastledoubledoorl",
            at = { 3166, 3302, 0 }, near = { 3166, 3301 }, far = { 3166, 3304 } })
        local MILLIE = "npc:Hello Adventurer. Welcome to Mill Lane Mill. Can I help you?"
        local MILLING = { "player:How do I mill flour?", "npc:Making flour is pretty easy.", "npc:from our field! There always seems to be plenty of wheat there.",
            "player:Then I bring my wheat here?", "npc:Yes, or one of the other mills in Gielinor.", "npc:Then you need to start the grinding process by pulling the hopper lever.",
            "player:So where does the flour go then?", "npc:The flour appears in this room here", "npc:And that's it!", "player:Great! Thanks for your help.", "end" }
        talk("millie.who", join({ MILLIE, "options", "choose:Who are you?", "player:Who are you?",
            "npc:I'm Miss Millicent Miller the Miller of Mill Lane Mill.", "player:It's a good business to be in. People will always need flour." }, MILLING), "millie_the_miller")
        talk("millie.place", join({ MILLIE, "options", "choose:What is this place?", "player:What is this place?",
            "npc:This is Mill Lane Mill. Millers of the finest flour in Gielinor", "npc:We take grain from the field nearby and mill into flour." }, MILLING), "millie_the_miller")
        talk("millie.how", join({ MILLIE, "options", "choose:How do I mill flour?" }, MILLING), "millie_the_miller")
        talk("millie.fine", { MILLIE, "options", "choose:I'm fine, thanks.", "player:I'm fine, thanks.", "end" }, "millie_the_miller")

        t.exec("bin.empty", t.player.click_loc, "millbase", 1)
        line("bin.empty.line", "The flour bin is already empty. You need to place wheat in the hopper upstairs first.")
        give("pot_empty", 3)
        t.exec("bin.empty.pot", t.player.use_on, "pot_empty", t.player.by_symbol("loc", "millbase"))
        line("bin.empty.pot.line", "The flour bin is empty.")

        local function climb(name, sym, op, want)
            t.player.click_loc(sym, op)
            local r = t.await({ level = function()
                local lr, lv = t.world.level()
                return lr == "ok" and lv == want
            end, note = name }, 12)
            t.check(name, r == "ok", sym .. " op " .. op .. " to level " .. want .. ": " .. tostring(r))
            t.ticks(1)
        end
        climb("mill.up1", "qip_cook_ladder", 1, 1)
        -- [1221..1228] "Climb" on the middle floor asks which way.
        t.exec("mill.ask", t.player.click_loc, "qip_cook_ladder_middle", 1)
        local tr, title = t.chat.options_title()
        t.check("mill.ask.title", tr == "ok" and title == "Climb up or down the ladder?", tostring(tr) .. " " .. tostring(title))
        t.exec("mill.ask.up", t.chat.choose, "Climb Up.")
        t.ticks(3)
        local _, floor = t.world.level()
        t.check("mill.up2", floor == 2, "level " .. tostring(floor))
        t.exec("hopper.nothing", t.player.click_loc, "hopper1", 1)
        t.exec("hopper.nothing.box", t.chat.play, { "objbox:You haven't got anything to fill the hopper with.", "end" })
        t.exec("lever.empty", t.player.click_loc, "hopperlevers1", 1)
        line("lever.empty.line", "You operate the empty hopper. Nothing interesting happens.")
        t.ticks(4)
        give("grain", 3)
        t.exec("hopper.fill", t.player.click_loc, "hopper1", 1)
        line("hopper.fill.line", "You put the grain in the hopper. You should now pull the lever nearby to operate the hopper.")
        t.exec("hopper.again", t.player.click_loc, "hopper1", 1)
        line("hopper.again.line", "There is already grain in the hopper.")
        t.check("hopper.one_taken", count("grain") == 2, "grain " .. count("grain"))
        t.exec("lever.one", t.player.click_loc, "hopperlevers1", 1)
        var("lever.one.flour", "varbit_mill_flour", 1)
        t.ticks(4)
        t.exec("hopper.use", t.player.use_on, "grain", t.player.by_symbol("loc", "hopper1"))
        t.inv.await("grain", 1, 10)
        t.ticks(3)
        t.exec("lever.two", t.player.click_loc, "hopperlevers1", 1)
        var("lever.two.flour", "varbit_mill_flour", 2)
        t.ticks(4)
        -- A full bin holds 30 (the wiki); its two lines are unverified. The count is
        -- set to 29 and back by cheat, the pulls are real.
        t.cheat("::setvar varbit_mill_flour 29", false)
        t.exec("hopper.thirtieth", t.player.use_on, "grain", t.player.by_symbol("loc", "hopper1"))
        t.ticks(4)
        t.exec("lever.thirtieth", t.player.click_loc, "hopperlevers1", 1)
        line("lever.thirtieth.line", "The flour bin downstairs is now full.")
        var("lever.thirtieth.flour", "varbit_mill_flour", 30)
        t.ticks(4)
        give("grain")
        t.exec("hopper.full_bin", t.player.click_loc, "hopper1", 1)
        t.ticks(4)
        t.exec("lever.full_bin", t.player.click_loc, "hopperlevers1", 1)
        line("lever.full_bin.line", "The flour bin downstairs is full, I should empty it first.")
        var("lever.full_bin.flour", "varbit_mill_flour", 30)
        t.ticks(4)
        t.cheat("::setvar varbit_mill_flour 2", false)
        t.ticks(2)
        climb("mill.down1", "qip_cook_ladder_top", 1, 1)
        climb("mill.down2", "qip_cook_ladder_middle", 3, 0)
        t.exec("bin.take", t.player.click_loc, "millbase", 1)
        line("bin.take.line", "You fill a pot with flour from the bin.")
        var("bin.take.count", "varbit_mill_flour", 1)
        t.exec("bin.take_last", t.player.use_on, "pot_empty", t.player.by_symbol("loc", "millbase"))
        line("bin.take_last.line", "You fill a pot with the last of the flour in the bin.")
        var("bin.take_last.count", "varbit_mill_flour", 0)
        var("bin.take_last.look", "varbit_mill_showflour", 0)
        t.check("bin.pots", count("pot_flour") == 2 and count("pot_empty") == 1,
            "pot_flour " .. count("pot_flour") .. ", pot_empty " .. count("pot_empty"))

        -- ------------------------------------------- the dairy cow with no bucket
        t.exec("mill.out", t.player.pass_door, { closed = "castledoubledoorl", open = "opencastledoubledoorl",
            at = { 3166, 3302, 0 }, near = { 3166, 3303 }, far = { 3166, 3300 } })
        -- Nobody near the cow west of the river (index 4523 [4268]).
        t.exec("west.in", t.player.pass_door, { closed = "rustic_fencegate_l", open = "rustic_openfencegate_l",
            at = { 3176, 3315, 0 }, near = { 3176, 3314 }, far = { 3175, 3317 } })
        t.exec("west.cow", t.player.click_loc, "fat_cow", 1)
        line("west.cow.line", "You'll need an empty bucket to collect the milk.")
        t.exec("west.out", t.player.pass_door, { closed = "rustic_fencegate_l", open = "rustic_openfencegate_l",
            at = { 3176, 3315, 0 }, near = { 3176, 3316 }, far = { 3176, 3313 } })
        t.exec("goto-gillie", t.player.goto_tile, 3251, 3266, 0)
        t.exec("cows.in", t.player.cross_gate, { loc = "fencegate_l", open = "openfencegate_l",
            at = { 3253, 3266, 0 }, near = { 3252, 3266 }, far = { 3254, 3267 } })
        t.exec("cow.gillie", t.player.click_loc, "fat_cow_fawest", 1, { at = { 3253, 3271 } })
        t.exec("cow.gillie.pages", t.chat.play, {
            "npc:Tee hee! You've never milked a cow before, have you?",
            "player:Erm... No. How could you tell?",
            "npc:Because you're spilling milk all over the floor. What a waste! You need something to hold the milk.",
            "player:Ah yes, I really should have guessed that one, shouldn't I?",
            "npc:You're from the city, aren't you... Try it again with an empty bucket.",
            "player:Right, I'll do that.", "end" })
        give("bucket_empty", 2)
        t.exec("cow.milk", t.player.click_loc, "fat_cow_fawest", 1, { at = { 3253, 3271 } })
        line("cow.milk.line", "You milk the cow.")
        t.ticks(4)
        -- One bucket a click.
        t.check("cow.one", count("bucket_milk") == 1 and count("bucket_empty") == 1,
            "bucket_milk " .. count("bucket_milk") .. ", bucket_empty " .. count("bucket_empty"))
        t.finish(0)
    end,
}
