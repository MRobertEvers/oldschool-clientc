-- giants_foundry: the Giants' Foundry minigame after Sleeping Giants, as RSProx 4753 (rev 243.1) plays it:
-- Kovac's Commission (op4) and its "already given" answer, the crucible filled with 14 mithril + 14 steel by
-- use ("All"), the mould set, the pour, the preform lifted, refined section by section with the tool the
-- section's seed names (mistakes cost 5; sweet spots), the hand-in (op3: payment line, points, summary,
-- swords count, "Receive another commission?"), and the reward shop (op5): too poor, an item bought, a mould
-- unlocked through Select + Buy. docs/rsprox-analysis/quests/giants_foundry.md has the recorded rows.
--
-- Run: TORIRSSERVER_DEV=1 TORIRSSERVER_CONTENT=$PWD/OSRS-Content/osrs-content
--      torirsserver --scriptrun test/minigames/giants_foundry.lua --bots 1 --name gf --ticks 6000
--      --session DIR --fixture test/minigames/fixtures/fresh_lumbridge.ini

local function sv(t, name) local _, v = t.var.server(name); return tonumber(v) or -1 end

-- The hud's bands (clientscripts/osrs243/torirs_foundry_preform_band*.cs2): width = 333 - difficulty*167/130; band 0 (trip
-- hammer) is centred on 832, band 1 (grindstone) 499, band 2 (polishing wheel) 166.
local function band(t, b)
    local w = 333 - math.floor(sv(t, "varbit_giants_foundry_preform_dificulty") * 167 / 130)
    local start = ({ [0] = 832, [1] = 499, [2] = 166 })[b] - math.floor(w / 2)
    return start, start + w
end

-- Sections by difficulty (torirs_foundry_preform_band): <20 3, <60 4, <90 5, <120 6, else 7.
local function sections(t)
    local d = sv(t, "varbit_giants_foundry_preform_dificulty")
    if d < 20 then return 3 elseif d < 60 then return 4 elseif d < 90 then return 5 elseif d < 120 then return 6 end
    return 7
end

-- The section's tool: 1 trip hammer, 2 grindstone, 3 polishing wheel (seed 0/1/2).
local function section_tool(t)
    local done = sv(t, "varbit_giants_foundry_preform_completion")
    local s = math.floor(done * sections(t) / 1000)
    return sv(t, "varbit_giants_foundry_seed_" .. s) + 1, s
end

local TOOLS = { "giants_foundry_trip_hammer", "giants_foundry_grindstone", "giants_foundry_polishing_wheel" }

local function press(t, loc, op)
    local target, why, name = t.player.by_symbol("loc", loc)
    if not target then t.check("press." .. loc, false, tostring(why) .. " " .. tostring(name)); return false end
    local r, d = t.drive.click_minimenu(target, op)
    if r ~= "ok" then t.note("press " .. loc .. " op " .. op .. ": " .. tostring(r) .. " " .. tostring(d)) end
    return r == "ok"
end

