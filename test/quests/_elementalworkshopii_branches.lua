-- Elemental Workshop II, what test/quests/elementalworkshopii.lua does not do: every state of every
-- machine and what each lever makes of it, the wrong orders, the pipes and cogs put wrong, the parts
-- lost, and every refusal. The machines are entered with ::elem2machines on a state set by
-- ::setvar (elem2_bmp.rs2), so each case starts from exactly what it names.
-- The lines are RSProx index 4437's or the OSRS wiki's (Transcript:Elemental_Workshop_II), or ours
-- where neither has one; docs/rsprox-analysis/quests/elemental_workshop_ii.md says which.

return {
    id = "elementalworkshopii_branches",
    fixture = "fresh_lumbridge.ini",
    setup = { "::clearinv" },

    run = function(t)
        t.ticks(3)

        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function held(name, item, n)
            t.await({ level = function() return count(item) == n end, note = item }, 10)
            t.check(name, count(item) == n, item .. " " .. tostring(count(item)) .. " (want " .. n .. ")")
        end
        local function pack(...)
            t.cheat("clearinv")
            for _, item in ipairs({ ... }) do t.cheat("give " .. item) end
            t.ticks(2)
        end
        local function server(v)
            local r, n = t.var.server("varbit_elemental_quest_2_" .. v)
            return r == "ok" and n or nil
        end
        local function read(want)
            local got, ok = {}, true
            for v, n in want:gmatch("(%S+) (%-?%d+)") do
                got[#got + 1] = v .. " " .. tostring(server(v))
                if server(v) ~= tonumber(n) then ok = false end
            end
            return ok, table.concat(got, " ")
        end
        local function state(name, want)
            t.await({ level = function() return (read(want)) end, note = name }, 12)
            local ok, got = read(want)
            t.check(name, ok, got .. " (want " .. want .. ")")
        end
        local function set(vars)
            for v, n in vars:gmatch("(%S+) (%-?%d+)") do
                t.cheat("setvar varbit_elemental_quest_2_" .. v .. " " .. n)
            end
        end
        local BASE = "main 6 fire_state 1 fire_pos 0 jig_state 0 jig_pos 0 water_door 0 water_level 0 water_valve_1 0"
            .. " water_valve_2 0 air_state 0 air_fan_state 0 mind_jig 0 water_state 1 air_cog1 1 air_cog2 2 air_cog3 3"
            .. " earth_pipe_1_state 5 earth_pipe_2_state 6 earth_pipe_3_state 13 "
        local function enter(vars)
            t.chat.drain({})
            set(BASE .. (vars or ""))
            t.cheat("elem2machines")
            t.ticks(2)
        end
        local function tc(x, z)
            local r, tl = t.world.tile()
            if r ~= "ok" or tl.x < 6400 then return x, z end
            return tl.x - tl.x % 64 + (x - 1920), tl.z - tl.z % 64 + (z - 5120)
        end
        local function here()
            local _, tl = t.world.tile()
            local _, level = t.world.level()
            if tl.x >= 6400 then return (1920 + tl.x % 64) .. "," .. (5120 + tl.z % 64) .. "," .. level end
            return tl.x .. "," .. tl.z .. "," .. level
        end
        local function stand(name, want)
            t.await({ level = function() return here() == want end, note = name }, 12)
            t.check(name, here() == want, "at " .. here() .. ", want " .. want)
        end
        local function walk(x, z)
            local a, b = tc(x, z)
            local r, d = t.player.walk_to(a, b, 60)
            if r ~= "ok" then t.check("walk-" .. x .. "," .. z, false, tostring(r) .. " " .. tostring(d)) end
        end
        local function op(loc) t.drive.op(t.player.by_symbol("loc", loc), 1) end
        local function use(item, kind, target) t.player.use_on(item, t.player.by_symbol(kind, target)) end
        local function line(name, text)
            t.await({ level = function() return t.msg.expect(text) == "ok" end, note = text }, 12)
            t.expect(name, t.msg.expect(text))
        end
        local function page(name, ...)
            local list = { ... }
            list[#list + 1] = "end"
            t.await({ level = function() return t.chat.kind() ~= "none" end, note = name }, 14)
            t.exec(name, t.chat.play, list)
        end
        local function quiet(name)
            t.check(name, t.chat.kind() == "none", tostring(t.chat.kind()))
        end
        local function loc_at(name, loc, x, z)
            local a, b = tc(x, z)
            local function there()
                local r, _, copies = t.world.loc_copies(loc, 40)
                for _, c in ipairs(r == "ok" and copies or {}) do
                    if c.x == a and c.z == b then return true end
                end
                return false
            end
            t.await({ level = there, note = loc }, 10)
            t.check(name, there(), loc .. " at " .. x .. "," .. z)
        end
        local function cart_at(name, x, z)
            local a, b = tc(x, z)
            local function there()
                local r, n = t.npc.nearest("elem2_cart_npc", 40)
                return r == "ok" and n ~= nil and n.x == a and n.z == b
            end
            t.await({ level = there, note = name }, 24)
            t.check(name, there(), "the cart at " .. x .. "," .. z)
        end

        local HOOK = { [0] = "broken", "empty", "cool_bar", "hot_bar" }
        local ARM = { [0] = "track_up", "track_down", "lava_up", "lava_down" }
        local function crane(name, arm, hook)
            loc_at(name, "elem2_crane_" .. ARM[arm] .. "_" .. HOOK[hook], 1952, 5143)
        end

        -- The crane: every arm place under both levers, with everything the claw can hold.
        for hook = 0, 3 do
            for arm = 0, 3 do
                local s = "crane." .. HOOK[hook] .. "." .. ARM[arm]
                enter("fire_state " .. hook .. " fire_pos " .. arm .. " jig_pos 1")
                crane(s .. ".drawn", arm, hook)
                walk(1953, 5149)
                op("elem2_fire_lever_2")
                local to = ({ [0] = 1, 0, 3, 2 })[arm]
                local after = (arm == 2 and hook == 2) and 3 or hook
                state(s .. ".updown", "fire_pos " .. to .. " fire_state " .. after .. " jig_state 0")
                crane(s .. ".updown.loc", to, after)
            end
            for arm = 0, 3 do
                local s = "crane." .. HOOK[hook] .. "." .. ARM[arm]
                enter("fire_state " .. hook .. " fire_pos " .. arm)
                walk(1955, 5149)
                op("elem2_fire_lever_1")
                if arm == 1 or arm == 3 then
                    page(s .. ".turn", "mesbox:The arm cannot be rotated while the claw is down.")
                    state(s .. ".turn.var", "fire_pos " .. arm)
                else
                    local to = arm == 0 and 2 or 0
                    state(s .. ".turn", "fire_pos " .. to .. " fire_state " .. hook)
                    crane(s .. ".turn.loc", to, hook)
                end
            end
        end
        -- Up from the track with the cart below: what the claw takes and what it leaves.
        for hook = 0, 3 do
            for jig = 0, 5 do
                local h, j = hook, jig
                if hook == 1 and jig == 1 then h, j = 2, 0 end
                if hook == 1 and jig == 2 then h, j = 3, 0 end
                if hook == 2 and jig == 0 then h, j = 1, 1 end
                if hook == 3 and jig == 0 then h, j = 1, 2 end
                local s = "lift." .. HOOK[hook] .. ".jig" .. jig
                enter("fire_state " .. hook .. " fire_pos 1 jig_state " .. jig)
                walk(1953, 5149)
                op("elem2_fire_lever_2")
                state(s, "fire_pos 0 fire_state " .. h .. " jig_state " .. j)
                crane(s .. ".loc", 0, h)
            end
        end

        -- The claw out of reach with the arm anywhere but down over the track.
        pack("elem_broken_finger")
        enter("fire_state 0 fire_pos 0")
        walk(1954, 5148)
        use("elem_broken_finger", "loc", "elem2_crane_track_up_broken")
        line("claw.arm_up", "I can't reach that!")
        state("claw.arm_up.var", "fire_state 0")
        held("claw.arm_up.held", "elem_broken_finger", 1)

        -- The cart: what goes on it and what comes off.
        pack("elemental_workshop_bar 2", "bucket_empty")
        enter("")
        walk(1953, 5149)
        use("bucket_empty", "npc", "elem2_cart_npc")
        line("cart.bucket", "Nothing interesting happens.")
        use("elemental_workshop_bar", "npc", "elem2_cart_npc")
        state("cart.on", "jig_state 1")
        held("cart.on.bar", "elemental_workshop_bar", 1)
        use("elemental_workshop_bar", "npc", "elem2_cart_npc")
        t.ticks(3)
        held("cart.twice", "elemental_workshop_bar", 1)
        t.player.talk_to("elem2_cart_npc", 1)
        state("cart.off", "jig_state 0")
        held("cart.off.bar", "elemental_workshop_bar", 2)
        for jig = 2, 4 do
            pack()
            enter("jig_state " .. jig)
            walk(1954, 5148)
            t.player.talk_to("elem2_cart_npc", 1)
            t.ticks(2)
            state("cart.stays.jig" .. jig, "jig_state " .. jig)
        end
        pack("bucket_empty 28")
        enter("jig_state 5")
        walk(1954, 5148)
        t.player.talk_to("elem2_cart_npc", 1)
        page("cart.full", "mesbox:You don't have enough inventory space.")
        state("cart.full.var", "jig_state 5 main 6")

        -- Round with nothing on it, and nothing in its way.
        pack()
        enter("")
        local STOPS = { [0] = { 1954, 5147 }, { 1946, 5155 }, { 1953, 5162 }, { 1961, 5155 } }
        for i = 1, 4 do
            local pos = i % 4
            walk(1953, 5150)
            op("elem2_lever_3way")
            state("round." .. pos, "jig_pos " .. pos)
            if i == 1 then
                -- Again while it rolls: nothing.
                t.ticks(4)
                op("elem2_lever_3way")
                t.ticks(3)
                state("round.rolling", "jig_pos 1")
            end
            cart_at("round." .. pos .. ".cart", STOPS[pos][1], STOPS[pos][2])
        end
        local function stuck(name, vars, pos)
            enter(vars .. " jig_pos " .. pos)
            cart_at(name .. ".drawn", STOPS[pos][1], STOPS[pos][2])
            walk(1953, 5150)
            op("elem2_lever_3way")
            t.ticks(5)
            state(name, "jig_pos " .. pos)
            quiet(name .. ".silent")
        end
        stuck("stuck.arm", "fire_pos 1", 0)
        stuck("stuck.door", "water_door 1", 2)
        stuck("stuck.rack", "water_door 2", 2)
        stuck("stuck.fan", "air_state 1 air_fan_state 1", 3)
        enter("water_door 6 jig_state 6 jig_pos 2")
        walk(1953, 5150)
        op("elem2_lever_3way")
        t.ticks(5)
        state("stuck.in_tank", "jig_pos 2 water_door 6")

        -- The press.
        local function press(name, vars, text, want)
            enter(vars)
            walk(1951, 5153)
            op("elem2_earth_lever_1")
            page(name, "mesbox:" .. text)
            state(name .. ".var", want)
        end
        local NOTHING = "You pull the lever but nothing happens. Maybe "
        press("press.no_pipes", "jig_pos 1 jig_state 2 earth_pipe_1_state 0 earth_pipe_2_state 0 earth_pipe_3_state 0",
            NOTHING .. "it's broken.", "jig_state 2")
        press("press.two_pipes", "jig_pos 1 jig_state 2 earth_pipe_3_state 0", NOTHING .. "it's broken.", "jig_state 2")
        press("press.wrong_pipes", "jig_pos 1 jig_state 2 earth_pipe_1_state 1 earth_pipe_2_state 10 earth_pipe_3_state 15",
            NOTHING .. "the pipes are connected the wrong way round.", "jig_state 2")
        for _, order in ipairs({ { 6, 5, 13 }, { 5, 13, 6 }, { 13, 6, 5 } }) do
            press("press.order." .. table.concat(order, "_"), "jig_pos 1 jig_state 2 earth_pipe_1_state " .. order[1]
                .. " earth_pipe_2_state " .. order[2] .. " earth_pipe_3_state " .. order[3],
                "You pull the lever and the press responds. The hardy comes down, hitting the elemental bar. The bar has been flattened.",
                "jig_state 3")
        end
        press("press.no_cart", "jig_pos 0 jig_state 2", NOTHING .. "the jig needs to be under the press first.", "jig_state 2")
        for _, jig in ipairs({ 0, 1, 3 }) do
            press("press.jig" .. jig, "jig_pos 1 jig_state " .. jig,
                "You pull the lever and the press responds. The hardy comes down, stopping inches from the jig, then returns to its original position.",
                "jig_state " .. jig)
        end

        -- The tank's door, in all nine states, by its lever and by the corkscrew.
        local DOOR = { [0] = "closed_retracted_none", "open_retracted_none", "open_extended_none",
            "closed_retracted_hotbar", "open_retracted_hotbar", "open_extended_hotbar",
            "closed_retracted_coldbar", "open_retracted_coldbar", "open_extended_coldbar" }
        local BY_LEVER = { [0] = 1, 0, 2, 4, 3, 5, 7, 6, 8 }
        for door = 0, 8 do
            local jig = door >= 3 and 6 or 0
            enter("jig_pos 2 water_door " .. door .. " jig_state " .. jig)
            loc_at("door." .. door .. ".drawn", "elemental_waterdoor_" .. DOOR[door], 1953, 5162)
            walk(1953, 5160)
            op("elem2_water_lever")
            t.ticks(5)
            state("door." .. door .. ".lever", "water_door " .. BY_LEVER[door] .. " jig_state " .. jig)
            loc_at("door." .. door .. ".lever.loc", "elemental_waterdoor_" .. DOOR[BY_LEVER[door]], 1953, 5162)
        end
        local function screw(name, vars, want, door)
            enter("jig_pos 2 " .. vars)
            walk(1955, 5160)
            op("elem2_corkscrew")
            t.ticks(5)
            state(name, want)
            loc_at(name .. ".loc", "elemental_waterdoor_" .. DOOR[door], 1953, 5162)
        end
        for _, door in ipairs({ 0, 3, 6 }) do
            enter("jig_pos 2 water_door " .. door)
            walk(1955, 5160)
            op("elem2_corkscrew")
            page("screw." .. door, "mesbox:You cannot extend the rack while the door is closed.")
            state("screw." .. door .. ".var", "water_door " .. door)
        end
        screw("screw.1", "water_door 1", "water_door 2 jig_state 0", 2)
        screw("screw.4", "water_door 4", "water_door 5 jig_state 6", 5)
        screw("screw.7", "water_door 7", "water_door 8 jig_state 6", 8)
        screw("screw.2.empty", "water_door 2", "water_door 1 jig_state 0", 1)
        screw("screw.2.raw", "water_door 2 jig_state 1", "water_door 1 jig_state 1", 1)
        screw("screw.2.hot", "water_door 2 jig_state 2", "water_door 1 jig_state 2", 1)
        screw("screw.2.flat_hot", "water_door 2 jig_state 3", "water_door 4 jig_state 6", 4)
        screw("screw.2.flat_cool", "water_door 2 jig_state 4", "water_door 7 jig_state 6", 7)
        screw("screw.5", "water_door 5", "water_door 1 jig_state 3", 1)
        screw("screw.8", "water_door 8", "water_door 1 jig_state 4", 1)
        enter("jig_pos 1 jig_state 3 water_door 2")
        walk(1955, 5160)
        op("elem2_corkscrew")
        t.ticks(5)
        state("screw.no_cart", "water_door 1 jig_state 3")

        -- The valves.
        local WHISTLE = "mesbox:You open the valve and hear the whistling of air being sucked through a hole above the tank."
        local function valve(name, n, text, want)
            walk(n == 1 and 1949 or 1957, 5160)
            op("elem2_valve_" .. n)
            page(name, text)
            if want then state(name .. ".var", want) end
        end
        local OPEN, SHUT = "mesbox:You open the valve.", "mesbox:You close the valve."
        enter("water_state 0")
        valve("valve.broken.west", 1, WHISTLE, "water_valve_1 0 water_level 0")
        valve("valve.broken.east", 2, WHISTLE, "water_valve_2 0 water_level 0")
        -- The wiki's order: the west one shut on a full tank, the door refusing, the east one last.
        enter("jig_pos 2 jig_state 6 water_door 3")
        valve("wiki.west", 1, OPEN, "water_valve_1 1 water_level 1 water_door 6")
        valve("wiki.west_shut", 1, SHUT, "water_valve_1 0 water_level 1")
        loc_at("wiki.full", "elem_watertank_water_full", 1951, 5164)
        walk(1953, 5160)
        op("elem2_water_lever")
        page("wiki.door", "mesbox:" .. NOTHING .. "the tank needs to be empty first.")
        state("wiki.door.var", "water_door 6")
        valve("wiki.east", 2, OPEN, "water_valve_2 1 water_level 0")
        valve("wiki.east_shut", 2, SHUT, "water_valve_2 0 water_level 0 water_door 6")
        walk(1953, 5160)
        op("elem2_water_lever")
        state("wiki.door_opens", "water_door 7")
        -- The east one left open: the water runs through and the bar stays hot until it is shut.
        enter("jig_pos 2 jig_state 6 water_door 3")
        valve("through.east", 2, OPEN, "water_valve_2 1 water_level 0")
        valve("through.west", 1, OPEN, "water_valve_1 1 water_level 1 water_door 3")
        loc_at("through.water", "elem_watertank_water", 1951, 5164)
        valve("through.east_shut", 2, SHUT, "water_valve_2 0 water_level 1 water_door 6")
        -- Turned on with the door open: nothing until it shuts.
        enter("jig_pos 2 jig_state 6 water_door 4")
        valve("early.west", 1, OPEN, "water_valve_1 1 water_level 0 water_door 4")
        walk(1953, 5160)
        op("elem2_water_lever")
        t.ticks(8)
        state("early.shut", "water_door 6 water_level 1")
        -- Left full, the tank is full on the way back in.
        enter("water_level 1 jig_pos 2 water_valve_1 1")
        loc_at("reenter.full", "elem_watertank_water_full", 1951, 5164)

        -- The cogs: every cog on every pin, off again, and what the lever makes of every set of three.
        local COG = { "elem2_smallgear", "elem2_medgear", "elem2_biggear" }
        local NAME = { "small cog", "medium-sized cog", "big cog" }
        local PIN = { "elem2_wind_pin_high_multi", "elem2_wind_pin_low_multi", "elem2_wind_pin_left_multi" }
        local NONE = "air_cog1 0 air_cog2 0 air_cog3 0"
        for pin = 1, 3 do
            for cog = 1, 3 do
                local s = "cog" .. cog .. ".pin" .. pin
                pack(COG[cog])
                enter(NONE)
                walk(1958, 5155)
                use(COG[cog], "loc", PIN[pin])
                if pin == 2 and cog == 3 then
                    page(s, "objbox:The big cog won't fit here.")
                    state(s .. ".var", "air_cog2 0")
                    held(s .. ".held", COG[cog], 1)
                else
                    page(s, "objbox:You put the " .. NAME[cog] .. " onto the shaft.")
                    state(s .. ".var", "air_cog" .. pin .. " " .. cog)
                    held(s .. ".gone", COG[cog], 0)
                    op(PIN[pin])
                    page(s .. ".take", "objbox:You take the " .. NAME[cog] .. ".")
                    state(s .. ".take.var", "air_cog" .. pin .. " 0")
                    held(s .. ".take.held", COG[cog], 1)
                end
            end
        end
        for _, set3 in ipairs({ { 2, 1, 3 }, { 3, 1, 2 }, { 3, 2, 1 } }) do
            local s = "fan." .. table.concat(set3, "")
            enter("jig_pos 3 jig_state 4 air_cog1 " .. set3[1] .. " air_cog2 " .. set3[2] .. " air_cog3 " .. set3[3])
            walk(1958, 5154)
            op("elem2_air_lever")
            page(s, "mesbox:The fan is sucking, but it really needs to blow instead.", "mesbox:The machine starts rumbling.")
            state(s .. ".var", "air_state 1 air_fan_state 2 jig_state 4")
        end
        enter("jig_pos 3 jig_state 4 air_cog2 0")
        walk(1958, 5154)
        op("elem2_air_lever")
        page("fan.missing", "mesbox:The machine starts rumbling.")
        state("fan.missing.var", "air_state 1 air_fan_state 0 jig_state 4")
        op("elem2_air_lever")
        page("fan.missing.off", "mesbox:The machine grinds to a standstill.")
        enter("jig_pos 0 jig_state 4")
        walk(1958, 5154)
        op("elem2_air_lever")
        page("fan.no_cart", "mesbox:The fan starts to blow.", "mesbox:The machine starts rumbling.")
        state("fan.no_cart.var", "air_fan_state 1 jig_state 4")
        op(PIN[1])
        page("fan.take", "mesbox:You should stop the machine before you try that.")
        state("fan.take.var", "air_cog1 1")
        pack("bucket_empty 28")
        enter("")
        walk(1958, 5155)
        op(PIN[1])
        page("cog.full", "mesbox:You don't have enough inventory space.")
        state("cog.full.var", "air_cog1 1")

        -- The junction box: all fifteen pipes laid and taken off, then three wrong ones shutting it.
        pack()
        enter("earth_pipe_1_state 0 earth_pipe_2_state 0 earth_pipe_3_state 0")
        walk(1950, 5149)
        op("elem_gantry_stairs")
        stand("box.up", "1948,5149,1")
        walk(1943, 5152)
        op("elem2_press_junction_box")
        t.exec("box.open", t.ui.await_open, "elem_magicpress_pipes", 8)
        local ENDS = { "am", "bm", "cm", "1m", "2m", "3m" }
        local LETTER = { "a", "b", "c", "1", "2", "3" }
        local function pipe_end(i)
            local r, id = t.ui.widget("elem_magicpress_pipes:inlet" .. ENDS[i])
            if r == "ok" then t.ui.invoke(id, 0) end
            t.ticks(1)
        end
        local function shown(a, b)
            local r, on = t.ui.shown("elem_magicpress_pipes:connection" .. LETTER[a] .. "_" .. LETTER[b] .. "_l")
            return r == "ok" and on == true
        end
        local pair = 0
        for a = 1, 5 do
            for b = a + 1, 6 do
                pair = pair + 1
                local s = "box." .. LETTER[a] .. LETTER[b]
                -- Either end first.
                if pair % 2 == 0 then
                    pipe_end(a)
                    pipe_end(b)
                else
                    pipe_end(b)
                    pipe_end(a)
                end
                state(s, "earth_pipe_1_state " .. pair)
                t.check(s .. ".shown", shown(a, b), "the pipe's layer")
                pipe_end(pair % 3 == 0 and a or b)
                state(s .. ".off", "earth_pipe_1_state 0")
                t.check(s .. ".hidden", not shown(a, b), "the pipe's layer")
            end
        end
        pipe_end(1)
        pipe_end(1)
        pipe_end(1)
        pipe_end(2)
        state("box.changed_mind", "earth_pipe_1_state 1 earth_pipe_2_state 0")
        pipe_end(3)
        pipe_end(4)
        pipe_end(5)
        pipe_end(6)
        page("box.wrong", "player:I hope I got that right.")
        state("box.wrong.var", "earth_pipe_1_state 1 earth_pipe_2_state 10 earth_pipe_3_state 15")
        op("elem2_press_junction_box")
        t.exec("box.reopen", t.ui.await_open, "elem_magicpress_pipes", 8)
        t.check("box.reopen.shown", shown(1, 2) and shown(3, 4) and shown(5, 6), "the three pipes as they were left")
        pipe_end(4)
        state("box.reopen.off", "earth_pipe_1_state 1 earth_pipe_2_state 0 earth_pipe_3_state 15")
        t.ui.close_modal()

        -- The catwalk's other flight, both ways.
        walk(1959, 5159)
        op("elem_gantry_stairs_top")
        stand("gantry.north_east.down", "1957,5159,0")
        op("elem_gantry_stairs")
        stand("gantry.north_east.up", "1959,5159,1")
        -- The wrong thing on the broken pipe.
        pack("bucket_empty")
        set("water_state 0")
        walk(1953, 5167)
        use("bucket_empty", "loc", "elemental_piping_blue_broken_multi")
        line("pipe.bucket", "Nothing interesting happens.")
        state("pipe.bucket.var", "water_state 0")

        -- The crates: four different ones for every roll, the two known rolls as they are known.
        local KNOWN = { [1] = "7 6 5 8", [2] = "3 5 4 6" }
        for roll = 1, 7 do
            set("box_state " .. roll)
            local mark = t.msg.last(1)
            t.cheat("elem2crates")
            t.ticks(2)
            local _, rows = t.msg.last(8)
            local crate = {}
            for _, m in ipairs(rows or {}) do
                local text = type(m) == "table" and tostring(m.text or m.message or m[1]) or tostring(m)
                local part, c = text:match("part (%d): crate (%d)")
                if part and not crate[tonumber(part)] then crate[tonumber(part)] = c end
            end
            local got = table.concat(crate, " ")
            local seen, distinct = {}, 0
            for _, c in ipairs(crate) do
                if not seen[c] and tonumber(c) >= 1 and tonumber(c) <= 8 then distinct = distinct + 1 end
                seen[c] = true
            end
            t.check("crates.roll" .. roll, distinct == 4 and (KNOWN[roll] == nil or KNOWN[roll] == got), "small, medium, big, pipe in " .. got)
        end
        pack("bucket_empty 28")
        enter("box_state 2 air_cog1 0 water_state 0")
        walk(1951, 5155)
        op("elemental_workshop_2_box_3")
        line("crate.full", "You don't have enough inventory space.")
        pack()
        op("elemental_workshop_2_box_3")
        held("crate.found", "elem2_smallgear", 1)
        op("elemental_workshop_2_box_3")
        line("crate.found.empty", "It's empty.")
        pack()
        op("elemental_workshop_2_box_3")
        held("crate.lost", "elem2_smallgear", 1)

        -- The schematics.
        walk(1953, 5150)
        pack("elemental_workshop_claw_book")
        op("elem2_maintenance_book_crate")
        page("schematic.owned", "options", "choose:Crane schematic", "mesbox:You already have a copy of that schematic drawing.")
        pack("bucket_empty 28")
        op("elem2_maintenance_book_crate")
        page("schematic.full", "options", "choose:Lever schematic", "mesbox:You don't have enough inventory space.")

        -- The mind corridor: the body door, the gun, the chair without the Magic for it.
        local function mind(vars)
            t.chat.drain({})
            set(BASE .. vars)
            t.cheat("elem2mind")
            t.ticks(2)
        end
        pack("elem_primed_bar", "bucket_empty")
        mind("main 7")
        walk(1946, 5144)
        op("elem2_door_body")
        page("body_door", "mesbox:The door is securely locked, for now...")
        walk(1951, 5150)
        op("elem2_door_mindl")
        t.ticks(2)
        state("mind_door", "main 8")
        walk(1961, 5148)
        use("bucket_empty", "loc", "elem_extractor_gun")
        line("gun.bucket", "Nothing interesting happens.")
        use("elem_primed_bar", "loc", "elem_extractor_gun")
        page("gun.on", "objbox:You place the primed bar under the device.")
        op("elem_extractor_gun")
        page("gun.off", "objbox:You take the primed bar.")
        held("gun.off.held", "elem_primed_bar", 1)
        state("gun.off.var", "mind_jig 0 main 9")
        use("elem_primed_bar", "loc", "elem_extractor_gun")
        page("gun.on.2", "objbox:You place the primed bar under the device.")
        t.cheat("setlevel magic 19")
        op("elem_extractor_hat")
        page("chair.magic", "mesbox:You need a Magic level of at least 20 to do this.")
        state("chair.magic.var", "mind_jig 1 main 9")
        pack("bucket_empty 28")
        op("elem_extractor_gun")
        page("gun.full", "mesbox:You don't have enough inventory space.")
        state("gun.full.var", "mind_jig 1")
        -- A finished bar already under the gun: the chair has nothing to do but shock.
        t.cheat("setlevel magic 40")
        set("mind_jig 2")
        op("elem_extractor_hat")
        t.ticks(20)
        state("chair.finished", "mind_jig 2 main 9")

        -- The logout hook, both copies (scriptrun has no relog, so the hook is called): the top of the
        -- hatch, and nothing for a player who is not down there.
        t.cheat("elem2logout")
        stand("logout.mind", "2720,9892,0")
        enter("")
        t.cheat("elem2logout")
        stand("logout.machines", "2720,9892,0")
        walk(2718, 9890)
        t.cheat("elem2logout")
        t.ticks(2)
        stand("logout.above", "2718,9890,0")

        -- The bench.
        local BAR, MIND, HELM, SLASHED, CLAW = "elemental_workshop_bar", "elem_mind_bar", "elemental_workshop_helm_book",
            "elemental_workshop_shield_book_slashed", "elemental_workshop_claw_book"
        local BENCH = "elemental_workshop_workbench"
        walk(2718, 9888)
        t.cheat("setlevel smithing 30")
        local function bench(name, text)
            op(BENCH)
            page(name, "mesbox:" .. text)
        end
        local function menu(name, letter, n)
            op(BENCH)
            t.exec(name .. ".menu", t.ui.await_open, "skillmulti", 8)
            t.exec(name, t.ui.make, letter, n)
        end
        set("fire_state 0 main 6")
        pack(BAR, CLAW)
        bench("bench.claw.no_hammer", "You need a hammer to work the metal with.")
        pack(MIND, HELM)
        bench("bench.mind.no_hammer", "You need a hammer to work the metal with.")
        pack()
        bench("bench.nothing", "You don't have any suitable metals to use with this workbench.")
        pack("hammer", BAR)
        bench("bench.no_book", "This workbench is too complicated. You need instructions to follow.")
        pack("hammer", BAR, HELM)
        bench("bench.helm_too_soon", "This workbench is too complicated. You need instructions to follow.")
        pack("hammer", BAR, CLAW)
        op(BENCH)
        line("bench.claw.one", "Following the instructions from the schematic, you make an elemental claw.")
        held("bench.claw.one.held", "elem_broken_finger", 1)
        pack("hammer", BAR .. " 3", CLAW)
        menu("bench.claw.two", "a", 2)
        held("bench.claw.two.held", "elem_broken_finger", 2)
        t.ticks(6)
        held("bench.claw.two.bars", BAR, 1)
        pack("hammer", BAR, CLAW, SLASHED)
        menu("bench.claw_or_shield", "b", 1)
        held("bench.claw_or_shield.held", "elemental_shield", 1)
        set("fire_state 1")
        pack("hammer", BAR, CLAW)
        bench("bench.claw.fitted", "This workbench is too complicated. You need instructions to follow.")
        pack("hammer", MIND, HELM)
        t.cheat("setlevel smithing 29")
        bench("bench.mind.level", "You need a Smithing level of at least 30 to work this metal.")
        t.cheat("setlevel smithing 30")
        set("main 10")
        pack("hammer", MIND, SLASHED)
        op(BENCH)
        line("bench.mind_shield", "Following the instructions in the book, you make a mind shield.")
        held("bench.mind_shield.held", "elemental_mind_shield", 1)
        state("bench.mind_shield.stage", "main 10")
        t.player.inv_op("elemental_mind_shield", 2)
        line("wear.early", "You need to complete Elemental Workshop II to wear this.")
        held("wear.early.held", "elemental_mind_shield", 1)
        pack("hammer", MIND .. " 2", HELM, SLASHED)
        menu("bench.both", "b", 1)
        held("bench.both.held", "elemental_mind_shield", 1)
        set("main 11")
        pack("hammer", BAR, HELM)
        op(BENCH)
        line("bench.helmet", "Following the instructions in the book, you make an elemental helmet.")
        held("bench.helmet.held", "elem_elemental_helm", 1)
        t.exec("wear.helmet", t.player.equip, "elem_elemental_helm")
        pack("hammer", MIND, HELM)
        use(MIND, "loc", BENCH)
        line("bench.mind_helmet.again", "Following the instructions in the book, you make a mind helmet.")
        held("bench.mind_helmet.again.held", "elem_mind_helm", 1)
        state("bench.mind_helmet.again.stage", "main 11")

        -- The hatch and the key.
        set("main 4 hatch 0 hide_key 1")
        pack("bucket_empty")
        walk(2719, 9892)
        op("elem2_stairs_door")
        page("hatch.locked", "mesbox:The hatch is securely locked.")
        use("bucket_empty", "loc", "elem2_stairs_door")
        line("hatch.bucket", "Nothing interesting happens.")
        pack("elemental_workshop_2_key")
        use("elemental_workshop_2_key", "loc", "elem2_stairs_door")
        page("hatch.key_used", "objbox:The key fits the lock in the hatch perfectly.")
        state("hatch.key_used.var", "hatch 1 main 5")
        set("main 3 hatch 0")
        pack("bucket_empty 28")
        t.exec("goto-boiler", t.player.goto_tile, 2715, 9904, 0)
        op("elemental_workshop_2_boiler_multi")
        page("key.full", "objbox:You find a key hidden in the third pipe. However, you don't have enough room to take it.")
        pack()
        op("elemental_workshop_2_boiler_multi")
        page("key.found", "objbox:You find a key hidden in the third pipe.")
        op("elemental_workshop_2_boiler_multi")
        line("key.owned", "Nothing interesting happens.")
        pack()
        op("elemental_workshop_2_boiler_multi")
        page("key.lost", "objbox:You find a key hidden in the third pipe.")
        state("key.stage", "main 4")

        -- The bookcase and the book.
        local BOOKCASE = "elemental_workshop_2_bookcase"
        t.exec("goto-bookcase", t.player.goto_tile, 3366, 3336, 0)
        set("main 0")
        t.cheat("setvar varbit_elemental_workshop_finished 0")
        pack()
        op(BOOKCASE)
        line("bookcase.first_quest", "The label on this shelf reads 'Earth Sciences'")
        t.cheat("setvar varbit_elemental_workshop_finished 1")
        t.cheat("setlevel magic 1")
        pack("bucket_empty 28")
        op(BOOKCASE)
        page("bookcase.full", "mesbox:Before starting this quest, be aware that your combat level is lower than the recommended level of 15.",
            "options", "choose:Yes.", "objbox:You find an old-looking book. However, you don't have enough room to take it.")
        state("bookcase.full.stage", "main 0")
        set("main 1")
        pack(HELM, "bucket_empty 27")
        t.player.inv_op(HELM, 1)
        page("book.full", "objbox:You find a slip of paper that has been used for a bookmark. However, you don't have enough room to take it.")
        state("book.full.stage", "main 1")
        t.ui.close_modal()
        t.ticks(2)
        pack(HELM)
        op(BOOKCASE)
        line("bookcase.owned", "You search the bookcase but find nothing of interest.")
        set("main 4")
        t.player.inv_op(HELM, 1)
        page("book.slip_lost", "objbox:You find a slip of paper that has been used for a bookmark. You put it in your pack to study later.")
        state("book.slip_lost.stage", "main 4")
        t.ui.close_modal()
        held("book.slip_lost.held", "elemental_workshop_2_note", 1)

        -- The journal at every step.
        for main = 1, 11 do
            set("main " .. main)
            t.ticks(1)
            local r, j = t.ui.journal_open("Elemental Workshop II")
            local text = table.concat((r == "ok" and j and j.lines) or {}, " "):gsub("<[^>]*>", "")
            if r == "ok" then t.ui.journal_close() end
            t.check("journal." .. main, r == "ok" and text:find("I have found a book at the Dig Site.", 1, true) ~= nil
                and (text:find("QUEST COMPLETE!", 1, true) ~= nil) == (main == 11), tostring(r) .. " " .. text)
        end
    end,
}
