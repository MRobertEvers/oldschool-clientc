-- karambwan_1tick: cooking karambwans on the Rogues' Den fire after Tinsay's
-- lesson, against RSProx index 4691 [691..2100] (rev 243;
-- docs/rsprox-analysis/skilling/skilling_2026-11-30.md "Karambwan"):
--   * a karambwan USED on the fire opens one panel over two products
--     (Cooked karambwan | Poison karambwan) and cooks on the pick's own tick
--     (menu M, pick M+1, cook M+1: 749 of 765), "You cook the karambwan. It
--     looks delicious.", human_firecooking (897);
--   * the fire's own Cook op opens the same panel and cooks at M+3, as every
--     other food (23 of 23).
-- The scriptrun panel answers quantity 1, so the batch's later gaps (+3, +4)
-- are the recording's, not checked here.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/skills/karambwan_1tick.lua --bots 1 \
--       --name karam --ticks 600 --session /tmp/karam --fixture test/raids/fixtures/fresh_lumbridge.ini

local SEQ_FIRECOOK = 897
local LINES = { "You cook the karambwan. It looks delicious.", "You accidentally burn the karambwan." }

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function tick(t)
    local _, n = t.tick()
    return n
end

local function first_anim(t, seq, from)
    local _, rows = t.ticklog.rows({ kind = "player_anim" })
    for _, r in ipairs(rows or {}) do
        if r.seq == seq and r.tick >= from then
            return r.tick
        end
    end
    return nil
end

-- Wait for the panel; its opening tick.
local function menu_tick(t)
    local r = t.ui.await_open("skillmulti", 10)
    if r ~= "ok" then return nil end
    return tick(t)
end

local function cooked_line(t)
    for _, l in ipairs(LINES) do
        if t.msg.expect(l) then return true end
    end
    return false
end

return {
    id = "karambwan_1tick",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel cooking 41",
        "::setlevel hitpoints 99",
        "::setvar varp_torirs_tbwt_tinsay ^tbwt_tinsay_claimed_final_reward",
        "::goto 3043 4972 1",
        "::give tbwt_raw_karambwan 5",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()
        local fire = t.player.by_symbol("loc", "fire_cook")

        t.ticklog.mark("use")
        local u0 = tick(t)
        t.player.use_on("tbwt_raw_karambwan", fire)
        local m = menu_tick(t)
        t.check("use.menu", m ~= nil, "skillmulti open at " .. tostring(m))
        t.exec("use.pick", t.ui.make, "a")
        t.ticks(4)
        local k = first_anim(t, SEQ_FIRECOOK, u0)
        t.check("use.instant", m ~= nil and k ~= nil and k - m <= 1,
            "menu " .. tostring(m) .. ", cook " .. tostring(k) .. " (recorded: menu+1, the pick's tick)")
        t.check("use.line", cooked_line(t))
        t.check("use.one", count(t, "tbwt_raw_karambwan") == 4, "raw left " .. count(t, "tbwt_raw_karambwan"))

        t.ticklog.mark("op")
        t.ticks(2)
        local o0 = tick(t)
        t.drive.op(fire, 1)
        m = menu_tick(t)
        t.check("op.menu", m ~= nil, "skillmulti open at " .. tostring(m))
        t.exec("op.pick", t.ui.make, "a")
        t.ticks(5)
        k = first_anim(t, SEQ_FIRECOOK, o0)
        t.check("op.plus3", m ~= nil and k ~= nil and k - m == 3,
            "menu " .. tostring(m) .. ", cook " .. tostring(k) .. " (recorded: menu+3)")
        t.check("op.one", count(t, "tbwt_raw_karambwan") == 3, "raw left " .. count(t, "tbwt_raw_karambwan"))
        t.ticklog.mark("end")
    end,
}
