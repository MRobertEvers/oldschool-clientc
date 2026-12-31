-- Elemental Workshop I as RSProx index 4436 plays it (rev 241.1, world 369):
-- docs/rsprox-analysis/quests/elemental_workshop_i.md. Bracketed ticks are the recording's.
--   [542..549] a Camelot tablet; [571..578] the house, the bookcase and the battered book
--   [579..595] the start prompt turned down, the knife refused, then "Yes." and both spreads
--   [600..611] the spine cut; both finds dropped and searched for again
--   [617..631] the odd wall, the stairs and the first look round
--   [642..659] the leather, the stone bowl; [667] the workbench with nothing to work
--   [719..763] the lever pulled too soon, then east, west, lever
--   [808..894] the needle, the bellows pumped with their hole, stitched, pumped again
--   [942..978] the cold furnace, the lava, the lit one
--   [991..1043] a rock woken, killed, and its ore; [1062..1091] the bar and the shield
--   [1106..1118] the shield on, off and on
-- Every other branch is test/quests/_elemental_workshop_branches.lua.

return {
    id = "elemental_workshop",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        -- What the recorder carried in, bought on the Grand Exchange [107..538]. No needle or
        -- leather: the crates give them.
        "::give poh_tablet_camelotteleport 1",
        "::give knife 1",
        "::give hammer 1",
        "::give black_pickaxe 1",
        "::give thread 20",
        "::give coal 5", -- one is over after the bar: the lit furnace refuses it
        "::give rune_scimitar 1",
        "::give lobster 4", -- the fight's margin
        "::setlevel mining 20",
        "::setlevel smithing 20",
        "::setlevel crafting 20",
        "::setlevel attack 40",
        "::setlevel strength 40",
        "::setlevel defence 40",
        "::setlevel hitpoints 40",
    },

    run = function(t)
        t.quest.bind({
            varp = "varbit_elementalworkshop",
            constants = { not_started = 0, started = 1, complete = 2 },
            row = "quest_elementalworkshop1",
            display = "Elemental Workshop I",
            points = 1,
        })
        t.ticks(3)
        t.ticklog.start()
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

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
        local function flag(name, varbit, value)
            t.exec(name, t.var.await_server, varbit, value, 10)
        end
        local function walk(name, x, z)
            t.exec(name, t.player.walk_to, x, z, 60)
        end
        local function line(name, text)
            t.await({ level = function() return t.msg.expect(text) == "ok" end, note = text }, 10)
            t.expect(name, t.msg.expect(text))
        end
        -- One press and the line it answers with.
        local function press(name, loc, text)
            t.exec(name, t.player.click_loc, loc, 1)
            line(name .. ".line", text)
        end
        local function use(name, item, loc, text)
            t.exec(name, t.player.use_on, item, t.player.by_symbol("loc", loc))
            line(name .. ".line", text)
        end
        local function page(name, spec)
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = name }, 12)
            t.exec(name, t.chat.play, spec)
        end
        local function door(name, near_z, far_z)
            t.exec(name, t.player.pass_door, { closed = "kr_poordoor", open = "kr_poordooropen",
                at = { 2713, 3483, 0 }, near = { 2713, near_z }, far = { 2713, far_z } })
        end
        local EMPTY = "It's empty."

        t.exec("equipScimitar", t.player.equip, "rune_scimitar")

        -- [542..578]
        t.ticklog.mark("leg.bookcase")
        t.exec("tablet.break", t.player.inv_op, "poh_tablet_camelotteleport", 1)
        t.ticks(8)
        t.exec("goto-house", t.player.goto_tile, 2713, 3485, 0)
        door("house.in", 3483, 3481)
        t.exec("bookcase", t.player.click_loc, "elemental_workshop_bookcase", 1)
        page("bookcase.box", { "objbox:You search the bookcase and find a battered book. You take it.", "end" })
        held("bookcase.book", "elemental_workshop_shield_book", 1)

        -- [579..595]
        t.ticklog.mark("leg.book")
        t.exec("read.refused", t.player.inv_op, "elemental_workshop_shield_book", 1)
        t.await({ level = function() return t.chat.kind() ~= "none" end, note = "the start prompt" }, 10)
        local title_r, title = t.chat.options_title()
        t.check("read.title", title == "Start the Elemental Workshop I quest?", tostring(title_r) .. " " .. tostring(title))
        page("read.no", { "options", "choose:No.", "end" })
        t.expect("read.still_not_started", t.quest.expect_stage("not_started"))
        t.exec("knife.early", t.player.use_item_on_item, "knife", "elemental_workshop_shield_book")
        line("knife.early.line", "You don't want to damage the book.")
        t.exec("read", t.player.inv_op, "elemental_workshop_shield_book", 1)
        page("read.yes", { "options", "choose:Yes." })
        line("read.started_line", "You've started a new quest: ")
        line("read.line1", "The book has two parts: an introduction and an instruction section.")
        line("read.line2", "You flip the book open to the introduction and start reading.")
        t.expect("quest.stage.started", t.quest.expect_stage("started"))
        flag("read.var", "varbit_elemental_workshop_book", 1)
        local function row(com, want)
            local r, text = t.ui.text("book:" .. com)
            t.check("book." .. com, r == "ok" and text == want, tostring(r) .. " " .. tostring(text))
        end
        t.ui.await_open("book", 5)
        row("title", "Book of the elemental shield")
        row("page_left_text_4", "themselves.")
        row("page_left_text_15", "devices made from the")
        row("page_right_text_1", "unique ore, found only in the")
        row("page_right_text_2", "village of the Seers.")
        t.exec("book.pages", t.ui.read_book, 10)

        -- [600]
        t.exec("knife", t.player.use_item_on_item, "knife", "elemental_workshop_shield_book")
        line("knife.line1", "You make a small cut in the spine of the book.")
        line("knife.line2", "Inside you find a small, old, battered key.")
        held("knife.book", "elemental_workshop_shield_book", 0)
        held("knife.slashed", "elemental_workshop_shield_book_slashed", 1)
        held("knife.key", "elemental_workshop_key", 1)
        flag("knife.var", "varbit_elemental_workshop_key", 1)
        -- [603..611]
        press("bookcase.again", "elemental_workshop_bookcase", "You search the bookcase but find nothing of interest.")
        t.exec("drop.book", t.player.drop, "elemental_workshop_shield_book_slashed")
        t.exec("drop.key", t.player.drop, "elemental_workshop_key")
        t.exec("bookcase.lost", t.player.click_loc, "elemental_workshop_bookcase", 1)
        page("bookcase.lost.box", {
            "objbox:You search the bookcase and find a slashed book and a battered key. You take them.", "end" })
        held("bookcase.lost.book", "elemental_workshop_shield_book_slashed", 1)
        held("bookcase.lost.key", "elemental_workshop_key", 1)

        -- [612..631] from beside the leaves: onto the clicked one's tile, then through.
        t.ticklog.mark("leg.wall")
        door("house.out", 3482, 3485)
        walk("walk-wall", 2708, 3495)
        t.exec("wall", t.player.cross_gate, { loc = "elemental_workshop_oddwall_l", at = { 2709, 3495, 0 },
            near = { 2708, 3495 },
            far_ok = function(tile) return tile.z == 3496 and tile.x == 2709 end,
            far_desc = "2709,3496, north of the clicked leaf" })
        line("wall.line", "You use the battered key to open the doors.")
        t.exec("stairs", t.player.climb, { loc = "elemental_workshop_spiralstairstop", op = 1,
            op_name = "Climb-down", at = { 2710, 3497, 0 }, dest = { 2716, 9888, 0 } })
        page("stairs.page", {
            "player:Now to explore this area thoroughly, to find what forgotten secrets it contains.", "end" })
        flag("stairs.var", "varbit_elemental_workshop_stairs", 1)

        -- [636..708]
        t.ticklog.mark("leg.crates")
        walk("walk-box1", 2717, 9893)
        press("box1", "elemental_workshop_box_1", "You find some leather.")
        held("box1.leather", "leather", 1)
        flag("box1.var", "varbit_elemental_workshop_leather", 1)
        press("box1.again", "elemental_workshop_box_1", EMPTY)
        press("crate2", "elem_crate_2", "You search the crate but find nothing.")
        press("crate3", "elem_crate_3", "You search the crate but find nothing.")
        walk("walk-box4", 2723, 9894)
        press("box4", "elemental_workshop_box_4", "You find a stone bowl.")
        held("box4.bowl", "elemental_workshop_lava_bowl", 1)
        walk("walk-bench1", 2722, 9890)
        t.exec("bench.early", t.player.click_loc, "elemental_workshop_workbench", 1)
        page("bench.early.box", { "mesbox:You don't have any suitable metals to use with this workbench.", "end" })
        walk("walk-box7", 2713, 9897)
        press("box7", "elemental_workshop_box_7", EMPTY)
        walk("walk-box6", 2726, 9904)
        press("box6", "elemental_workshop_box_6", EMPTY)

        -- [719..763]
        t.ticklog.mark("leg.water")
        walk("walk-east1", 2726, 9907)
        press("east1", "elemental_workshop_valve_1", "You turn the handle.")
        flag("east1.var", "varbit_elemental_workshop_gate2", 1)
        walk("walk-lever1", 2723, 9906)
        press("lever1", "elemental_workshop_water_lever", "You hear the sound of the flow gates resetting.")
        flag("lever1.var", "varbit_elemental_workshop_gate2", 0)
        walk("walk-east2", 2726, 9907)
        press("east2", "elemental_workshop_valve_1", "You turn the handle.")
        flag("east2.var", "varbit_elemental_workshop_gate2", 1)
        walk("walk-west", 2713, 9907)
        press("west", "elemental_workshop_valve_2", "You turn the handle.")
        flag("west.var", "varbit_elemental_workshop_gate1", 1)
        walk("walk-lever2", 2722, 9905)
        press("lever2", "elemental_workshop_water_lever", "You hear the sound of a water wheel starting up.")
        flag("lever2.var", "varbit_elemental_workshop_switch", 1)

        -- [799..808]
        t.ticklog.mark("leg.needle")
        walk("walk-box2", 2700, 9888)
        press("box2", "elemental_workshop_box_2", "You find a needle.")
        held("box2.needle", "needle", 1)

        -- [844..894]
        t.ticklog.mark("leg.air")
        walk("walk-air", 2733, 9887)
        press("air1", "elemental_workshop_air_lever", "Looks like they need fixing. You reset the lever.")
        walk("walk-box5", 2739, 9895)
        press("box5", "elemental_workshop_box_5", EMPTY)
        walk("walk-bellows", 2733, 9886)
        press("bellows", "elemental_workshop_bellows_multiloc", "You stitch the leather over the hole in the bellows.")
        flag("bellows.var", "varbit_elemental_workshop_bellows", 1)
        held("bellows.leather", "leather", 0)
        held("bellows.thread", "thread", 19)
        press("bellows.again", "elemental_workshop_bellows_multiloc", "The bellows already look fixed to you.")
        walk("walk-air2", 2733, 9887)
        press("air2", "elemental_workshop_air_lever", "The bellows pump air down the pipe.")
        flag("air2.var", "varbit_elemental_workshop_bellows_switch", 1)

        -- [926..978]
        t.ticklog.mark("leg.fire")
        walk("walk-box8", 2709, 9879)
        press("box8", "elemental_workshop_box_8", EMPTY)
        walk("walk-furnace1", 2724, 9875)
        use("furnace.cold", "coal", "elemental_workshop_furnace", "This furnace is cold and useless for anything.")
        walk("walk-trough", 2716, 9872)
        use("trough", "elemental_workshop_lava_bowl", "elemental_workshop_trough_3", "You fill the bowl with hot lava.")
        held("trough.full", "elemental_workshop_lava_bowl_full", 1)
        held("trough.empty", "elemental_workshop_lava_bowl", 0)
        walk("walk-furnace2", 2724, 9875)
        use("furnace.lava", "elemental_workshop_lava_bowl_full", "elemental_workshop_furnace",
            "You empty the lava into the furnace.")
        line("furnace.lit_line", "The furnace bursts to life.")
        flag("furnace.var", "varbit_elemental_workshop_fire", 1)
        held("furnace.bowl", "elemental_workshop_lava_bowl", 1)
        -- [978] "Nothing interesting happens.", which the driver reads as a press that did nothing.
        t.player.use_on("coal", t.player.by_symbol("loc", "elemental_workshop_furnace"))
        held("furnace.coal", "coal", 5)

        -- [991..1043]
        t.ticklog.mark("leg.rock")
        walk("walk-rock", 2704, 9894)
        t.exec("rock.mine", t.player.press, "elem1_qip_earth_elemental_rock_version_rock", 1, 4, { at = { 2703, 9894 } })
        t.exec("rock.woken", t.npc.await_present, "elem1_qip_earth_elemental_rock_version", 3, 10)
        local r, n = t.npc.nearest("elem1_qip_earth_elemental_rock_version", 3)
        t.check("rock.same_tile", r == "ok" and n ~= nil and n.x == 2703 and n.z == 9894,
            tostring(r) .. " " .. tostring(n and n.x) .. "," .. tostring(n and n.z))
        local eat = { eat = { item = "lobster", below = 20 } }
        local ar, ad = t.player.attack("elem1_qip_earth_elemental_rock_version", 2, 20, eat)
        t.check("rock.attack", ar == "ok", tostring(ar) .. " " .. tostring(ad))
        t.exec("rock.kill", t.npc.await_dead_engaged, 120, 40, eat)
        t.expect("player.alive", t.player.alive())
        t.await({ level = function() return t.world.obj_near("elemental_workshop_ore", 5) == "ok" end,
            note = "the ore on the floor" }, 10)
        t.check("rock.chunk", t.world.obj_near("swamprocks1", 5) == "ok", "the rock beside the ore")
        -- [1041] the rock stands on its tile again.
        local back = t.await({
            level = function()
                local rr, rock = t.npc.nearest("elem1_qip_earth_elemental_rock_version_rock", 3)
                return rr == "ok" and rock ~= nil and rock.x == 2703 and rock.z == 9894
            end,
            note = "the rock back at 2703,9894",
        }, 12)
        t.check("rock.back", back == "ok", tostring(back))
        -- [1042] taken from beside it.
        t.exec("ore.take", t.player.click_obj, "elemental_workshop_ore", 3)
        held("ore.held", "elemental_workshop_ore", 1)

        -- [1062..1067]
        t.ticklog.mark("leg.bar")
        walk("walk-furnace3", 2724, 9875)
        local _, xp = t.skill.snapshot()
        use("smelt", "elemental_workshop_ore", "elemental_workshop_furnace",
            "You place the elemental ore and four heaps of coal into the furnace.")
        line("smelt.bar_line", "You retrieve a bar of elemental metal.")
        held("smelt.bar", "elemental_workshop_bar", 1)
        held("smelt.ore", "elemental_workshop_ore", 0)
        held("smelt.coal", "coal", 1)
        t.expect("smelt.xp", t.skill.expect_gain("smithing", 8, xp))

        -- [1083..1097]
        t.ticklog.mark("leg.shield")
        walk("walk-bench2", 2721, 9887)
        _, xp = t.skill.snapshot()
        press("bench", "elemental_workshop_workbench",
            "Following the instructions in the book, you make an elemental shield.")
        held("bench.shield", "elemental_shield", 1)
        held("bench.bar", "elemental_workshop_bar", 0)
        line("complete.line", "Congratulations, you've completed a quest: ")
        t.ticks(2)
        local rows = {}
        for i = 1, 6 do
            local rr, text = t.ui.text("questscroll:quest_reward" .. i)
            rows[i] = rr == "ok" and text or ("<" .. tostring(rr) .. ">")
        end
        local got = table.concat(rows, "|")
        t.check("reward.scroll_rows",
            got == "1 Quest Point|5,000 Crafting XP|5,000 Smithing XP|Ability to make Elemental|Shields|", got)
        t.quest.expect_complete()
        t.expect("reward.crafting", t.skill.expect_gain("crafting", 5000, xp))
        t.expect("reward.smithing", t.skill.expect_gain("smithing", 5020, xp))
        t.chat.drain({})

        -- [1106..1118]
        t.ticklog.mark("leg.wear")
        t.exec("shield.on", t.player.equip, "elemental_shield")
        held("shield.worn", "elemental_shield", 0)
        t.exec("shield.off", t.player.unequip, "elemental_shield")
        held("shield.pack", "elemental_shield", 1)
        t.exec("shield.on_again", t.player.equip, "elemental_shield")

        -- The completed journal, row for row (4437 [208]).
        local jr, j = t.ui.journal_open("Elemental Workshop I")
        local text = jr == "ok" and table.concat(j.lines or {}, "|"):gsub("<[^>]*>", "") or ""
        if jr == "ok" then t.ui.journal_close() end
        t.check("journal.complete", text:find("I have found a battered book in a house in Seers' Village."
            .. "|It tells of magic ore and a workshop created to fashion it."
            .. "||After fixing up the old workshop machinery, collecting ore"
            .. "|and smelting it I was able to create an Elemental Shield."
            .. "||QUEST COMPLETE!", 1, true) ~= nil, tostring(jr) .. " " .. text)

        t.finish(0)
    end,
}
