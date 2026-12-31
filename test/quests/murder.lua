-- Murder Mystery from the first visit to the scroll, as RSProx index 4441 plays it
-- (docs/rsprox-analysis/quests/murder_mystery.md): Gossip and the ignored questions, the hall guard's
-- confirm, the study, the thread proof handed in alone, the poison salesman, the proof, the case.
--
-- The culprit is the player's own roll, %murdersus 1..6 = Anna..Frank, sent on the tick of the stage
-- (4441 [294], where it was 1). This test plays whichever it rolls; _murder_branches.lua plays all six.
--
-- THE ROUTE (fix_b59, owner rule 2026-10-03: no goto into or out of any
-- closed space). Every room is entered and left on foot through its door
-- with t.player.pass_door, pressed by tile AND level:
--   * the mansion grounds are walled in (456 tiles, comp.py 2741 3562): the
--     only way in or out is the double gate murder_qip_metalgateclosedl/r
--     (2741-2742,3555, north edge). Every goto lands on, and leaves from,
--     the road south of it (2741,3552).
--   * level 0: the front double door kr_mansion_double_door_l/r (2740-2741,
--     3572, north edge) opens on the front room (x 2736-2744, z 3573-3575),
--     which runs west into the corridor x 2736-2737 z 3576-3582 (the
--     staircase stands at 2736-2737,3581-3582). Off the front room,
--     kr_sin_poshdoor 2745,3575 (W edge) to the antechamber and 2746,3576
--     (N edge) from it to the study (x 2746-2747, z 3577-3582: dagger and
--     pungent pot), and 2741,3576 (S edge) to the central hall (x 2738-2744,
--     z 3576-3582) where David and Frank stand. Off the corridor (all E
--     edge): 2735,3575 Anna's room, 2735,3578 Bob's room, 2735,3580 the
--     kitchen and its flour barrel.
--   * the shed with the flypaper sacks opens only to the west yard, by
--     kr_sin_poordoor 2731,3579 (N edge).
--   * level 1, by murder_qip_spiralstairs (2736,3581,0: ~climb(1) outside
--     King's Ransom since seam pass matthew-mbp-m4-b59-seam1, landing
--     2737,3580,1) and back down by murder_qip_spiralstairstop: the landing
--     x 2736-2737 z 3578-3580, the corridor z 3577 x 2736-2744 and the strip
--     x 2743-2744 z 3577-3582. Off them (kr_sin_poshdoor, level-1 copies;
--     the two at 2735,3578 and 2735,3580 stand straight above the level-0
--     doors of the same tile): 2735,3580 (E edge) Carol's room with her
--     barrel; 2735,3578 (E) David's room with his barrel; 2745,3581 (W)
--     Elizabeth's room with her barrel; 2745,3578 (W) Frank's room with his
--     barrel; 2736,3577 (S edge) the south bedroom with David's spiders'
--     nest (2740,3574,1).
--   * the first trip: Camelot Teleport from the Lumbridge fixture tile
--     (every walk from there opens the Taverley members' gate
--     membergater 2933,3320), then the open road north to 2741,3552.
--     The later hops between the mansion road and the pub street are
--     open overland travel (reach.py: REACH closed-doors both ways).
--   * the Seers' pub: its front double door stands open in the map
--     (kr_opendoubledoor_l/r 2694-2695,3488): the goto lands on the street,
--     the open leaf is asserted, and the player walks in and back out.

-- --------------------------------------------------------------- helpers

local function txt(v)
    local kind = type(v)
    if kind == "string" or kind == "number" or kind == "boolean" or kind == "nil" then
        return tostring(v)
    end
    return "<" .. kind .. ">"
end

local function tile_text(r, tt)
    if r == "ok" and type(tt) == "table" then
        return tt.x .. "," .. tt.z .. "," .. tt.level
    end
    return tostring(r)
end

-- Walk to x,z on `level` (default 0) and grade the tile reached: within
-- one tile of the target, on that level, and on the side `side_ok` names
-- (walk_to answers ok with no detail, so the tile read is the evidence).
local function walk_check(t, name, x, z, side_ok, side_desc, level)
    level = level or 0
    local wr = t.player.walk_to(x, z, 60)
    local tr, tt = t.world.tile()
    t.check(name,
        tr == "ok" and tt.level == level and math.abs(tt.x - x) <= 1 and math.abs(tt.z - z) <= 1 and side_ok(tt),
        "walk_to " .. x .. "," .. z .. "," .. level .. " -> " .. tostring(wr) .. "; tile " .. tile_text(tr, tt)
            .. " (want within 1 on level " .. level .. ", " .. side_desc .. ")")
end

