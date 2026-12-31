-- Elemental Workshop I, the branches test/quests/elemental_workshop.lua does not take: the bookcase
-- with one find lost or no room, the start's combat warning, the wall without its key, from a leaf's
-- own tile and from inside, the crates again, the controls in the wrong order and with the wheel
-- running, the furnace and the workbench without what they need, two bars at once, the rock without
-- a pickaxe, the shield before the quest, and the journal at every step.
-- No recording takes most of them: the lines are the OSRS wiki's or LostCity's, marked so in
-- docs/rsprox-analysis/quests/elemental_workshop_i.md.

return {
    id = "elemental_workshop_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

    run = function(t)
        t.quest.bind({
            varp = "varbit_elementalworkshop",
            constants = { not_started = 0, started = 1, complete = 2 },
            row = "quest_elementalworkshop1",
            display = "Elemental Workshop I",
            points = 1,
        })
        t.ticks(3)

        local BATTERED, SLASHED, KEY = "elemental_workshop_shield_book", "elemental_workshop_shield_book_slashed",
            "elemental_workshop_key"
        local BOWL, FULL, ORE, BAR = "elemental_workshop_lava_bowl", "elemental_workshop_lava_bowl_full",
            "elemental_workshop_ore", "elemental_workshop_bar"
        local ROCK, ELEMENTAL = "elem1_qip_earth_elemental_rock_version_rock", "elem1_qip_earth_elemental_rock_version"

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function held(name, item, n)
            for _ = 1, 8 do
                if count(item) == n then break end
                t.ticks(1)
            end
            t.check(name, count(item) == n, item .. " " .. tostring(count(item)) .. " (want " .. n .. ")")
        end
        local function pack(...)
            t.cheat("clearinv")
            for _, item in ipairs({ ... }) do t.cheat("give " .. item) end
            t.ticks(2)
        end
        local function set(...)
            for _, v in ipairs({ ... }) do t.cheat("setvar varbit_elemental_workshop_" .. v) end
            t.ticks(2)
        end
        local function flag(name, varbit, value)
            t.exec(name, t.var.await_server, "varbit_elemental_workshop_" .. varbit, value, 10)
        end
        local function line(name, text)
            t.await({ level = function() return t.msg.expect(text) == "ok" end, note = text }, 12)
            t.expect(name, t.msg.expect(text))
        end
        local function click(name, loc) t.exec(name, t.player.click_loc, loc, 1) end
        local function press(name, loc, text)
            click(name, loc)
            line(name .. ".line", text)
        end
        local function use(name, item, loc, text)
            t.exec(name, t.player.use_on, item, t.player.by_symbol("loc", loc))
            if text then line(name .. ".line", text) end
        end
        local function page(name, ...)
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = name }, 12)
            t.exec(name, t.chat.play, { ..., "end" })
        end
        local function go(name, x, z)
            t.exec(name, t.player.goto_tile, x, z, 0)
        end
        -- The rows read as one line, their colours dropped.
        local function journal(name, want)
            local r, j = t.ui.journal_open("Elemental Workshop I")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, " "):gsub("<[^>]*>", ""):gsub("%s+", " ")
            t.check(name, r == "ok" and got == want, tostring(r) .. " " .. got)
        end

        -- The shield before the quest is done.
        pack("elemental_shield")
        t.player.inv_op("elemental_shield", 2)
        line("shield.early", "You need to complete Elemental Workshop I to wield this.")
        held("shield.early.held", "elemental_shield", 1)

        -- The bookcase, the start and the knife.
        go("goto-bookcase", 2715, 3481)
        pack("bucket_empty 28")
        click("bookcase.full", "elemental_workshop_bookcase")
        page("bookcase.full.box", "objbox:You search the bookcase and find a battered book. However, you don't have enough room to take it.")
        pack("bronze_dagger", "spade")
        click("bookcase", "elemental_workshop_bookcase")
        page("bookcase.box", "objbox:You search the bookcase and find a battered book. You take it.")
        press("bookcase.twice", "elemental_workshop_bookcase", "You search the bookcase but find nothing of interest.")
        t.exec("read", t.player.inv_op, BATTERED, 1)
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "the warning" }, 10)
        t.exec("read.warning", t.chat.play, {
            "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 15.",
            "options", "choose:Yes." })
        t.expect("quest.stage.started", t.quest.expect_stage("started"))
        t.ui.await_open("book", 5)
        t.exec("read.pages", t.ui.read_book, 10)
        local FOUND = "I have found a battered book in a house in Seers' Village. It tells of magic ore and a workshop created to fashion it. "
        local WHERE = "Where is this workshop and how do I get in?"
        journal("journal.book", FOUND .. WHERE)
        t.player.use_item_on_item("spade", BATTERED)
        t.ticks(2)
        held("knife.spade", BATTERED, 1)
        t.exec("knife.dagger", t.player.use_item_on_item, "bronze_dagger", BATTERED)
        line("knife.dagger.line", "You make a small cut in the spine of the book.")
        held("knife.dagger.key", KEY, 1)
        local CUT = FOUND .. "Cutting open the spine of the book with a blade, I found a key hidden under the leather binding. "
        journal("journal.key", CUT .. WHERE)

        pack(BATTERED, SLASHED)
        click("bookcase.keyLost", "elemental_workshop_bookcase")
        page("bookcase.keyLost.box", "objbox:You search the bookcase and find a battered key. You take it.")
        held("bookcase.keyLost.key", KEY, 1)
        held("bookcase.keyLost.uncut", BATTERED, 0)
        pack(KEY)
        click("bookcase.bookLost", "elemental_workshop_bookcase")
        page("bookcase.bookLost.box", "objbox:You search the bookcase and find a slashed book. You take it.")
        held("bookcase.bookLost.book", SLASHED, 1)
        t.exec("slashed.read", t.player.inv_op, SLASHED, 1)
        t.ui.await_open("book", 5)
        t.exec("slashed.pages", t.ui.read_book, 10)

        pack("knife", BATTERED, "bucket_empty 26")
        set("key 0")
        t.exec("knife.full", t.player.use_item_on_item, "knife", BATTERED)
        line("knife.full.line", "You drop the key on the floor as you have no space in your backpack.")
        held("knife.full.key", KEY, 0)
        t.check("knife.full.floor", t.world.obj_near(KEY, 2) == "ok", "the key on the floor")

        -- The wall.
        pack("spade")
        go("goto-wall", 2709, 3495)
        press("wall.noKey", "elemental_workshop_oddwall_l", "You see a small hole in the wall but no way to open it.")
        use("wall.spade", "spade", "elemental_workshop_oddwall_l", "You can't unlock the door with that.")
        local function at(name, x, z)
            t.ticks(4)
            local r, p = t.world.tile()
            t.check(name, r == "ok" and p.x == x and p.z == z, tostring(r) .. " " .. tostring(p and p.x) .. "," .. tostring(p and p.z))
        end
        pack(KEY)
        t.player.use_on(KEY, t.player.by_symbol("loc", "elemental_workshop_oddwall_r"))
        at("wall.key.otherLeaf", 2710, 3496)
        line("wall.key.line", "You use the battered key to open the doors.")
        journal("journal.wall", CUT .. "I have found a secret door in the Seers' Village smithy. " .. WHERE)
        pack()
        t.player.click_loc("elemental_workshop_oddwall_r", 1)
        at("wall.fromInside", 2710, 3495)

        -- The stairs: the page once, and back up.
        go("goto-stairs", 2709, 3498)
        t.exec("stairs", t.player.climb, { loc = "elemental_workshop_spiralstairstop", op = 1,
            op_name = "Climb-down", at = { 2710, 3497, 0 }, dest = { 2716, 9888, 0 } })
        page("stairs.page", "player:Now to explore this area thoroughly, to find what forgotten secrets it contains.")
        t.exec("stairs.up", t.player.climb, { loc = "elemental_workshop_spiralstairs", op = 1,
            op_name = "Climb-up", at = { 2714, 9887, 0 }, dest = { 2709, 3497, 0 } })
        t.exec("stairs.again", t.player.climb, { loc = "elemental_workshop_spiralstairstop", op = 1,
            op_name = "Climb-down", at = { 2710, 3497, 0 }, dest = { 2716, 9888, 0 } })
        t.check("stairs.again.noPage", t.chat.kind() == "none", tostring(t.chat.kind()))
        local INSIDE = CUT .. "I have found a secret door in the Seers' Village smithy. " .. WHERE .. " "
        local LOTS = "There is obviously lots to do here."
        journal("journal.stairs", INSIDE .. LOTS)

        -- The crates.
        go("goto-box1", 2717, 9893)
        pack("bucket_empty 28")
        press("box1.full", "elemental_workshop_box_1", "You don't have enough inventory space.")
        flag("box1.full.var", "leather", 0)
        go("goto-box4", 2723, 9894)
        pack(FULL)
        press("box4.owned", "elemental_workshop_box_4", "It's empty.")
        go("goto-box2", 2700, 9888)
        pack("needle")
        press("box2.owned", "elemental_workshop_box_2", "It's empty.")

        -- The water: west first holds the east control; a second pull stops the wheel.
        pack()
        go("goto-west", 2713, 9907)
        press("west", "elemental_workshop_valve_2", "You turn the handle.")
        flag("west.var", "gate1", 1)
        go("goto-east", 2726, 9907)
        press("east.held", "elemental_workshop_valve_1", "You turn the handle.")
        t.ticks(5)
        flag("east.held.var", "gate2", 0)
        go("goto-west2", 2713, 9907)
        press("west.back", "elemental_workshop_valve_2", "You turn the handle.")
        flag("west.back.var", "gate1", 0)
        set("gate1 1", "gate2 1", "bellows 1")
        go("goto-lever", 2722, 9905)
        press("lever.on", "elemental_workshop_water_lever", "You hear the sound of a water wheel starting up.")
        flag("lever.on.var", "switch", 1)
        set("bellows_switch 1")
        go("goto-east2", 2726, 9907)
        press("east.locked", "elemental_workshop_valve_1", "Now that the water wheel is running, the valve seems locked off.")
        go("goto-lever2", 2722, 9905)
        press("lever.off", "elemental_workshop_water_lever", "You hear the sound of a water wheel coming to a standstill.")
        flag("lever.off.var", "switch", 0)
        flag("lever.off.bellows", "bellows_switch", 0)

        -- The air.
        go("goto-air", 2733, 9887)
        press("air.noWheel", "elemental_workshop_air_lever", "Nothing happens; the lever resets itself.")
        set("switch 1")
        press("air.on", "elemental_workshop_air_lever", "The bellows pump air down the pipe.")
        t.ticks(3)
        press("air.off", "elemental_workshop_air_lever", "The bellows stop pumping air.")
        flag("air.off.var", "bellows_switch", 0)
        set("bellows 0")
        pack("needle", "thread")
        go("goto-bellows", 2733, 9886)
        t.cheat("setlevel crafting 19")
        press("bellows.level", "elemental_workshop_bellows_multiloc", "You need a Crafting level of 20 to fix this.")
        t.cheat("setlevel crafting 20")
        press("bellows.materials", "elemental_workshop_bellows_multiloc", "You need a piece of leather, some thread and a needle to fix this.")
        flag("bellows.var", "bellows", 0)

        -- The fire.
        pack("tinderbox", FULL, ORE, "coal 4")
        go("goto-furnace", 2724, 9875)
        use("furnace.tinderbox", "tinderbox", "elemental_workshop_furnace", "The tinderbox cannot make a spark large enough to light this.")
        set("fire 1", "bellows 1", "bellows_switch 0")
        use("furnace.lavaAgain", FULL, "elemental_workshop_furnace", "The lava makes little difference to the furnace's searing heat.")
        use("furnace.noAir", ORE, "elemental_workshop_furnace", "The furnace needs to be hotter to be of any use.")
        set("bellows_switch 1")
        t.cheat("setlevel smithing 19")
        use("furnace.level", ORE, "elemental_workshop_furnace", "You need a Smithing level of 20 to smelt elemental ore.")
        t.cheat("setlevel smithing 20")
        pack(ORE, "coal 3")
        use("furnace.coal", ORE, "elemental_workshop_furnace", "You need four heaps of coal to smelt elemental ore.")
        held("furnace.ore", ORE, 1)
        journal("journal.machines", INSIDE
            .. "I managed to get the waterwheel in the northern water area going by turning some valves and pulling a lever. "
            .. "The bellows in the eastern air area are now fixed, I just needed to stitch some leather over that hole. "
            .. "I lit the furnace with lava taken from the trough, using the stone bowl I found. " .. LOTS)
        pack(FULL)
        go("goto-trough", 2716, 9872)
        use("trough.full", FULL, "elemental_workshop_trough_3", "The bowl is already full of lava.")

        -- The rock.
        go("goto-rock", 2704, 9894)
        t.cheat("setlevel mining 19")
        t.player.press(ROCK, 1, 5)
        line("rock.level", "You need a Mining level of at least 20 to mine elemental ore.")
        t.cheat("setlevel mining 20")
        t.player.press(ROCK, 1, 5)
        page("rock.pickaxe", "mesbox:You do not have a pickaxe which you have the Mining level to use.")
        t.check("rock.asleep", t.npc.nearest(ELEMENTAL, 5) ~= "ok", "no elemental")

        -- The workbench.
        go("goto-bench", 2721, 9887)
        local function bench(name, text)
            click(name, "elemental_workshop_workbench")
            page(name .. ".box", "mesbox:" .. text)
        end
        pack(BAR .. " 2", SLASHED)
        bench("bench.hammer", "You need a hammer to work the metal with.")
        pack(BAR .. " 2", "hammer")
        bench("bench.book", "This workbench is too complicated. You need instructions to follow.")
        pack(BAR .. " 2", "hammer", BATTERED)
        t.cheat("setlevel smithing 19")
        bench("bench.level", "You need a Smithing level of at least 20 to work elemental bars.")
        t.cheat("setlevel smithing 20")
        journal("journal.bar", INSIDE
            .. "I managed to get the waterwheel in the northern water area going by turning some valves and pulling a lever. "
            .. "The bellows in the eastern air area are now fixed, I just needed to stitch some leather over that hole. "
            .. "I lit the furnace with lava taken from the trough, using the stone bowl I found. "
            .. "I have made a bar from the elemental ore. Now I just need to make something from it.")
        -- Two bars open the skill menu; both are worked, and only the first completes the quest.
        set("finished 1")
        t.cheat("setvar varbit_elementalworkshop 2")
        t.player.click_loc("elemental_workshop_workbench", 1)
        t.exec("bench.menu", t.ui.await_open, "skillmulti", 10)
        local mr, cell = t.ui.widget("skillmulti:a")
        t.check("bench.menu.pick", t.ui.invoke(cell, 1), "skillmulti:a " .. tostring(mr))
        t.ticks(12)
        held("bench.two.shields", "elemental_shield", 2)
        held("bench.two.bars", BAR, 0)

        -- The ore on any other furnace. (Superheat's line has no row: scriptrun cannot cast on a
        -- backpack item.)
        pack(ORE)
        go("goto-lumbridgeFurnace", 3227, 3255)
        t.player.use_on(ORE, t.player.by_symbol("loc", "fai_falador_furnace"))
        page("furnace.other", "mesbox:This furnace is not hot enough to smelt elemental ore.")

        t.finish(0)
    end,
}