local function messages_since(t, serial)
    local r, rows = t.chat.lines(serial)
    local out = {}
    if r == "ok" or type(r) == "table" then
        for _, m in ipairs(type(r) == "table" and r or rows or {}) do out[#out + 1] = m.text end
    end
    return out
end

local function last_serial(t)
    local r, rows = t.chat.lines(0)
    local list = type(r) == "table" and r or rows or {}
    local s = 0
    for _, m in ipairs(list) do if m.serial > s then s = m.serial end end
    return s
end

local function saw(lines, needle)
    for _, l in ipairs(lines) do if string.find(l, needle, 1, true) then return true end end
    return false
end

return {
    id = "giants_foundry",
    fixture = "fresh_lumbridge.ini",
    max_frames = 600000,
    setup = {
        "::clearinv",
        "::setvar varbit_sleeping_giants 30",
        "::setvar varbit_sleeping_giants_tutorial 65",   -- ^sg_tut_done, as the quest leaves it
        "::setlevel smithing 99",
        "::give mithril_bar 14",
        "::give steel_bar 14",
        "::goto 3361 3148 0",
    },
    run = function(t)
        t.note(select(2, t.ticklog.start()))
        t.ticks(2)
        t.exec("enter", t.player.click_loc, "giants_foundry_entrance", 1)
        t.ticks(6)

        -- Commission (4753 [1398]): the words are rolled with the page; never Heavy with Light.
        t.exec("commission", t.player.talk_to, "giants_foundry_kovac_multi", 4)
        t.exec("commission-dialog", t.chat.play, { "npc:Make" })
        t.ticks(1)
        local w1, w2 = sv(t, "varbit_giants_foundry_commission_word_1"), sv(t, "varbit_giants_foundry_commission_word_2")
        local heavy_light = (w1 == 2 and w2 == 5) or (w1 == 5 and w2 == 2)
        t.check("commission.words", w1 >= 1 and w1 <= 6 and w2 >= 1 and w2 <= 6 and w1 ~= w2 and not heavy_light,
            "words " .. w1 .. " " .. w2)
        t.exec("commission.again", t.player.talk_to, "giants_foundry_kovac_multi", 4)
        t.exec("commission.again-dialog", t.chat.play, { "npc:Kovac give commission already" })
        t.ticks(1)

        -- The crucible by use: "How many would you like to add?" 1|5|X|All, then the one-object box.
        -- Op 1 (4753 [470..]): "What metal would you like to add?", the six bars, the count at the most carried.
        local cr0, cd0 = t.player.click_loc("giants_foundry_crucible_multi", 1)
        t.note("crucible op1: " .. tostring(cr0) .. " " .. tostring(cd0))
        t.check("crucible.menu", t.ui.await_open("skillmulti", 10))
        local cr, cell = t.ui.widget("skillmulti:d")
        t.check("crucible.mithril.press", cr == "ok" and t.ui.invoke(cell, 1) == "ok", "skillmulti:d -> " .. tostring(cr))
        t.ticks(4)
        t.exec("crucible.mithril.box", t.chat.play, { "*" })
        -- The pick is kept as skillmulti_previousselection, the button's 0-based index (4753 [460]: d -> 3).
        t.check("crucible.previous", sv(t, "varp_skillmulti_previousselection") == 3,
                "skillmulti_previousselection " .. sv(t, "varp_skillmulti_previousselection"))
        t.ticks(1)
        t.chat.drain()
        for _, bar in ipairs({ "steel_bar" }) do
            local ur, ud = t.player.use_on(bar, t.player.by_symbol("loc", "giants_foundry_crucible_multi"))
            t.note("crucible use " .. bar .. ": " .. tostring(ur) .. " " .. tostring(ud))
            t.ticks(2)
            t.exec("crucible." .. bar .. ".all", t.chat.play, { "choose:All" })
            t.ticks(3)
            t.chat.drain()
        end
        t.check("crucible.filled", sv(t, "varbit_giants_foundry_mithril_count") == 14 and sv(t, "varbit_giants_foundry_steel_count") == 14,
            "mithril " .. sv(t, "varbit_giants_foundry_mithril_count") .. " steel " .. sv(t, "varbit_giants_foundry_steel_count"))

        -- The mould: three free parts (11), then Set.
        t.exec("jig", t.player.click_loc, "giants_foundry_mould_jig", 1)
        t.exec("jig.open", t.ui.await_open, "giants_foundry_mould", 10)
        local function pick(name, sub, comp)
            local wr, widget = t.ui.widget(comp, sub)
            t.check(name .. ".widget", wr == "ok", comp .. " " .. tostring(sub) .. " -> " .. tostring(wr))
            t.check(name, t.ui.invoke(widget, 1) == "ok", "pressed " .. comp .. " " .. tostring(sub))
            t.ticks(2)
        end
        pick("forte", 10 * 17, "giants_foundry_mould:content")
        pick("bladesTab", 9, "giants_foundry_mould:side_menu")
        pick("blade", 10 * 17, "giants_foundry_mould:content")
        pick("tipsTab", 18, "giants_foundry_mould:side_menu")
        pick("tip", 10 * 17, "giants_foundry_mould:content")
        local _, setw = t.ui.widget("giants_foundry_mould:set_button", -1)
        t.check("setMould", t.ui.invoke(setw, 1) == "ok", "set")
        t.ticks(2)
        t.check("setMould.read", sv(t, "varbit_giants_foundry_mould_state") == 1, "mould state " .. sv(t, "varbit_giants_foundry_mould_state"))

        -- The pour (4753: six ticks to the poured mould; no count drop in the minigame).
        t.exec("pour", t.player.click_loc, "giants_foundry_crucible_multi", 1)
        t.ticks(8)
        t.check("pour.read", sv(t, "varbit_giants_foundry_mould_state") == 2 and sv(t, "varbit_giants_foundry_mithril_count") == 0,
            "mould " .. sv(t, "varbit_giants_foundry_mould_state") .. " mithril " .. sv(t, "varbit_giants_foundry_mithril_count"))

        -- Cool the mould and lift the preform: the seeds are rolled here, adjacent sections differ.
        -- The bucket pile (4753 [1878..1880]) and the waterfall ([1885..1889]): the recorded lines.
        local serial0 = last_serial(t)
        t.exec("bucket", t.player.click_loc, "my2arm_throne_room_buckets", 1)
        t.inv.await("bucket_empty", 1, 10)
        local fr, fd = t.player.use_on("bucket_empty", t.player.by_symbol("loc", "giants_foundry_waterfall"))
        t.note("waterfall use: " .. tostring(fr) .. " " .. tostring(fd))
        t.inv.await("bucket_water", 1, 10)
        local bl = messages_since(t, serial0)
        t.check("bucket.lines", saw(bl, "You take an empty bucket.") and saw(bl, "You fill the bucket from the waterfall."), table.concat(bl, " | "))
        -- With water in the pack one click cools the mould and lifts the preform (as the quest's leg 2 does).
        t.exec("lift", t.player.click_loc, "giants_foundry_mould_jig", 1)
        t.ticks(3)
        local seeds = {}
        local adjacent_ok = true
        for s = 0, sections(t) - 1 do
            seeds[#seeds + 1] = sv(t, "varbit_giants_foundry_seed_" .. s)
            if s > 0 and seeds[#seeds] == seeds[#seeds - 1] then adjacent_ok = false end
        end
        t.check("lift.seeds", seeds[1] == 0 and adjacent_ok, "seeds " .. table.concat(seeds, ",") .. " temp " .. sv(t, "varbit_giants_foundry_preform_temperature"))
        t.check("lift.sweet", sv(t, "varp_torirs_gf_sweet_at") > 0, "sweet spots packed " .. sv(t, "varp_torirs_gf_sweet_at"))
        -- The cooled mould carries the alloy (4753 [9886..9890]: mould 3, then difficulty and both qualities).
        local start_q = sv(t, "varbit_giants_foundry_preform_quality")
        t.check("lift.difficulty", sv(t, "varbit_giants_foundry_preform_dificulty") == 65 and start_q > 0
            and sv(t, "varbit_giants_foundry_preform_start_quality") == start_q,
            "difficulty " .. sv(t, "varbit_giants_foundry_preform_dificulty") .. " (14 mithril + 14 steel = 65, 4753 3/3) quality " .. start_q)

        -- Lava at the top (4753 [761..762]): the step to 1000 is taken, then the box and the run ends.
        press(t, "giants_foundry_lava_pool", 2)
        local hot = t.ui.await_open("chat_left", 1) -- warm-up read; the box is checked below
        for _ = 1, 8 do
            if t.chat.kind() == "mesbox" then break end
            t.ticks(1)
        end
        local _, hot_text = t.chat.text()
        t.check("lava.hot_enough", sv(t, "varbit_giants_foundry_preform_temperature") == 1000
            and string.find(tostring(hot_text), "The preform is already hot enough", 1, true) ~= nil,
            "temp " .. sv(t, "varbit_giants_foundry_preform_temperature") .. " text " .. tostring(hot_text) .. " " .. tostring(hot))
        t.chat.drain()

        -- A mistake (4753 [744], [1265]): the hammer above its band costs 5, the heat still drops, no progress,
        -- and the work goes on.
        local hi0 = select(2, band(t, 0))
        press(t, "giants_foundry_trip_hammer", 1)
        for _ = 1, 12 do
            if sv(t, "varbit_giants_foundry_preform_quality") < start_q then break end
            t.ticks(1)
        end
        local mq, mt = sv(t, "varbit_giants_foundry_preform_quality"), sv(t, "varbit_giants_foundry_preform_temperature")
        t.check("mistake.cost", mq == start_q - 5 and mt < 1000 and mt > hi0 - 30 and sv(t, "varbit_giants_foundry_preform_completion") == 0,
            "quality " .. mq .. "/" .. start_q .. " temp " .. mt .. " (band top " .. hi0 .. ") done " .. sv(t, "varbit_giants_foundry_preform_completion"))

        -- Slow cool (waterfall op 1, 4753 x20): steps of 7, 8, 9, 11 on successive ticks.
        press(t, "giants_foundry_waterfall", 1)
        local temps = {}
        for _ = 1, 12 do
            temps[#temps + 1] = sv(t, "varbit_giants_foundry_preform_temperature")
            t.ticks(1)
        end
        -- The preform's own cooling (-1 every 2 ticks) is a separate write on the wire (4753 [777..780]: -1, -7,
        -- -8, -1, -9, -11); a tick's net change here may carry it too.
        local steps = {}
        for i = 2, #temps do
            local d = temps[i - 1] - temps[i]
            if d > 1 then steps[#steps + 1] = d end
        end
        local want, ok = { 7, 8, 9, 11 }, #steps >= 4
        for i = 1, 4 do
            if ok and not (steps[i] == want[i] or steps[i] == want[i] + 1) then ok = false end
        end
        t.check("slow_cool.steps", ok, "temps " .. table.concat(temps, ",") .. " steps " .. table.concat(steps, ","))

        -- The wrong tool (4754 [581], [594], [620]): the grindstone on the hammer's section is a mistake: -5 and
        -- glassblowing a work, the grindstone's +15 still made, no progress. Taken to 0 (4754 [714..716]): the
        -- run goes on to its next work tick, then the red line, the animation stopped, the run over.
        t.cheat("::setvar varbit_giants_foundry_preform_temperature 500", false)
        t.cheat("::setvar varbit_giants_foundry_preform_quality 12", false)
        t.ticks(1)
        local serial0 = last_serial(t)
        press(t, "giants_foundry_grindstone", 1)
        local wq, zero_at, line_at, tick = {}, nil, nil, 0
        for _ = 1, 20 do
            t.ticks(1)
            tick = tick + 1
            local q = sv(t, "varbit_giants_foundry_preform_quality")
            if wq[#wq] ~= q then wq[#wq + 1] = q end
            if q == 0 and not zero_at then zero_at = tick end
            if not line_at and saw(messages_since(t, serial0), "This sword is too damaged to keep working. You should give it to Kovac and try again.") then line_at = tick end
            if line_at then break end
        end
        local wt = sv(t, "varbit_giants_foundry_preform_temperature")
        t.check("wrong_tool.cost", wq[1] == 12 and wq[2] == 7 and wq[3] == 2 and wq[4] == 0 and wt > 500
            and sv(t, "varbit_giants_foundry_preform_completion") == 0,
            "qualities " .. table.concat(wq, ",") .. " temp " .. wt .. " done " .. sv(t, "varbit_giants_foundry_preform_completion"))
        t.check("ruin.line", zero_at ~= nil and line_at ~= nil and line_at - zero_at == 2,
            "quality 0 at +" .. tostring(zero_at) .. ", the line at +" .. tostring(line_at) .. " (4754: two ticks, the next work)")
        t.ticks(4)
        t.check("ruin.stopped", sv(t, "varbit_giants_foundry_preform_temperature") <= wt,
            "temp " .. wt .. " -> " .. sv(t, "varbit_giants_foundry_preform_temperature") .. " (no more works)")
        t.cheat("::setvar varbit_giants_foundry_preform_quality " .. (start_q - 5), false)

        -- Cooled to 0 (4754 [655..660]): the step that reaches 0 is taken, then the box; the op at 0 is the box at once.
        t.cheat("::setvar varbit_giants_foundry_preform_temperature 60", false)
        t.ticks(1)
        press(t, "giants_foundry_waterfall", 2)
        for _ = 1, 8 do
            if t.chat.kind() == "mesbox" then break end
            t.ticks(1)
        end
        local _, cold_text = t.chat.text()
        t.check("waterfall.cold_enough", sv(t, "varbit_giants_foundry_preform_temperature") == 0
            and string.find(tostring(cold_text), "The preform is already cold enough", 1, true) ~= nil,
            "temp " .. sv(t, "varbit_giants_foundry_preform_temperature") .. " text " .. tostring(cold_text))
        t.chat.drain()
        press(t, "giants_foundry_waterfall", 1)
        for _ = 1, 4 do
            if t.chat.kind() == "mesbox" then break end
            t.ticks(1)
        end
        local _, cold2 = t.chat.text()
        t.check("waterfall.cold_op", string.find(tostring(cold2), "The preform is already cold enough", 1, true) ~= nil, "text " .. tostring(cold2))
        t.chat.drain()
        t.cheat("::setvar varbit_giants_foundry_preform_temperature 700", false)
        t.ticks(1)

        -- Out with the preform in hand (4754 [553..558]): stored on the landing, the line; back in ([566]) the
        -- red line; the storage gives it back on L+2 ([577]) with its heat kept.
        serial0 = last_serial(t)
        t.exec("exit.preform", t.player.click_loc, "giants_foundry_exit", 1)
        t.ticks(8)
        local xl = messages_since(t, serial0)
        t.check("exit.stored", sv(t, "varbit_giants_foundry_preform_stored") == 1 and sv(t, "varp_torirs_sg_cooling") == 0
            and saw(xl, "You place the preform in the handy storage area. It should stay nice and warm there."),
            "stored " .. sv(t, "varbit_giants_foundry_preform_stored") .. " cooling " .. sv(t, "varp_torirs_sg_cooling") .. "; " .. table.concat(xl, " | "))
        local kept = sv(t, "varbit_giants_foundry_preform_temperature")
        t.ticks(4)
        t.check("exit.kept_warm", sv(t, "varbit_giants_foundry_preform_temperature") == kept,
            "temp " .. kept .. " -> " .. sv(t, "varbit_giants_foundry_preform_temperature") .. " in the storage")
        serial0 = last_serial(t)
        t.exec("enter.stored", t.player.click_loc, "giants_foundry_entrance", 1)
        t.ticks(8)
        xl = messages_since(t, serial0)
        t.check("enter.stored.line", saw(xl, "You notice your current commission is being kept warm in the preform storage."), table.concat(xl, " | "))
        serial0 = last_serial(t)
        t.exec("storage.take", t.player.click_loc, "giants_foundry_preform_storage", 1)
        t.ticks(3)
        xl = messages_since(t, serial0)
        t.check("storage.take", sv(t, "varbit_giants_foundry_preform_stored") == 0 and sv(t, "varp_torirs_sg_cooling") == 1
            and saw(xl, "You take the preform from the handy storage area. It will start to get cold now.")
            and sv(t, "varbit_giants_foundry_preform_temperature") >= kept - 1,
            "stored " .. sv(t, "varbit_giants_foundry_preform_stored") .. " temp " .. kept .. " -> " .. sv(t, "varbit_giants_foundry_preform_temperature") .. "; " .. table.concat(xl, " | "))

        -- Refine: work each section with its tool, heating at the lava or cooling at the waterfall (op 2, fast)
        -- when the heat nears the tool's band edge; click the tool again when a sweet spot opens.
        local mode, cur_tool = "none", 0
        local sweet_caught, mistakes = 0, 0
        local last_q = sv(t, "varbit_giants_foundry_preform_quality")
        for tick = 1, 2500 do
            local done = sv(t, "varbit_giants_foundry_preform_completion")
            if done >= 1000 then break end
            local tool = section_tool(t)
            local lo, hi = band(t, tool - 1)
            local tp = sv(t, "varbit_giants_foundry_preform_temperature")
            local mid = math.floor((lo + hi) / 2)
            local q = sv(t, "varbit_giants_foundry_preform_quality")
            if q < last_q then mistakes = mistakes + 1 end
            last_q = q
            -- Hammer cools 25 a work, the grindstone heats 15, the wheel cools 17: leave room for one more.
            local need_heat = (tool == 1 and tp < lo + 30) or (tool ~= 1 and tp < lo + 20)
            local need_cool = (tool == 2 and tp > hi - 20) or (tool ~= 2 and tp > hi - 5)
            if mode == "heat" then
                if tp >= mid + (tool == 2 and -40 or 40) then mode = "none" end
            elseif mode == "cool" then
                if tp <= mid + (tool == 2 and -40 or 40) then mode = "none" end
            end
            if mode == "none" or (mode == "tool" and tool ~= cur_tool) then
                if need_heat then press(t, "giants_foundry_lava_pool", 2); mode = "heat"
                elseif need_cool then press(t, "giants_foundry_waterfall", 2); mode = "cool"
                else press(t, TOOLS[tool], 1); mode = "tool"; cur_tool = tool end
            elseif mode == "tool" then
                if need_heat then press(t, "giants_foundry_lava_pool", 2); mode = "heat"
                elseif need_cool then press(t, "giants_foundry_waterfall", 2); mode = "cool"
                elseif sv(t, "varp_torirs_sg_sweet") % 4 == 1 then
                    press(t, TOOLS[tool], 1); sweet_caught = sweet_caught + 1
                    t.note("sweet spot at done " .. done)
                    t.ticks(2)
                end
            end
            t.ticks(1)
        end
        local final_q = sv(t, "varbit_giants_foundry_preform_quality")
        t.check("refine.done", sv(t, "varbit_giants_foundry_preform_completion") >= 1000,
            "completion " .. sv(t, "varbit_giants_foundry_preform_completion") .. " quality " .. final_q .. "/" .. start_q
            .. " mistakes " .. mistakes .. " sweet clicks " .. sweet_caught)
        t.check("refine.sweet", sweet_caught >= 1, "sweet clicks " .. sweet_caught)
        t.ticks(2)

        -- Hand-in (4753 [949..]): the line, then on its continue the payment, the points and the summary box.
        local serial = last_serial(t)
        local _, xp_before = t.skill.snapshot()
        t.exec("handin", t.player.talk_to, "giants_foundry_kovac_multi", 3)
        t.exec("handin-dialog", t.chat.play, { "npc:Hmm... sword look good", "mesbox:Sword completed in", "choose:No." })
        t.ticks(2)
        local lines = messages_since(t, serial)
        t.check("handin.payment", saw(lines, "Kovac deposits") and saw(lines, "coins into your bank as payment."), table.concat(lines, " | "))
        t.check("handin.count", saw(lines, "Total swords made in the Giants Foundry: 1"), table.concat(lines, " | "))
        t.check("handin.points", sv(t, "varp_giants_foundry_reward_shop_points") == final_q,
            "points " .. sv(t, "varp_giants_foundry_reward_shop_points") .. " quality " .. final_q)
        t.check("handin.cleared", sv(t, "varbit_giants_foundry_commission_word_1") == 0 and sv(t, "varbit_giants_foundry_preform_quality") == 0,
            "word1 " .. sv(t, "varbit_giants_foundry_commission_word_1") .. " quality " .. sv(t, "varbit_giants_foundry_preform_quality"))
        local xp = (math.floor(final_q * final_q / 73) + math.floor(final_q * 3 / 2) + 1) * 30
        t.check("handin.xp", t.skill.expect_gain("smithing", xp, xp_before))

        -- Reward shop (4753 [14976..14979]).
        t.exec("shop", t.player.talk_to, "giants_foundry_kovac_multi", 5)
        t.exec("shop.open", t.ui.await_open, "giants_foundry_reward_shop", 10)
        local function list_op(name, entry, op)
            local wr, widget = t.ui.widget("giants_foundry_reward_shop:list", (entry - 1) * 13)
            t.check(name .. ".widget", wr == "ok", "list row " .. entry .. " -> " .. tostring(wr))
            t.check(name, t.ui.invoke(widget, op) == "ok", "op " .. op .. " on row " .. entry)
            t.ticks(2)
        end
        -- Too poor: Kovac's grog (entry 2) costs 300.
        serial = last_serial(t)
        list_op("shop.poor", 2, 2)
        lines = messages_since(t, serial)
        t.check("shop.poor.line", saw(lines, "You do not have enough Foundry Reputation to buy that."), table.concat(lines, " | "))
        t.cheat("::setvar varp_giants_foundry_reward_shop_points 1000", false)
        t.ticks(1)
        serial = last_serial(t)
        list_op("shop.grog", 2, 2)
        lines = messages_since(t, serial)
        t.check("shop.grog.have", select(2, t.inv.count("kovacs_grog")) == 1 and sv(t, "varp_giants_foundry_reward_shop_points") == 700,
            "grog " .. tostring(select(2, t.inv.count("kovacs_grog"))) .. " points " .. sv(t, "varp_giants_foundry_reward_shop_points") .. "; " .. table.concat(lines, " | "))
        -- A mould: Select (op1) then Buy: forte 8 (entry 11, 300).
        list_op("shop.select", 11, 1)
        local _, buyw = t.ui.widget("giants_foundry_reward_shop:buy_button", -1)
        serial = last_serial(t)
        t.check("shop.buy", t.ui.invoke(buyw, 1) == "ok", "buy")
        t.ticks(2)
        lines = messages_since(t, serial)
        t.check("shop.mould", sv(t, "varbit_giants_foundry_unlocked_mould_ricasso_8") == 1 and sv(t, "varp_giants_foundry_reward_shop_points") == 400
            and saw(lines, "Kovac hands you a mould"),
            "ricasso_8 " .. sv(t, "varbit_giants_foundry_unlocked_mould_ricasso_8") .. " points " .. sv(t, "varp_giants_foundry_reward_shop_points") .. "; " .. table.concat(lines, " | "))
        t.finish(0)
    end,
}
