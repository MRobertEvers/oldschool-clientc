-- Heroes' Quest, the Black Arm side: the route RSProx index 4731 records
-- (rev 243, start to finish), page for page:
--   Achietties [485..497] -> Katrine [3102..3136] -> Grubor's door
--   [3479..3522] -> Trobert [3569..3615] -> Garv in black armour
--   [4315..4323] -> Grip [4615..4899] -> the attack refused [5166..5179] ->
--   the drinks cabinet lure [5107..5129] -> (the Phoenix partner kills Grip,
--   4732 [691..741]: ::hero_partner_kill stands in) -> the keyring [5298] ->
--   the treasure door [5339] -> the candlestick chest [5346..5354] ->
--   Katrine's armband [5451..5463] -> Achietties [5578..5588].
-- The feather and the eel are the other legs (test/quests/hero.lua earns
-- both for real); this test is given them in setup.
--
-- Travel: gotos only onto open outdoor tiles; every door is pressed.

return {
    id = "hero_blackarm",
    fixture = "fresh_lumbridge.ini",
    max_frames = 200000,
    setup = {
        "::clearinv",
        "::setvar varp101_qp 55", -- prerequisite quest points
        "::setvar varp147_zanaris 6", -- Lost City complete
        "::setvar varp176_dragonquest 10", -- Dragon Slayer I complete
        "::setvar varp14_arthur 7", -- Merlin's Crystal complete
        "::setvar varp146_blackarmgang 4", -- Shield of Arrav, Black Arm side, complete (4731 [0]: 4)
        "::setvar varp145_phoenixgang 3", -- the recorder's own Phoenix varp (4731 [0]: 3)
        "::setlevel cooking 53", -- the quest row's levels: no warning box (the recorder met them all)
        "::setlevel fishing 53",
        "::setlevel herblore 25",
        "::setlevel mining 50",
        "::setlevel hitpoints 60",
        "::setlevel defence 10", -- black armour's own requirement
        "::give black_full_helm 1", -- Hartigen's disguise (4731 [4096..4098])
        "::give black_platebody 1",
        "::give black_platelegs 1",
        "::give hot_feather 1", -- the other legs' items (hero.lua earns them)
        "::give lava_eel 1",
        "::give coins 30", -- seaman_lorris's fare to Musa Point
        "::setlevel magic 37",
        "::give lawrune 2",
        "::give airrune 6",
        "::give firerune 1",
        "::give waterrune 1",
    },

    run = function(t)
        local bind_result, bind_detail = t.quest.bind({
            varp = "varp188_heroquest",
            constants = {
                not_started = 0, started = 1,
                blackarm_gangmember_spoken = 7, blackarm_hq_door_unlocked = 8,
                blackarm_id_papers_obtained = 9, blackarm_mansion_unlocked = 10,
                blackarm_id_papers_given = 11, blackarm_looted_chest = 12,
                blackarm_obtained_armband = 13, complete = 15,
            },
            row = "quest_heroes",
            display = "Heroes' Quest",
            points = 1,
        })
        t.step("quest.bind", bind_result == "ok" and "PASS" or "FAIL", bind_detail)
        t.ticks(3)
        t.expect("quest.stage.not_started", t.quest.expect_stage("not_started"))

        local function tile_text(r, tt)
            if r == "ok" and type(tt) == "table" then
                return tt.x .. "," .. tt.z .. "," .. tt.level
            end
            return tostring(r)
        end
        local function await_tile(pred, ticks, what)
            return t.await({
                level = function()
                    local r, tt = t.world.tile()
                    return r == "ok" and pred(tt)
                end,
                note = what .. ": waiting for the landing",
            }, ticks)
        end
        -- A scripted walk-through, graded on the tiles before and after.
        local function cross(name, sym, lx, lz, far_ok, far_desc)
            local br, bt = t.world.tile()
            local cr, cd = t.player.click_loc(sym, 1, { at = { lx, lz } })
            await_tile(far_ok, 10, name)
            local wr, wt = t.world.tile()
            t.check(name, (cr == "ok" or cr == "timeout") and br == "ok" and not far_ok(bt) and wr == "ok" and far_ok(wt),
                "from " .. tile_text(br, bt) .. " click_loc(" .. sym .. " at " .. lx .. "," .. lz .. ") -> " .. tostring(cr) .. " " .. tostring(cd)
                    .. "; world.tile -> " .. tile_text(wr, wt) .. " (want " .. far_desc .. ")")
        end
        -- A swinging door: pressed when its closed leaf stands at x,z.
        -- (a selector with no closed copy there answers no_row and presses
        -- nothing: the door already stands open)
        local function open_if_closed(name, closed_sym, x, z)
            local cr, cd = t.player.click_loc(closed_sym, 1, { at = { x, z } })
            t.note(name .. ": click_loc(" .. closed_sym .. " at " .. x .. "," .. z .. ") -> " .. tostring(cr) .. " " .. tostring(cd))
            t.ticks(2)
        end
        local function teleport(name, spell, want_x, want_z)
            local cr, cd = t.player.cast(spell)
            await_tile(function(tt) return tt.level == 0 and math.abs(tt.x - want_x) <= 2 and math.abs(tt.z - want_z) <= 2 end, 10, name)
            local wr, wt = t.world.tile()
            t.check(name, cr == "ok" and wr == "ok" and math.abs(wt.x - want_x) <= 2 and math.abs(wt.z - want_z) <= 2,
                "cast " .. spell .. " -> " .. tostring(cr) .. " " .. tostring(cd) .. "; landed " .. tile_text(wr, wt))
        end

        -- -----------------------------------------------------------------
        -- Achietties: the start. The Taverley members' east gate first.
        -- -----------------------------------------------------------------
        t.exec("goto-taverleyGate", t.player.goto_tile, 2938, 3450, 0)
        t.player.walk_to(2936, 3450, 10)
        cross("taverleyGate.in", "membergater", 2935, 3450,
            function(tt) return tt.level == 0 and tt.x <= 2935 end, "into Taverley, x <= 2935")
        t.exec("goto-achietties", t.player.goto_tile, 2903, 3510, 0)
        t.exec("talkToAchietties", t.player.talk_to, "achietties")
        t.exec("talkToAchietties-dialog", t.chat.play, {
            "npc:Greetings. Welcome to the Heroes' Guild.",
            "npc:Only the greatest heroes of this land may gain entrance to this guild.",
            "choose:Yes.",
            "player:I'm a hero. May I apply to join?",
            "npc:Well, you seem to meet our initial requirements",
            "npc:The three items required for entrance are:",
            "choose:Any hints on getting the armband?",
            "player:Any hints on getting the thieves armband?",
            "npc:I'm sure you have relevant contacts to find out about that.",
        })
        t.expect("quest.stage.started", t.quest.expect_stage("started"))
        t.expect("start.message", t.msg.expect("You've started a new quest"))

        -- -----------------------------------------------------------------
        -- Katrine, in the Black Arm Gang's Varrock house (3185,3386; its
        -- door fai_varrock_poor_door 3190,3384).
        -- -----------------------------------------------------------------
        t.exec("goto-katrineStreet", t.player.goto_tile, 3193, 3384, 0)
        open_if_closed("katrineDoor.open", "fai_varrock_poor_door", 3190, 3384)
        t.exec("talkToKatrine-1", t.player.talk_to, "katrine")
        t.exec("talkToKatrine-1-dialog", t.chat.play, {
            "player:Hey.",
            "npc:Hey.",
            "choose:Is there any way I can get the rank of master thief?",
            "player:Is there any way I can get the rank of master thief?",
            "npc:Master thief? Ain't we the ambitious one!",
            "npc:Well, you're gonna have to do something pretty",
            "player:Anything you can suggest?",
            "npc:Well, some of the MOST coveted prizes",
            "npc:The pirate leader Scarface Pete",
            "npc:His security is VERY good.",
            "npc:We, of course, have gang members",
            "npc:Visit our hideout in the alleyway on Palm Street.",
        })
        t.expect("quest.stage.blackarm_gangmember_spoken", t.quest.expect_stage("blackarm_gangmember_spoken"))
        t.exec("talkToKatrine-2", t.player.talk_to, "katrine")
        t.exec("talkToKatrine-2-dialog", t.chat.play, {
            "player:Hey.",
            "npc:Hey.",
            "choose:So I'm part of the gang now?",
            "player:So I'm part of the gang now?",
            "npc:You are, but don't make me regret it.",
            "player:Imagine doing something like that!",
        })

        -- -----------------------------------------------------------------
        -- To Brimhaven: seaman_lorris to Musa Point, the members' gate.
        -- -----------------------------------------------------------------
        t.exec("goto-seaman", t.player.goto_tile, 3028, 3221, 0)
        t.exec("talkToSeaman", t.player.talk_to, "seaman_lorris", 1)
        t.exec("talkToSeaman-dialog", t.chat.play, {
            "npc:Do you want to go on a trip to Karamja?",
            "npc:The trip will cost you 30 coins.",
            "options",
            "choose:Yes please.",
            "player:Yes please.",
        })
        await_tile(function(tt) return tt.x == 2956 and tt.z == 3146 end, 14, "seaman")
        t.exec("goto-karamjaGate", t.player.goto_tile, 2818, 3182, 0)
        t.player.walk_to(2817, 3182, 10)
        cross("karamjaGate.cross", "membergatel", 2816, 3182,
            function(tt) return tt.level == 0 and tt.x <= 2815 end, "west of the gate in Brimhaven, x <= 2815")

        -- -----------------------------------------------------------------
        -- Grubor: the password through the door (grubordoor 2811,3170).
        -- -----------------------------------------------------------------
        t.exec("goto-gruborDoor", t.player.goto_tile, 2809, 3170, 0)
        t.player.walk_to(2810, 3170, 10)
        t.exec("gruborDoor.knock", t.player.click_loc, "grubordoor", 1, { at = { 2811, 3170 } })
        t.exec("gruborDoor.wrong-dialog", t.chat.play, {
            "npc:Yes? What do you want?",
            "choose:Black cat.",
            "player:Black cat.",
            "npc:Eh? What are you on about? Go away!",
        })
        t.expect("quest.stage.still7", t.quest.expect_stage("blackarm_gangmember_spoken"))
        t.exec("gruborDoor.knock2", t.player.click_loc, "grubordoor", 1, { at = { 2811, 3170 } })
        t.exec("gruborDoor.password-dialog", t.chat.play, {
            "npc:Yes? What do you want?",
            "choose:Four leaved clover.",
            "player:Four leaved clover.",
            "npc:Oh, you're one of the gang are you?",
            "mesbox:You hear the door being unbarred from inside.",
        })
        t.expect("quest.stage.blackarm_hq_door_unlocked", t.quest.expect_stage("blackarm_hq_door_unlocked"))
        cross("gruborDoor.in", "grubordoor", 2811, 3170,
            function(tt) return tt.level == 0 and tt.x >= 2811 end, "inside the hideout, x >= 2811")

        -- -----------------------------------------------------------------
        -- Trobert: the plan and Hartigen's papers.
        -- -----------------------------------------------------------------
        t.exec("talkToTrobert", t.player.talk_to, "trobert")
        t.exec("talkToTrobert-dialog", t.chat.play, {
            "npc:Hi. Welcome to our Brimhaven headquarters.",
            "choose:So can you help me get Scarface Pete's candlesticks?",
            "player:So can you help me get Scarface Pete's candlesticks?",
            "npc:Well, we have made some progress there.",
            "npc:Grip was taking on a new deputy called Hartigen",
            "npc:We managed to waylay him on the journey here",
            "choose:I volunteer to undertake that mission!",
            "player:I volunteer to undertake that mission!",
            "npc:Good good. Here's the I.D. papers.",
        })
        t.expect("quest.stage.blackarm_id_papers_obtained", t.quest.expect_stage("blackarm_id_papers_obtained"))
        t.expect("trobert.papers", t.inv.await("id_papers", 1, 5))
        t.player.walk_to(2811, 3170, 20)
        cross("gruborDoor.out", "grubordoor", 2811, 3170,
            function(tt) return tt.level == 0 and tt.x == 2810 and tt.z == 3170 end, "back in the alley, 2810,3170")

        -- -----------------------------------------------------------------
        -- Garv: refused without the armour, let in with it and the papers.
        -- -----------------------------------------------------------------
        t.exec("goto-garvDoor", t.player.goto_tile, 2774, 3185, 0)
        t.player.walk_to(2774, 3187, 10)
        t.exec("garvDoor.noArmour", t.player.click_loc, "garvdoor", 1, { at = { 2774, 3187 } })
        t.exec("garvDoor.noArmour-dialog", t.chat.play, {
            "npc:Oi! Where do you think you're going pal?",
            "player:Hi. I'm Hartigen. I've come to work here.",
            "npc:Hartigen the Black Knight? I don't think so.",
        })
        t.exec("equipHelm", t.player.equip, "black_full_helm")
        t.exec("equipBody", t.player.equip, "black_platebody")
        t.exec("equipLegs", t.player.equip, "black_platelegs")
        t.exec("garvDoor.disguised", t.player.click_loc, "garvdoor", 1, { at = { 2774, 3187 } })
        t.exec("garvDoor.disguised-dialog", t.chat.play, {
            "npc:Oi! Where do you think you're going pal?",
            "player:Hi. I'm Hartigen. I've come to work here.",
            "npc:I assume you have your I.D. papers then?",
            "npc:You'd better come in then. Grip will want to talk to you.",
        })
        t.expect("quest.stage.blackarm_mansion_unlocked", t.quest.expect_stage("blackarm_mansion_unlocked"))
        cross("garvDoor.in", "garvdoor", 2774, 3187,
            function(tt) return tt.level == 0 and tt.z >= 3188 end, "inside the mansion, z >= 3188")

        -- -----------------------------------------------------------------
        -- Grip: the papers, the duties, the key.
        -- -----------------------------------------------------------------
        t.exec("talkToGrip-1", t.player.talk_to, "grip")
        t.exec("talkToGrip-1-dialog", t.chat.play, {
            "player:Hi there. I am Hartigen. reporting for duty as your new deputy sir!",
            "npc:Ah good, at last.",
            "npc:I'll get your hours and duty roster sorted out",
            "player:Right here sir!",
            "mesbox:You hand the ID papers over to Grip.",
            "choose:So what do my duties involve?",
            "npc:You'll have various guard related duties",
            "npc:you'll need to take over as head guard here.",
            "npc:me anytime soon!",
            "mesbox:Grip laughs to himself at the thought.",
            "choose:Anything I can do now?",
            "player:Anything I can do now?",
            "npc:Hmm. Well, you could find out what this key opens",
            "mesbox:Grip hands you a key.",
        })
        t.expect("quest.stage.blackarm_id_papers_given", t.quest.expect_stage("blackarm_id_papers_given"))
        t.expect("grip.key", t.inv.await("misc_key", 1, 5))
        t.expect("grip.papersGone", t.inv.expect_absent("id_papers"))

        -- 4731 [5166..5179]: the deputy cannot fight him.
        t.player.attack("grip", 2, 10)
        t.exec("attackGrip.refused-dialog", t.chat.play, {
            "player:I can't attack the head guard here!",
            "mesbox:Perhaps you need another player's help...?",
        })

        -- -----------------------------------------------------------------
        -- The drinks cabinet (gripcbshut 2775,3196): the guard's warning,
        -- and going ahead lures Grip in (grip.rs2 ~hero_grip_lure).
        -- -----------------------------------------------------------------
        open_if_closed("cabinetRoomDoor.open", "poordoor", 2777, 3196)
        local g0r, g0 = t.npc.nearest("grip", 15)
        t.exec("openCabinet", t.player.click_loc, "gripcbshut", 1, { at = { 2775, 3196 } })
        t.exec("openCabinet-dialog", t.chat.play, {
            "npc:I don't think Mr Grip will like you opening that.",
            "choose:He won't notice me having a quick look.",
            "player:He won't notice me having a quick look.",
        })
        local lured = t.await({
            level = function()
                local r, g = t.npc.nearest("grip", 15)
                return r == "ok" and g ~= nil and g.x == 2777 and g.z >= 3194
            end,
            note = "Grip walking up the doorway column toward 2777,3198",
        }, 14)
        local g1r, g1 = t.npc.nearest("grip", 15)
        -- Toward 2777,3198 (4731 [5136]); a pirate guard standing in the
        -- column stops him short, as Jagex's does ([5231]: at 2777,3197 with
        -- a guard on 2777,3198), so the row asks for the doorway, not the tile.
        t.check("cabinet.lure", lured == "ok",
            "Grip " .. (g0 and (g0.x .. "," .. g0.z) or tostring(g0r)) .. " -> "
                .. (g1 and (g1.x .. "," .. g1.z) or tostring(g1r)) .. " (want x 2777, z >= 3194: out of his room up the doorway column)")

        -- The Phoenix partner's kill (4732 [691..741]) and the keyring.
        local kr, kd = t.cheat("::hero_partner_kill")
        t.check("hero_partner_kill.cheat", kr == "ok", "t.cheat(::hero_partner_kill) -> " .. tostring(kr) .. " " .. tostring(kd))
        t.ticks(2)
        t.exec("takeKeys", t.player.click_obj, "grip_keys")
        t.expect("grip.keys", t.inv.await("grip_keys", 1, 10))

        -- -----------------------------------------------------------------
        -- The treasure room (pete_treasuredoor 2764,3197): by the west rooms.
        -- -----------------------------------------------------------------
        open_if_closed("westDoor1.open", "poshdoor", 2771, 3189)
        open_if_closed("westDoor2.open", "poshdoor", 2767, 3194)
        t.player.walk_to(2763, 3197, 30)
        t.exec("treasureDoor.locked", t.player.click_loc, "pete_treasuredoor", 1, { at = { 2764, 3197 } })
        t.expect("treasureDoor.lockedLine", t.msg.expect("The door is locked."))
        t.check("treasureDoor.tabInventory", t.ui.tab("inventory") == "ok", "t.ui.tab(inventory)")
        t.ticks(2)
        local door_target = t.player.by_symbol("loc", "pete_treasuredoor")
        local ur, ud = t.player.use_on("grip_keys", door_target)
        await_tile(function(tt) return tt.x >= 2764 end, 6, "treasureDoor")
        local tr, tt2 = t.world.tile()
        t.check("treasureDoor.in", tr == "ok" and tt2.x >= 2764 and tt2.z >= 3197,
            "use_on(grip_keys, pete_treasuredoor) -> " .. tostring(ur) .. " " .. tostring(ud) .. "; tile " .. tile_text(tr, tt2))
        t.expect("treasureDoor.line", t.msg.expect("Grip's key unlocks the door."))

        t.exec("openCandleChest", t.player.click_loc, "shutcandlechest", 1, { at = { 2766, 3199 } })
        t.expect("candleChest.opened", t.msg.expect("You open the chest."))
        t.ticks(2)
        t.exec("searchCandleChest", t.player.click_loc, "opencandlechest", 1, { at = { 2766, 3199 } })
        t.exec("searchCandleChest-dialog", t.chat.play, {
            "mesbox:You find two candlesticks in the chest.",
        })
        t.expect("quest.stage.blackarm_looted_chest", t.quest.expect_stage("blackarm_looted_chest"))
        local cr, cc = t.inv.count("petecandlestick")
        t.check("candleChest.two", cr == "ok" and cc == 2, "inv.count(petecandlestick) -> " .. tostring(cr) .. " " .. tostring(cc) .. " (want 2)")

        -- -----------------------------------------------------------------
        -- Katrine: the armband.
        -- -----------------------------------------------------------------
        teleport("varrockTeleport", "varrock_teleport", 3213, 3424)
        t.exec("goto-katrineStreet-2", t.player.goto_tile, 3193, 3384, 0)
        open_if_closed("katrineDoor.open2", "fai_varrock_poor_door", 3190, 3384)
        t.exec("talkToKatrine-3", t.player.talk_to, "katrine")
        t.exec("talkToKatrine-3-dialog", t.chat.play, {
            "choose:I have a candlestick now.",
            "player:I have a candlestick now!",
            "npc:Wow.... is... it REALLY it?",
            "npc:This really is a FINE bit of thievery.",
            "npc:Us thieves have been trying to get hold of this one",
            "npc:You wanted to be ranked as a master thief",
            "mesbox:Katrine gives you a master thief armband.",
        })
        t.expect("quest.stage.blackarm_obtained_armband", t.quest.expect_stage("blackarm_obtained_armband"))
        t.expect("katrine.armband", t.inv.await("master_thief_armband", 1, 5))

        -- -----------------------------------------------------------------
        -- Achietties: the hand-in (Falador, then the south gate).
        -- -----------------------------------------------------------------
        teleport("faladorTeleport", "falador_teleport", 2965, 3379)
        t.exec("goto-taverleySouthGate", t.player.goto_tile, 2933, 3317, 0)
        t.player.walk_to(2933, 3319, 10)
        cross("taverleyGate.south", "membergater", 2933, 3320,
            function(tt) return tt.level == 0 and tt.z >= 3320 end, "into Taverley, z >= 3320")
        t.exec("goto-achietties-2", t.player.goto_tile, 2903, 3510, 0)
        t.exec("achietties.handIn", t.player.talk_to, "achietties")
        t.exec("achietties.handIn-dialog", t.chat.play, {
            "npc:Greetings. Welcome to the Heroes' Guild.",
            "npc:How goes thy quest adventurer?",
            "player:I have all the required items.",
            "npc:I see that you have. Well done;",
            "player:W-what? What do you mean? There's MORE???",
            "npc:I'm sorry, I was just having a little fun with you.",
            "npc:Congratulations! You have completed the Heroes' Guild entry requirements!",
        })
        t.ticks(3)
        t.quest.expect_complete()
        t.expect("reward.armbandConsumed", t.inv.expect_absent("master_thief_armband"))
    end,
}
