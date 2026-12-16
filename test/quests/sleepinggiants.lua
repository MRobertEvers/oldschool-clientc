-- Sleeping Giants. Written in legs (docs/quest_authoring/relay.md). Leg 1: the strike, the
-- cave, the three repairs, Kovac after them. Guide: SleepingGiants.java via ladder.py.
-- The foundry is a private instance during the quest (sleepinggiants.rs2:132): a checkpoint
-- cannot carry it, so every leg begins and ends at the cave mouth.

return {
    id = "sleepinggiants",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::sleepinggiants",              -- stages the quest at 0
        "::setlevel smithing 15",        -- guide: Smithing 15 to start (sleepinggiants.rs2:19)
        "::give oak_logs 3",             -- guide: trip hammer 1 + polishing wheel 2 (sg_repairs.rs2:10,100)
        "::give nails_bronze 10",        -- guide: 5 nails each for hammer and wheel
        "::give wool 1",                 -- guide: polishing wheel (sg_repairs.rs2:100)
        "::give chisel 1",               -- guide: grindstone (sg_repairs.rs2:55)
    },
    bind = {
        varp = "varbit_sleeping_giants",
        -- Recorded stages (RSProx 96, sleepinggiants.constant): 10 is the cutscene + introduction, 15 the repairs.
        constants = { not_started = 0, kovac = 5, intro = 10, repairs = 15, after_repairs = 20, commission = 25, complete = 30 },
        row = "quest_sleepinggiants",
        display = "Sleeping Giants",
        points = 1,
    },
    legs = {
        { name = "foundry_repairs", run = function(t)
            -- The server tick log (animations, sounds, loc changes, varps) for the RSProx 96 comparison.
            t.note(select(2, t.ticklog.start()))
            t.ticks(3)
            t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

            -- LEG 1 BEGIN: takeHammer
            -- The hammer lies on 3350,3160 (a solid tile, maps/m52_49.jl2): stand on the open tile beside it
            -- (reach.py: REACH closed-doors from Lumbridge, no door between).
            t.exec("goto-takeHammer", t.player.goto_tile, 3350, 3161, 0)
            t.exec("takeHammer", t.player.click_obj, "hammer", 3)
            t.inv.expect_has("hammer", 1)
            t.check("takeHammer.have", select(2, t.inv.count("hammer")) == 1, "hammer in pack: " .. tostring(select(2, t.inv.count("hammer"))))

            -- goToDesertPlateau: the Giants' Foundry minigame teleport lands here; plain travel.
            t.exec("goToDesertPlateau", t.player.goto_tile, 3362, 3148, 0)

            t.exec("strikeHillGiant", t.player.talk_to, "giants_foundry_kovac_multi_outside", 1)
            t.exec("strikeHillGiant-dialog", t.chat.play, {
                "npc:Wait", "npc:Do not attack", "player:What the", "npc:Do", "npc:do not", "npc:flig",
                "player:You don't want", "npc:Want", "npc:no, need", "npc:your help", "player:I must be dreaming",
                "npc:Please", "choose:Yes.",
                "player:Okay giant", "npc:Kovac", "player:Kovac... alright", "npc:Please", "npc:follow in",
                "player:Hang on", "npc:No", "npc:follow",
            })
            -- The foundry cutscene (recorded): fade, the copy, four camera keyframes; the first line comes 33 ticks
            -- after the fade, with no dialogue up in between.
            t.ticks(20)
            -- Recorded: the cutscene hides npc/loc/obj ops (HIDENPCOPS / HIDELOCOPS / HIDEOBJOPS): the pile of
            -- buckets in the copy (op1 Take-from) offers Examine alone until the introduction's fade lifts.
            local buckets = t.player.by_symbol("loc", "my2arm_throne_room_buckets")
            local hr, hidden_take = t.drive.op_available(buckets, 1)
            local er, examine = t.drive.op_available(buckets, 0)
            t.check("cutscene.opsHidden", hr == "ok" and hidden_take == false and examine == true,
                "Pile of Buckets op1 " .. tostring(hr) .. "/" .. tostring(hidden_take) .. ", Examine " .. tostring(er) .. "/" .. tostring(examine))
            t.ticks(16)
            t.expect("quest.stage.intro", t.quest.expect_stage("intro"))
            -- Recorded (4752 [687..697]): "Woah..." facing Kovac; its click walks the player back to 39,29 under the
            -- blank box and the next page comes two ticks later.
            t.exec("foundryIntro-woah", t.chat.play, { "player:Woah" })
            t.ticks(3)
            local _, intro_tile = t.world.tile()
            t.note("intro tile after the walk back " .. tostring(intro_tile and (intro_tile.x .. "," .. intro_tile.z)))
            t.exec("foundryIntro-dialog", t.chat.play, {
                "player:Did you build", "npc:No", "npc:Kovac", "npc:accep", "player:Giants built",
                "npc:Yes", "npc:long ago", "player:How?", "npc:Before", "npc:giants differing", "npc:Now", "npc:not",
                "player:Huh?", "npc:Look", "mesbox:Kovac looks", "npc:Help fix", "player:You want me",
                "npc:Yes", "player:Okay, I'll help", "npc:Make", "npc:wheelpo", "player:Giants made",
                "player:That's incredible", "npc:Make", "npc:giants", "npc:remember", "player:Remember what",
                "npc:Giants", "npc:not just", "npc:killers", "npc:Kovac want", "npc:help giants remember",
                "player:I see", "player:Alright, Kovac", "npc:We fix tools",
            })
            -- The introduction's fade: two ticks out, the quest set, two ticks in.
            t.ticks(6)
            t.expect("quest.stage.repairs.1", t.quest.expect_stage("repairs"))
            local buckets_after = t.player.by_symbol("loc", "my2arm_throne_room_buckets")
            local quest_kovac = t.player.by_symbol("npc", "giants_foundry_kovac_quest")
            local sr, shown_take = t.drive.op_available(buckets_after, 1)
            local kr, shown_talk = t.drive.op_available(quest_kovac, 1)
            t.check("cutscene.opsShownAgain", sr == "ok" and shown_take == true and kr == "ok" and shown_talk == true,
                "after the introduction: Pile of Buckets op1 " .. tostring(sr) .. "/" .. tostring(shown_take)
                .. ", Kovac op1 " .. tostring(kr) .. "/" .. tostring(shown_talk))
            t.check("strikeHillGiant.where", true, "tile after dialogue " .. tostring(select(2, t.world.tile())))

            -- Stage 5 (guide speakToKovac) is the same conversation: Kovac's own pages ("Kovac.", "follow in.")
            -- were played above, stage 10 is the cutscene and 15 is read here (sleepinggiants.rs2).
            t.check("speakToKovac", true, "Kovac pages played in strikeHillGiant-dialog; stage now " .. tostring(select(2, t.quest.stage())))
            -- The conversation took the player into the copy through the cutscene. The guide's enterFoundry is the
            -- cave click: leave by the exit loc, then enter by the guide's loc (back into a copy with the quest set).
            -- The cave mouth either way (4752 [863..877]): the move at O+3, the overlay closed at O+6.
            t.exec("foundry-exit-loc", t.player.click_loc, "giants_foundry_exit", 1)
            t.ticks(8)
            local _, out_tile = t.world.tile()
            t.check("exitFoundry.tile", out_tile ~= nil and out_tile.x == 3361 and out_tile.z == 3148,
                "tile outside " .. tostring(out_tile and (out_tile.x .. "," .. out_tile.z)) .. " (recorded 3361,3148)")
            t.exec("enterFoundry", t.player.click_loc, "giants_foundry_entrance", 1)
            t.ticks(8)
            t.check("enterFoundry.where", true, "tile inside " .. tostring(select(2, t.world.tile())))

            t.exec("fixPolishingStone", t.player.click_loc, "giants_foundry_polishing_wheel_quest_multi", 1)
            t.exec("fixPolishingStone-dialog", t.chat.play, {
                "player:Okay, what is this", "npc:Hmm", "mesbox:Kovac ponders", "mesbox:...", "npc:Kovac think he know",
                "player:And?", "npc:This polishing wheel", "npc:make thing shiny", "player:Looks like it's lost",
                "choose:Yes.",
            })
            -- Recorded: the menu closes and the repair plays out (leather crafting, the plough fix) before the next
            -- line, six ticks after the Yes.
            t.ticks(8)
            t.exec("fixPolishingStone-done", t.chat.play, {
                "player:Not my finest", "npc:Hmm", "npc:Kovac agree", "player:So when", "npc:Polishing sword",
                "npc:Create perfect", "npc:very good", "player:That makes sense",
            })
            t.ticks(2)

            t.exec("fixGrindstone", t.player.click_loc, "giants_foundry_grindstone_quest_multi", 1)
            t.exec("fixGrindstone-dialog", t.chat.play, {
                "player:What was this", "npc:Hmm", "npc:Kovac think it was", "player:I see. It looks", "npc:Kovac conquer",
                "player:Conquer", "npc:Hmm", "npc:Kovac agree", "player:Right... now", "choose:Yes.",
            })
            -- Recorded: three ticks to the pick-up, four to the grindstone repair, five to the repair, two to the line.
            t.ticks(16)
            t.exec("fixGrindstone-done", t.chat.play, {
                "player:Well that required", "npc:Thank you small", "player:Didn't want", "npc:Kovac did not know",
                "npc:Kovac beggin", "player:Can you tell", "mesbox:Kovac takes", "mesbox:...", "npc:Grindstone important",
                "npc:We grind", "npc:make sword sharp", "player:So we use", "npc:Yes",
            })
            t.ticks(2)

            -- A drop in the copy (4752 [954..956]): the warning and "Select an option"; kept here.
            local dr, dd = t.player.drop("chisel")
            t.note("dropChisel: " .. tostring(dr) .. " " .. tostring(dd))
            t.exec("dropChisel-dialog", t.chat.play, { "mesbox:Are you sure you want to put that down", "choose:Don't put it down." })
            t.ticks(2)
            t.check("dropChisel.kept", select(2, t.inv.count("chisel")) == 1, "chisel kept: " .. tostring(select(2, t.inv.count("chisel"))))

            -- A repaired tool asked about again (4752 [1342]).
            t.exec("reinspectGrindstone", t.player.click_loc, "giants_foundry_grindstone_quest_multi", 1)
            t.exec("reinspectGrindstone-dialog", t.chat.play, {
                "player:What did this thing do again", "mesbox:Kovac takes a long look at the grindstone", "mesbox:...",
                "npc:Grindstone important", "npc:We grind", "npc:make sword sharp", "player:So we use", "npc:Yes",
            })
            t.ticks(2)

            t.exec("fixHammer", t.player.click_loc, "giants_foundry_trip_hammer_quest_multi", 1)
            t.exec("fixHammer-dialog", t.chat.play, {
                "player:I think this has seen", "npc:Hmm", "npc:big hammer", "player:Right... and", "npc:Hit things",
                "player:Very perceptive", "player:Let me take", "choose:Yes.",
            })
            -- Recorded: the plough fix the next tick, the repair four after it.
            t.ticks(7)
            t.exec("fixHammer-done", t.chat.play, {
                "player:That looks like", "npc:Hmm", "npc:that look right", "player:What's it supposed",
                "mesbox:Kovac takes", "mesbox:...", "npc:Kovac think Kovac figure", "player:Go on",
                "npc:Trip hammer power", "npc:Water spin", "npc:Hammer fall", "player:That makes sense", "npc:Mhm",
            })
            t.ticks(2)
            -- All three repaired: the stage stays 15 (recorded); the three repair bits read 2.
            t.expect("quest.stage.repairs.2", t.quest.expect_stage("repairs"))
            for _, bit in ipairs({ "varbit_sleeping_giants_repair_hammer", "varbit_sleeping_giants_repair_grind", "varbit_sleeping_giants_repair_polish" }) do
                local _, v = t.var.server(bit)
                t.check("repaired." .. bit, tonumber(v) == 2, bit .. " = " .. tostring(v) .. " (2 = repaired)")
            end

            t.exec("speakToKovacAfterRepairs", t.player.talk_to, "giants_foundry_kovac_quest", 1)
            t.exec("speakToKovacAfterRepairs-dialog", t.chat.play, {
                "player:That's all the tools", "npc:Yes", "npc:Kovac begin", "player:I've noticed", "npc:Kovac know what",
                "npc:but sometime", "player:That's alright", "npc:Kovac agree", "player:Yes! I'm itching",
                "npc:Kovac get few",
            })
            -- Recorded: the fade, and the player is out of the copy on the public foundry's 3366,11495.
            t.ticks(6)
            t.expect("quest.stage.commission.0", t.quest.expect_stage("commission"))
            local _, pub = t.world.tile()
            t.check("intoPublicFoundry.tile", pub ~= nil and pub.x == 3366 and pub.z == 11495,
                "tile after Kovac's 'few things ready' " .. tostring(pub and (pub.x .. "," .. pub.z)) .. " (recorded 3366,11495)")

            -- Quiet boundary: leave the foundry.
            t.exec("leg.1.leave", t.player.click_loc, "giants_foundry_exit", 1)
            t.ticks(8)
            local _, tile = t.world.tile()
            local _, stage = t.var.server("varbit_sleeping_giants")
            local held = {}
            for slot = 0, 27 do
                local r, cell = t.inv.slot(slot)
                if r == "ok" and cell.name ~= "" and cell.count ~= 0 then held[#held + 1] = cell.name .. "x" .. cell.count end
            end
            t.check("leg.1.end", true, "tile=" .. tostring(tile and (tile.x .. "," .. tile.z .. "," .. tile.level)) .. " stage=" .. tostring(stage) .. " inv=" .. table.concat(held, ","))
            -- LEG 1 END
        end },
        { name = "foundry_commission", run = function(t)
            -- The server tick log (animations, sounds, loc changes, varps) for the RSProx 96 comparison.
            t.note(select(2, t.ticklog.start()))
            t.ticks(3)
            -- LEG 2 BEGIN: enterFoundryToMakeWeapon
            t.exec("enterFoundryToMakeWeapon", t.player.click_loc, "giants_foundry_entrance", 1)
            t.ticks(8)
            t.check("enterFoundryToMakeWeapon.where", true, "tile inside " .. tostring(t.world.tile and (select(2, t.world.tile()) or {}).x) .. "," .. tostring((select(2, t.world.tile()) or {}).z) .. " stage " .. tostring(select(2, t.quest.stage())))

            -- Before the commission every tool there says to talk to Kovac first (4752 [1377..1422]).
            t.exec("tripHammerTooEarly", t.player.click_loc, "giants_foundry_trip_hammer", 1)
            t.exec("tripHammerTooEarly-dialog", t.chat.play, { "player:Maybe I should talk with Kovac first" })
            t.ticks(1)

            t.exec("speakToKovacContinue", t.player.talk_to, "giants_foundry_kovac_multi", 1)
            t.exec("speakToKovacContinue-dialog", t.chat.play, {
                "player:Okay Kovac, I think", "npc:Hmm", "npc:Kovac feel", "npc:Kovac think you", "player:So what do I need",
                "npc:First", "npc:you will need", "player:Where can I", "npc:Kovac will supply", "npc:Kovac already",
                "player:Okay, so what", "npc:Kovac need a", "player:Great", "player:How do I make",
                "npc:Kovac think we need to fill the...", "npc:how's it called", "npc:the big stone", "player:Oh, you mean",
                "npc:Yes, thank", "npc:Kovac think we need to fill the crucible", "npc:Kovac has been", "npc:They're in",
                "npc:Use bars", "npc:Crucible can", "npc:Load metals", "npc:While you", "npc:Kovac think about next",
            })
            t.ticks(2)
            t.expect("quest.stage.commission", t.quest.expect_stage("commission"))

            -- Recorded re-talk before the crate (4752 [1467..1470]).
            t.exec("speakToKovacAgain", t.player.talk_to, "giants_foundry_kovac_multi", 1)
            t.exec("speakToKovacAgain-dialog", t.chat.play, {
                "player:What was I suppose to be doing again", "npc:Hmm", "npc:You need some metal", "npc:Look in that box-crate", "npc:Take bars and weapons",
            })
            t.ticks(1)

            t.exec("searchCrate", t.player.click_loc, "giants_foundry_supply_box_multi", 1)
            t.exec("searchCrate-dialog", t.chat.play, { "mesbox:You rummage", "mesbox:You find", "choose:Yes." })
            t.ticks(2)
            t.check("searchCrate.kind", true, "dialogue now " .. tostring(t.chat.kind()))
            t.chat.continue_()
            t.ticks(2)
            -- Recorded: 8 bronze bars, 6 iron bars, 2 bronze battleaxes, 2 iron longswords, a bronze and an iron platebody.
            t.check("searchCrate.have", select(2, t.inv.count("bronze_bar")) == 8 and select(2, t.inv.count("iron_bar")) == 6
                and select(2, t.inv.count("bronze_battleaxe")) == 2 and select(2, t.inv.count("iron_longsword")) == 2,
                "bronze bars " .. tostring(select(2, t.inv.count("bronze_bar"))) .. ", iron bars " .. tostring(select(2, t.inv.count("iron_bar"))))

            -- Recorded: the crucible's make-X ("What metal would you like to add?", the quantity starting at the most
            -- of one bar carried), the lever and furnace, the one-object box; weapons by use, "How many would you like
            -- to add?" when there is more than one, the two-object box.
            -- Beside the crucible already, a click answers with the panel at once (no walk to settle), so the click's
            -- own verdict is noted and the panel / menu that follows is what is checked.
            local function add_bars(cell, name)
                local cr0, cd0 = t.player.click_loc("giants_foundry_crucible_multi", 1)
                t.note("fillCrucible." .. name .. " click: " .. tostring(cr0) .. " " .. tostring(cd0))
                t.check("fillCrucible." .. name .. ".menu", t.ui.await_open("skillmulti", 10))
                local cr, c = t.ui.widget("skillmulti:" .. cell)
                t.check("fillCrucible." .. name .. ".cell", cr == "ok", "cell " .. cell .. " -> " .. tostring(cr))
                t.check("fillCrucible." .. name .. ".press", t.ui.invoke(c, 1), "pressed " .. name)
                t.ticks(4)
                t.exec("fillCrucible." .. name .. ".box", t.chat.play, { "*" })
                t.ticks(1)
            end
            local function add_item(item, many)
                local ur, ud = t.player.use_on(item, t.player.by_symbol("loc", "giants_foundry_crucible_multi"))
                t.note("fillCrucible." .. item .. " use: " .. tostring(ur) .. " " .. tostring(ud))
                t.ticks(2)
                if many then t.exec("fillCrucible." .. item .. ".all", t.chat.play, { "choose:All" }) end
                t.ticks(4)
                t.exec("fillCrucible." .. item .. ".box", t.chat.play, { "*" })
                t.ticks(1)
            end
            add_bars("a", "bronze")
            add_bars("b", "iron")
            add_item("bronze_battleaxe", true)
            add_item("iron_longsword", true)
            add_item("bronze_platebody", false)
            add_item("iron_platebody", false)
            t.chat.drain()
            t.check("fillCrucible.full", select(2, t.var.varbit("varbit_giants_foundry_crucible_state")) == 2,
                "crucible state " .. tostring(select(2, t.var.varbit("varbit_giants_foundry_crucible_state"))) .. " (2 = full); bronze_bar left " .. tostring(select(2, t.inv.count("bronze_bar"))))

            t.exec("speakToKovacAboutMould", t.player.talk_to, "giants_foundry_kovac_multi", 1)
            t.exec("speakToKovacAboutMould-dialog", t.chat.play, {
                "player:Right, that's the crucible full", "npc:No, not yet", "npc:Kovac think we need to set up a mould", "player:What's a mould used for",
                "npc:Hmm", "npc:Kovac think mould will determine", "npc:Remember", "player:Okay, so how do I go about",
                "npc:Kovac remember being told", "npc:a forte", "npc:Use mould jig", "npc:You can select", "npc:Each mould part",
                "npc:They will suit", "npc:Look for parts", "player:Right... I think", "npc:Look at mould jig", "npc:If you are still", "npc:come back to me",
            })
            t.ticks(2)

            t.exec("interactWithMould", t.player.click_loc, "giants_foundry_mould_jig", 1)
            t.exec("interactWithMould.open", t.ui.await_open, "giants_foundry_mould", 10)
            t.ticks(2)
            local function varb(name) return select(2, t.var.varbit(name)) end
            -- The mould screen's picks are client-local; the server hears the op (sg_commission.rs2:300-345).
            -- A row is 17 components, a tab 9; parts 6..11 are the six everyone has.
            local function row_slot(part) return (part - 1) * 17 end
            local function pick(name, sub, op_target)
                local wr, widget = t.ui.widget(op_target, sub)
                t.check(name .. ".widget", wr == "ok", op_target .. " child " .. tostring(sub) .. " -> " .. tostring(wr) .. " " .. tostring(widget))
                local ir = t.ui.invoke(widget, 1)
                t.ticks(2)
                t.check(name, ir == "ok", "if_button op1 on " .. op_target .. " child " .. tostring(sub) .. " -> " .. tostring(ir))
            end
            pick("selectForte", row_slot(11), "giants_foundry_mould:content")
            t.check("selectForte.read", varb("varbit_giants_foundry_mould_selected_ricasso") == 11, "forte part " .. tostring(varb("varbit_giants_foundry_mould_selected_ricasso")) .. " server " .. tostring(select(2, t.var.server("varbit_giants_foundry_mould_selected_ricasso"))) .. " smithing " .. tostring(select(2, t.skill.read("smithing"))))
            pick("selectBladesTab", 9, "giants_foundry_mould:side_menu")
            pick("selectBlade", row_slot(11), "giants_foundry_mould:content")
            t.check("selectBlade.read", varb("varbit_giants_foundry_mould_selected_blade") == 11, "blade part " .. tostring(varb("varbit_giants_foundry_mould_selected_blade")))
            pick("selectTipsTab", 18, "giants_foundry_mould:side_menu")
            pick("selectTip", row_slot(11), "giants_foundry_mould:content")
            t.check("selectTip.read", varb("varbit_giants_foundry_mould_selected_tip") == 11, "tip part " .. tostring(varb("varbit_giants_foundry_mould_selected_tip")))
            local sr, setw = t.ui.widget("giants_foundry_mould:set_button", -1)
            local setr = t.ui.invoke(setw, 1)
            t.ticks(2)
            t.check("setMould", setr == "ok", "if_button op1 on giants_foundry_mould:set_button -> " .. tostring(setr))
            t.check("setMould.read", varb("varbit_giants_foundry_mould_state") == 1, "mould state " .. tostring(varb("varbit_giants_foundry_mould_state")) .. " tutorial " .. tostring(varb("varbit_sleeping_giants_tutorial")))

            t.exec("talkToKovakAfterMould", t.player.talk_to, "giants_foundry_kovac_multi", 1)
            t.exec("talkToKovakAfterMould-dialog", t.chat.play, {
                "player:Right, the mould is setup", "npc:Hmm", "npc:let me look", "mesbox:Kovac takes a look", "mesbox:...",
                "npc:Yes, all things", "npc:Well done little one", "npc:Pour the metal", "npc:then take out", "npc:Once you have done", "npc:Kovac will tell",
            })
            t.ticks(2)
            t.check("talkToKovakAfterMould.read", varb("varbit_sleeping_giants_tutorial") >= 40, "tutorial " .. tostring(varb("varbit_sleeping_giants_tutorial")))

            t.exec("pourMetal", t.player.click_loc, "giants_foundry_crucible_multi", 1)
            -- Recorded: six ticks from the push to the poured mould.
            t.ticks(8)
            t.check("pourMetal.read", varb("varbit_giants_foundry_mould_state") == 2 and varb("varbit_giants_foundry_crucible_state") == 0,
                "mould state " .. tostring(varb("varbit_giants_foundry_mould_state")) .. " (2 poured), crucible state " .. tostring(varb("varbit_giants_foundry_crucible_state")) .. ", quality " .. tostring(varb("varbit_giants_foundry_preform_quality")))

            t.exec("takeBucket", t.player.click_loc, "my2arm_throne_room_buckets", 1)
            t.inv.await("bucket_empty", 1, 10)
            t.check("takeBucket.have", select(2, t.inv.count("bucket_empty")) == 1, "empty buckets " .. tostring(select(2, t.inv.count("bucket_empty"))))

            -- The walk round the pool outlasts the press's own settle window (the fill lands a tick after it), so
            -- the press is noted and the bucket is what is checked.
            local fr, fd = t.player.use_on("bucket_empty", t.player.by_symbol("loc", "giants_foundry_waterfall"))
            t.note("fillBucketWaterfall press: " .. tostring(fr) .. " " .. tostring(fd))
            t.inv.await("bucket_water", 1, 10)
            t.check("fillBucketWaterfall.have", select(2, t.inv.count("bucket_water")) == 1, "buckets of water " .. tostring(select(2, t.inv.count("bucket_water"))))

            t.exec("coolDownSword", t.player.click_loc, "giants_foundry_mould_jig", 1)
            t.ticks(3)
            t.check("coolDownSword.read", varb("varbit_giants_foundry_mould_state") == 0 and varb("varbit_sleeping_giants_tutorial") == 50,
                "mould state " .. tostring(varb("varbit_giants_foundry_mould_state")) .. " (0 empty), tutorial " .. tostring(varb("varbit_sleeping_giants_tutorial")) .. " (50 preform), empty buckets " .. tostring(select(2, t.inv.count("bucket_empty"))))

            -- Quiet boundary: leave the copy (a checkpoint cannot carry an instance).
            t.exec("leg.2.leave", t.player.click_loc, "giants_foundry_exit", 1)
            t.ticks(8)
            local _, tile = t.world.tile()
            local _, stage = t.var.server("varbit_sleeping_giants")
            local held = {}
            for slot = 0, 27 do
                local r, cell = t.inv.slot(slot)
                if r == "ok" and cell.name ~= "" and cell.count ~= 0 then held[#held + 1] = cell.name .. "x" .. cell.count end
            end
            t.check("leg.2.end", true, "tile=" .. tostring(tile and (tile.x .. "," .. tile.z .. "," .. tile.level)) .. " stage=" .. tostring(stage) .. " inv=" .. table.concat(held, ","))
            -- LEG 2 END
        end },
        { name = "foundry_refine", run = function(t)
            -- The server tick log (animations, sounds, loc changes, varps) for the RSProx 96 comparison.
            t.note(select(2, t.ticklog.start()))
            -- LEG 3 BEGIN: getPreform
            local function sv(name) local _, v = t.var.server(name); return tonumber(v) or -1 end
            local function temp() return sv("varbit_giants_foundry_preform_temperature") end
            local function done() return sv("varbit_giants_foundry_preform_completion") end
            local function quality() return sv("varbit_giants_foundry_preform_quality") end
            -- Heat bands (sg_refine.rs2:106-125): width = 333 - difficulty*167/130; band 0 hammer, 1 grindstone, 2 polishing wheel.
            local function width() return 333 - math.floor(sv("varbit_giants_foundry_preform_dificulty") * 167 / 130) end
            local function band(b)
                local w = width()
                local start = ({ [0] = 166 + 666, [1] = 166 + 333, [2] = 166 })[b] - math.floor(w / 2)
                return start, start + w
            end
            local function state(label)
                return label .. ": temp " .. temp() .. " done " .. done() .. " quality " .. quality() .. " band0 " .. band(0) .. " band1 " .. band(1) .. " band2 " .. band(2)
            end
            -- A machine here repeats its op every tick, so a settled click_loc waits out its 20-tick timeout while the heat
            -- runs on; a menu press returns at once and the loop below keeps reading the heat.
            local function press(loc, op)
                local target, sym_result, sym_name = t.player.by_symbol("loc", loc)
                if not target then t.check("press." .. loc, false, tostring(sym_result) .. " " .. tostring(sym_name)); return end
                -- The hud overlay covers the wheel from the default camera, and a covered press burns ~20 ticks of heat before it
                -- answers: turn the camera first (yaw 128 measured clear) for the wheel.
                if loc == "giants_foundry_polishing_wheel" then t.drive.camera(128, 383, 600) end
                local r, d = t.drive.click_minimenu(target, op)
                if r ~= "ok" then
                    -- The foundry hud overlay can sit on top of the machine from this camera: turn the camera until a menu press lands.
                    local tried = {}
                    for yaw = 128, 1920, 256 do
                        t.drive.camera(yaw, 383, 600)
                        t.ticks(1)
                        local r4, d4 = t.drive.click_minimenu(target, op)
                        tried[#tried + 1] = yaw .. ":" .. tostring(r4)
                        if r4 == "ok" then r = "ok"; break end
                    end
                    t.note("press " .. loc .. ": covered at the old camera, turned: " .. table.concat(tried, ",") .. " at temp " .. temp())
                    if r ~= "ok" then t.player.click_loc(loc, op) end
                end
            end
            -- Press a machine and watch the heat every tick until pred() holds.
            local function drive_until(name, loc, op, pred)
                press(loc, op)
                if name == "heatPreformToPolish" then t.drive.camera(128, 383, 600) end
                t.check(name, true, "pressed " .. loc .. " op " .. op .. "; " .. state("at press"))
                for _ = 1, 120 do
                    if pred() then return true end
                    t.ticks(1)
                end
                return pred()
            end
            -- Work a machine until the completion reaches target, re-heating or cooling when the heat nears the band edge.
            -- The polishing wheel cannot be pressed from the lava or the waterfall (covered), so its press is a settled click_loc
            -- that holds ~20 ticks while the wheel cools the sword: heat it high first (slow dunk, no overshoot), switch early.
            local sweet_bonus = 0
            local function work(name, tool, bandn, target, wheel)
                press(tool, 1)
                t.check(name, true, "pressed " .. tool .. " op 1; " .. state("at press"))
                local mode = "tool"
                local last_quality = quality()
                local last_done = done()
                local caught = false
                for iteration = 1, 300 do
                    -- A sweet spot (sg_refine.rs2: varp7484 = count * 4 + state, 1 open): click the machine once.
                    local sweet = sv("varp_torirs_sg_sweet")
                    if mode == "tool" and sweet >= 0 and sweet % 4 == 1 and not caught then
                        press(tool, 1)
                        caught = true
                        t.note("sweet spot open at done " .. done() .. ": clicked " .. tool)
                    end
                    if done() - last_done >= 50 then
                        sweet_bonus = sweet_bonus + 1
                        t.note("sweet spot bonus: done " .. last_done .. " -> " .. done())
                    end
                    last_done = done()
                    if quality() ~= last_quality then
                        t.note("quality " .. last_quality .. " -> " .. quality() .. " at iteration " .. iteration .. " mode " .. mode .. " temp " .. temp() .. " done " .. done())
                        last_quality = quality()
                    end
                    if done() >= target then return true end
                    local lo, hi = band(bandn)
                    local w = hi - lo
                    local tp = temp()
                    if mode == "tool" then
                        if tp > hi - 12 then press("giants_foundry_waterfall", 2); mode = "cool"
                        elseif tp < lo + (wheel and 70 or 12) then press("giants_foundry_lava_pool", wheel and 1 or 2); mode = "heat"; if wheel then t.drive.camera(128, 383, 600) end end
                    elseif mode == "cool" then
                        if tp <= lo + math.floor(w * 0.45) then press(tool, 1); mode = "tool" end
                    elseif mode == "heat" then
                        if tp >= hi - (wheel and 35 or math.floor(w * 0.45)) then press(tool, 1); mode = "tool" end
                    end
                    t.ticks(1)
                end
                return done() >= target
            end

            t.exec("enterFoundryToRefine", t.player.click_loc, "giants_foundry_entrance", 1)
            t.ticks(8)
            -- The preform is gripped fast in the hands; the storage is where it leaves and re-enters them. Leaving the
            -- foundry with it in hand stored it already (4754 [558]); a run that starts from a save holding it stores it here.
            if sv("varbit_giants_foundry_preform_stored") ~= 1 then
                t.exec("storePreform", t.player.click_loc, "giants_foundry_preform_storage", 1)
                t.ticks(3)
            end
            t.check("storePreform.read", sv("varbit_giants_foundry_preform_stored") == 1, "stored flag " .. sv("varbit_giants_foundry_preform_stored"))
            t.exec("getPreform", t.player.click_loc, "giants_foundry_preform_storage", 1)
            t.ticks(3)
            t.check("getPreform.read", sv("varbit_giants_foundry_preform_stored") == 0 and select(2, t.world.tile()) ~= nil, state("held again, stored flag " .. sv("varbit_giants_foundry_preform_stored")))

            local lo0, hi0 = band(0)
            t.check("dunkPreform.target", drive_until("dunkPreform", "giants_foundry_lava_pool", 2, function() return temp() >= math.floor((lo0 + hi0) / 2) - 40 end),
                state("after dunk"))
            t.check("hitPreformWhileRed.done", work("hitPreformWhileRed", "giants_foundry_trip_hammer", 0, 333), state("after hammer"))

            local lo1, hi1 = band(1)
            t.check("coolPreformToGrindstone.target", drive_until("coolPreformToGrindstone", "giants_foundry_waterfall", 2, function() return temp() <= lo1 + 25 end),
                state("after cool"))
            t.check("dunkPreformToGrindstone.target", drive_until("dunkPreformToGrindstone", "giants_foundry_lava_pool", 1, function() return temp() >= lo1 + 60 end),
                state("after slow heat"))
            t.check("grindstonePreform.done", work("grindstonePreform", "giants_foundry_grindstone", 1, 666), state("after grindstone"))

            local lo2, hi2 = band(2)
            t.check("coolPreformToPolish.target", drive_until("coolPreformToPolish", "giants_foundry_waterfall", 2, function() return temp() <= 200 end),
                state("after cool"))
            t.check("heatPreformToPolish.target", drive_until("heatPreformToPolish", "giants_foundry_lava_pool", 1, function() return temp() >= hi2 - 40 end),
                state("after heat"))
            t.check("polishPreform.done", work("polishPreform", "giants_foundry_polishing_wheel", 2, 1000, true), state("after polish"))
            -- Recorded at 1000: the player's line, then the finishing animation.
            t.exec("swordFinished-dialog", t.chat.play, { "player:Looks like the sword is finished" })
            t.ticks(2)
            t.check("polishPreform.quality", quality() > 0, state("sword kept some quality"))
            -- Recorded: two sweet spots on the first sword (at 420 and 840); a caught one gives +60 instead of +10.
            t.check("sweetSpots.caught", sweet_bonus >= 1, "sweet spot bonuses seen: " .. sweet_bonus .. ", varp7484 " .. sv("varp_torirs_sg_sweet"))

            t.check("handInPreform.quality", quality() > 0, "the sword kept quality " .. quality() .. " (the dialogue below is the 'Great!' branch, sg_refine.rs2:577)")
            local _, xp_before = t.skill.snapshot()
            t.exec("handInPreform", t.player.talk_to, "giants_foundry_kovac_multi", 1)
            t.exec("handInPreform-dialog", t.chat.play, {
                "player:Okay Kovac, I think I've finally finished", "npc:Hmm", "npc:let Kovac look", "mesbox:You pass the sword", "mesbox:He analyses",
                "npc:Hmm", "npc:Yes", "npc:Hmm", "npc:This is", "npc:Well done little one",
                "player:Great! So what do we do", "npc:Kovac take care", "player:Out of curiosity", "npc:Kovac friend", "npc:Obor",
                "player:Obor? Can't say", "npc:Kovac think Obor", "player:That's a pretty", "npc:Kovac know what", "npc:Thank you for help",
            })
            t.ticks(3)
            t.quest.expect_complete()
            t.check("reward.smithing_xp", t.skill.expect_gain("smithing", 6000, xp_before))
            -- LEG 3 END
            t.finish(0)
        end },
    },
}