-- Cross one door or gate on foot: t.player.pass_door (b59-seam1,
-- docs/quest_authoring/verbs-pointer.md). It walks to the near side, reads
-- the CLOSED leaf on the exact door tile AND level (kr_sin_poshdoor has a
-- level-1 copy straight above 2735,3578 and 2735,3580), presses it and
-- grades the closed leaf leaving and the open leaf standing within 1 -- or,
-- when an earlier crossing left the door open, grades the open leaf on
-- that level and does not press it -- then walks through and grades the far
-- tile with far_ok, which names the level too.
local function pass_door(t, name, closed_sym, open_sym, door_x, door_z, near_x, near_z, far_x, far_z, far_ok, far_desc, level)
    t.exec(name, t.player.pass_door, {
        closed = closed_sym, open = open_sym,
        at = { door_x, door_z, level or 0 },
        near = { near_x, near_z }, far = { far_x, far_z },
        far_ok = far_ok, far_desc = far_desc,
    })
end

-- Await `await_sym` in the pack, then grade the exact counts `want` lists
-- ({ {sym, n}, ... }): a "use X on Y" row proves the used item LEFT the pack
-- and the product arrived, not just that the click answered.
local function pack_after(t, name, await_sym, want)
    local ar, ad = t.inv.await(await_sym, 1, 6)
    local ok = ar == "ok"
    local parts = { "inv.await(" .. await_sym .. ") -> " .. tostring(ar) .. " " .. txt(ad) }
    for i = 1, #want do
        local cr, c = t.inv.count(want[i][1])
        ok = ok and cr == "ok" and c == want[i][2]
        parts[#parts + 1] = want[i][1] .. "=" .. txt(c) .. " (want " .. want[i][2] .. ")"
    end
    t.check(name, ok, table.concat(parts, "; "))
end

-- Sites (maps/m42_55.jl2).
local GATE, GATE_OPEN = "murder_qip_metalgateclosedl", "murder_qip_metalgateopenl"
local FRONT, FRONT_OPEN = "kr_mansion_double_door_l", "kr_mansion_open_double_door_l"
local POSH, POSH_OPEN = "kr_sin_poshdoor", "kr_sin_poshdooropen"
local POOR, POOR_OPEN = "kr_sin_poordoor", "kr_sin_poordooropen"

-- Areas. Every predicate names its floor: pass_door grades the far tile
-- with it alone.
local function on(level, x0, x1, z0, z1)
    return function(tt)
        return tt.level == level and tt.x >= x0 and tt.x <= x1 and tt.z >= z0 and tt.z <= z1
    end
end
local function in_grounds(tt) return tt.level == 0 and tt.z >= 3556 end
local function on_road(tt) return tt.level == 0 and tt.z <= 3555 end
local function outside_front(tt) return tt.level == 0 and tt.z <= 3572 end
local function west_yard(tt) return tt.level == 0 and tt.z <= 3579 and tt.x <= 2732 end
-- level 0 inside: the front room and the west corridor (open to each other)
local in_front_room = on(0, 2736, 2744, 3573, 3575)
local in_west_corridor = on(0, 2736, 2737, 3576, 3582)
local function in_hall(tt) return in_front_room(tt) or in_west_corridor(tt) end
local in_central_hall = on(0, 2738, 2744, 3576, 3582)
local in_antechamber = on(0, 2745, 2747, 3574, 3576)
local in_study = on(0, 2746, 2747, 3577, 3582)
local in_kitchen = on(0, 2733, 2735, 3580, 3582)
local in_shed = on(0, 2731, 2732, 3580, 3581)
-- level 1: the landing, the corridor and the east strip (open to each other)
local function upper_hall(tt)
    return on(1, 2736, 2737, 3577, 3580)(tt) or on(1, 2736, 2744, 3577, 3577)(tt)
        or on(1, 2743, 2744, 3577, 3582)(tt)
end
local in_south_bedroom = on(1, 2733, 2747, 3574, 3576)

return {
    id = "murder",
    fixture = "fresh_lumbridge.ini",
    max_frames = 160000,
    setup = {
        "::clearinv",
        "::give pot_empty 1",
        -- Camelot Teleport, cast once from Lumbridge (see THE ROUTE).
        "::setlevel magic 45",
        "::give airrune 5",
        "::give lawrune 1",
    },

    run = function(t)
        -- room is the barrel room's door: { door x, z, level, outside tile x,z, inside tile x,z, inside
        -- predicate + text, way-back tile x,z, way-back predicate + text }. talk is where the suspect
        -- stands (m42_55.spawn): "room", "hall" (the level-0 central hall) or "garden".
        local SUS = {
            [1] = {
                name = "anna", npc = "kr_anna_sinclair_multi",
                barrel = "murderbarrela", barrel_level = 0,
                room = { 2735, 3575, 0, 2736, 3575, 2734, 3576,
                    on(0, 2733, 2735, 3574, 3577), "in Anna's room x 2733-2735 z 3574-3577, level 0",
                    2737, 3575, in_hall, "back in the front room / corridor, level 0" },
                talk = "room",
                item = "murdernecklace", itemdust = "murdernecklacedust", print = "murderfingerprinta",
                poison_loc = "murdercompost", proof = "nobody's used poison here",
            },
            [2] = {
                name = "bob", npc = "kr_bob_sinclair_multi",
                barrel = "murderbarrelb", barrel_level = 0,
                room = { 2735, 3578, 0, 2736, 3578, 2734, 3578,
                    on(0, 2733, 2735, 3578, 3579), "in Bob's room x 2733-2735 z 3578-3579, level 0",
                    2737, 3578, in_hall, "back in the corridor, level 0" },
                talk = "garden",
                item = "murdercup", itemdust = "murdercupdust", print = "murderfingerprintb",
                poison_loc = "murderhive", proof = "don't seem poisoned at all",
            },
            [3] = {
                name = "carol", npc = "kr_carol_sinclair_multi",
                barrel = "murderbarrelc", barrel_level = 1,
                room = { 2735, 3580, 1, 2736, 3580, 2734, 3580,
                    on(1, 2733, 2735, 3580, 3582), "in Carol's room x 2733-2735 z 3580-3582, level 1",
                    2737, 3580, upper_hall, "back on the level-1 landing" },
                talk = "room",
                item = "murderbottle", itemdust = "murderbottledust", print = "murderfingerprintc",
                poison_loc = "murderdrain", proof = "nobody's cleaned it recently",
            },
            [4] = {
                name = "david", npc = "kr_david_sinclair_multi",
                barrel = "murderbarreld", barrel_level = 1,
                room = { 2735, 3578, 1, 2736, 3578, 2734, 3578,
                    on(1, 2733, 2735, 3577, 3579), "in David's room x 2733-2735 z 3577-3579, level 1",
                    2737, 3578, upper_hall, "back on the level-1 landing" },
                talk = "hall",
                item = "murderbook", itemdust = "murderbookdust", print = "murderfingerprintd",
                poison_loc = "murderweb", poison_upstairs = true, proof = "nobody's used poison here",
            },
            [5] = {
                name = "elizabeth", npc = "kr_elizabeth_sinclair_multi",
                barrel = "murderbarrele", barrel_level = 1,
                room = { 2745, 3581, 1, 2744, 3581, 2746, 3580,
                    on(1, 2745, 2747, 3580, 3582), "in Elizabeth's room x 2745-2747 z 3580-3582, level 1",
                    2743, 3581, upper_hall, "back in the level-1 east strip" },
                talk = "room",
                item = "murderneedle", itemdust = "murderneedledust", print = "murderfingerprinte",
                -- quest_murder_poisonproof.rs2:82-86: the murderer arm's
                -- mosquitos mesbox, a player line, then the proof mesbox.
                poison_loc = "murderfountain", proof = "nobody's used poison here",
                proof_pages = {
                    "mesbox:The fountain is swarming with mosquitos",
                    "player:I hate mosquitos",
                    "mesbox:It's certainly clear nobody's used poison here",
                },
            },
            [6] = {
                name = "frank", npc = "kr_frank_sinclair_multi",
                barrel = "murderbarrelf", barrel_level = 1,
                room = { 2745, 3578, 1, 2744, 3578, 2746, 3578,
                    on(1, 2745, 2747, 3577, 3579), "in Frank's room x 2745-2747 z 3577-3579, level 1",
                    2743, 3578, upper_hall, "back in the level-1 east strip" },
                talk = "hall",
                item = "murderpot", itemdust = "murderpotdust", print = "murderfingerprintf",
                poison_loc = "murdersign", proof = "nobody's cleaned it recently",
            },
        }
        local NAME = { "Anna", "Bob", "Carol", "David", "Elizabeth", "Frank" }
        local FATHER = { "her", "his", "her", "his", "her", "his" }
        local PLACE = { "compost heap", "beehive", "drain", "spiders nest", "fountain", "Sinclair Crest" }
        local THREAD = { "murderthreadg", "murderthreadr", "murderthreadr", "murderthreadg", "murderthreadb", "murderthreadb" }
        local HERE = "player:I'm here to help the guards with their investigation."

        t.quest.bind({
            varp = "varp_murderquest",
            constants = { not_started = 0, started = 1, complete = 2 },
            display = "Murder Mystery",
            points = 3,
        })
        t.ticklog.start()

        local function talk(name, sym, pages)
            t.exec(name .. ".talk", t.player.talk_to, sym, 1)
            t.exec(name, t.chat.play, pages)
        end
        local function said(name, press, line)
            press[1](press[2], press[3])
            t.ticks(4)
            local _, lines = t.chat.lines(0)
            local hit = false
            for i = math.max(1, #(lines or {}) - 5), #(lines or {}) do
                local text = type(lines[i]) == "table" and lines[i].text or tostring(lines[i])
                if text:find(line, 1, true) then hit = true end
            end
            t.check(name, hit, line)
        end
        local function journal(name, rows)
            local r, j = t.ui.journal_open("Murder Mystery")
            local lines = (r == "ok" and j and j.lines) or {}
            if r == "ok" then t.ui.journal_close() end
            local got = table.concat(lines, "/")
            local want = table.concat(rows, "/")
            t.check(name, r == "ok" and got:find(want, 1, true) ~= nil, tostring(r) .. " " .. got .. " (want " .. want .. ")")
        end
        local BEGAN = {
            "Lord Sinclair, a prominent nobleman, had been horribly", "murdered at his mansion. The guards had been sent to",
            "investigate his murder, but have been completely stuck.",
        }
        local function rows(...)
            local all = {}
            for _, l in ipairs(BEGAN) do all[#all + 1] = l end
            for _, l in ipairs({ ... }) do all[#all + 1] = l end
            return all
        end

        -- ------------------------------------------------- route pieces
        local function grounds_in(tag)
            t.exec("goto.road." .. tag, t.player.goto_tile, 2741, 3552, 0)
            t.ticks(2)
            pass_door(t, "grounds.in." .. tag, GATE, GATE_OPEN, 2741, 3555, 2741, 3554, 2741, 3557,
                in_grounds, "inside the grounds, z >= 3556, level 0")
        end
        local function grounds_out(tag)
            pass_door(t, "grounds.out." .. tag, GATE, GATE_OPEN, 2741, 3555, 2741, 3556, 2741, 3553,
                on_road, "on the road south of the gate, z <= 3555, level 0")
        end
        local function mansion_in(tag)
            pass_door(t, "mansion.in." .. tag, FRONT, FRONT_OPEN, 2740, 3572, 2740, 3572, 2740, 3574,
                in_front_room, "in the front room x 2736-2744 z 3573-3575, level 0")
        end
        local function mansion_out(tag)
            pass_door(t, "mansion.out." .. tag, FRONT, FRONT_OPEN, 2740, 3572, 2740, 3573, 2740, 3570,
                outside_front, "outside the front door, z <= 3572, level 0")
        end
        local function central_in(tag)
            pass_door(t, "centralhall.in." .. tag, POSH, POSH_OPEN, 2741, 3576, 2741, 3575, 2741, 3577,
                in_central_hall, "in the central hall x 2738-2744 z 3576-3582, level 0")
        end
        local function central_out(tag)
            pass_door(t, "centralhall.out." .. tag, POSH, POSH_OPEN, 2741, 3576, 2741, 3576, 2741, 3574,
                in_front_room, "back in the front room, level 0")
        end
        local function kitchen_in(tag)
            pass_door(t, "kitchen.in." .. tag, POSH, POSH_OPEN, 2735, 3580, 2736, 3580, 2734, 3581,
                in_kitchen, "in the kitchen x 2733-2735 z 3580-3582, level 0")
        end
        local function kitchen_out(tag)
            pass_door(t, "kitchen.out." .. tag, POSH, POSH_OPEN, 2735, 3580, 2735, 3580, 2737, 3580,
                in_west_corridor, "back in the corridor x 2736-2737, level 0")
        end
        local function room_in(s, tag)
            local r = s.room
            pass_door(t, "room.in." .. tag .. "." .. s.name, POSH, POSH_OPEN, r[1], r[2], r[4], r[5], r[6], r[7],
                r[8], r[9], r[3])
        end
        local function room_out(s, tag)
            local r = s.room
            pass_door(t, "room.out." .. tag .. "." .. s.name, POSH, POSH_OPEN, r[1], r[2], r[1], r[2], r[10], r[11],
                r[12], r[13], r[3])
        end
        local function bedroom_in(tag)
            pass_door(t, "bedroom.in." .. tag, POSH, POSH_OPEN, 2736, 3577, 2736, 3577, 2736, 3576,
                in_south_bedroom, "in the level-1 south bedroom z 3574-3576", 1)
        end
        local function bedroom_out(tag)
            pass_door(t, "bedroom.out." .. tag, POSH, POSH_OPEN, 2736, 3577, 2736, 3576, 2736, 3578,
                upper_hall, "back on the level-1 landing", 1)
        end
        local function take_flour(tag)
            t.exec("flour.get." .. tag, t.player.click_loc, "flourbarrel", 2)
            t.exec("flour.close." .. tag, t.chat.drain, { stop_at = "none" })
            pack_after(t, "flour.have." .. tag, "pot_flour", { { "pot_flour", 1 }, { "pot_empty", 0 } })
        end

        -- The staircase (2736-2737,3581-3582 on both floors), climbed by
        -- click: the row is the level change, then the landing within 1 of
        -- the stair tile and in the space it opens on (seam run: up lands
        -- 2737,3580,1, down 2736,3580,0).
        local function climb(name, sym, from_level, to_level, landed_ok, landed_desc)
            local br, bt = t.world.tile()
            local cr, cd = t.player.click_loc(sym, 1, { at = { 2736, 3581, from_level } })
            local ar = t.await({
                level = function()
                    local lr, lv = t.world.level()
                    return lr == "ok" and lv == to_level
                end,
                note = sym .. ": waiting for level " .. to_level,
            }, 8)
            local tr, tt = t.world.tile()
            t.check(name,
                br == "ok" and bt.level == from_level and ar == "ok" and tr == "ok" and tt.level == to_level
                    and math.abs(tt.x - 2736) <= 1 and math.abs(tt.z - 3581) <= 1 and landed_ok(tt),
                "from " .. tile_text(br, bt) .. "; click_loc(" .. sym .. ", 1, at 2736,3581," .. from_level .. ") -> "
                    .. tostring(cr) .. " " .. txt(cd) .. "; level " .. to_level .. " await -> " .. tostring(ar)
                    .. "; landed " .. tile_text(tr, tt) .. " (want level " .. to_level
                    .. ", within 1 of the stairs 2736,3581, " .. landed_desc .. ")")
        end
        local function stairs_up(tag)
            walk_check(t, "stairs.up." .. tag .. ".atFoot", 2737, 3580, in_west_corridor,
                "in the corridor beside the staircase 2736,3581")
            climb("stairs.up." .. tag, "murder_qip_spiralstairs", 0, 1, upper_hall, "on the level-1 landing")
        end
        local function stairs_down(tag)
            walk_check(t, "stairs.down." .. tag .. ".atTop", 2737, 3580, upper_hall,
                "on the level-1 landing beside the stair top", 1)
            climb("stairs.down." .. tag, "murder_qip_spiralstairstop", 1, 0, in_west_corridor,
                "in the level-0 corridor")
        end

        -- --------------------------------------------------- the first visit [139..237]
        t.player.teleport_cast("camelot_teleport", { 2757, 3478, 0 }, { name = "camelotTeleport",
            runes = { { "airrune", 5 }, { "lawrune", 1 } }, where = "Camelot, tele_coord 0_43_54_5_22" })
        t.exec("goto.road.gossip", t.player.goto_tile, 2741, 3552, 0)
        talk("gossip.before", "gossipy_man", { "npc:There's some kind of commotion up at the Sinclair place I hear. Not surprising all things considered.", "end" })
        grounds_in("accept")
        mansion_in("accept")
        central_in("accept")
        said("frank.before", { t.player.talk_to, "kr_frank_sinclair_multi", 1 }, "He is ignoring you.")
        said("david.before", { t.player.talk_to, "kr_david_sinclair_multi", 1 }, "He is ignoring you.")

        -- --------------------------------------------------- accept [288..296]
        talk("accept.quest", "kr_murderguard_house_multi", {
            "player:What's going on here?",
            "npc:Oh, it's terrible! Lord Sinclair has been murdered",
            "npc:If you can help us we will be very grateful",
            "options", "choose:Yes.",
            "player:Sure, I'll help!", "npc:Thanks a lot!",
            "player:What should I be doing to help?", "npc:Look around and investigate who might be responsible.", "end",
        })
        t.expect("quest.stage.started", t.quest.expect_stage("started"))
        local rr, roll = t.var.server("varp_murdersus")
        t.check("roll.sent", rr == "ok" and type(roll) == "number" and roll >= 1 and roll <= 6,
            "varp_murdersus -> " .. tostring(rr) .. " " .. tostring(roll) .. " (1..6, with the stage: 4441 [294])")
        journal("journal.started", rows("One of the guards has asked me for my help in solving the",
            "murder. I should examine the crime scene very closely for", "evidence, and interrogate everybody in the area carefully"))

        -- --------------------------------------------------- the two in the hall [304..327], [493..495]
        talk("frank.who", "kr_frank_sinclair_multi", { HERE, "npc:Good for you. Now what do you want?", "npc:...And can you spare me any money? I'm a little short...", "options",
            "choose:Who do you think was responsible?", "player:Who do you think was responsible?", "npc:I don't know.", "npc:You don't know how long it takes an inheritance", "end" })
        talk("frank.where", "kr_frank_sinclair_multi", { HERE, "npc:Good for you.", "npc:...And can you spare me", "options",
            "choose:Where were you when the murder happened?", "player:Where were you when the murder happened?", "npc:I don't know, somewhere around here probably.", "npc:Could you spare me a few coins?", "end" })
        talk("david.who", "kr_david_sinclair_multi", { HERE, "npc:And? Make this quick", "options", "choose:Who do you think was responsible?", "player:Who do you think was responsible?",
            "npc:I don't really know or care.", "npc:There was a suspicious red headed man", "end" })
        central_out("accept")

        -- --------------------------------------------------- the study [554..587]
        pass_door(t, "antechamber.in", POSH, POSH_OPEN, 2745, 3575, 2744, 3575, 2746, 3575,
            in_antechamber, "in the antechamber x 2745-2747 z 3574-3576")
        pass_door(t, "study.in", POSH, POSH_OPEN, 2746, 3576, 2746, 3576, 2746, 3577,
            in_study, "in the study x 2746-2747 z 3577-3582")
        t.exec("weapon.pickup", t.player.click_obj, "murderweapon")
        t.exec("weapon.box", t.chat.play, { "mesbox:This knife doesn't seem sturdy enough to have killed Lord Sinclair.", "end" })
        pack_after(t, "weapon.have", "murderweapon", { { "murderweapon", 1 } })
        said("weapon.again", { t.player.click_obj, "murderweapon" }, "I already have the murder weapon.")
        t.exec("pot.pickup", t.player.click_obj, "murderpot2")
        t.exec("pot.box", t.chat.play, { "mesbox:It seems like Lord Sinclair was drinking from this before he died.", "end" })
        pack_after(t, "pot.have", "murderpot2", { { "murderpot2", 1 } })
        said("bookcase", { t.player.click_loc, "kr_sin_bookcase4a", 1 }, "You search the books...")
        t.exec("window.op", t.player.click_loc, "kr_mansion_window_multi_01", 2)
        t.exec("window.box", t.chat.play, { "mesbox:Some thread seems to have been caught on a loose nail on the window.", "end" })
        pack_after(t, "evidence.thread", THREAD[roll], { { THREAD[roll], 1 } })
        t.shot("evidence.thread")
        journal("journal.found", rows("One of the guards has asked me for my help in solving the",
            "murder. I should examine the crime scene very closely for", "evidence, and interrogate everybody in the area carefully", "",
            "I have found some coloured thread. It might be useful.", "I have taken the murder weapon. I think it might help me.",
            "I have a strange smelling pot. It seems like a clue."))
        pass_door(t, "study.out", POSH, POSH_OPEN, 2746, 3576, 2746, 3577, 2746, 3575,
            in_antechamber, "back in the antechamber")
        pass_door(t, "antechamber.out", POSH, POSH_OPEN, 2745, 3575, 2745, 3575, 2743, 3575,
            in_hall, "back in the hall")

        -- --------------------------------------------------- the thread alone [1556..1562]
        central_in("thread")
        talk("guard.how", "kr_murderguard_house_multi", { "options", "choose:How did Lord Sinclair die?", "player:How did Lord Sinclair die?", "npc:Well, it's all very mysterious.", "npc:The door was found locked", "end" })
        talk("guard.thread", "kr_murderguard_house_multi", { "options", "choose:I know who did it!", "player:I know who did it!", "player:I have proof that it wasn't any of the servants!",
            "mesbox:You show the guard the thread you found on the window.", "player:All the servants dress in black", "npc:That's some good work there.", "end" })
        central_out("thread")
        mansion_out("study")

        -- --------------------------------------------------- the window from outside [663..667], the shed [1211..1238]
        walk_check(t, "window.walk", 2748, 3576,
            function(tt) return tt.x >= 2748 and tt.z <= 3577 end, "outside the east wall, x >= 2748")
        t.exec("window.again.op", t.player.click_loc, "kr_mansion_window_multi_01", 2)
        t.exec("window.again", t.chat.play, { "mesbox:Some thread seems", "mesbox:You have already taken the thread.", "end" })
        pass_door(t, "shed.in", POOR, POOR_OPEN, 2731, 3579, 2731, 3579, 2731, 3581,
            in_shed, "in the shed x 2731-2732 z 3580-3581")
        for i = 1, 3 do
            t.exec("sack.search." .. i, t.player.click_loc, "murdersacks", 2)
            t.exec("sack." .. i, t.chat.play, { "mesbox:There's some flypaper in there. Should I take it?", "options", "choose:Yes, it might be useful.",
                "mesbox:You take a piece of fly paper. There is still plenty of fly paper left.", "end" })
        end
        t.expect("evidence.paper_count", t.inv.await("murderpaper", 3, 8))
        pass_door(t, "shed.out", POOR, POOR_OPEN, 2731, 3579, 2731, 3580, 2731, 3577,
            west_yard, "in the west yard, z <= 3579")

        -- --------------------------------------------------- flour and flypaper [1423..1435]
        mansion_in("kitchen")
        kitchen_in("weapon")
        take_flour("weapon")
        t.exec("weapon.flour", t.player.use_item_on_item, "pot_flour", "murderweapon")
        pack_after(t, "weapon.have_dust", "murderweapondust",
            { { "murderweapondust", 1 }, { "murderweapon", 0 }, { "pot_flour", 0 }, { "pot_empty", 1 } })
        t.exec("weapon.fingerprint", t.player.use_item_on_item, "murderpaper", "murderweapondust")
        pack_after(t, "evidence.fingerprint1", "murderfingerprint1",
            { { "murderfingerprint1", 1 }, { "murderweapon", 1 }, { "murderweapondust", 0 }, { "murderpaper", 2 } })

        -- --------------------------------------------------- the prints [1398..1650]: the other one whose
        -- trousers match the thread first, then the culprit
        local where = "kitchen"
        local other = ({ 4, 3, 2, 1, 6, 5 })[roll]
        local paper = 2
        for _, sid in ipairs({ other, roll }) do
            local s = SUS[sid]
            if where == "up" then stairs_down(s.name) where = "hall" end
            if where == "hall" then kitchen_in(s.name) end
            take_flour(s.name)
            kitchen_out(s.name)
            where = "hall"
            if s.barrel_level == 1 then stairs_up(s.name) where = "up" end
            room_in(s, "barrel")
            t.exec("barrel.search." .. s.name, t.player.click_loc, s.barrel, 2)
            t.exec("barrel." .. s.name, t.chat.play, { "mesbox:There's something shiny hidden at the bottom. You take " .. NAME[sid] .. "'s", "end" })
            t.expect("evidence.have_item." .. s.name, t.inv.await(s.item, 1, 6))
            t.exec("item.flour." .. s.name, t.player.use_item_on_item, "pot_flour", s.item)
            pack_after(t, "evidence.have_itemdust." .. s.name, s.itemdust,
                { { s.itemdust, 1 }, { s.item, 0 }, { "pot_flour", 0 }, { "pot_empty", 1 } })
            t.exec("item.paper." .. s.name, t.player.use_item_on_item, "murderpaper", s.itemdust)
            paper = paper - 1
            pack_after(t, "evidence.have_print." .. s.name, s.print,
                { { s.print, 1 }, { s.item, 1 }, { s.itemdust, 0 }, { "murderpaper", paper } })
            if sid == roll then
                said("fingerprint.match", { t.player.use_item_on_item, s.print, "murderfingerprint1" }, "The finger prints are an exact match to " .. NAME[sid] .. "'s.")
                pack_after(t, "evidence.fingerprint", "murderfingerprint", { { "murderfingerprint", 1 }, { "murderfingerprint1", 0 }, { s.print, 1 } })
                t.shot("evidence.fingerprint_match")
            else
                t.exec("fingerprint.compare", t.player.use_item_on_item, s.print, "murderfingerprint1")
                t.exec("fingerprint.cleared", t.chat.play, { "mesbox:They don't seem to be the same. I guess that clears " .. NAME[sid] .. " of the crime. You destroy the useless fingerprint.", "end" })
                t.ticks(1)
                pack_after(t, "fingerprint.destroyed", "murderfingerprint1", { { "murderfingerprint1", 1 }, { s.print, 0 } })
            end
            room_out(s, "barrel")
        end
        if where == "up" then stairs_down("prints") end
        mansion_out("prints")

        -- --------------------------------------------------- Gossip, then the salesman [1761..1900]
        grounds_out("gossip")
        talk("gossip", "gossipy_man", { "player:I'm investigating the murder up at the Sinclair place.", "npc:Murder is it? Well, I'm not really surprised...", "options",
            "choose:Who do you think was responsible?", "player:Who do you think was responsible?", "npc:Well, I guess it could have been an intruder", "npc:Especially as I heard that the poison salesman", "end" })
        -- He wanders into the grounds, and talk_to follows.
        local gr, gt = t.world.tile()
        if gr == "ok" and in_grounds(gt) then grounds_out("pub") end
        walk_check(t, "road.beforePub", 2741, 3552, on_road, "on the road south of the gate, z <= 3555")
        t.exec("goto.pub", t.player.goto_tile, 2693, 3484, 0)
        t.ticks(2)
        walk_check(t, "pub.in", 2693, 3490, function(tt) return tt.z >= 3488 end, "inside the pub, z >= 3488")
        talk("salesman.who", "poison_salesman", { "player:I'm investigating the murder at the Sinclair house.", "npc:There was a murder at the Sinclair House???", "options",
            "choose:Who did you sell Poison to at the house?", "player:Who did you sell Poison to at the house?", "npc:Well, Peter Potter's Patented", "npc:Anna, Bob, Carol, David, Elizabeth and Frank all bought a bottle!",
            "npc:Maybe I can take your name", "player:Uh... no, it's ok.", "end" })
        -- [1877], [1894]: no greeting the second time
        talk("salesman.poison", "poison_salesman", { "options", "choose:Patented Multi Purpose Poison?", "player:Patented Multi Purpose Poison?", "npc:Aaaaah...", "npc:This exclusive concoction",
            "npc:So incredibly versatile", "npc:all with our uniquely fragrant concoction", "mesbox:The salesman stops for breath.", "npc:I'd love to sell you some", "npc:Nine out of Ten poisoners",
            "npc:Can I help you with anything else?", "npc:Perhaps I can take your name", "player:Uh... no, it's ok. Really.", "end" })
        talk("salesman.pot", "poison_salesman", { "options", "choose:I have this pot I found at the murder scene...", "player:I have this pot I found at the murder scene...",
            "mesbox:You show the poison salesman the pot you found at the murder scene with the unusual smell.", "npc:Hmmm... yes, that smells exactly like", "npc:'Not to be taken internally",
            "player:Perhaps someone else put it in his wine?", "npc:Yes... I suppose that could have happened...", "end" })
        walk_check(t, "pub.out", 2693, 3485, function(tt) return tt.z <= 3487 end, "on the street, z <= 3487")

        -- --------------------------------------------------- the culprit's poison and where it was not used [2199..2218]
        local s = SUS[roll]
        grounds_in("poison")
        local upstairs = false
        if s.talk == "room" then
            mansion_in("poison")
            if s.barrel_level == 1 then stairs_up("poison") upstairs = true end
            room_in(s, "poison")
        elseif s.talk == "hall" then
            mansion_in("poison")
            central_in("poison")
        end
        t.exec("suspect.talk", t.player.talk_to, s.npc, 1)
        t.exec("suspect.drain_to_options", t.chat.drain, { stop_at = "options" })
        t.exec("suspect.choose_poison", t.chat.choose, "Why'd you buy poison the other day?")
        t.exec("suspect.close", t.chat.drain, { stop_at = "none" })
        if s.talk == "room" then
            room_out(s, "poison")
            if upstairs then stairs_down("poison") end
            mansion_out("poison")
        elseif s.talk == "hall" then
            central_out("poison")
            if s.poison_upstairs then stairs_up("web") bedroom_in("web") else mansion_out("poison") end
        end
        t.exec("poisonloc.search", t.player.click_loc, s.poison_loc, 2)
        if s.proof_pages then
            t.exec("poisonloc.proof", t.chat.play, s.proof_pages)
        else
            local pr, pd = t.chat.expect_text(s.proof)
            t.expect("poisonloc.proof", pr, "chat.expect_text(" .. s.proof .. ") -> " .. txt(pd))
        end
        t.exec("poisonloc.close", t.chat.drain, { stop_at = "none" })
        journal("journal.proved", rows("One of the guards asked me for my help in solving the", "murder. After careful examination of the crime scene and",
            "interrogating all suspects, I worked out who was guilty.", "I have indisputable evidence of who the murderer must be.", "I should take it to one of the Guards immediately."))
        if s.poison_upstairs then bedroom_out("web") stairs_down("web") else mansion_in("handin") end

        -- --------------------------------------------------- the case [2290..2308]
        central_in("handin")
        local _, xp_before = t.skill.snapshot()
        local _, coins_before = t.inv.count("coins")
        talk("guard.case", "kr_murderguard_house_multi", { "options", "choose:I know who did it!", "player:I know who did it!", "player:I have conclusive proof who the killer was.",
            "npc:You do? That's excellent work. Let's hear it then.", "player:I don't think it was an intruder", "npc:Hmmm? Really? Why not?", "player:Nobody heard the guard dog barking",
            "player:Nobody heard any signs of a struggle either.", "npc:Yes, that makes sense. But who did do it then?",
            "mesbox:You prove to the guard the thread matches " .. NAME[roll] .. "'s clothes.", "npc:Yes, I'd have to agree with that... but we need more evidence!",
            "mesbox:You prove to the guard " .. NAME[roll] .. " did not use poison on the " .. PLACE[roll] .. ".", "npc:Excellent work - have you considered a career as a detective?",
            "mesbox:You match " .. NAME[roll] .. "'s finger prints with those on the dagger found in the body of Lord Sinclair.",
            "npc:Yes. There's no doubt about it. It must have been " .. NAME[roll] .. " who killed " .. FATHER[roll] .. " father.",
            "npc:We don't have many murders here in Gielinor, and I'm afraid", "npc:You have our gratitude", "mesbox:You hand over all the evidence.", "npc:Please accept this reward from the family!" })
        t.ticks(2)
        t.expect("scroll.title", t.ui.expect_text("questscroll:quest_title", "You have solved the Murder Mystery!", 5))
        local got = ""
        for i = 1, 4 do
            local r, text = t.ui.text("questscroll:quest_reward" .. i)
            if r == "ok" and text ~= "" then got = got .. text .. "|" end
        end
        t.check("scroll.rows", got == "3 Quest Points|1,406 Crafting XP|2,000 Coins|", got)
        t.quest.expect_complete()
        t.expect("reward.crafting_xp", t.skill.expect_gain("crafting", 1406, xp_before))
        local cr, coins_after = t.inv.count("coins")
        t.check("reward.coins", cr == "ok" and coins_after - (coins_before or 0) == 2000, tostring(coins_before) .. " -> " .. tostring(coins_after))
        local _, sus_after = t.var.server("varp_murdersus")
        t.check("roll.cleared", sus_after == 0, "varp_murdersus -> " .. tostring(sus_after) .. " (4441 [2308]: 0)")
        for _, sym in ipairs({ "murderweapon", "murderpot2", "murderfingerprint", THREAD[roll], s.item, s.print }) do
            local r, c = t.inv.count(sym)
            t.check("handed." .. sym, r == "ok" and c == 0, sym .. "=" .. tostring(c))
        end
        t.finish(0)
    end,
}
