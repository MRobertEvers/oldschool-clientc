-- Legends' Quest (quest_legends), a 9-leg relay (docs/quest_authoring/relay.md); ladder:
-- python3 tools/quest_gate/ladder.py legends --leg K. Each leg is self-contained: it shares no local
-- with another leg (a resumed leg never ran the others).
--
-- Quest Helper legendsquest requirements: the guard (legends_guard.rs2 legends_guard_eligible) reads
-- the Family Crest / Shilo Village / Underground Pass varps and qp; quest_cheat.rs2 has no ::complete
-- arm for those three, so they are staged with ::setvar on the varps the guard reads (prerequisite
-- quests only, never legendsquest).
--
-- Travel (door rule, owner 2026-10-03/b70; every closed space and island crossing by its own click):
--   * Lumbridge -> the guild: the Taverley members' gate membergater 2933,3320 is the only walk west
--     (reach.py 3206,3233 -> 2933,3318 REACH 388; 2933,3322 -> 2728,3345 REACH 610), pressed by cross_gate.
--   * The guild grounds sit behind the mithril gates legendsguildgatel 2728,3349 (legends_gate.rs2
--     open_legends_gate -> legends_double_door_use, a walk-through that carries the player): cross_gate
--     out and in; Radimus's hut door poshdoor 2726,3368 is pass_door in and out.
--   * Karamja is an island: captain_barnaby at Ardougne 2678,3275 (30 coins, deck 2775,3234,1 at
--     Brimhaven, totem.lua), the gangplank ardougneshipplank_off ashore, then overland to the jungle's
--     north edge 2795,2943 (reach.py 2772,3229 -> 2795,2943 REACH 357, no door) and the dense band cut
--     through (jungle_tree.rs2, legends_cut_jungle below).
--   * Out of a cave or the Viyeldi caves and home from Karamja: Camelot Teleport (Magic 56 staged for
--     the quest's own trials), landing 2757,3478; Seers -> Ardougne's pier REACH 282, Seers -> the guild
--     gate REACH 172 (both doors shut).
--   * The bowl is forged at Tai Bwo Wannai's anvil 2790,3101 (reach.py 2772,3234 -> 2790,3100 REACH 180,
--     2790,3100 -> 2795,2943 REACH 214), any anvil serving (smithing.rs2:274 -> quest_legends.rs2:1287).
-- Setup's 120 coins pay four fares (legs 1, 4, 7, 9); 20 air and 4 of the 6 law runes pay four
-- Camelot Teleports (legs 4, 7, 9, 10), the other 2 law runes are the marked wall's S-M-E-L-L.

-- A paid sailing Ardougne -> Brimhaven (ardougne_east_thin.rs2 captain_barnaby, as totem.lua), then the
-- gangplank ashore. No state is kept: every leg passes its own t.
local function legends_barnaby_to_brimhaven(t, name)
    t.exec("goto-" .. name .. ".barnaby", t.player.goto_tile, 2678, 3275, 0)
    local _, coins_before = t.inv.count("coins")
    t.exec(name .. ".barnaby", t.player.talk_to, "captain_barnaby", 1)
    t.exec(name .. ".barnaby-dialog", t.chat.play, {
        "npc:Do you want to go on a trip to Brimhaven?",
        "npc:The trip will cost you 30 coins.",
        "options",
        "choose:Yes please.",
        "player:Yes please.",
    })
    t.expect(name .. ".barnaby.paid", t.msg.expect("pay the 30 coins and board the ship"))
    local r, d = t.await({
        level = function() return t.chat.kind() == "mesbox" end,
        note = name .. ": the arrival mesbox after p_delay(2) + telejump",
    }, 15)
    t.step(name .. ".barnaby.sail", r == "ok" and "PASS" or "FAIL",
        "await(chat.kind() == mesbox) -> " .. tostring(r) .. " " .. tostring(d))
    t.exec(name .. ".barnaby.arrive", t.chat.play, { "mesbox:The ship arrives at Brimhaven." })
    local dr, deck = t.world.tile()
    local _, coins_after = t.inv.count("coins")
    t.check(name .. ".barnaby.onDeck", dr == "ok" and deck.level == 1 and math.abs(deck.x - 2775) <= 2
            and math.abs(deck.z - 3234) <= 2 and (coins_before or 0) - (coins_after or 0) == 30,
        "tile " .. tostring(deck and deck.x) .. "," .. tostring(deck and deck.z) .. "," .. tostring(deck and deck.level)
            .. " (want the deck 2775,3234,1), coins " .. tostring(coins_before) .. " -> " .. tostring(coins_after) .. " (want -30)")
    t.exec(name .. ".disembark", t.player.climb, { loc = "ardougneshipplank_off", op_name = "Cross",
        at = { 2774, 3234, 1 }, dest = { 2772, 3234, 0 }, slack = 2 })
end

-- Camelot Teleport (magic_spells.dbrow: 5 air, 1 law), landing 2757,3478 (teleport.rs2 map_findsquare).
local function legends_camelot_teleport(t, name)
    t.player.teleport_cast("camelot_teleport", { 2757, 3478, 0 }, { name = name,
        runes = { { "airrune", 5 }, { "lawrune", 1 } }, where = "Camelot, tele_coord 0_43_54_5_22" })
end

