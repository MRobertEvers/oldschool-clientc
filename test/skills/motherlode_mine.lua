-- Motherlode Mine against RSProx index 4658..4674
-- (docs/rsprox-analysis/skilling/motherlode_mine.md): mine pay-dirt off a
-- vein, put it in the hopper, wait out the channel, empty the sack, repair a
-- strut, search the crate for a hammer and clear a rockfall. The tick log is
-- what the wire audit diffs.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_skl_opt/torirsserver --scriptrun test/skills/motherlode_mine.lua --bots 1 \
--       --name mlm0 --ticks 2400 --session /tmp/mlm --fixture test/raids/fixtures/fresh_lumbridge.ini
local function now(t) local _, k = t.tick() return k or -1 end

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function serial_now(t)
    local _, list = t.msg.last(100)
    local top = 0
    for _, m in ipairs(list or {}) do
        if m.serial > top then top = m.serial end
    end
    return top
end

-- Lines newer than `serial` containing `text`, and their types.
local function lines_since(t, serial, text)
    local _, list = t.msg.last(100)
    local out = {}
    for _, m in ipairs(list or {}) do
        if m.serial > serial and string.find(m.text, text, 1, true) then out[#out + 1] = m end
    end
    return out
end

local function sackvar(t)
    local _, v = t.var.server("varb5558_motherlode_sack_transmit")
    return tonumber(v) or -1
end

return {
    id = "motherlode_mine",
    fixture = "fresh_lumbridge.ini",
    max_frames = 90000,
    setup = {
        "::clearinv",
        -- 4665 [0]: the recorder was 44..45 Mining, 37 Smithing.
        -- 57 for the restricted mine (4721); the vein's rate barely moves.
        "::setlevel mining 57",
        "::setlevel smithing 37",
        "::setlevel hitpoints 99",
        "::give rune_pickaxe 1",
        "::give motherlode_nugget 100",
        -- 4665 [9]: the recorder mined 3748,5646 from 3748,5647.
        "::goto 3748 5647 0",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()
        t.cheat("::~mlmstruts 1")
        t.ticks(1)

        -- The vein: pay-dirt until three have landed.
        t.ticklog.mark("vein")
        -- The click shows only the swing on its tick (the line comes a tick later).
        local vs = serial_now(t)
        local v0 = now(t)
        local vr, vd = t.player.click_loc("motherlode_ore_middle", 1, { at = { 3748, 5646, 0 } })
        t.note("vein.click: " .. tostring(vr) .. " " .. tostring(vd))
        for _ = 1, 120 do
            if count(t, "paydirt") >= 3 then break end
            t.ticks(1)
        end
        local dirt = count(t, "paydirt")
        t.check("vein.paydirt", dirt >= 3, "paydirt " .. tostring(dirt))
        t.check("vein.msg", t.msg.expect("You manage to mine some pay-dirt."))
        -- One swing line for the click, spam, however many attempts followed
        -- (4711..4737); the pay-dirt line is spam too.
        local sw = lines_since(t, vs, "You swing your pick at the rock.")
        local pd = lines_since(t, vs, "You manage to mine some pay-dirt.")
        t.check("vein.one_line", #sw == 1 and sw[1].type == 105 and #pd >= 1 and pd[1].type == 105,
            "swing lines " .. #sw .. " type " .. tostring(sw[1] and sw[1].type) .. ", pay-dirt type " .. tostring(pd[1] and pd[1].type))
        -- A find lands the tick after its attempt's swing (4711 [156] -> [157]):
        -- every seq -1 (the find) follows a wall swing by one tick.
        local _, arows = t.ticklog.rows({ kind = "player_anim", where = function(r) return r.tick > v0 end })
        local swing_at, finds, after = {}, 0, 0
        for _, r in ipairs(arows or {}) do
            if r.seq == 6752 then swing_at[r.tick] = true end
        end
        for _, r in ipairs(arows or {}) do
            if r.seq == -1 or r.seq == 65535 then
                finds = finds + 1
                if swing_at[r.tick - 1] and not swing_at[r.tick] then after = after + 1 end
            end
        end
        t.check("vein.find_after_swing", finds >= 3 and after == finds, "finds " .. finds .. ", a tick after a swing " .. after)

        -- The hopper: everything in, the sack 12 ticks later.
        t.ticklog.mark("hopper")
        t.exec("hopper.click", t.player.click_loc, "motherlode_hopper", 1, { at = { 3748, 5672, 0 } })
        for _ = 1, 40 do
            if count(t, "paydirt") == 0 then break end
            t.ticks(1)
        end
        local inhand = count(t, "paydirt")
        t.check("hopper.emptied", inhand == 0, "paydirt left " .. tostring(inhand))
        t.ticks(14)
        local sack = sackvar(t)
        t.check("sack.arrived", sack >= dirt, "varbit 5558 = " .. tostring(sack) .. ", deposited " .. tostring(dirt))
        t.check("sack.msg", t.msg.expect("Some ore is ready to be collected from the sack."))

        -- The sack.
        t.ticklog.mark("sack")
        -- The sack and the struts are bridged locs: the selector names the map's
        -- level 1, the server answers on the plane they are walked from.
        t.exec("sack.click", t.player.click_loc, "motherlode_sack", 1, { at = { 3748, 5659, 1 } })
        t.ticks(12)
        local ore = count(t, "coal") + count(t, "gold_ore") + count(t, "motherlode_nugget")
        t.check("sack.collected", ore > 0 and sackvar(t) == 0, "ores " .. tostring(ore) .. ", varbit " .. tostring(sackvar(t)))

        -- The crate: a hammer (4666 [770]).
        t.ticklog.mark("crate")
        t.exec("crate.click", t.player.click_loc, "crate2_old", 1, { at = { 3752, 5664, 0 } })
        t.ticks(10)
        t.check("crate.hammer", count(t, "hammer") == 1, "hammers " .. tostring(count(t, "hammer")))
        -- A second hammer crate with one held: nothing (4721 [46]); 3756,5668 is
        -- a hammer crate and 3758,5671 a bronze pickaxe one (4721 [38], [42]).
        local cs = serial_now(t)
        t.exec("crate.held", t.player.click_loc, "crate2_old", 1, { at = { 3756, 5668, 0 } })
        t.ticks(4)
        t.check("crate.nothing", count(t, "hammer") == 1 and #lines_since(t, cs, "You search the crate but find nothing.") == 1,
            "hammers " .. count(t, "hammer"))
        t.exec("crate.pick", t.player.click_loc, "crate2_old", 1, { at = { 3758, 5671, 0 } })
        t.ticks(4)
        t.check("crate.bronze_pickaxe", count(t, "bronze_pickaxe") == 1, "bronze pickaxes " .. count(t, "bronze_pickaxe"))
        t.chat.drain()

        -- Both struts broken, then the south one repaired.
        t.cheat("::~mlmstruts 0")
        t.ticks(2)
        t.ticklog.mark("strut")
        local since = now(t)
        t.exec("strut.click", t.player.click_loc, "motherlode_wheel_strut_broken", 1, { at = { 3742, 5663, 1 } })
        local fixed = false
        for _ = 1, 120 do
            local _, rows = t.ticklog.rows({ kind = "loc_set", where = function(r) return r.x == 3742 and r.z == 5663 and r.tick > since end })
            if rows and #rows >= 1 then fixed = true break end
            t.ticks(1)
        end
        t.check("strut.fixed", fixed, "strut 3742,5663")

        -- A rockfall (4658 [5089]).
        t.ticklog.mark("rockfall")
        t.exec("rockfall.click", t.player.click_loc, "motherlode_rockfall_1", 1, { at = { 3733, 5680, 0 } })
        t.ticks(14)
        local _, rrows = t.ticklog.rows({ kind = "loc_set", where = function(r) return r.x == 3733 and r.z == 5680 end })
        t.check("rockfall.cleared", rrows and #rrows >= 1, "loc rows " .. tostring(rrows and #rrows))
        -- ...and falls back 75..101 ticks later.
        t.ticks(110)
        _, rrows = t.ticklog.rows({ kind = "loc_set", where = function(r) return r.x == 3733 and r.z == 5680 end })
        t.check("rockfall.back", rrows and #rrows >= 2, "loc rows " .. tostring(rrows and #rrows))

        -- The restricted mine. Not bought: Percy from his post, "Thanks.", no
        -- climb (4721 [14..21]).
        t.ticklog.mark("ladder")
        t.cheat("::goto 3755 5671 0")
        t.ticks(3)
        t.exec("ladder.refused", t.player.click_loc, "motherlode_ladder_bottom", 1, { at = { 3755, 5673, 0 } })
        t.exec("ladder.refused.pages", t.chat.play, {
            "npc:Ye wants to go up there, eh? Gimme 100 golden",
            "player:Thanks." })
        local _, tile = t.world.tile()
        t.check("ladder.stays", tile and tile.z ~= nil and tile.z < 5674, "tile " .. tostring(tile and tile.x) .. "," .. tostring(tile and tile.z))

        -- Percy sells it (4721 [99..116]): the offers, the menu, the payment,
        -- the question again; Cancel goes back to his first menu.
        t.ticklog.mark("percy")
        t.cheat("::goto 3754 5666 0")
        t.ticks(3)
        t.exec("percy.talk", t.player.talk_to, "motherlode_percy", 1)
        t.exec("percy.unlock", t.chat.play, {
            "npc:Git back ter work",
            "choose:Is there anything else I can unlock here?",
            "player:Is there anything else I can unlock here?",
            "npc:Let me have a think...",
            "npc:If ye've got level 57 Mining",
            "npc:How would ye like it if the sack were bigger?",
            "npc:but you'll need access to the restricted mine first.",
            "choose:Restricted mine access: 100 nuggets",
            "player:I'd like to buy access to the restricted mine, please.",
            "objbox:You pay Percy 100 nuggets.",
            "npc:Right, ye can go up there whenever ye likes.",
            "player:Is there anything else I can unlock here?",
            "npc:Let me have a think...",
            "npc:How would ye like it if the sack were bigger?",
            "npc:it connects to the hopper down here.",
            "choose:Cancel",
            "choose:I'll leave you alone.",
            "player:I'll leave you alone." })
        t.check("percy.paid", count(t, "motherlode_nugget") == 0, "nuggets " .. count(t, "motherlode_nugget"))
        t.chat.drain()

        -- Up (4721 [123..128]): reach on L+2, the move on L+4, 2086 = 1.
        t.ticklog.mark("ladder_up")
        t.cheat("::goto 3755 5671 0")
        t.ticks(3)
        t.exec("ladder.up", t.player.click_loc, "motherlode_ladder_bottom", 1, { at = { 3755, 5673, 0 } })
        t.ticks(6)
        _, tile = t.world.tile()
        local _, deck = t.var.server("varb2086_motherlode_in_restricted_area")
        t.check("ladder.on_deck", tile and tile.x == 3755 and tile.z == 5675 and tonumber(deck) == 1,
            "tile " .. tostring(tile and tile.x) .. "," .. tostring(tile and tile.z) .. ", 2086 = " .. tostring(deck))

        -- The deck's hopper, not bought: Percy's Ma's page from across its rail
        -- (4722 [450..451], from 3756,5677).
        t.exec("upper_hopper", t.player.click_loc, "motherlode_hopper", 1, { at = { 3755, 5677, 1 } })
        t.exec("upper_hopper.page", t.chat.play, { "npc:I don't think you should be using that without speaking" })
        t.chat.drain()

        -- Down (4722 [455..460]).
        t.exec("ladder.down", t.player.click_loc, "motherlode_ladder_top", 1, { at = { 3755, 5674, 1 } })
        t.ticks(6)
        _, tile = t.world.tile()
        _, deck = t.var.server("varb2086_motherlode_in_restricted_area")
        t.check("ladder.on_floor", tile and tile.x == 3755 and tile.z == 5672 and tonumber(deck) == 0,
            "tile " .. tostring(tile and tile.x) .. "," .. tostring(tile and tile.z) .. ", 2086 = " .. tostring(deck))
        t.ticklog.mark("end")
    end,
}