-- kharazi_dense_jungle (legends_zones.dbrow): chop the jungle loc straight ahead (jungle_tree.rs2 moves
-- the player two tiles through it); a free tile ahead is walked. South: until z < 2934; north: z > 2942.
local function legends_cut_jungle(t, name, want_south, limit)
    local symbols = { "kharazi_jungle_plant1", "kharazi_jungle_plant2", "kharazi_jungle_tree1",
                      "kharazi_jungle_tree2", "kharazi_jungle_tree_logs" }
    local dz = want_south and -1 or 1
    local stuck = 0
    for i = 1, limit do
        local _, tile = t.world.tile()
        if want_south and tile.z < 2934 then return true end
        if (not want_south) and tile.z > 2942 then return true end
        local pressed = false
        for _, symbol in ipairs(symbols) do
            if t.world.loc_near(symbol, 1) == "ok" then
                local result, detail = t.player.click_loc(symbol, 1, { at = { tile.x, tile.z + dz } })
                if result == "ok" then
                    t.step(name .. "-chop-" .. i, result == "ok" and "PASS" or "FAIL", symbol .. " at " .. tile.x .. "," .. (tile.z + dz) .. ": " .. tostring(detail))
                    pressed = true
                    break
                end
            end
        end
        if not pressed then
            local walked = t.player.walk_to(tile.x, tile.z + dz, 10)
            t.step(name .. "-walk-" .. i, walked == "ok" and "PASS" or "FAIL",
                "walk to " .. tile.x .. "," .. (tile.z + dz) .. ": " .. tostring(walked))
        end
        local moved = t.await({ level = function()
            local _, now = t.world.tile()
            return now.x ~= tile.x or now.z ~= tile.z
        end, note = "moved" }, 40)
        if moved ~= "ok" then
            -- a cut whose woodcutting roll missed leaves the player standing: the next pass cuts again.
            -- jungle_tree.rs2: "This way is blocked off" when the tile two ahead is blocked; after a
            -- second miss in a row side-step one column (whichever side is open) and cut there instead
            stuck = stuck + 1
            if stuck % 2 == 0 then
                local tried = {}
                local stepped = false
                for _, side in ipairs({ 1, -1 }) do
                    local sidestep = t.player.walk_to(tile.x + side, tile.z, 10)
                    tried[#tried + 1] = (tile.x + side) .. "," .. tile.z .. " " .. tostring(sidestep)
                    if sidestep == "ok" then stepped = true break end
                end
                t.step(name .. "-sidestep-" .. i, stepped and "PASS" or "FAIL",
                    "stuck twice at " .. tile.x .. "," .. tile.z .. ", side-step: " .. table.concat(tried, "; "))
            end
        else
            stuck = 0
        end
    end
    local _, last = t.world.tile()
    if want_south then return last.z < 2934 end
    return last.z > 2942
end

-- jungle_tree.rs2 hands out a log per cut that rolls one: drop them, a full backpack swallows a quest
-- item later (b70: the forester's bullroarer, jungle_forester.rs2, and Ungadulu's Holy Force,
-- ungadulu.rs2:536-539, were both added to a pack the logs had filled)
local function legends_drop_logs(t, name)
    local _, logs_before = t.inv.count("logs")
    for _ = 1, 12 do
        local _, n = t.inv.count("logs")
        if (n or 0) == 0 then break end
        t.player.drop("logs")
        t.ticks(1)
    end
    local _, logs_after = t.inv.count("logs")
    t.check(name .. ".logsDropped", (logs_after or 0) == 0, "logs from the jungle cuts " .. tostring(logs_before)
        .. " -> " .. tostring(logs_after))
end

-- The newest n chat lines as text (t.msg.last answers a list of {text=...} rows, newest first).
local function legends_last_lines(t, n)
    local _, rows = t.msg.last(n)
    local out = {}
    for _, row in ipairs(type(rows) == "table" and rows or {}) do
        out[#out + 1] = type(row) == "table" and tostring(row.text) or tostring(row)
    end
    return table.concat(out, " | ")
end

-- The Viyeldi caves from the winch landing to the furnace side: three rocky ledges and three climbing
-- rocks (quest_legends.rs2:1459-1665), each asking before the crossing. Each obstacle is graded on the
-- far side the first trip reached (rocky_ledge -> z 4717-4718, ledge1 -> 2378,4728, ledge2 -> x >= 2381,
-- climbrock1 -> 2388,4728, climbrock2 -> 2390,4723, climbrock3 -> 2390,4717); a slip
-- (quest_legends.rs2:1564 "You slip and fall!") throws the player off the path, so the source tile is
-- walked to again before the next press. A rock crossed from its far side climbs without a question.
local function legends_viycaves_forward(t, prefix, settle_chat)
    local crossings = {
        { ob = "rocky_ledge", src = { 2377, 4712 }, past = function(tt) return tt.z >= 4716 and tt.z < 4726 end },
        { ob = "rocky_ledge1", src = { 2377, 4717 }, past = function(tt) return tt.z >= 4727 end },
        { ob = "rocky_ledge2", src = { 2378, 4728 }, past = function(tt) return tt.x >= 2381 end },
        { ob = "viycaves_climbrock1", src = { 2382, 4728 }, past = function(tt) return tt.x >= 2388 and tt.z >= 4726 end },
        { ob = "viycaves_climbrock2", src = { 2388, 4728 }, past = function(tt) return tt.x >= 2389 and tt.z <= 4723 and tt.z >= 4719 end },
        { ob = "viycaves_climbrock3", src = { 2390, 4723 }, past = function(tt) return tt.z <= 4717 end },
    }
    -- A slip off climbrock1 or climbrock2 drops the player into the gully below the path (seen at
    -- 2386,4724 and 2385,4721), which runs on to climbrock3's far side (reach.py 2386,4724 ->
    -- 2390,4717 REACH 23, doors shut; 2390,4717 -> the barrier 2421,4693 REACH 75): from there the
    -- fall itself carried the player past the rocks still ahead, and the gully is walked out.
    local function in_gully(tt)
        return tt.x >= 2383 and tt.x <= 2388 and tt.z >= 4719 and tt.z <= 4726
    end
    for _, c in ipairs(crossings) do
        local _, from = t.world.tile()
        local presses = 0
        if in_gully(from) and string.find(c.ob, "climbrock", 1, true) then
            local walked = t.player.walk_to(2390, 4717, 30)
            local _, out = t.world.tile()
            t.check(prefix .. c.ob, out.x == 2390 and out.z == 4717, "fell from the previous rock into the gully at "
                .. from.x .. "," .. from.z .. ", walked out past " .. c.ob .. " to " .. out.x .. "," .. out.z
                .. " (" .. tostring(walked) .. ")")
            goto continue
        end
        for attempt = 1, 8 do
            local _, here = t.world.tile()
            if c.past(here) or (in_gully(here) and string.find(c.ob, "climbrock", 1, true)) then break end
            if math.abs(here.x - c.src[1]) > 1 or math.abs(here.z - c.src[2]) > 1 then
                t.player.walk_to(c.src[1], c.src[2], 30)
            end
            t.player.click_loc(c.ob, 1)
            presses = presses + 1
            if t.await({ level = function() return t.chat.kind() ~= "none" end, note = "crossing page" }, 5) == "ok" then
                local _, kind = t.chat.drain({ stop_at = "options", max_pages = 10 })
                if kind == "options" then
                    t.chat.choose("/Yes/")
                    t.ticks(1)
                end
                settle_chat(prefix .. c.ob .. "-settle-" .. attempt)
            end
            t.ticks(4)
        end
        do
            local _, to = t.world.tile()
            if in_gully(to) and string.find(c.ob, "climbrock", 1, true) then
                -- this rock's press slipped: the gully carries on past it (see above)
                local walked = t.player.walk_to(2390, 4717, 30)
                local _, out = t.world.tile()
                t.check(prefix .. c.ob, out.x == 2390 and out.z == 4717, from.x .. "," .. from.z .. " -> slipped into the gully at "
                    .. to.x .. "," .. to.z .. " after " .. presses .. " press(es), walked out to " .. out.x .. "," .. out.z
                    .. " (" .. tostring(walked) .. "); last messages: " .. legends_last_lines(t, 2))
            else
                t.check(prefix .. c.ob, c.past(to), from.x .. "," .. from.z .. " -> " .. to.x .. "," .. to.z
                    .. " (the far side) after " .. presses .. " press(es); last messages: " .. legends_last_lines(t, 2))
            end
        end
        ::continue::
    end
end

-- Attack and see a hit land: a press whose first hits all miss reads "no hit landed inside N ticks"
-- although the fight is on (b70 legends_b70v killSan), so it is pressed again, at most three times;
-- the row fails only when no press lands a hit while the npc still stands.
local function legends_attack(t, name, symbol, ticks)
    local tried = {}
    local landed = false
    for try = 1, 3 do
        local r, d = t.player.attack(symbol, 2, ticks)
        tried[#tried + 1] = "press " .. try .. ": " .. tostring(r) .. " " .. tostring(d)
        if r == "ok" then landed = true break end
        if t.npc.nearest(symbol, 16) ~= "ok" then break end
    end
    t.check(name, landed, table.concat(tried, " || "))
    return landed
end

-- Eat sharks until hitpoints reach `want` (at most four), so a fight never opens on a low bar (b70
-- second account: Ranalph's fight ended at 7/99 and leg 7 walked into the deathwings at 7).
local function legends_eat_up(t, name, want)
    local _, before = t.skill.read("hitpoints")
    local start = type(before) == "table" and before.level or 0
    local ate = 0
    for _ = 1, 4 do
        local _, hp = t.skill.read("hitpoints")
        local now = type(hp) == "table" and hp.level or 0
        if now >= want then break end
        local _, sharks = t.inv.count("shark")
        if (sharks or 0) == 0 then break end
        t.player.inv_op("shark", 1)
        t.ticks(3)
        ate = ate + 1
    end
    local _, after = t.skill.read("hitpoints")
    local now = type(after) == "table" and after.level or 0
    local _, left = t.inv.count("shark")
    t.check(name .. ".eatUp", now >= want or (left or 0) == 0, "hitpoints " .. start .. " -> " .. now
        .. " (want >= " .. want .. "), ate " .. ate .. " shark(s), " .. tostring(left) .. " left")
end

-- Brimhaven's pier -> the jungle's north edge (x=2795: the cut that worked) -> south through the band.
local function legends_into_jungle(t, name)
    t.exec("goto-" .. name .. ".jungleEdge", t.player.goto_tile, 2795, 2943, 0)
    t.player.walk_to(2795, 2943, 10)
    local crossed = legends_cut_jungle(t, name .. ".band", true, 16)
    local _, at = t.world.tile()
    t.check(name .. ".band", crossed, "cut south through the dense band with the axe and machete: now at "
        .. at.x .. "," .. at.z)
    legends_drop_logs(t, name)
end

return {
    id = "legends",
    fixture = "fresh_lumbridge.ini",
    max_frames = 240000, -- the relay runs ~8000 server ticks; the default budget is ~2000 (run.unfinished names an exhausted one)
    setup = {
        "::clearinv",
        -- prerequisite quests (Quest Helper: Family Crest, Heroes' Quest, Shilo Village, Underground
        -- Pass, Waterfall Quest) and 107 quest points
        "::complete quest_heroes", "::complete quest_waterfall",
        -- Druidic Ritual unlocks Herblore, which the bravery potion (leg 6) needs; it pays 4 quest
        -- points, so it runs before the qp is set and before the quest binds its qp baseline
        "::complete quest_druidicritual",
        "::setvar varp_crestquest ^crest_complete", "::setvar varp_zombiequeen ^zombiequeen_complete",
        "::setvar varp_upass ^upass_complete",
        "::setvar varp_qp 107",
        -- Quest Helper skill requirements: Crafting 50, Herblore 45, Magic 56, Mining 52, Prayer 42,
        -- Smithing 50, Strength 50, Thieving 50, Woodcutting 50, Agility 50
        -- Crafting 70, not 50: each sketch is stat_random(crafting, 100, 250) (radimus_notes.rs2:82), about
        -- two in three at 50; legends_b70x missed the east section five times running and the whole
        -- relay fell through. Crafting is no combat stat; the scripts only gate it at 50.
        "::setlevel crafting 70", "::setlevel woodcutting 50", "::setlevel agility 50",
        -- Mining 70, not 52: every missed swing at a trial boulder drains a Mining level (quest_legends.rs2
        -- legends_boulder_mine: stat_sub(mining, 1, 0), as the OSRS wiki says: "If you fail, your Mining
        -- level will decrease by 1") and below 52 the next boulder refuses, so a few misses at 55 strand
        -- the player between boulders (b70 run 2: stuck at boulder 3 on 51); Mining feeds no combat level
        -- and no dialogue branches on it (only the 52 gate and the journal)
        -- Herblore 80, not 45: the Yommi seed's roll (legends_yommi.rs2, stat_random(herblore, 40, 243))
        -- is about one in two at 45, so the three germinated seeds all died on the second account at 45
        -- and at 60 (b70 content-fix runs); at 65 a two-in-three roll still loses all three seeds about
        -- one run in thirty, at 80 (four in five) about one in a hundred. Herblore is no combat stat and
        -- no dialogue reads it.
        "::setlevel herblore 80", "::setlevel magic 56", "::setlevel mining 70", "::setlevel prayer 60",
        -- Smithing 75, not 50: the bowl is stat_random(smithing, 31, 256) (quest_legends.rs2:1289), a bit over
        -- one in two at 50, and a miss burns one or two of the six bars (about one run in sixteen ends
        -- with no bowl); at 75 about four in five. The scripts only gate Smithing at 50.
        "::setlevel smithing 75", "::setlevel thieving 50", "::setlevel strength 90",
        -- The Kharazi jungle animals attack a character with a fresh 10 hitpoints while the
        -- bullroarer is swung (spinBull died at tick 247); Quest Helper lists combat gear for the
        -- fights of later legs (Nezikchened, the heart-crystal trio), so the character is armed once
        -- Attack/Strength/Defence 90: at 80 a fresh account (legends_b70v) left the source fight at 12/99;
        -- at 75 both accounts ran out of sharks on Ranalph (leg 6 margin), at 70 also on Nezikchened, and
        -- at 60 the character died to him (b70 content-fix runs); no quest_legends script reads the combat level
        -- (grep combat_level / ~player_combat_level: none), so the staging changes no dialogue branch
        "::setlevel hitpoints 99", "::setlevel attack 90", "::setlevel defence 90",
        "::give rune_full_helm 1", "::wield rune_full_helm", "::give rune_chainbody 1", "::wield rune_chainbody",
        "::give rune_platelegs 1", "::wield rune_platelegs", "::give rune_kiteshield 1", "::wield rune_kiteshield",
        "::give rune_scimitar 1", "::wield rune_scimitar",
        -- Quest Helper item requirements for leg 1: any axe, papyrus, charcoal (the machete is
        -- Radimus's cupboard, the map and the Radimus notes come from the quest)
        "::give rune_axe 1", "::give papyrus 10", "::give charcoal 5",
        -- Quest Helper item requirements for leg 2 (enterMossyRockAgain): lockpicks (multiple in
        -- case they break), any pickaxe, Soul/Mind/Earth/Law runes (Law twice: the wall wants
        -- S-M-E-L-L). The seven gems the guide also lists do not fit the 28-slot backpack beside
        -- leg 1's papyrus and charcoal: leg 2 gives them after dropping those (leg.2.pack).
        -- One lockpick: the lock never breaks one (quest_legends.rs2:441-443 is commented out).
        "::give lockpick 1", "::give rune_pickaxe 1",
        "::give soulrune 1", "::give mindrune 1", "::give earthrune 1",
        -- law: 2 for the wall, 4 for the Camelot Teleports; air: the teleports (see Travel above)
        "::give lawrune 6", "::give airrune 20",
        -- four 30-coin fares, Ardougne -> Brimhaven (see Travel above)
        "::give coins 120",
    },
    bind = {
        varp = "varp_legendsquest",
        constants = {
            not_started = 0, started = 1, mapped_jungle = 2, got_bullroarer = 3,
            swung_bullroarer = 4, accepted_rescue_ungadulu = 5,
            complete = 75,
        },
        row = "quest_legends",
        display = "Legends' Quest",
        points = 4,
    },
    legs = {
        { name = "start_and_bullroarer", run = function(t)
            -- LEG 1 BEGIN: talkToGuard
            -- Pages a script opens one after another (p_delay between boxes) are answered by
            -- draining to each options page, choosing, and draining to the end.
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 25 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    local _, rows = t.chat.options()
                    local texts = {}
                    for _, row in ipairs(rows or {}) do
                        texts[#texts + 1] = type(row) == "table" and tostring(row.text) or tostring(row)
                    end
                    t.note("options: " .. table.concat(texts, " / "))
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 25 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end

            local function cross_jungle(name, want_south, limit)
                return legends_cut_jungle(t, name, want_south, limit)
            end

            ---------------------------------------------------------------- 0: the guild guard
            -- the first goto: Lumbridge -> the open ground SOUTH of the Taverley members' gate (reach.py
            -- 3206,3233 -> 2933,3318 REACH 388), the walk-through gate pressed (gates.rs2
            -- member_fencegate_try, as chompybird.lua), then overland to the guild's road (reach.py
            -- 2933,3322 -> 2728,3345 REACH 610, no door)
            t.exec("goto-talkToGuard.memberGate", t.player.goto_tile, 2933, 3318, 0)
            t.exec("talkToGuard.memberGate", t.player.cross_gate, { loc = "membergater", at = { 2933, 3320, 0 },
                near = { 2933, 3318 }, far_ok = function(tile) return tile.z >= 3320 and math.abs(tile.x - 2933) <= 2 end,
                far_desc = "north of the members' gate, z >= 3320", far = { 2933, 3322 } })
            t.exec("goto-talkToGuard", t.player.goto_tile, 2728, 3345, 0)
            t.exec("talkToGuard", t.player.talk_to, "legends_guild_guard1")
            t.exec("talkToGuard-dialog", t.chat.play, {
                "npc:how can I help you",
                "choose:Can I speak to someone in charge?",
                "player:Can I speak to someone in charge",
                "npc:Radimus Erkle is the Grand Vizier",
                "choose:Can I go on the quest?",
                "player:Can I go on the quest",
                "mesbox:scroll of paper",
                "npc:eligible for the quest",
                "choose:Yes, I'd like to talk to Grand Vizier Erkle.",
                "player:I'd like to talk",
                "npc:building on the left",
                "mesbox:unlocks the gate",
                "npc:Good Luck",
            })
            t.ticks(4)
            local _, inside = t.world.tile()
            t.check("talkToGuard-gate", inside.z >= 3350,
                "the guard's gate carried the player inside the guild: tile " .. inside.x .. "," .. inside.z)

            ---------------------------------------------------------------- 0: Radimus Erkle
            local walked = t.player.walk_to(2727, 3368, 30)
            local _, hut = t.world.tile()
            t.check("goto-talkToRadimus", walked == "ok", "walked to the hut door: now at " .. hut.x .. "," .. hut.z)
            -- the hut's door poshdoor 2726,3368 (east wall; reach.py 2727,3368 -> 2725,3368 NEEDS-DOOR)
            t.exec("talkToRadimus-door", t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { 2726, 3368, 0 }, near = { 2727, 3368 }, far = { 2725, 3368 } })
            t.exec("talkToRadimus", t.player.talk_to, "radimus_erkle_hut")
            converse("talkToRadimus-dialog", { "Yes actually, what's involved?", "Yes, it sounds great!" })
            t.ticks(2)
            t.expect("quest.stage.started", t.quest.expect_stage("started"))
            t.exec("talkToRadimus-cupboard", t.player.click_loc, "legends_cupboard", 1)
            t.ticks(2)
            t.exec("talkToRadimus-search", t.player.click_loc, "legends_cupboardopen", 2)
            t.exec("talkToRadimus-machete", t.inv.await, "machette", 1, 10)
            t.chat.drain({ max_pages = 3 })

            ---------------------------------------------------------------- 1: the jungle, the sketch
            -- out of the hut and the guild grounds by their own door and gate, Ardougne's pier, the boat
            -- to Brimhaven (Karamja is an island), overland to the jungle's north edge
            t.exec("enterJungle.hutDoorOut", t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { 2726, 3368, 0 }, near = { 2725, 3368 }, far = { 2727, 3368 } })
            t.player.walk_to(2728, 3351, 30)
            t.exec("enterJungle.guildGateOut", t.player.cross_gate, { loc = "legendsguildgatel", at = { 2728, 3349, 0 },
                near = { 2728, 3350 }, far_ok = function(tile) return tile.z <= 3349 end,
                far_desc = "outside the guild's mithril gates, z <= 3349" })
            legends_barnaby_to_brimhaven(t, "enterJungle")
            t.exec("goto-enterJungle", t.player.goto_tile, 2795, 2943, 0)
            local crossed = cross_jungle("enterJungle", true, 16)
            local _, jungle = t.world.tile()
            t.check("enterJungle", crossed, "cut through the dense band with the axe and machete: now at "
                .. jungle.x .. "," .. jungle.z)
            legends_drop_logs(t, "enterJungle")
            for _, sketch in ipairs({ { "moveToWest", 2791, 2917 }, { "moveToMiddle", 2852, 2915 }, { "moveToEast", 2910, 2916 } }) do
                local step, x, z = sketch[1], sketch[2], sketch[3]
                t.exec("goto-" .. step, t.player.goto_tile, x, z, 0)
                local _, bits_before = t.var.server("varp_torirs_legends_bits")
                local drawn = false
                for try = 1, 8 do
                    t.exec(step .. "-map-" .. try, t.player.inv_op, "thkaramjamap", 2)
                    t.chat.drain({ max_pages = 4 })
                    t.ticks(3)
                    local _, bits_after = t.var.server("varp_torirs_legends_bits")
                    local _, complete = t.inv.count("thkaramjamapcomp")
                    if bits_after ~= bits_before or complete > 0 then
                        t.ticks(3)
                        t.chat.drain({ max_pages = 6 })
                        t.ticks(2)
                        t.chat.drain({ max_pages = 6 })
                        t.check(step, true, "sketch drawn at " .. x .. "," .. z .. " on try " .. try
                            .. ": legends_bits " .. tostring(bits_before) .. " -> " .. tostring(bits_after)
                            .. ", completed maps in the backpack " .. tostring(complete))
                        drawn = true
                        break
                    end
                end
                if not drawn then
                    t.check(step, false, "no sketch progress at " .. x .. "," .. z .. " after 8 tries")
                end
            end
            t.ticks(2)
            t.exec("moveToEast-complete", t.inv.await, "thkaramjamapcomp", 1, 10)
            t.expect("quest.stage.mapped_jungle", t.quest.expect_stage("mapped_jungle"))

            ---------------------------------------------------------------- 2: the forester copies the notes
            t.exec("goto-useNotes", t.player.goto_tile, 2795, 2930, 0)
            local left = cross_jungle("leaveJungle", false, 16)
            local _, north = t.world.tile()
            t.check("useNotes-leave", left, "north of the dense band again: " .. north.x .. "," .. north.z)
            legends_drop_logs(t, "useNotes")
            local forester = t.player.by_symbol("npc", "jungleforester_m")
            t.exec("useNotes-approach", t.player.walk_near, forester, 30)
            t.exec("useNotes", t.player.use_on, "thkaramjamapcomp", forester)
            converse("useNotes-dialog", { "Yes, go ahead make a copy!" })
            t.exec("useNotes-bullroarer", t.inv.await, "bullroarer", 1, 10)
            t.expect("quest.stage.got_bullroarer", t.quest.expect_stage("got_bullroarer"))

            ---------------------------------------------------------------- 3: the bullroarer
            t.exec("goto-enterJungleWithRoarer", t.player.goto_tile, 2795, 2943, 0)
            -- ::goto can land one column west (2794), where the tile two ahead is blocked; the cut
            -- that worked runs down x=2795
            t.player.walk_to(2795, 2943, 10)
            local in_again = cross_jungle("enterJungleWithRoarer", true, 16)
            local _, jungle_again = t.world.tile()
            t.check("enterJungleWithRoarer", in_again, "south of the dense band again with the bullroarer: "
                .. jungle_again.x .. "," .. jungle_again.z)
            t.exec("goto-spinBull", t.player.goto_tile, 2791, 2917, 0)
            -- jungle animals nearby cancel Gujuo (1/6 each): swing up to sixteen times, 14 ticks apart
            local met = false
            local swings = 0
            for i = 1, 16 do
                t.exec("spinBull-" .. i, t.player.inv_op, "bullroarer", 1)
                swings = i
                t.ticks(14)
                if t.npc.nearest("gujuo", 14) == "ok" then met = true break end
            end
            t.check("spinBull", met, "Gujuo appeared after " .. swings .. " swing(s) of the bullroarer")
            t.exec("talkToGujuo", t.player.talk_to, "gujuo")
            converse("talkToGujuo-dialog", {
                "I was hoping to attract the attention of a native.",
                "I want to develop friendly relations with your people.",
                "Can you get your people together?",
                "What can we do instead then?",
                "How do we make the totem pole?",
                "I will release Ungadulu...",
            })
            t.ticks(2)
            t.expect("quest.stage.accepted_rescue_ungadulu", t.quest.expect_stage("accepted_rescue_ungadulu"))
            -- the jungle cuts left logs in the backpack (jungle_tree.rs2 hands out a log per roll);
            -- later legs need the slots, so drop them at the boundary
            local _, logs_before = t.inv.count("logs")
            local dropped = 0
            for _ = 1, 30 do
                local _, remaining = t.inv.count("logs")
                if remaining == 0 then break end
                t.player.drop("logs")
                dropped = dropped + 1
                t.ticks(1)
            end
            local _, logs_after = t.inv.count("logs")
            t.check("leg.1.logs", logs_after == 0, "dropped " .. dropped .. " logs from the jungle cuts: "
                .. tostring(logs_before) .. " -> " .. tostring(logs_after))
            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            local _, roarer = t.inv.count("bullroarer")
            t.check("leg.1.end", true, "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0)
                .. ", legendsquest=" .. tostring(stage) .. " read from the server, bullroarer x" .. tostring(roarer)
                .. ", rune axe, machete, papyrus, charcoal, completed sketch map carried on")
            -- LEG 1 END
        end },
        { name = "mossy_rock_to_marked_wall", run = function(t)
            -- LEG 2 BEGIN: enterMossyRock
            -- Pages a script opens one after another (p_delay between boxes) are answered by
            -- draining to each options page, choosing, and draining to the end.
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 40 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end

            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end
            local function await_underground(note)
                return t.await({ level = underground, note = note }, 16)
            end

            -- legends_search_rocks: an agility roll (quest_legends.rs2:335); a failed squeeze costs
            -- 5 hitpoints and leaves the player on the surface, so the press is repeated
            local function crawl_in(name)
                for i = 1, 12 do
                    t.exec(name .. "-press-" .. i, t.player.click_loc, "lgshamancaverock1", 1)
                    if not converse(name .. "-dialog-" .. i, { "/crawl through/" }) then return false end
                    if await_underground(name .. " underground") == "ok" then return true end
                end
                return false
            end

            ---------------------------------------------------------------- the pack for the rest of the quest
            -- Quest Helper lists one of each gem for enterMossyRockAgain (leg 3 places them). The map
            -- is drawn, so leg 1's leftover papyrus and charcoal are dropped to make room.
            for _, junk in ipairs({ "papyrus", "charcoal" }) do
                for _ = 1, 12 do
                    local _, remaining = t.inv.count(junk)
                    if remaining == 0 then break end
                    t.player.drop(junk)
                    t.ticks(1)
                end
            end
            for _, gem in ipairs({ "opal", "jade", "red_topaz", "sapphire", "emerald", "ruby", "diamond" }) do
                t.cheat("::give " .. gem .. " 1")
                t.ticks(1)
            end
            local _, junk_papyrus = t.inv.count("papyrus")
            local _, junk_charcoal = t.inv.count("charcoal")
            local _, diamonds = t.inv.count("diamond")
            local _, emeralds = t.inv.count("emerald")
            t.check("leg.2.pack", junk_papyrus == 0 and junk_charcoal == 0 and diamonds == 1 and emeralds == 1,
                "dropped the spent papyrus/charcoal (" .. junk_papyrus .. "/" .. junk_charcoal .. " left) and "
                .. "gave the seven gems the guide lists (diamond x" .. diamonds .. ", emerald x" .. emeralds .. ")")

            ---------------------------------------------------------------- enterMossyRock
            -- overland to the open tile south of the rocks (2781,2934, where the cave exit drops the player;
            -- 2782,2935 is lgshamancaverock3's own solid tile), north-west of the Kharazi jungle band
            t.exec("goto-enterMossyRock", t.player.goto_tile, 2781, 2934, 0)
            local inside = crawl_in("enterMossyRock")
            local _, cave_at = t.world.tile()
            t.check("enterMossyRock", inside, "crawled through the Mossy Rocks to " .. cave_at.x .. "," .. cave_at.z
                .. " (underground z>9000), legendsquest read next")
            t.ticks(2)
            t.expect("quest.stage.found_entrance", t.quest.expect_stage(6))

            ---------------------------------------------------------------- investigateFireWall
            -- the wall's north face (2790,9333), outside the octagram; Search (op2) opens
            -- ungadulu_no_closer (ungadulu.rs2:67)
            t.exec("investigateFireWall-press", t.player.click_loc, "lqfirewall_straight", 2, { at = { 2790, 9333 } })
            converse("investigateFireWall-dialog", {
                "How can I extinguish the flames?",
                "Where do I get pure water from?",
            })
            t.ticks(2)
            t.expect("quest.stage.spoke_ungadulu", t.quest.expect_stage(7))

            ---------------------------------------------------------------- leaveCave
            t.exec("leaveCave", t.player.click_loc, "shaman_entrance_caver", 1)
            local out = t.await({ level = function() return not underground() end, note = "surface" }, 20)
            local _, surface_at = t.world.tile()
            t.check("leaveCave-surface", out == "ok", "back on the surface at " .. surface_at.x .. "," .. surface_at.z)

            ---------------------------------------------------------------- spinBullAgain
            local met = false
            local swings = 0
            for i = 1, 16 do
                t.exec("spinBullAgain-" .. i, t.player.inv_op, "bullroarer", 1)
                swings = i
                t.ticks(14)
                if t.npc.nearest("gujuo", 14) == "ok" then met = true break end
            end
            t.check("spinBullAgain", met, "Gujuo appeared after " .. swings .. " swing(s) of the bullroarer")

            ---------------------------------------------------------------- talkToGujuoAgain
            -- gujuo.rs2 gujuo_how_goes_ungadulu -> gujuo_pure_water (Ungadulu's 'who' page was not
            -- asked, so the pool branch gujuo_pool_where sets asked_gujuo_holy_water)
            t.exec("talkToGujuoAgain", t.player.talk_to, "gujuo")
            converse("talkToGujuoAgain-dialog", {
                "/pure water/",
                "Where is the pool of sacred water?",
                "Ok, thanks... Goodbye.",
            })
            t.ticks(2)
            t.expect("quest.stage.asked_gujuo_holy_water", t.quest.expect_stage(8))

            ---------------------------------------------------------------- enterMossyRockAgain
            local inside_again = crawl_in("enterMossyRockAgain")
            local _, cave_again = t.world.tile()
            t.check("enterMossyRockAgain", inside_again, "underground again at " .. cave_again.x .. "," .. cave_again.z)

            ---------------------------------------------------------------- enterBookcase
            -- quest_legends.rs2:91: mesbox, options, an agility roll (stat_random(agility,60,254));
            -- a failure slides the player back out to 2794,9339
            local past_bookcase = false
            for i = 1, 12 do
                t.exec("enterBookcase-press-" .. i, t.player.click_loc, "shaman_bookcase", 1)
                if not converse("enterBookcase-dialog-" .. i, { "Yes please!" }) then break end
                local squeezed = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.x >= 2798
                end, note = "squeezed past the bookcase" }, 14)
                if squeezed == "ok" then past_bookcase = true break end
            end
            local _, book_at = t.world.tile()
            t.check("enterBookcase", past_bookcase, "in the tunnel behind the bookcase at " .. book_at.x .. "," .. book_at.z)

            ---------------------------------------------------------------- enterGate1
            -- lockpick gate (quest_legends.rs2:400 op2 search): a thieving roll, repeated on failure
            local through_gate1 = false
            for i = 1, 12 do
                t.exec("enterGate1-press-" .. i, t.player.click_loc, "lglockpickgatebottoml", 2)
                -- the first press only walks to the gate; the lock script opens its boxes on arrival
                -- the lock script closes its box (if_close + p_delay) between the third and fourth
                -- page, so drain, wait for the next box and drain again until none comes
                local wait = 25
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "lock page" }, wait)
                    if came ~= "ok" then break end
                    t.chat.drain({ max_pages = 40 })
                    wait = 6
                end
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9332 then through_gate1 = true break end
            end
            local _, gate1_at = t.world.tile()
            t.check("enterGate1", through_gate1, "picked the lock and stands south of the gate at " .. gate1_at.x .. "," .. gate1_at.z)

            ---------------------------------------------------------------- enterGate2 (boulders, then the doors)
            local boulder_z = { mine_test_boulder1 = 9327, mine_test_boulder2 = 9323, mine_test_boulder3 = 9319 }
            for _, symbol in ipairs({ "mine_test_boulder1", "mine_test_boulder2", "mine_test_boulder3" }) do
                local passed = false
                for i = 1, 14 do
                    t.exec("enterGate2-" .. symbol .. "-press-" .. i, t.player.click_loc, symbol, 1)
                    t.ticks(6)
                    local _, at = t.world.tile()
                    if at.z < boulder_z[symbol] then passed = true break end
                end
                local _, at = t.world.tile()
                t.check("enterGate2-" .. symbol, passed, "smashed the rock and stands past it at " .. at.x .. "," .. at.z)
            end

            local through_gate2 = false
            for i = 1, 12 do
                t.exec("enterGate2Door-press-" .. i, t.player.click_loc, "lgstrengthtrialgatel", 1)
                converse("enterGate2Door-dialog-" .. i, { "/very strong/" })
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9314 then through_gate2 = true break end
            end
            local _, gate2_at = t.world.tile()
            t.check("enterGate2Door", through_gate2, "forced the strength doors and stands south of them at " .. gate2_at.x .. "," .. gate2_at.z)

            ---------------------------------------------------------------- searchMarkedWall
            -- "Follow the cave around": the passage south of the strength doors winds down to the
            -- crumbled wall (2789,9295), which is jumped over (quest_legends.rs2:618, Agility 50)
            t.player.walk_to(2790, 9294, 160)
            do
                local _, south = t.world.tile()
                t.check("searchMarkedWall-follow-cave", south.z < 9295, "followed the cave to the crumbled wall's south side at "
                    .. south.x .. "," .. south.z)
            end
            local jumped = false
            for i = 1, 8 do
                t.exec("searchMarkedWall-jump-" .. i, t.player.click_loc, "crumbled_wall", 1)
                local over = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.z >= 9296
                end, note = "over the crumbled wall" }, 14)
                if over == "ok" then jumped = true break end
            end
            do
                local _, north = t.world.tile()
                t.check("searchMarkedWall-jump", jumped, "jumped the crumbled wall, now at " .. north.x .. "," .. north.z)
            end
            t.player.walk_to(2780, 9306, 60)
            do
                local _, near = t.world.tile()
                t.check("searchMarkedWall-walk", near.z >= 9304 and near.x <= 2785, "walked on to the marked wall, now at " .. near.x .. "," .. near.z)
            end
            t.exec("searchMarkedWall-press", t.player.click_loc, "lgancientwalldoor", 2, { at = { 2779, 9305 } })
            converse("searchMarkedWall-dialog", { "Yes, I'll read it." })

            ---------------------------------------------------------------- useSoul
            local wall = t.player.by_symbol("loc", "lgancientwalldoor")
            t.exec("useSoul", t.player.use_on, "soulrune", wall, { at = { 2779, 9305 } })
            t.chat.drain({ max_pages = 10 })
            t.ticks(2)
            t.inv.expect_absent("soulrune")

            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            t.check("leg.2.end", true, "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0)
                .. ", legendsquest=" .. tostring(stage) .. " read from the server, soul rune set into the marked wall; "
                .. "carrying mind, earth, 2 law runes, 7 gems, lockpicks, pickaxe, bullroarer, rune axe, machete")
            -- LEG 2 END
        end },
        { name = "runes_and_gems", run = function(t)
            -- LEG 3 BEGIN: useMind
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 25 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 25 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end

            ---------------------------------------------------------------- the runes S-M-E-L-L
            -- quest_legends.rs2:650-745: each rune is slid into the next depression of the marked
            -- wall (soul was set in leg 2); the second law rune opens the door (a choice)
            local wall_at = { 2779, 9305 }
            -- the backpack also carries the four law runes of the later Camelot Teleports, so each
            -- slide is graded on its rune count falling by exactly one
            local function slide(step, rune)
                local _, before = t.inv.count(rune)
                local wall = t.player.by_symbol("loc", "lgancientwalldoor")
                t.exec(step, t.player.use_on, rune, wall, { at = wall_at })
                t.chat.drain({ max_pages = 10 })
                t.ticks(2)
                local _, left = t.inv.count(rune)
                t.check(step .. "-merged", left == (before or 0) - 1, rune .. " in the backpack: " .. tostring(before)
                    .. " -> " .. tostring(left) .. " (wanted one set into the wall)")
            end
            slide("useMind", "mindrune")
            slide("useEarth", "earthrune")
            slide("useLaw", "lawrune")

            local _, laws_before = t.inv.count("lawrune")
            local lawwall = t.player.by_symbol("loc", "lgancientwalldoor")
            t.exec("useLaw2", t.player.use_on, "lawrune", lawwall, { at = wall_at })
            converse("useLaw2-door", { "Yes, I'll go through!" })
            t.ticks(3)
            do
                local _, laws = t.inv.count("lawrune")
                local _, at = t.world.tile()
                t.check("useLaw2-through", laws == (laws_before or 0) - 1 and at.x < 2779 and at.z < 9305,
                    "law runes " .. tostring(laws_before) .. " -> " .. tostring(laws) .. " (the second law set; the rest pay "
                    .. "the teleports); walked through the wall into the gem cavern at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- the gems (rs2:780)
            -- each gem goes on its own carved rock (the rock's coordinate is checked by the script)
            local function place(step, gem, x, z)
                local rock = t.player.by_symbol("loc", "lg_gemplacerock")
                t.exec(step, t.player.use_on, gem, rock, { at = { x, z } })
                t.chat.drain({ max_pages = 6 })
                t.ticks(2)
                local _, left = t.inv.count(gem)
                local spinning = t.msg.expect("starts spinning")
                t.check(step .. "-placed", left == 0 and spinning == "ok",
                    gem .. " left in the backpack: " .. tostring(left) .. "; server line 'starts spinning' -> "
                    .. tostring(spinning))
            end
            place("useSapphire", "sapphire", 2781, 9291)
            place("useDiamond", "diamond", 2774, 9287)
            place("useRuby", "ruby", 2767, 9289)
            place("useTopaz", "red_topaz", 2772, 9295)
            place("useJade", "jade", 2771, 9303)
            -- the far west rocks stand beside a carved-rock copy that steals the press from a distance:
            -- stand beside the emerald's rock first
            do
                local walked = t.player.walk_to(2758, 9298, 20)
                local _, at = t.world.tile()
                t.check("goto-useEmerald", math.abs(at.x - 2758) <= 3 and math.abs(at.z - 9298) <= 3, "beside the emerald's rock at " .. at.x .. "," .. at.z .. ", walk " .. tostring(walked))
            end
            place("useEmerald", "emerald", 2757, 9297)

            local _, opal = t.inv.count("opal")
            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            t.check("leg.3.end", opal == 1 and t.chat.kind() == "none", "tile " .. at.x .. "," .. at.z .. " level "
                .. (at.level or 0) .. ", legendsquest=" .. tostring(stage) .. " read from the server; six gems set "
                .. "above their rocks, the opal (x" .. tostring(opal) .. ") is left for leg 4's far west rock; "
                .. "carrying bullroarer, rune axe, machete, map, pickaxe, lockpicks")
            -- LEG 3 END
        end },
        { name = "book_bowl_and_fire_demon", run = function(t)
            -- LEG 4 BEGIN: useOpal
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 40 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end
            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end

            ---------------------------------------------------------------- useOpal (rs2:808)
            -- the seventh gem: placing it starts the puzzle-complete cutscene (rs2:932), which
            -- blows the player to the middle of the room and, ~13 ticks later, drops the book
            do
                -- leg 3's emerald press can miss its rock (a carved-rock copy in front of it); the
                -- puzzle needs all seven gems, so finish it here before the opal
                local _, emeralds = t.inv.count("emerald")
                if emeralds > 0 then
                    local erock = t.player.by_symbol("loc", "lg_gemplacerock")
                    t.player.walk_to(2758, 9298, 8)
                    t.ticks(2)
                    t.exec("useEmerald-retry", t.player.use_on, "emerald", erock, { at = { 2757, 9297 } })
                    t.chat.drain({ max_pages = 6 })
                    t.ticks(2)
                    local _, left = t.inv.count("emerald")
                    t.check("useEmerald-retry-placed", left == 0, "emerald left in the backpack: " .. tostring(left))
                end
            end
            local rock = t.player.by_symbol("loc", "lg_gemplacerock")
            t.exec("useOpal", t.player.use_on, "opal", rock, { at = { 2764, 9309 } })
            t.chat.drain({ max_pages = 6 })
            t.ticks(2)
            do
                local _, left = t.inv.count("opal")
                local spinning = t.msg.expect("starts spinning")
                t.check("useOpal-placed", left == 0 and spinning == "ok",
                    "opal left in the backpack: " .. tostring(left) .. "; server line 'starts spinning' -> " .. tostring(spinning))
            end

            ---------------------------------------------------------------- waitForBook / pickUpBook
            local appeared = t.await({ level = function() return t.world.obj_near("book_of_binding", 20) == "ok" end,
                note = "the book of binding appears" }, 80)
            local _, book_at = t.world.obj_near("book_of_binding", 20)
            t.check("waitForBook", appeared == "ok" and type(book_at) == "table",
                "the book of binding lies at " .. (type(book_at) == "table" and (book_at.tile_x .. "," .. book_at.tile_z) or "?")
                .. " (search result " .. tostring(appeared) .. ")")
            t.exec("pickUpBook", t.player.click_obj, "book_of_binding", 3)
            t.ticks(1)
            do
                local _, books = t.inv.count("book_of_binding")
                t.check("pickUpBook-count", books == 1, "book_of_binding in the backpack: " .. tostring(books))
            end

            ---------------------------------------------------------------- the pack for the rest of the leg
            -- the lockpicks and swamp rocks are spent (the gates are behind us): dropped to make room
            -- for what Quest Helper lists for makeBowl (gold bars, hammer), the blessing (prayer
            -- potions) and enterMossyRockWithBowl / the fight (combat gear, food)
            for _, junk in ipairs({ "lockpick", "swamprocks1", "swamprocks2", "swamprocks3" }) do
                for _ = 1, 6 do
                    local got, remaining = t.inv.count(junk)
                    if got ~= "ok" or remaining == 0 then break end
                    t.player.drop(junk)
                    t.ticks(1)
                end
            end
            -- gold bar x2 makes the bowl (quest_legends.rs2:1287); a failed forge burns one or two,
            -- so six; hammer: the anvil wants one; 4-dose prayer restores: the blessing's failure
            -- costs 5 Prayer (gujuo.rs2:518) and Gujuo refuses below 42; sharks for the fight
            t.cheat("::give hammer 1")
            for _ = 1, 6 do t.cheat("::give gold_bar 1") t.ticks(1) end
            for _ = 1, 2 do t.cheat("::give 4doseprayerrestore 1") t.ticks(1) end
            for _ = 1, 6 do t.cheat("::give shark 1") t.ticks(1) end
            do
                local _, bars = t.inv.count("gold_bar")
                local _, hammers = t.inv.count("hammer")
                local _, pots = t.inv.count("4doseprayerrestore")
                local _, sharks = t.inv.count("shark")
                t.check("leg.4.pack", bars == 6 and hammers == 1 and pots == 2 and sharks == 6,
                    "gold bars " .. bars .. ", hammer " .. hammers .. ", prayer restores " .. pots .. ", sharks " .. sharks)
            end

            ---------------------------------------------------------------- makeBowl
            -- Quest Helper: "Travel to an anvil". Out of the gem cavern (behind the marked wall, the
            -- strength doors and the lockpick gate) by Camelot Teleport, Ardougne's boat to Brimhaven, and
            -- Tai Bwo Wannai's anvil 2790,3101 (the nearest to the jungle; reach.py 2772,3234 -> 2790,3100
            -- REACH 180, its hut's doorway is open). The gold bar on the anvil with legendsquest >=
            -- asked_gujuo_holy_water forges the bowl (smithing.rs2:274 -> quest_legends.rs2:1287): a "Yes"
            -- choice, 4 ticks, stat_random
            legends_camelot_teleport(t, "makeBowl.camelotTeleport")
            legends_barnaby_to_brimhaven(t, "makeBowl")
            t.exec("goto-makeBowl", t.player.goto_tile, 2790, 3100, 0)
            local forged = false
            for i = 1, 6 do
                local anvil = t.player.by_symbol("loc", "anvil")
                t.exec("makeBowl-press-" .. i, t.player.use_on, "gold_bar", anvil, { at = { 2790, 3101 } })
                converse("makeBowl-dialog-" .. i, { "Yes" })
                t.ticks(6)
                local _, bowls = t.inv.count("goldbowl_empty")
                local _, bars = t.inv.count("gold_bar")
                if bowls == 1 then
                    forged = true
                    t.check("makeBowl", true, "golden bowl forged on try " .. i .. "; gold bars left " .. bars)
                    break
                end
                if bars < 2 then break end
            end
            if not forged then
                t.check("makeBowl", false, "no golden bowl after the gold bars ran out")
                t.blocked("makeBowl: six gold bars did not forge a bowl (stat_random(smithing,31,256) misses); rerun")
                return
            end
            -- The forging roll (quest_legends.rs2:1289-1300: stat_random, random(256) < 135 burns one or
            -- two bars) leaves 0-4 of the six bars; any left over fill the backpack before Ungadulu's holy
            -- force (b51-seam1: 'Your inventory is full.' three runs of three). They are spares the
            -- setup staged, not quest items, so drop every one. The drop verb grades on the ground
            -- count rising, which a second identical bar on the same tile does not do, so the backpack
            -- count below is the evidence, not each drop.
            for _ = 1, 6 do
                local _, left = t.inv.count("gold_bar")
                if left == 0 then break end
                t.player.drop("gold_bar")
                t.ticks(1)
            end
            do
                local _, left = t.inv.count("gold_bar")
                t.check("makeBowl.spare-bars-dropped", left == 0, "gold bars left " .. tostring(left))
            end

            ---------------------------------------------------------------- enterJungleWithBowl
            -- overland from the anvil to the jungle's north edge (reach.py 2790,3100 -> 2795,2943 REACH 214),
            -- the dense band cut through, then the open jungle to the spot leg 1 swung at
            legends_into_jungle(t, "enterJungleWithBowl")
            t.exec("goto-enterJungleWithBowl", t.player.goto_tile, 2791, 2917, 0)
            do
                local _, at = t.world.tile()
                t.check("enterJungleWithBowl", at.z < 2934 and at.x > 2780, "in the Kharazi jungle south of the dense band at "
                    .. at.x .. "," .. at.z .. ", golden bowl, bullroarer, book, machete, axe, food carried")
            end

            ---------------------------------------------------------------- spinBullToBless
            local met = false
            local swings = 0
            for i = 1, 16 do
                t.exec("spinBullToBless-" .. i, t.player.inv_op, "bullroarer", 1)
                swings = i
                t.ticks(14)
                if t.npc.nearest("gujuo", 14) == "ok" then met = true break end
            end
            t.check("spinBullToBless", met, "Gujuo appeared after " .. swings .. " swing(s) of the bullroarer")

            ---------------------------------------------------------------- talkToGujuoWithBowl
            -- gujuo.rs2:30 gujuo_start -> gujuo_bless_bowl (:490): Prayer >= 42, a chant of p_delays,
            -- then the trance fails 1 time in (Prayer - 40) (OpenRSC failCalculation; never at 62+),
            -- costing 5 Prayer and asking "try again?". Below 42 Gujuo refuses, so the choice depends
            -- on the live Prayer level and a prayer restore is drunk between attempts.
            local function prayer_level()
                local _, reading = t.skill.read("prayer")
                return type(reading) == "table" and reading.level or 0
            end
            local function drink_restore(step)
                for _, pot in ipairs({ "4doseprayerrestore", "3doseprayerrestore", "2doseprayerrestore", "1doseprayerrestore" }) do
                    local got, n = t.inv.count(pot)
                    if got == "ok" and n > 0 then
                        t.exec(step, t.player.inv_op, pot, 1)
                        t.ticks(3)
                        return true
                    end
                end
                return false
            end
            local function bless_chat(name)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for n = 1, 40 do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then return kind end
                    local patterns
                    if prayer_level() >= 42 then
                        patterns = { "/bless my gold bowl/", "/thanks for your help/", "/Goodbye/" }
                    else
                        patterns = { "/help with something else/", "/I.ll wait/", "/thanks for your help/", "/Goodbye/" }
                    end
                    local chose
                    for _, p in ipairs(patterns) do
                        if t.chat.choose(p) == "ok" then chose = p break end
                    end
                    t.step(name .. "-choose" .. n, chose and "PASS" or "FAIL",
                        "prayer " .. prayer_level() .. ", chose " .. tostring(chose))
                    if not chose then return "options" end
                    t.ticks(1)
                end
                return "options"
            end
            local blessed = false
            -- At Prayer 60 the trance fails 1 time in 20, then 1 in 15, 10 and 5 as each miss drains 5:
            -- four tries all miss about 1 time in 15,000; a restore dose whenever Prayer is under 42
            for attempt = 1, 4 do
                t.ticks(1)
                if prayer_level() < 42 then
                    if not drink_restore("talkToGujuoWithBowl-restore-" .. attempt) then break end
                end
                -- Gujuo walks off when a conversation ends: swing the bullroarer again for him
                for swing = 1, 16 do
                    if t.npc.nearest("gujuo", 14) == "ok" then break end
                    t.exec("talkToGujuoWithBowl-reswing-" .. attempt .. "-" .. swing, t.player.inv_op, "bullroarer", 1)
                    t.ticks(14)
                end
                local step = attempt == 1 and "talkToGujuoWithBowl" or ("talkToGujuoWithBowl-retry-" .. attempt)
                t.exec(step, t.player.talk_to, "gujuo")
                local kind = bless_chat(step .. "-dialog")
                t.ticks(2)
                local _, blessed_bowls = t.inv.count("goldbowlbless_empty")
                if blessed_bowls == 1 then
                    blessed = true
                    t.check(step .. "-blessed", true, "blessed golden bowl in the backpack after " .. attempt
                        .. " attempt(s); Prayer now " .. prayer_level() .. "; dialogue ended on " .. tostring(kind))
                    break
                end
            end
            if not blessed then
                t.check("talkToGujuoWithBowl-blessed", false, "the bowl was not blessed in four attempts")
                t.blocked("talkToGujuoWithBowl: four blessing attempts failed (gujuo.rs2 trance roll); rerun")
                return
            end

            ---------------------------------------------------------------- useMacheteOnReeds
            -- rs2:1129: the machete on the tall reeds cuts a hollow reed
            t.exec("goto-useMacheteOnReeds", t.player.goto_tile, 2834, 2916, 0)
            local reeds = t.player.by_symbol("loc", "tall_reeds")
            t.exec("useMacheteOnReeds", t.player.use_on, "machette", reeds, { at = { 2836, 2916 } })
            t.exec("useMacheteOnReeds-reed", t.inv.await, "reed_hollow", 1, 10)

            ---------------------------------------------------------------- useReedOnPool
            -- rs2:1039: with the blessed bowl the reed syphons pure water into it and stage 8 -> 10
            local pool = t.player.by_symbol("loc", "sacred_water")
            t.exec("useReedOnPool", t.player.use_on, "reed_hollow", pool, { at = { 2837, 2915 } })
            t.chat.drain({ max_pages = 6 })
            t.ticks(2)
            do
                local _, pure = t.inv.count("goldbowlbless_pure")
                local _, empty = t.inv.count("goldbowlbless_empty")
                t.check("useReedOnPool-filled", pure == 1 and empty == 0,
                    "blessed pure-water bowl x" .. pure .. ", empty blessed bowl x" .. empty)
            end
            t.expect("quest.stage.filled_bowl", t.quest.expect_stage(10))

            ---------------------------------------------------------------- enterMossyRockWithBowl
            local function await_underground(note)
                return t.await({ level = underground, note = note }, 16)
            end
            t.exec("goto-enterMossyRockWithBowl", t.player.goto_tile, 2781, 2934, 0)
            local inside = false
            for i = 1, 12 do
                t.exec("enterMossyRockWithBowl-press-" .. i, t.player.click_loc, "lgshamancaverock1", 1)
                if not converse("enterMossyRockWithBowl-dialog-" .. i, { "/crawl through/" }) then break end
                if await_underground("enterMossyRockWithBowl underground") == "ok" then inside = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("enterMossyRockWithBowl", inside, "crawled into the Ungadulu cave at " .. at.x .. "," .. at.z
                    .. " with the blessed pure-water bowl")
            end

            ---------------------------------------------------------------- useBowlOnFireWall
            -- rs2:301: pure water on the wall of fire deletes the wall and walks the player through
            local firewall = t.player.by_symbol("loc", "lqfirewall_straight")
            t.exec("useBowlOnFireWall", t.player.use_on, "goldbowlbless_pure", firewall, { at = { 2790, 9333 } })
            t.chat.drain({ max_pages = 6 })
            t.ticks(3)
            -- quest_legends.rs2 legends_use_on_fire_wall: loc_del, then this line, then the walk through
            t.expect("useBowlOnFireWall.splash", t.msg.expect("You splash some pure water on the flames."))
            do
                local _, at = t.world.tile()
                t.check("useBowlOnFireWall-through", at.z < 9333 and at.z > 9322,
                    "walked through the extinguished wall into the octagram at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- useBindingBookOnUngadulu
            -- ungadulu.rs2:500: mesbox, Ungadulu's chat, mesbox, then Nezikchened appears (owner-private)
            -- and the stage moves to summoned_nezikchened_fire
            local shaman = t.player.by_symbol("npc", "ungadulu_good")
            t.exec("useBindingBookOnUngadulu", t.player.use_on, "book_of_binding", shaman)
            t.chat.drain({ max_pages = 12 })
            t.ticks(2)
            t.expect("quest.stage.summoned_nezikchened_fire", t.quest.expect_stage(11))

            ---------------------------------------------------------------- fightNezikchenedInFire
            legends_eat_up(t, "fightNezikchenedInFire", 90)
            legends_attack(t, "fightNezikchenedInFire", "nezikchened", 20)
            do
                local _, sharks_before = t.inv.count("shark")
                local _, detail = t.exec("fightNezikchenedInFire.dead", t.npc.await_dead_engaged, 500, 60, { eat = { item = "shark", below = 50 } })
                local lowest = tonumber(tostring(detail):match("lowest hp (%d+)/"))
                local _, sharks_left = t.inv.count("shark")
                t.check("fightNezikchenedInFire-margin", lowest ~= nil and lowest >= 25 and (sharks_left or 0) >= 1,
                    "lowest hp " .. tostring(lowest) .. "/99, sharks " .. tostring(sharks_before) .. " -> " .. tostring(sharks_left)
                    .. " (margin: lowest hp >= 25 AND sharks left >= 1)")
            end
            -- nezikchened.rs2:99: the corpse stage, then a last-ditch hit and Ungadulu's mesbox
            t.ticks(6)
            t.chat.drain({ max_pages = 8 })
            t.ticks(2)
            t.expect("quest.stage.defeated_nezikchened_fire", t.quest.expect_stage(12))

            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            local _, sharks_left = t.inv.count("shark")
            local _, pure_bowl = t.inv.count("goldbowlbless_pure")
            local _, hp = t.skill.read("hitpoints")
            t.check("leg.4.end", stage == 12 and t.chat.kind() == "none",
                "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                .. " read from the server; Nezikchened's first form is dead, sharks left " .. tostring(sharks_left)
                .. ", blessed pure-water bowl x" .. tostring(pure_bowl) .. ", hitpoints " .. tostring(type(hp) == "table" and hp.level or hp)
                .. ", Prayer " .. prayer_level())
            -- LEG 4 END
        end },
        { name = "seeds_and_dried_pool", run = function(t)
            -- LEG 5 BEGIN: talkToUngadulu
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 40 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end
            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end

            ---------------------------------------------------------------- talkToUngadulu
            -- ungadulu.rs2:116 ungadulu_after_demon at stage 12: the "Yommi tree seeds" option
            -- (:394) gives three yommi seeds after an objbox, then a three-option page
            t.exec("talkToUngadulu", t.player.talk_to, "ungadulu_good")
            converse("talkToUngadulu-dialog", { "/Yommi tree seeds/", "/Ok, thanks/" })
            t.ticks(2)
            do
                local _, seeds = t.inv.count("yommiseeds")
                t.check("talkToUngadulu-seeds", seeds == 3, "yommiseeds in the backpack: " .. tostring(seeds))
            end

            ---------------------------------------------------------------- useBowlOnSeeds
            -- quest_legends.rs2:1211 [opheldu,goldbowlbless_pure] with the seeds: the seeds germinate,
            -- the pure water is used up (the bowl is left empty) and stage 12 -> 13
            t.exec("useBowlOnSeeds", t.player.use_item_on_item, "yommiseeds", "goldbowlbless_pure")
            t.chat.drain({ max_pages = 6 })
            t.ticks(2)
            do
                local _, germ = t.inv.count("yommiseeds_germ")
                local _, plain = t.inv.count("yommiseeds")
                local _, empty = t.inv.count("goldbowlbless_empty")
                t.check("useBowlOnSeeds-germinated", germ == 3 and plain == 0 and empty == 1,
                    "germinated yommi seeds x" .. germ .. ", plain seeds x" .. plain .. ", empty blessed bowl x" .. empty)
            end
            t.expect("quest.stage.germinated_seeds", t.quest.expect_stage(13))

            ---------------------------------------------------------------- leaveCaveWithSeed
            -- quest_legends.rs2:392: the cave exit crawls the player back out to 2781,2934
            -- the octagram's wall of fire lies between the player and the exit; with Nezikchened dead
            -- the flames let the player through (quest_legends.rs2:221 legends_touch_fire_wall)
            t.exec("leaveCaveWithSeed-firewall", t.player.click_loc, "lqfirewall_straight", 1, { at = { 2790, 9333 } })
            t.ticks(4)
            do
                local _, at = t.world.tile()
                t.check("leaveCaveWithSeed-firewall-through", at.z > 9333,
                    "walked out through the wall of fire to " .. at.x .. "," .. at.z)
            end
            t.player.walk_to(2775, 9341, 20)
            t.ticks(2)
            local out = false
            for i = 1, 6 do
                t.exec("leaveCaveWithSeed-press-" .. i, t.player.click_loc, "shaman_entrance_caver", 1)
                if t.await({ level = function() return not underground() end, note = "back on the surface" }, 16) == "ok" then
                    out = true
                    break
                end
            end
            do
                local _, at = t.world.tile()
                t.check("leaveCaveWithSeed", out and at.z < 3000, "crawled out of the Ungadulu cave to " .. at.x .. "," .. at.z
                    .. " carrying the germinated seeds")
            end

            ---------------------------------------------------------------- useMacheteOnReedsAgain
            t.exec("goto-useMacheteOnReedsAgain", t.player.goto_tile, 2834, 2916, 0)
            local reeds = t.player.by_symbol("loc", "tall_reeds")
            t.exec("useMacheteOnReedsAgain", t.player.use_on, "machette", reeds, { at = { 2836, 2916 } })
            t.exec("useMacheteOnReedsAgain-reed", t.inv.await, "reed_hollow", 1, 10)

            ---------------------------------------------------------------- useReedOnPoolAgain
            -- quest_legends.rs2:1036: with the seeds germinated the pool is a dried sludge and stage
            -- 13 -> 14 (the reed is not used up)
            local pool = t.player.by_symbol("loc", "sacred_water")
            t.exec("useReedOnPoolAgain", t.player.use_on, "reed_hollow", pool, { at = { 2837, 2915 } })
            t.chat.drain({ max_pages = 6 })
            t.ticks(2)
            t.expect("quest.stage.water_pool_dried_up", t.quest.expect_stage(14))

            ---------------------------------------------------------------- spinBullAfterSeeds
            -- bullroarer.rs2:19: only inside the kharazi_jungle zone does a native answer; the pool's
            -- reeds at x=2836 lie outside it, so go back to the jungle spot leg 4 swung at
            t.exec("goto-spinBullAfterSeeds", t.player.goto_tile, 2791, 2917, 0)
            local met = false
            local swings = 0
            for i = 1, 16 do
                if t.npc.nearest("gujuo", 14) == "ok" then met = true break end
                t.exec("spinBullAfterSeeds-" .. i, t.player.inv_op, "bullroarer", 1)
                swings = i
                t.ticks(14)
                if t.npc.nearest("gujuo", 14) == "ok" then met = true break end
            end
            t.check("spinBullAfterSeeds", met, "Gujuo appeared after " .. swings .. " swing(s) of the bullroarer")

            ---------------------------------------------------------------- talkToGujuoAfterSeeds
            -- gujuo.rs2:72 (stage 14) -> gujuo_pool_dried (:318) -> gujuo_source (:342) -> gujuo_helpme
            -- (:369) which sets stage 15 (talk_gujuo_pool) after the recipe hint
            t.exec("talkToGujuoAfterSeeds", t.player.talk_to, "gujuo")
            converse("talkToGujuoAfterSeeds-dialog", {
                "/pool has dried up/", "/Where is the source/", "/could you help me/", "/thanks for your help/" })
            t.ticks(2)
            t.expect("quest.stage.talk_gujuo_pool", t.quest.expect_stage(15))

            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            local _, germ = t.inv.count("yommiseeds_germ")
            local _, reed = t.inv.count("reed_hollow")
            t.check("leg.5.end", stage == 15 and t.chat.kind() == "none",
                "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                .. " read from the server; germinated yommi seeds x" .. tostring(germ) .. ", hollow reed x" .. tostring(reed)
                .. ", empty blessed golden bowl, bullroarer, machete, axe, pickaxe carried")
            -- LEG 5 END
        end },
        { name = "bravery_and_heart_crystal", run = function(t)
            -- LEG 6 BEGIN: addArdrigal
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 40 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end
            -- drain pages until none reopens for 6 ticks (scripts with p_delay between boxes)
            local function settle_chat(name)
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 6)
                    if came ~= "ok" then return true end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.step(name .. "-options", "FAIL", "an options page is still open")
                        return false
                    end
                end
                return true
            end
            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end
            local function kill(name, symbol)
                legends_eat_up(t, name, 75)
                local _, sharks_before = t.inv.count("shark")
                legends_attack(t, name, symbol, 30)
                local _, detail = t.exec(name .. "-dead", t.npc.await_dead_engaged, 300, 6, { eat = { item = "shark", below = 50 } })
                local lowest = tonumber(tostring(detail):match("lowest hp (%d+)/"))
                local _, sharks_left = t.inv.count("shark")
                t.check(name .. "-margin", lowest ~= nil and lowest >= 25 and (sharks_left or 0) >= 1,
                    "lowest hp " .. tostring(lowest) .. "/99, sharks " .. tostring(sharks_before) .. " -> " .. tostring(sharks_left)
                    .. " (margin: lowest hp >= 25 AND sharks left >= 1)")
                settle_chat(name .. "-settle")
            end

            ---------------------------------------------------------------- the pack for the descent
            -- Quest Helper (enterJungleToGoToSource): a bravery potion (made below from an ardrigal, a
            -- snake weed and a vial of water), Charge Orb runes and an unpowered orb, a rope, lockpicks,
            -- combat gear and food. The backpack is full of leg 4/5's leftovers, so drop the hammer, the
            -- unused book of binding and the spare hollow reed first (leg 9 cuts the reed it uses,
            -- useMacheteOnReedsEnd; the coins, air and law runes of the travel take three slots).
            -- The bullroarer is spent too: Gujuo was last called in leg 5, and at the end the replaced totem
            -- pole brings him itself (quest_legends.rs2:1823); its slot carries two more sharks for the heroes.
            -- So are leg 4's prayer potions (the blessing is done; leg 10 is given its own two): their two
            -- slots carry two more sharks.
            for _, junk in ipairs({ "book_of_binding", "hammer", "reed_hollow", "bullroarer", "4doseprayerrestore",
                                    "3doseprayerrestore", "2doseprayerrestore", "1doseprayerrestore" }) do
                for _ = 1, 8 do
                    local _, remaining = t.inv.count(junk)
                    if remaining == 0 then break end
                    t.player.drop(junk)
                    t.ticks(1)
                end
            end
            -- (Druidic Ritual, which unlocks Herblore for the bravery potion, is completed in setup)
            for _, gift in ipairs({ "ardrigal 1", "snake_weed 1", "vial_water 1", "rope 1", "stafforb 2", "cosmicrune 6",
                                    "waterrune 60", "lockpick 1", "shark 8" }) do
                t.cheat("::give " .. gift)
                t.ticks(1)
            end
            do
                local _, ardrigal = t.inv.count("ardrigal")
                local _, snake = t.inv.count("snake_weed")
                local _, vial = t.inv.count("vial_water")
                local _, rope = t.inv.count("rope")
                local _, orbs = t.inv.count("stafforb")
                local _, sharks = t.inv.count("shark")
                local _, picks = t.inv.count("lockpick")
                t.check("leg.6.pack", ardrigal == 1 and snake == 1 and vial == 1 and rope == 1 and orbs == 2 and sharks >= 4,
                    "ardrigal " .. ardrigal .. ", snake weed " .. snake .. ", vial of water " .. vial .. ", rope " .. rope
                    .. ", unpowered orbs " .. orbs .. ", sharks " .. sharks .. ", lockpicks " .. picks)
            end

            ---------------------------------------------------------------- addArdrigal
            -- shared Herblore recipe (ardrigal + vial of water) then quest_legends.rs2 snake weed on the
            -- ardrigal solution; the potion is the permanent-bravery access receipt
            t.exec("addArdrigal", t.player.use_item_on_item, "ardrigal", "vial_water")
            settle_chat("addArdrigal-settle")
            t.exec("addSnake", t.player.use_item_on_item, "snake_weed", "ardrigal_sol")
            settle_chat("addSnake-settle")
            t.exec("addArdrigalToSnake", t.inv.await, "bravery_pot", 1, 10)

            ---------------------------------------------------------------- enterJungleToGoToSource
            do
                local _, at = t.world.tile()
                local _, axe = t.inv.count("rune_axe")
                local _, machete = t.inv.count("machette")
                local _, pickaxe = t.inv.count("rune_pickaxe")
                local _, potion = t.inv.count("bravery_pot")
                local _, bowl = t.inv.count("goldbowlbless_empty")
                t.check("enterJungleToGoToSource", axe == 1 and machete == 1 and pickaxe == 1 and potion == 1 and bowl == 1,
                    "standing in the Kharazi jungle at " .. at.x .. "," .. at.z .. " with rune axe x" .. axe .. ", machete x" .. machete
                    .. ", rune pickaxe x" .. pickaxe .. ", bravery potion x" .. potion .. ", blessed bowl x" .. bowl
                    .. ", the charge orb runes, orb, rope, lockpicks and food")
            end

            ---------------------------------------------------------------- enterMossyRockToSource
            -- plain travel to the rock (2782,2937); legends_search_rocks is an agility roll, repeated
            t.exec("goto-enterMossyRockToSource", t.player.goto_tile, 2781, 2934, 0)
            local inside = false
            for i = 1, 12 do
                t.exec("enterMossyRockToSource-press-" .. i, t.player.click_loc, "lgshamancaverock1", 1)
                if not converse("enterMossyRockToSource-dialog-" .. i, { "/crawl through/" }) then break end
                if t.await({ level = underground, note = "underground" }, 16) == "ok" then inside = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("enterMossyRockToSource", inside, "crawled through the Mossy Rocks to " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- the cave up to the marked wall
            -- the same trials as the first trip (bookcase, lockpick gate, boulders, strength doors, the
            -- crumbled wall): none of them stays open behind the player
            local past_bookcase = false
            for i = 1, 12 do
                t.exec("src-enterBookcase-press-" .. i, t.player.click_loc, "shaman_bookcase", 1)
                if not converse("src-enterBookcase-dialog-" .. i, { "Yes please!" }) then break end
                local squeezed = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.x >= 2798
                end, note = "squeezed past the bookcase" }, 14)
                if squeezed == "ok" then past_bookcase = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("src-enterBookcase", past_bookcase, "in the tunnel behind the bookcase at " .. at.x .. "," .. at.z)
            end
            -- the double doors this leg opened on the first trip (temporary loc_del/loc_add swings,
            -- legends_procs.rs2 legends_double_door_swing) are back in the world: the loc revert queue
            -- keeps one lifecycle per loc (seam32), so they are picked/forced as on the first trip.
            local gate1_present = t.world.loc_near("lglockpickgatebottoml", 30) == "ok"
            do
                local _, at = t.world.tile()
                t.check("src-gate1-state", gate1_present, "at " .. at.x .. "," .. at.z .. " lockpick gate present: " .. tostring(gate1_present))
            end
            local through_gate1 = false
            for i = 1, 14 do
                t.exec("src-enterGate1-press-" .. i, t.player.click_loc, "lglockpickgatebottoml", 2)
                local wait = 25
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "lock page" }, wait)
                    if came ~= "ok" then break end
                    t.chat.drain({ max_pages = 40 })
                    wait = 6
                end
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9332 then through_gate1 = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("src-enterGate1", through_gate1, "picked the lock and stands south of the gate line at " .. at.x .. "," .. at.z)
            end
            local boulder_z = { mine_test_boulder1 = 9327, mine_test_boulder2 = 9323, mine_test_boulder3 = 9319 }
            for _, symbol in ipairs({ "mine_test_boulder1", "mine_test_boulder2", "mine_test_boulder3" }) do
                local passed = false
                for i = 1, 14 do
                    t.exec("src-mine-" .. symbol .. "-press-" .. i, t.player.click_loc, symbol, 1)
                    t.ticks(6)
                    local _, at = t.world.tile()
                    if at.z < boulder_z[symbol] then passed = true break end
                end
                local _, at = t.world.tile()
                t.check("src-mine-" .. symbol, passed, "smashed the rock and stands past it at " .. at.x .. "," .. at.z)
            end
            local through_gate2 = false
            for i = 1, 12 do
                t.exec("src-enterGate2-press-" .. i, t.player.click_loc, "lgstrengthtrialgatel", 1)
                converse("src-enterGate2-dialog-" .. i, { "/very strong/" })
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9314 then through_gate2 = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("src-enterGate2", through_gate2, "forced the strength doors and stands south of them at " .. at.x .. "," .. at.z)
            end
            -- the deathwings (m43_145.spawn) near the crumbled wall are aggressive: fight those that engage
            for i = 1, 4 do
                if t.npc.nearest("deathwing", 6) ~= "ok" then break end
                legends_eat_up(t, "src-deathwing-" .. i, 60)
                t.exec("src-deathwing-" .. i, t.player.attack, "deathwing", 2, 20)
                t.exec("src-deathwing-dead-" .. i, t.npc.await_dead_engaged, 80, 2, { eat = { item = "shark", below = 50 } })
            end
            t.player.walk_to(2790, 9294, 160)
            local jumped = false
            for i = 1, 8 do
                t.exec("src-jumpCrumbledWall-" .. i, t.player.click_loc, "crumbled_wall", 1)
                local over = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.z >= 9296
                end, note = "over the crumbled wall" }, 14)
                if over == "ok" then jumped = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("src-jumpCrumbledWall", jumped, "jumped the crumbled wall, now at " .. at.x .. "," .. at.z)
            end
            t.player.walk_to(2780, 9306, 60)

            ---------------------------------------------------------------- searchMarkedWallToSource
            -- quest_legends.rs2:650; the five runes were set on the first trip, so op2 offers the door
            t.exec("searchMarkedWallToSource", t.player.click_loc, "lgancientwalldoor", 2, { at = { 2779, 9305 } })
            converse("searchMarkedWallToSource-dialog", { "Investigate the outline of the door.", "Yes, I'll go through!" })
            settle_chat("searchMarkedWallToSource-settle")
            do
                local _, at = t.world.tile()
                t.check("searchMarkedWallToSource-through", at.x < 2790 and at.z < 9305 and at.z > 9295,
                    "through the marked wall into the gem room at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- useSpellOnDoor
            -- LostCity charge_orb.rs2:16 -> legends_cast_orb_door: Charge Water Orb on the fused gate
            t.player.walk_to(2763, 9311, 60)
            do
                local _, at = t.world.tile()
                t.check("walk-magicDoor", at.z >= 9309 and at.z <= 9313, "beside the ancient gate at " .. at.x .. "," .. at.z)
            end
            t.exec("useSpellOnDoor", t.player.cast, "charge_water_orb", t.player.by_symbol("loc", "lgmagictrialgateclosed"), 14)
            settle_chat("useSpellOnDoor-settle")
            do
                local _, at = t.world.tile()
                t.check("useSpellOnDoor-through", at.z >= 9318, "through the magic gate to " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- useRopeOnWinch
            t.exec("useRopeOnWinch", t.player.use_on, "rope", t.player.by_symbol("loc", "lg_winchdown_norope"))
            settle_chat("useRopeOnWinch-settle")

            ---------------------------------------------------------------- drinkBraveryPotionAndClimbDown
            t.exec("drinkBraveryPotionAndClimbDown", t.player.inv_op, "bravery_pot", 1)
            converse("drinkBraveryPotionAndClimbDown-dialog", { "Yes, I'll bravely drink the bravery potion." })
            settle_chat("drinkBraveryPotionAndClimbDown-settle")
            for i = 1, 4 do
                if t.world.loc_near("lg_winchdown_rope", 8) ~= "ok" then
                    t.exec("searchWinch-" .. i, t.player.click_loc, "lg_winchdown_norope", 1)
                    t.ticks(2)
                end
                t.exec("climbDownWinch-" .. i, t.player.click_loc, "lg_winchdown_rope", 1)
                converse("climbDownWinch-dialog-" .. i, { "Yes, I'll shimmy down the rope into possible doom." })
                settle_chat("climbDownWinch-settle-" .. i)
                if t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.x < 2500
                end, note = "down the winch" }, 10) == "ok" then break end
            end
            do
                local _, at = t.world.tile()
                t.check("climbDownWinch", at.x < 2500, "down the winch into the Viyeldi caves at " .. at.x .. "," .. at.z)
            end
            t.expect("quest.stage.enter_lower_dungeon", t.quest.expect_stage(16))

            ---------------------------------------------------------------- the ledges and climbing rocks
            -- quest_legends.rs2 rocky_ledge/1/2, viycaves_climbrock1-3 (each asks before the crossing)
            legends_viycaves_forward(t, "", settle_chat)

            ---------------------------------------------------------------- the three heroes' crystal pieces
            -- san_tojalon.rs2 / irvig_senay.rs2 / ranalph_devere.rs2 ai_queue3: one piece each
            kill("killSan", "san_tojalon")
            t.exec("sectionA", t.inv.await, "heartcrystal_sectiona", 1, 10)
            kill("killIrvig", "irvig_senay")
            t.exec("sectionB", t.inv.await, "heartcrystal_sectionb", 1, 10)
            kill("killRanalph", "ranalph_devere")
            t.exec("sectionC", t.inv.await, "heartcrystal_sectionc", 1, 10)

            ---------------------------------------------------------------- useCrystalsOnFurnace
            t.player.walk_to(2425, 4724, 80)
            local furnace = t.player.by_symbol("loc", "furnace_legendsquest")
            for _, piece in ipairs({ "heartcrystal_sectiona", "heartcrystal_sectionb", "heartcrystal_sectionc" }) do
                t.exec("useCrystalsOnFurnace-" .. piece, t.player.use_on, piece, furnace)
                converse("useCrystalsOnFurnace-dialog-" .. piece, {})
                settle_chat("useCrystalsOnFurnace-settle-" .. piece)
            end
            t.exec("useCrystalsOnFurnace", t.inv.await, "heartcrystal", 1, 10)
            t.expect("quest.stage.crystal_pieces_smelted", t.quest.expect_stage(17))

            ---------------------------------------------------------------- useHeartOnRock
            t.exec("useHeartOnRock", t.player.use_on, "heartcrystal", t.player.by_symbol("loc", "dragons_eye_rock"))
            settle_chat("useHeartOnRock-settle")
            t.exec("useHeartOnRock-glow", t.inv.await, "heartcrystal_glow", 1, 10)

            ---------------------------------------------------------------- useHeartOnRecess
            t.exec("useHeartOnRecess", t.player.use_on, "heartcrystal_glow", t.player.by_symbol("loc", "heart_recess_empty"))
            settle_chat("useHeartOnRecess-settle")
            t.expect("quest.stage.heart_in_recess", t.quest.expect_stage(18))
            t.exec("forceBarrier", t.player.click_loc, "legendsquest_force_barrier", 1)
            settle_chat("forceBarrier-settle")
            do
                local _, at = t.world.tile()
                t.check("forceBarrier-through", at.z <= 4690, "through the force barrier to " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- pushBoulder
            t.player.walk_to(2395, 4679, 60)
            t.exec("pushBoulder", t.player.press, "boulder_legends", 1, 10, { at = { 2392, 4678 } })
            -- legends_boulder.rs2:6: below "defeated Nezikchened" the push conjures Echned Zekin from the
            -- mist and opens echned_dialogue on the spot; close it, the talk is the next step
            do
                local wait = 12
                for _ = 1, 6 do
                    if t.await({ level = function() return t.chat.kind() ~= "none" end, note = "echned page" }, wait) ~= "ok" then break end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        -- "Er... me?" / "Who's asking?": walk away from it (Escape), talkToEchned reopens it
                        t.chat.close()
                        t.ticks(2)
                        t.check("pushBoulder-echned-closed", t.chat.kind() == "none", "closed Echned's first options page, kind " .. tostring(t.chat.kind()))
                        break
                    end
                    wait = 6
                end
            end
            settle_chat("pushBoulder-settle")
            t.expect("quest.stage.pushed_boulder", t.quest.expect_stage(19))

            ---------------------------------------------------------------- talkToEchned
            -- echned_zekin.rs2 echned_dialogue -> echned_who -> echned_whatdo -> echned_mustwater
            t.exec("talkToEchned", t.player.talk_to, "echned_zekin")
            converse("talkToEchned-dialog", { "Who's asking?", "What can I do about that?",
                "I'll do what I must to get the water.", "Ok, I'll do it." })
            settle_chat("talkToEchned-settle")
            t.exec("talkToEchned-dagger", t.inv.await, "deathdagger", 1, 10)
            t.expect("quest.stage.received_dagger", t.quest.expect_stage(20))

            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            t.check("leg.6.end", stage == 20 and t.chat.kind() == "none",
                "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                .. " read from the server; Echned Zekin's death dagger carried, the south room beyond the force barrier "
                .. "of the Viyeldi caves; rune armour worn, sharks, bowl, rune axe, machete, pickaxe carried")
            -- LEG 6 END
        end },
        { name = "holy_force_to_the_source", run = function(t)
            -- LEG 7 BEGIN: pickUpHat
            local function converse(name, choices)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 25)
                for i, c in ipairs(choices or {}) do
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 40 })
                    if kind ~= "options" then
                        t.step(name .. "-opt" .. i, "FAIL", "wanted options for '" .. c .. "', got " .. tostring(kind))
                        return false
                    end
                    t.exec(name .. "-choose" .. i, t.chat.choose, c)
                    t.ticks(1)
                end
                local result, kind = t.chat.drain({ max_pages = 40 })
                if kind == "options" then
                    t.step(name .. "-end", "FAIL", "unanswered options page")
                    return false
                end
                t.check(name .. "-end", result == "ok", "drained to " .. tostring(kind))
                return true
            end
            -- drain pages until none reopens for 6 ticks (scripts with p_delay between boxes)
            local function settle_chat(name)
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 6)
                    if came ~= "ok" then return true end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.step(name .. "-options", "FAIL", "an options page is still open")
                        return false
                    end
                end
                return true
            end
            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end

            ---------------------------------------------------------------- the pack for the second fight
            -- Quest Helper (pushBoulderWithForce): combat gear, food and potions. Leg 6 left one shark: the
            -- junk (swamp rocks, the empty vial) is dropped and the food topped up to eleven (brought-along food).
            for _, junk in ipairs({ "swamprocks1", "vial_empty", "logs" }) do
                for _ = 1, 4 do
                    local _, remaining = t.inv.count(junk)
                    if remaining == 0 then break end
                    t.player.drop(junk)
                    t.ticks(1)
                end
            end
            do
                local _, have = t.inv.count("shark")
                if have < 11 then t.cheat("::give shark " .. (11 - have)) end
            end
            t.ticks(1)
            -- leg 6's three heroes leave the bar low, and the deathwings come before any food stop
            legends_eat_up(t, "secondFightPack", 80)
            do
                local _, sharks = t.inv.count("shark")
                local _, dagger = t.inv.count("deathdagger")
                local _, picks = t.inv.count("lockpick")
                local _, cosmic = t.inv.count("cosmicrune")
                local _, water = t.inv.count("waterrune")
                local _, orbs = t.inv.count("stafforb")
                t.check("leg.7.pack", sharks >= 6 and dagger == 1 and orbs == 1 and cosmic >= 3 and water >= 30,
                    "sharks " .. sharks .. ", death dagger " .. dagger .. ", unpowered orb " .. orbs .. ", cosmic runes " .. cosmic
                    .. ", water runes " .. water .. ", lockpicks " .. picks)
            end

            ---------------------------------------------------------------- pickUpHat (killViyeldi)
            -- the south room is beyond the force barrier: click it from the south side to cross back
            t.exec("forceBarrierBack", t.player.click_loc, "legendsquest_force_barrier", 1)
            t.ticks(5)
            t.player.walk_to(2390, 4718, 80)
            -- back over the climbing rocks and ledges to the winch landing (the hat lies beside the rope)
            for _, ob in ipairs({ "viycaves_climbrock3", "viycaves_climbrock2", "viycaves_climbrock1",
                                  "rocky_ledge2", "rocky_ledge1", "rocky_ledge" }) do
                local _, from = t.world.tile()
                for attempt = 1, 4 do
                    t.exec("back-" .. ob .. "-" .. attempt, t.player.click_loc, ob, 1)
                    if t.await({ level = function() return t.chat.kind() ~= "none" end, note = "crossing page" }, 5) == "ok" then
                        local _, kind = t.chat.drain({ stop_at = "options", max_pages = 10 })
                        if kind == "options" then
                            t.chat.choose("/Yes/")
                            t.ticks(1)
                        end
                        settle_chat("back-" .. ob .. "-settle-" .. attempt)
                    end
                    t.ticks(4)
                    local _, to = t.world.tile()
                    if to.x ~= from.x or to.z ~= from.z then break end
                end
                local _, to = t.world.tile()
                t.check("back-" .. ob, to.x ~= from.x or to.z ~= from.z, from.x .. "," .. from.z .. " -> " .. to.x .. "," .. to.z)
            end
            -- the guide's option 2 (Save): "If you wish to keep Viyeldi alive, teleport out now, and you'll be
            -- guided to get the holy force" -- the hat beside the rope is left where it lies, Viyeldi is not
            -- summoned, and Camelot Teleport leaves the caves with Echned's dark dagger
            -- ANY-OF: killViyeldi talkToUngaduluForForce the Save option keeps Viyeldi alive and hands the dark dagger to Ungadulu for the Holy Force instead: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/ungadulu.rs2:525
            do
                local _, hat = t.world.obj_near("viyeldihat", 8)
                local _, dagger = t.inv.count("deathdagger")
                t.check("pickUpHat.beside", type(hat) == "table" and dagger == 1,
                    "beside the hat at " .. (type(hat) == "table" and (hat.tile_x .. "," .. hat.tile_z) or "?")
                    .. " with the dark dagger x" .. tostring(dagger) .. ": teleporting out keeps Viyeldi alive")
            end
            legends_camelot_teleport(t, "pickUpHat.camelotTeleport")
            do
                local _, at = t.world.tile()
                local _, dagger = t.inv.count("deathdagger")
                t.check("pickUpHat", at.z < 4000 and at.x > 2700 and dagger == 1 and t.npc.nearest("viyeldi", 30) ~= "ok",
                    "teleported out of the Viyeldi caves to " .. at.x .. "," .. at.z .. " with the dark dagger x"
                    .. tostring(dagger) .. ", Viyeldi never summoned")
            end

            ---------------------------------------------------------------- enterMossyRockHolyForce
            -- back to Karamja by Ardougne's boat, the band cut through, then the rocks entered by hand
            legends_barnaby_to_brimhaven(t, "enterMossyRockHolyForce")
            legends_into_jungle(t, "enterMossyRockHolyForce")
            t.exec("goto-enterMossyRockHolyForce", t.player.goto_tile, 2781, 2934, 0)
            local inside = false
            for i = 1, 12 do
                t.exec("enterMossyRockHolyForce-press-" .. i, t.player.click_loc, "lgshamancaverock1", 1)
                if not converse("enterMossyRockHolyForce-dialog-" .. i, { "/crawl through/" }) then break end
                if t.await({ level = underground, note = "underground" }, 16) == "ok" then inside = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("enterMossyRockHolyForce", inside, "crawled through the Mossy Rocks to " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- talkToUngaduluForForce
            -- quest_legends.rs2:221 legends_touch_fire_wall: with Nezikchened's first form dead the flames let the player in
            t.exec("talkToUngaduluForForce-firewall", t.player.click_loc, "lqfirewall_straight", 1, { at = { 2790, 9333 } })
            t.ticks(4)
            do
                local _, at = t.world.tile()
                t.check("talkToUngaduluForForce-inside", at.z < 9333, "inside the octagram at " .. at.x .. "," .. at.z)
            end
            -- ungadulu.rs2:525: the dark dagger handed over; the shaman ADDS the Holy Force before he takes
            -- the dagger (:533-535, "this order is correct"), so a full backpack loses the spell: a free slot first
            do
                local free = 0
                for i = 0, 27 do
                    local r, sl = t.inv.slot(i)
                    if r == "ok" and type(sl) == "table" and sl.name == "" then free = free + 1 end
                end
                t.check("talkToUngaduluForForce-room", free >= 1, "free backpack slots " .. free)
            end
            t.exec("talkToUngaduluForForce", t.player.use_on, "deathdagger", t.player.by_symbol("npc", "ungadulu_good"))
            settle_chat("talkToUngaduluForForce-settle")
            t.exec("talkToUngaduluForForce-holyforce", t.inv.await, "holyforce", 1, 10)
            t.exec("talkToUngaduluForForce-dagger", t.inv.expect_absent, "deathdagger")
            -- back out through the wall of fire, then the same trials as the first two trips
            t.exec("hf-leaveOctagram", t.player.click_loc, "lqfirewall_straight", 1, { at = { 2790, 9333 } })
            t.ticks(4)
            local past_bookcase = false
            for i = 1, 12 do
                t.exec("hf-enterBookcase-press-" .. i, t.player.click_loc, "shaman_bookcase", 1)
                if not converse("hf-enterBookcase-dialog-" .. i, { "Yes please!" }) then break end
                local squeezed = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.x >= 2798
                end, note = "squeezed past the bookcase" }, 14)
                if squeezed == "ok" then past_bookcase = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("hf-enterBookcase", past_bookcase, "in the tunnel behind the bookcase at " .. at.x .. "," .. at.z)
            end
            -- the double doors this leg opened on the first trip (temporary loc_del/loc_add swings,
            -- legends_procs.rs2 legends_double_door_swing) are back in the world: the loc revert queue
            -- keeps one lifecycle per loc (seam32), so they are picked/forced as on the first trip.
            local gate1_present = t.world.loc_near("lglockpickgatebottoml", 30) == "ok"
            do
                local _, at = t.world.tile()
                t.check("hf-gate1-state", gate1_present, "at " .. at.x .. "," .. at.z .. " lockpick gate present: " .. tostring(gate1_present))
            end
            local through_gate1 = false
            for i = 1, 14 do
                t.exec("hf-enterGate1-press-" .. i, t.player.click_loc, "lglockpickgatebottoml", 2)
                local wait = 25
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "lock page" }, wait)
                    if came ~= "ok" then break end
                    t.chat.drain({ max_pages = 40 })
                    wait = 6
                end
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9332 then through_gate1 = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("hf-enterGate1", through_gate1, "picked the lock and stands south of the gate line at " .. at.x .. "," .. at.z)
            end
            local boulder_z = { mine_test_boulder1 = 9327, mine_test_boulder2 = 9323, mine_test_boulder3 = 9319 }
            for _, symbol in ipairs({ "mine_test_boulder1", "mine_test_boulder2", "mine_test_boulder3" }) do
                local passed = false
                for i = 1, 14 do
                    t.exec("hf-mine-" .. symbol .. "-press-" .. i, t.player.click_loc, symbol, 1)
                    t.ticks(6)
                    local _, at = t.world.tile()
                    if at.z < boulder_z[symbol] then passed = true break end
                end
                local _, at = t.world.tile()
                t.check("hf-mine-" .. symbol, passed, "smashed the rock and stands past it at " .. at.x .. "," .. at.z)
            end
            local through_gate2 = false
            for i = 1, 12 do
                t.exec("hf-enterGate2-press-" .. i, t.player.click_loc, "lgstrengthtrialgatel", 1)
                converse("hf-enterGate2-dialog-" .. i, { "/very strong/" })
                t.ticks(3)
                local _, at = t.world.tile()
                if at.z < 9314 then through_gate2 = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("hf-enterGate2", through_gate2, "forced the strength doors and stands south of them at " .. at.x .. "," .. at.z)
            end
            -- the deathwings (m43_145.spawn) near the crumbled wall are aggressive: fight those that engage
            for i = 1, 4 do
                if t.npc.nearest("deathwing", 6) ~= "ok" then break end
                legends_eat_up(t, "hf-deathwing-" .. i, 60)
                t.exec("hf-deathwing-" .. i, t.player.attack, "deathwing", 2, 20)
                t.exec("hf-deathwing-dead-" .. i, t.npc.await_dead_engaged, 80, 2, { eat = { item = "shark", below = 50 } })
            end
            t.player.walk_to(2790, 9294, 160)
            local jumped = false
            for i = 1, 8 do
                t.exec("hf-jumpCrumbledWall-" .. i, t.player.click_loc, "crumbled_wall", 1)
                local over = t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.z >= 9296
                end, note = "over the crumbled wall" }, 14)
                if over == "ok" then jumped = true break end
            end
            do
                local _, at = t.world.tile()
                t.check("hf-jumpCrumbledWall", jumped, "jumped the crumbled wall, now at " .. at.x .. "," .. at.z)
            end
            t.player.walk_to(2780, 9306, 60)

            ---------------------------------------------------------------- hf-searchMarkedWall
            -- quest_legends.rs2:650; the five runes were set on the first trip, so op2 offers the door
            t.exec("hf-searchMarkedWall", t.player.click_loc, "lgancientwalldoor", 2, { at = { 2779, 9305 } })
            converse("hf-searchMarkedWall-dialog", { "Investigate the outline of the door.", "Yes, I'll go through!" })
            settle_chat("hf-searchMarkedWall-settle")
            do
                local _, at = t.world.tile()
                t.check("hf-searchMarkedWall-through", at.x < 2790 and at.z < 9305 and at.z > 9295,
                    "through the marked wall into the gem room at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- useSpellOnDoorHolyForce
            -- LostCity charge_orb.rs2:16 -> legends_cast_orb_door: Charge Water Orb on the fused gate
            t.player.walk_to(2763, 9311, 60)
            do
                local _, at = t.world.tile()
                t.check("hf-walk-magicDoor", at.z >= 9309 and at.z <= 9313, "beside the ancient gate at " .. at.x .. "," .. at.z)
            end
            t.exec("useSpellOnDoorHolyForce", t.player.cast, "charge_water_orb", t.player.by_symbol("loc", "lgmagictrialgateclosed"), 14)
            settle_chat("useSpellOnDoorHolyForce-settle")
            do
                local _, at = t.world.tile()
                t.check("useSpellOnDoorHolyForce-through", at.z >= 9318, "through the magic gate to " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- climbDownWinchHolyForce
            -- the rope stays tied (bit legends_tied_rope_winch); the bravery potion is still in effect
            for i = 1, 4 do
                if t.world.loc_near("lg_winchdown_rope", 8) ~= "ok" then
                    t.exec("hf-searchWinch-" .. i, t.player.click_loc, "lg_winchdown_norope", 1)
                    t.ticks(2)
                end
                t.exec("climbDownWinchHolyForce-" .. i, t.player.click_loc, "lg_winchdown_rope", 1)
                converse("climbDownWinchHolyForce-dialog-" .. i, { "Yes, I'll shimmy down the rope into possible doom." })
                settle_chat("climbDownWinchHolyForce-settle-" .. i)
                if t.await({ level = function()
                    local _, at = t.world.tile()
                    return at.x < 2500
                end, note = "down the winch" }, 10) == "ok" then break end
            end
            do
                local _, at = t.world.tile()
                t.check("climbDownWinchHolyForce", at.x < 2500, "down the winch into the Viyeldi caves at " .. at.x .. "," .. at.z)
            end
            -- back over the ledges and climbing rocks (quest_legends.rs2:1459-1665), forwards as on the first trip
            legends_viycaves_forward(t, "hf-", settle_chat)
            -- the barrier lets a player with the heart in the recess (stage >= 18) through (quest_legends.rs2:1816)
            for _ = 1, 4 do
                t.player.walk_to(2421, 4693, 80)
                local _, near = t.world.tile()
                if math.abs(near.x - 2421) <= 3 and math.abs(near.z - 4693) <= 3 then break end
            end
            t.exec("hf-forceBarrier", t.player.click_loc, "legendsquest_force_barrier", 1)
            settle_chat("hf-forceBarrier-settle")
            do
                local _, at = t.world.tile()
                t.check("hf-forceBarrier-through", at.z <= 4690, "through the force barrier to " .. at.x .. "," .. at.z)
            end
            -- The three heroes' skeletons (ranalph_devere.rs2:19 ai_opplayer) respawn behind the barrier and
            -- keep the player engaged at the barrier line (checkpoint 7 was refused with "Ranalph Devere is
            -- attacking", and Attack answers "I can't reach that!" across it): walk on into the south room,
            -- out of their reach, and let the engagement lapse before the boundary
            t.player.walk_to(2396, 4679, 60)
            t.ticks(12)
            do
                local _, at = t.world.tile()
                t.check("hf-southRoom", at.x <= 2400 and at.z <= 4685, "in the south room beside the boulders at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- the quiet point
            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            t.check("leg.7.end", t.chat.kind() == "none",
                "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                .. " read from the server; holy force in the backpack, in the south room beside the boulders (Echned not yet summoned)")
            -- LEG 7 END
        end },
        { name = "nezikchened_at_the_source", run = function(t)
            -- LEG 8 BEGIN: pushBoulderWithForce
            local function settle_chat(name)
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 6)
                    if came ~= "ok" then return true end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.step(name .. "-options", "FAIL", "an options page is still open")
                        return false
                    end
                end
                return true
            end

            ---------------------------------------------------------------- the pack for the fight
            -- Quest Helper (pushBoulderWithForce): combat gear, food and potions; the character wears full
            -- rune from setup, sharks were topped up to eleven in leg 7 (leg 6 dropped the prayer restores)
            do
                local _, sharks = t.inv.count("shark")
                local _, force = t.inv.count("holyforce")
                local _, bowl = t.inv.count("goldbowlbless_empty")
                t.check("leg.8.pack", force == 1 and bowl == 1 and sharks >= 5,
                    "holy force " .. force .. ", empty blessed golden bowl " .. bowl .. ", sharks " .. sharks)
            end

            ---------------------------------------------------------------- pushBoulderWithForce
            -- legends_boulder.rs2:6 below stage 22 summons Echned and opens echned_dialogue itself;
            -- echned_zekin.rs2:75 asks for the dagger, the Holy Force answers by inventory op instead
            -- ANY-OF: pushBoulderAgain pushBoulderWithForce the boulder press summons Echned for the holy force route: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/legends_boulder.rs2:6
            -- ANY-OF: giveDaggerToEchned castForce the holy force card stands in for the glowing dagger (long route): OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/echned_zekin.rs2:39
            t.player.walk_to(2395, 4679, 60)
            t.exec("pushBoulderWithForce", t.player.press, "boulder_legends", 1, 10, { at = { 2392, 4678 } })
            do
                local wait = 12
                for _ = 1, 6 do
                    if t.await({ level = function() return t.chat.kind() ~= "none" end, note = "echned page" }, wait) ~= "ok" then break end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.chat.close()
                        t.ticks(2)
                        break
                    end
                    wait = 6
                end
            end
            settle_chat("pushBoulderWithForce-settle")
            t.check("pushBoulderWithForce-echned", t.npc.nearest("echned_zekin", 8) == "ok",
                "Echned Zekin stands in the mist, chat " .. tostring(t.chat.kind()))

            ---------------------------------------------------------------- castForce (giveDaggerToEchned)
            -- echned_zekin.rs2:39 opheld1 holyforce -> legends_use_holy_force: the spirit is exposed as Nezikchened
            t.exec("castForce", t.player.inv_op, "holyforce", 1)
            settle_chat("castForce-settle")
            t.exec("castForce-nezikchened", t.npc.await_present, "nezikchened", 10, 20)

            ---------------------------------------------------------------- fightNezikchenedAtSource
            legends_eat_up(t, "fightNezikchenedAtSource", 90)
            legends_attack(t, "fightNezikchenedAtSource", "nezikchened", 30)
            do
                local _, sharks_before = t.inv.count("shark")
                local _, detail = t.exec("fightNezikchenedAtSource-dead", t.npc.await_dead_engaged, 500, 60,
                    { eat = { item = "shark", below = 50 } })
                local lowest = tonumber(tostring(detail):match("lowest hp (%d+)/"))
                local _, sharks_left = t.inv.count("shark")
                t.check("fightNezikchenedAtSource-margin", lowest ~= nil and lowest >= 25 and (sharks_left or 0) >= 1,
                    "lowest hp " .. tostring(lowest) .. "/99, sharks " .. tostring(sharks_before) .. " -> " .. tostring(sharks_left)
                    .. " (margin: lowest hp >= 25 AND sharks left >= 1)")
            end
            settle_chat("fightNezikchenedAtSource-settle")
            t.ticks(1)
            t.expect("quest.stage.defeated_nezikchened_water", t.quest.expect_stage(22))

            ---------------------------------------------------------------- pushBoulderAfterFight
            t.player.walk_to(2395, 4679, 60)
            t.exec("pushBoulderAfterFight", t.player.press, "boulder_legends", 1, 10, { at = { 2392, 4678 } })
            settle_chat("pushBoulderAfterFight-settle")
            t.exec("pushBoulderAfterFight-pool", t.world.loc_near, "lgwaterpool", 8)

            ---------------------------------------------------------------- useBowlOnSacredWater
            t.exec("useBowlOnSacredWater", t.player.use_on, "goldbowlbless_empty", t.player.by_symbol("loc", "lgwaterpool"))
            settle_chat("useBowlOnSacredWater-settle")
            t.exec("useBowlOnSacredWater-bowl", t.inv.await, "goldbowlbless_pure", 1, 10)

            ---------------------------------------------------------------- the quiet point
            t.ticks(12)
            local _, stage = t.var.server("varp_legendsquest")
            local _, at = t.world.tile()
            local _, pure = t.inv.count("goldbowlbless_pure")
            t.check("leg.8.end", t.chat.kind() == "none" and pure == 1,
                "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                .. " read from the server; the blessed golden bowl full of sacred water (goldbowlbless_pure x" .. pure .. ") carried")
            -- LEG 8 END
        end },
        { name = "yommi_totem", run = function(t)
            -- LEG 9 BEGIN: returnToSurface
            local function settle_chat(name)
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 6)
                    if came ~= "ok" then return true end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.step(name .. "-options", "FAIL", "an options page is still open")
                        return false
                    end
                end
                return true
            end
            -- the yommi tree stands on the soil copy at 2778,2916 (the guide lists 2779,2917)
            local function stands(symbol)
                local result, row = t.world.loc_near(symbol, 8)
                return result == "ok" and row.tile_x == 2778 and row.tile_z == 2916
            end
            -- polled tick by tick, not inside t.await: before 194a1ff0f a loc_near in an await predicate could
            -- raise "attempt to yield across a C-call boundary" (fixed; polling is kept as the simpler form)
            local function stands_within(name, symbol, ticks)
                for i = 0, ticks do
                    if stands(symbol) then
                        t.check(name, true, symbol .. " stands on the soil at 2778,2916 after " .. i .. " tick(s)")
                        return true
                    end
                    t.ticks(1)
                end
                t.check(name, false, "no " .. symbol .. " on the soil at 2778,2916 after " .. ticks .. " tick(s)")
                return false
            end
            local function underground()
                local _, at = t.world.tile()
                return at.z > 9000
            end

            ---------------------------------------------------------------- the pack
            -- Quest Helper (enterJungleToPlant): radimus notes, a rune axe, a machete, the blessed golden
            -- bowl, the yommi seeds, combat gear and food -- all carried from earlier legs
            do
                local _, axe = t.inv.count("rune_axe")
                local _, machete = t.inv.count("machette")
                local _, seeds = t.inv.count("yommiseeds_germ")
                local _, bowl = t.inv.count("goldbowlbless_pure")
                local _, sharks = t.inv.count("shark")
                t.check("leg.9.pack", axe == 1 and machete == 1 and seeds >= 1 and bowl == 1 and sharks >= 1,
                    "rune axe " .. axe .. ", machete " .. machete .. ", germinated seeds " .. seeds
                    .. ", golden bowl of pure sacred water " .. bowl .. ", sharks " .. sharks)
            end

            ---------------------------------------------------------------- returnToSurface
            -- guide: "Return to the surface. Teleporting out will evaporate the water but the pool above
            -- ground is restored and can be used." Camelot Teleport out of the source (the content has no
            -- teleport hook: only cutting jungle with a full bowl drains it, jungle_tree.rs2:58), so the
            -- water is poured out by hand, the bowl's own Empty op (quest_legends.rs2:1151): the bowl is
            -- empty when the reeds are used
            legends_camelot_teleport(t, "returnToSurface.camelotTeleport")
            do
                local _, at = t.world.tile()
                t.check("returnToSurface", not underground() and at.z < 4000,
                    "out of the Viyeldi caves, back on the surface at " .. at.x .. "," .. at.z)
            end
            t.exec("returnToSurface-empty", t.player.inv_op, "goldbowlbless_pure", 1)
            t.exec("returnToSurface-bowl", t.inv.await, "goldbowlbless_empty", 1, 10)

            ---------------------------------------------------------------- enterJungleToPlant
            -- Ardougne's boat to Brimhaven, the band cut through, then the open jungle to the pool; the
            -- fights the guide warns of are the animals
            legends_barnaby_to_brimhaven(t, "enterJungleToPlant")
            legends_into_jungle(t, "enterJungleToPlant")
            t.exec("goto-enterJungleToPlant", t.player.goto_tile, 2834, 2916, 0)
            do
                local _, at = t.world.tile()
                t.check("enterJungleToPlant", at.x >= 2830 and at.x <= 2840 and at.z < 2934,
                    "in the Kharazi jungle beside the pool at " .. at.x .. "," .. at.z)
            end

            ---------------------------------------------------------------- useMacheteOnReedsEnd
            local reeds = t.player.by_symbol("loc", "tall_reeds")
            t.exec("useMacheteOnReedsEnd", t.player.use_on, "machette", reeds, { at = { 2836, 2916 } })
            t.exec("useMacheteOnReedsEnd-reed", t.inv.await, "reed_hollow", 1, 10)

            ---------------------------------------------------------------- useReedOnPoolEnd
            -- quest_legends.rs2:1023: stage 25 is past the dried-up window, the empty blessed bowl is filled
            local pool = t.player.by_symbol("loc", "sacred_water")
            t.exec("useReedOnPoolEnd", t.player.use_on, "reed_hollow", pool, { at = { 2837, 2915 } })
            settle_chat("useReedOnPoolEnd-settle")
            t.exec("useReedOnPoolEnd-bowl", t.inv.await, "goldbowlbless_pure", 1, 10)

            ---------------------------------------------------------------- plantSeed
            -- legends_yommi.rs2:5: a germinated seed on the fertile soil; staged Herblore 80 rolls stat_random(40, 243)
            -- (about four in five; one in two at the guide's 45), a failed roll costs the seed, the pack carries three
            t.exec("goto-plantSeed", t.player.goto_tile, 2780, 2916, 0)
            local soil = t.player.by_symbol("loc", "fertilesoil")
            local planted = false
            for i = 1, 3 do
                t.exec("plantSeed-" .. i, t.player.use_on, "yommiseeds_germ", soil, { at = { 2778, 2916 } })
                settle_chat("plantSeed-settle-" .. i)
                -- legends_yommi.rs2:5: a good roll puts the baby tree down and the sapling 2 ticks later; a bad
                -- roll ("The plant withers and dies.") costs the seed and leaves the soil
                for _ = 1, 8 do
                    if stands("yommitree_sapling") then planted = true break end
                    t.ticks(1)
                end
                if planted then break end
            end
            do
                local _, seeds = t.inv.count("yommiseeds_germ")
                t.check("plantSeed", planted, "the yommi seed grew on the fertile soil, germinated seeds left " .. tostring(seeds))
            end
            stands_within("plantSeed-sapling", "yommitree_sapling", 30)

            ---------------------------------------------------------------- useWaterOnTree
            t.exec("useWaterOnTree", t.player.use_on, "goldbowlbless_pure", t.player.by_symbol("loc", "yommitree_sapling"), { at = { 2778, 2916 } })
            settle_chat("useWaterOnTree-settle")
            t.exec("useWaterOnTree-bowl", t.inv.await, "goldbowlbless_empty", 1, 10)
            stands_within("useWaterOnTree-adult", "yommitree_adult", 20)

            ---------------------------------------------------------------- useAxe
            t.exec("useAxe", t.player.use_on, "rune_axe", t.player.by_symbol("loc", "yommitree_adult"), { at = { 2778, 2916 } })
            settle_chat("useAxe-settle")
            stands_within("useAxe-felled", "yommitree_felled", 20)

            ---------------------------------------------------------------- useAxeAgain
            t.exec("useAxeAgain", t.player.use_on, "rune_axe", t.player.by_symbol("loc", "yommitree_felled"), { at = { 2778, 2916 } })
            settle_chat("useAxeAgain-settle")
            stands_within("useAxeAgain-trimmed", "yommitree_trimmed", 20)

            ---------------------------------------------------------------- craftTree
            t.exec("craftTree", t.player.use_on, "rune_axe", t.player.by_symbol("loc", "yommitree_trimmed"), { at = { 2778, 2916 } })
            settle_chat("craftTree-settle")
            stands_within("craftTree-totem", "yommitree_totem", 20)

            ---------------------------------------------------------------- pickUpTotem
            -- legends_yommi.rs2:148: stage 25 -> 30 (collected_totem), the totem pole joins the backpack
            t.exec("pickUpTotem", t.player.click_loc, "yommitree_totem", 1, { at = { 2778, 2916 } })
            settle_chat("pickUpTotem-settle")
            t.exec("pickUpTotem-totem", t.inv.await, "thtotempole", 1, 10)
            t.ticks(1)
            t.expect("quest.stage.collected_totem", t.quest.expect_stage(30))

            ---------------------------------------------------------------- the quiet point
            -- the jungle wolves the guide warns of ("be prepared for some fights") engage the character while it
            -- works (a checkpoint refuses "attacking Jungle Wolf"): finish any that is still fighting
            for i = 1, 4 do
                if t.npc.nearest("jungle_wolf", 8) ~= "ok" then break end
                t.exec("leg.9.wolf-attack-" .. i, t.player.attack, "jungle_wolf", 2, 20)
                t.exec("leg.9.wolf-dead-" .. i, t.npc.await_dead_engaged, 120, 6, { eat = { item = "shark", below = 50 } })
            end
            t.ticks(6)
            do
                local _, stage = t.var.server("varp_legendsquest")
                local _, at = t.world.tile()
                local _, totem = t.inv.count("thtotempole")
                t.check("leg.9.end", t.chat.kind() == "none" and totem == 1,
                    "tile " .. at.x .. "," .. at.z .. " level " .. (at.level or 0) .. ", legendsquest=" .. tostring(stage)
                    .. " read from the server; the yommi totem pole (thtotempole x" .. totem .. ") carried")
            end
            -- LEG 9 END
        end },
        { name = "totems_and_the_guild", run = function(t)
            -- LEG 10 BEGIN: useTotemOnTotem
            local function settle_chat(name)
                for _ = 1, 8 do
                    local came = t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 6)
                    if came ~= "ok" then return true end
                    local _, kind = t.chat.drain({ stop_at = "options", max_pages = 20 })
                    if kind == "options" then
                        t.step(name .. "-options", "FAIL", "an options page is still open")
                        return false
                    end
                end
                return true
            end
            local function prayer_level()
                local _, reading = t.skill.read("prayer")
                return type(reading) == "table" and reading.level or 0
            end

            -- Prayer does not regenerate: every point the final fight spends comes from a prayer potion.
            -- Prayer 60 (setup) is 60 points; a dose restores 7 + 60/4 = 22. Protect from Melee drains
            -- one point per 5 ticks at +0 prayer bonus (full rune), so a fight of T ticks costs T/5.
            local potions = { "1doseprayerrestore", "2doseprayerrestore", "3doseprayerrestore", "4doseprayerrestore" }
            local function doses_left()
                local doses = 0
                for size, pot in ipairs(potions) do
                    local got, n = t.inv.count(pot)
                    if got == "ok" and type(n) == "number" then doses = doses + size * n end
                end
                return doses
            end
            -- drink the smallest potion first until the points reach `want`; the row asserts they rose
            local function drink_to(step, want)
                local before = prayer_level()
                local drank = 0
                for _ = 1, 4 do
                    if prayer_level() >= want then break end
                    local pot
                    for _, p in ipairs(potions) do
                        local got, n = t.inv.count(p)
                        if got == "ok" and type(n) == "number" and n > 0 then pot = p break end
                    end
                    if not pot then break end
                    t.player.inv_op(pot, 1)
                    t.ticks(3)
                    drank = drank + 1
                end
                local after = prayer_level()
                t.check(step, (drank > 0 and after > before and after >= want) or (drank == 0 and before >= want),
                    "prayer " .. before .. " -> " .. after .. " after " .. drank .. " dose(s) (want >= " .. want
                    .. "), doses left " .. doses_left())
            end
            local function melee_varbit()
                local _, on = t.var.varbit("varbit_prayer_protectfrommelee")
                return on
            end
            -- Protect from Melee on if a dry prayer book switched it off; the row asserts it is on
            local function protect_on(step)
                if melee_varbit() ~= 1 then
                    t.ui.tab("prayer")
                    t.ticks(1)
                    local widget_result, widget = t.ui.widget("prayerbook:prayer15")
                    if widget_result == "ok" then t.ui.invoke(widget, 1) end
                    t.ticks(2)
                end
                local on = melee_varbit()
                t.check(step, on == 1, "prayer_protectfrommelee varbit " .. tostring(on) .. ", prayer " .. prayer_level())
            end

            ---------------------------------------------------------------- the pack
            -- Quest Helper (useTotemOnTotem): the Yommi totem, combat gear, food and potions. The
            -- character wears full rune (setup); food is topped up here, four hero fights follow.
            -- The spent lockpicks, swamp rocks and pickaxe of legs 2-7 fill the backpack first: with them
            -- carried the sharks below take the last free slots and the two prayer potions never land
            -- (leg.10.pack read sharks 11 and only leg 4's two potions, 2026-10-03).
            -- The spare reed and the two germinated seeds the planting left are dropped too: the air and
            -- law runes of the last Camelot Teleport ride in two slots until the return to Radimus.
            for _, junk in ipairs({ "lockpick", "swamprocks1", "swamprocks2", "swamprocks3", "rune_pickaxe",
                                    "reed_hollow", "yommiseeds_germ", "holyforce" }) do
                for _ = 1, 4 do
                    local got, remaining = t.inv.count(junk)
                    if got ~= "ok" or remaining == 0 then break end
                    t.player.drop(junk)
                    t.ticks(1)
                end
            end
            -- the potions first: twelve sharks on top of leftovers fill the backpack and a potion given
            -- after them never lands (b70 second account: 20 sharks, 0 potions)
            t.cheat("::give 4doseprayerrestore 2")
            t.ticks(1)
            t.cheat("::give shark 12")
            t.ticks(1)
            do
                local _, totem = t.inv.count("thtotempole")
                local _, sharks = t.inv.count("shark")
                local _, pots = t.inv.count("4doseprayerrestore")
                t.check("leg.10.pack", totem == 1 and sharks >= 10,
                    "yommi totem pole " .. totem .. ", sharks " .. sharks .. ", 4-dose prayer restores " .. pots
                    .. ", prayer " .. prayer_level())
            end
            -- the plan below drinks about 6 doses from an empty book (3 to fill to 55 before Nezikchened,
            -- about 3 more after his arrival drain); on the Save route no ancient hero rises before him
            -- (nezikchened.rs2:151), so the two 4-dose potions given above (8 doses) carry it
            do
                local doses = doses_left()
                t.check("leg.10.pack-prayer", doses >= 8, "prayer potion doses " .. doses .. " (need >= 8), prayer "
                    .. prayer_level() .. " of 60")
            end

            ---------------------------------------------------------------- Protect from Melee
            -- the guide: "Put Protect from Melee on" -- the prayer book's own button (prayerbook:prayer15).
            -- Fill the book first: it arrives empty (leg 4's fire chamber drains 90%, nothing regenerates)
            drink_to("useTotemOnTotem-drink", 50)
            do
                local tab_result, tab_detail = t.ui.tab("prayer")
                t.check("useTotemOnTotem-prayertab", tab_result == "ok", "prayer tab -> " .. tostring(tab_result) .. " " .. tostring(tab_detail))
                t.ticks(1) -- verbs-combat.md: the widget resolves a tick after the tab switch (the drink above left the inventory open)
            end
            do
                local widget_result, widget = t.ui.widget("prayerbook:prayer15")
                t.check("useTotemOnTotem-prayerwidget", widget_result == "ok", "prayerbook:prayer15 -> " .. tostring(widget_result) .. " " .. tostring(widget))
                t.ui.invoke(widget, 1)
                t.ticks(2)
                local _, on = t.var.varbit("varbit_prayer_protectfrommelee")
                t.check("useTotemOnTotem-protect", on == 1, "prayer_protectfrommelee varbit " .. tostring(on))
            end

            ---------------------------------------------------------------- useTotemOnTotem
            -- quest_legends.rs2:1838 oplocu lg_ord_totem_pole: below stage 35 the pole conjures the demon
            -- (nezikchened.rs2 summon_nezi_part3); San, Irvig and Ranalph only when Viyeldi was slain
            t.exec("goto-useTotemOnTotem", t.player.goto_tile, 2850, 2917, 0)
            local pole = t.player.by_symbol("loc", "lg_ord_totem_pole")
            t.exec("useTotemOnTotem", t.player.use_on, "thtotempole", pole, { at = { 2852, 2917 } })
            settle_chat("useTotemOnTotem-settle")

            -- `want`: drink up to it once the fighter is present (Nezikchened's arrival takes 75% of the
            -- current Prayer, nezikchened.rs2:189, so his top-up waits for him); `need`: the points the
            -- fight costs, from its length on the v3 run of 2026-10-03 (San 121, Irvig 113, Ranalph 147,
            -- Nezikchened 269 ticks) at one point per 5 ticks
            local function hero(step, symbol, want, need)
                t.exec(step .. "-present", t.npc.await_present, symbol, 12, 40)
                drink_to(step .. "-drink", want)
                protect_on(step .. "-protect")
                t.check(step .. "-prayer", prayer_level() >= need, "prayer " .. prayer_level() .. " (need >= " .. need
                    .. " for the fight), doses left " .. doses_left())
                local _, sharks_before = t.inv.count("shark")
                legends_attack(t, step, symbol, 30)
                local _, detail = t.exec(step .. "-dead", t.npc.await_dead_engaged, 400, 30, { eat = { item = "shark", below = 50 } })
                local lowest = tonumber(tostring(detail):match("lowest hp (%d+)/"))
                local _, sharks_left = t.inv.count("shark")
                t.check(step .. "-margin", lowest ~= nil and lowest >= 25 and (sharks_left or 0) >= 1,
                    "lowest hp " .. tostring(lowest) .. "/99, sharks " .. tostring(sharks_before) .. " -> " .. tostring(sharks_left)
                    .. ", prayer after " .. prayer_level() .. " (margin: lowest hp >= 25 AND sharks left >= 1)")
                settle_chat(step .. "-settle")
            end
            -- The Save route (leg 7) left Viyeldi alive: summon_nezi_part3 raises San, Irvig and Ranalph only
            -- when legends_killed_viyeldi is set (nezikchened.rs2:151, "Corrupted are we now Viyeldi was
            -- slain..."), so the pole brings Nezikchened alone. Quest Helper's kill steps are conditioned on
            -- each hero standing nearby (placingTheTotem ranalphNearby/irvigNearby/sanNearby).
            -- ANY-OF: killSan defeatDemon on the Save route Viyeldi lives and no ancient hero rises, Nezikchened is fought alone: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/nezikchened.rs2:151
            -- ANY-OF: killIrvig defeatDemon on the Save route Viyeldi lives and no ancient hero rises, Nezikchened is fought alone: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/nezikchened.rs2:151
            -- ANY-OF: killRanalph defeatDemon on the Save route Viyeldi lives and no ancient hero rises, Nezikchened is fought alone: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/nezikchened.rs2:151
            t.ticks(2)
            do
                local risen = {}
                for _, symbol in ipairs({ "san_tojalon", "irvig_senay", "ranalph_devere" }) do
                    if t.npc.nearest(symbol, 24) == "ok" then risen[#risen + 1] = symbol end
                end
                t.check("useTotemOnTotem-noHeroes", #risen == 0, "ancient heroes within 24 tiles after the pole: "
                    .. (#risen == 0 and "none (Viyeldi lives)" or table.concat(risen, ", ")))
            end
            hero("defeatDemon", "nezikchened", 55, 55)
            t.ticks(2)
            t.expect("quest.stage.defeated_nezikchened_final", t.quest.expect_stage(35))
            -- the rest of the leg is talk and travel: Protect from Melee off
            do
                if melee_varbit() == 1 then
                    t.ui.tab("prayer")
                    t.ticks(1)
                    local widget_result, widget = t.ui.widget("prayerbook:prayer15")
                    if widget_result == "ok" then t.ui.invoke(widget, 1) end
                    t.ticks(2)
                end
                local on = melee_varbit()
                t.check("defeatDemon-protectOff", on == 0, "prayer_protectfrommelee varbit " .. tostring(on) .. ", prayer " .. prayer_level()
                    .. ", doses left " .. doses_left())
            end

            ---------------------------------------------------------------- useTotemOnTotemAgain
            -- quest_legends.rs2:1820: stage 35 -> 40, the corrupted pole is replaced and Gujuo comes
            t.exec("useTotemOnTotemAgain", t.player.use_on, "thtotempole", t.player.by_symbol("loc", "lg_ord_totem_pole"), { at = { 2852, 2917 } })
            do
                local pages = {}
                for _ = 1, 30 do
                    if t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 8) ~= "ok" then break end
                    local _, text = t.chat.text()
                    local _, head = t.chat.head()
                    pages[#pages + 1] = t.chat.kind() .. ":" .. tostring(head) .. "/" .. tostring(text)
                    t.chat.drain({ stop_at = "options", max_pages = 1 })
                end
                t.check("useTotemOnTotemAgain-pages", true, table.concat(pages, " | "))
            end
            t.ticks(2)
            -- the pages above are the whole scene: the pole is replaced (stage 40), Gujuo appears beside
            -- the player on his own (quest_legends.rs2:1823-1826 npc_add gujuo + opplayer2) and his stage-40
            -- talk (gujuo.rs2:113) hands over the gilded totem pole and moves the stage to 45
            t.exec("useTotemOnTotemAgain-gift", t.inv.await, "thtotempolegift", 1, 10)
            t.expect("quest.stage.got_gilded_totem", t.quest.expect_stage(45))
            -- ANY-OF: summonGujou useTotemOnTotemAgain the replaced pole itself brings Gujuo, no bullroarer swing is asked for: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/quest_legends.rs2:1823
            -- ANY-OF: talkToGujouForTotem useTotemOnTotemAgain Gujuo opens his own stage-40 talk and gives the gift, then leaves: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/gujuo.rs2:113

            ---------------------------------------------------------------- returnToRadimus
            -- Karamja is an island: Camelot Teleport home (the guide's hint is a teleport too), overland to
            -- the guild's road (reach.py 2757,3478 -> 2728,3345 REACH 172), the mithril gates
            -- (legends_gate.rs2, a walk-through) and the hut's door by their own clicks
            legends_camelot_teleport(t, "returnToRadimus.camelotTeleport")
            t.exec("goto-returnToRadimus", t.player.goto_tile, 2728, 3346, 0)
            t.exec("returnToRadimus-gate", t.player.cross_gate, { loc = "legendsguildgatel", at = { 2728, 3349, 0 },
                near = { 2728, 3348 }, far_ok = function(tile) return tile.z >= 3350 end,
                far_desc = "inside the guild's mithril gates, z >= 3350" })
            do
                local walked = t.player.walk_to(2727, 3368, 40)
                local _, at = t.world.tile()
                t.check("returnToRadimus-inside", walked == "ok" and at.z >= 3360, "inside the grounds at " .. at.x .. "," .. at.z)
            end
            t.exec("returnToRadimus-door", t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { 2726, 3368, 0 }, near = { 2727, 3368 }, far = { 2725, 3368 } })
            t.exec("returnToRadimus", t.player.talk_to, "radimus_erkle_hut")
            settle_chat("returnToRadimus-dialog")
            t.ticks(2)
            t.expect("quest.stage.returned_to_radimus", t.quest.expect_stage(50))

            ---------------------------------------------------------------- talkToRadimusInGuild
            -- legends_door.rs2:1: from stage 50 the guild's main doors open (walk in from the hut, the
            -- doors stand at 2728,3373 / 2729,3373)
            t.exec("talkToRadimusInGuild.hutDoorOut", t.player.pass_door, { closed = "poshdoor", open = "poshdooropen",
                at = { 2726, 3368, 0 }, near = { 2725, 3368 }, far = { 2727, 3368 } })
            do
                local walked = t.player.walk_to(2728, 3371, 30)
                local _, at = t.world.tile()
                t.check("goto-talkToRadimusInGuild", walked == "ok", "at the hall doors " .. at.x .. "," .. at.z .. ", walk " .. tostring(walked))
            end
            t.exec("talkToRadimusInGuild-doors", t.player.click_loc, "legendsguilddoorl", 1, { at = { 2728, 3373 } })
            t.ticks(3)
            do
                local walked = t.player.walk_to(2729, 3380, 30)
                local _, at = t.world.tile()
                t.check("talkToRadimusInGuild-hall", walked == "ok" and at.z >= 3374,
                    "in the main hall at " .. at.x .. "," .. at.z .. ", walk " .. tostring(walked))
            end
            -- radimus_erkle.rs2:13: he greets, offers the training; each pick (label radimus_train, :143) adds
            -- 30,000 xp (stat_advance $skill, 300000 tenths) and 5 to the stage; four picks -> stage 70
            local xp_before_result, xp_before = t.skill.snapshot()
            t.check("talkToRadimusInGuild-snapshot", xp_before_result == "ok", "skill.snapshot before the hand-in -> " .. tostring(xp_before_result))
            t.exec("talkToRadimusInGuild", t.player.talk_to, "radimus_erkle_guild")
            local function to_options(name)
                t.await({ level = function() return t.chat.kind() ~= "none" end, note = "page" }, 12)
                local _, kind = t.chat.drain({ stop_at = "options", max_pages = 30 })
                if kind ~= "options" then
                    t.step(name, "FAIL", "wanted an options page, got " .. tostring(kind))
                    return false
                end
                return true
            end
            if to_options("talkToRadimusInGuild-welcome") then
                t.exec("talkToRadimusInGuild-train", t.chat.choose, "Yes, I'll train now.")
            end
            -- attack, defence, strength (menu 1), hitpoints (menu 2)
            local picks = { { 1 }, { 2 }, { 3 }, { 4, 1 } }
            local names = { "attack", "defence", "strength", "hitpoints" }
            for i, path in ipairs(picks) do
                for j, index in ipairs(path) do
                    if to_options("talkToRadimusInGuild-menu-" .. names[i] .. "-" .. j) then
                        t.exec("talkToRadimusInGuild-pick-" .. names[i] .. "-" .. j, t.chat.choose, index)
                    end
                end
                t.ticks(1)
            end
            -- the fourth pick reaches stage 70 and radimus_training (:92) queues legends_quest_complete
            -- (:95) in the same talk, so the guide's second talk (talkToRadimusInGuildAgain) has no scene left
            -- ANY-OF: talkToRadimusInGuildAgain talkToRadimusInGuild the fourth training pick already runs radimus_training's stage-70 branch and queues legends_quest_complete in the same talk: OSRS-Content/osrs-content/server/scripts/osrs243/quests/quest_legends/scripts/radimus_erkle.rs2:95
            t.exec("talkToRadimusInGuild-finish", t.chat.drain, { max_pages = 20 })
            t.ticks(4)

            ---------------------------------------------------------------- the rewards
            -- Quest Helper rewards: 4 quest points, 30,000 xp in each of four skills of the player's
            -- choice (120,000 in all), access to the Legends' Guild, the dragon square shield
            for _, skill in ipairs(names) do
                local gain_result, gain_detail = t.skill.expect_gain(skill, 30000, xp_before)
                t.check("reward." .. skill .. "_xp", gain_result, skill .. " gain 30,000 xp -> " .. tostring(gain_detail))
            end
            t.quest.expect_complete()
            -- LEG 10 END
            t.finish(0)
        end },
    },
}
