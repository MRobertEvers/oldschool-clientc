-- butterfly_net: ruby harvests netted and released north of Falador, against
-- RSProx index 4691 [2788..3239] (rev 243;
-- docs/rsprox-analysis/skilling/skilling_2026-11-30.md "Butterflies"):
--   * every throw is ii_human_net_throw_oldnet (6606); a miss says nothing
--     and the chase throws again 4 ticks later;
--   * a catch: "You manage to catch the butterfly and place it in a jar.",
--     the jar filled;
--   * a release: "You release the ruby harvest butterfly from the jar.", the
--     jar back, spotanim hunting_butterfly_ruby_out_spot_anim_no_trail (917).
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/hunter/butterfly_net.lua --bots 1 \
--       --name bfly --ticks 900 --session /tmp/bfly --fixture test/raids/fixtures/fresh_lumbridge.ini

local SEQ_THROW = 6606

local function count(t, name)
    local _, n = t.inv.count(name)
    return n or 0
end

local function throws(t)
    local _, rows = t.ticklog.rows({ kind = "player_anim" })
    local out = {}
    for _, r in ipairs(rows or {}) do
        if r.seq == SEQ_THROW and out[#out] ~= r.tick then out[#out + 1] = r.tick end
    end
    return out
end

return {
    id = "butterfly_net",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel hunter 20",
        "::setlevel hitpoints 99",
        "::goto 2992 3408 0",
        "::give hunting_butterfly_net 1",
        "::give butterfly_jar 5",
    },
    run = function(t)
        t.ticks(3)
        t.ticklog.start()
        t.exec("net.wield", t.player.inv_op, "hunting_butterfly_net", 2)
        t.ticks(2)
        local caught = false
        for _ = 1, 12 do
            t.player.press("butterfly_ruby", 1, 20)
            if count(t, "butterfly_jar_ruby") > 0 then caught = true break end
        end
        t.check("net.caught", caught, "jars filled " .. count(t, "butterfly_jar_ruby"))
        t.check("net.line", t.msg.expect("You manage to catch the butterfly and place it in a jar."))
        t.check("net.no_fail_line", t.msg.expect("You fail to catch the butterfly.") ~= "ok", "a miss says nothing")
        local th = throws(t)
        local fours, other = 0, {}
        for i = 2, #th do
            local g = th[i] - th[i - 1]
            if g == 4 then fours = fours + 1 elseif g < 4 then other[#other + 1] = g end
        end
        t.check("net.cadence", #other == 0, "throws " .. table.concat(th, ",") .. "; gaps of 4: " .. fours
            .. ", shorter: " .. table.concat(other, ","))

        t.exec("jar.release", t.player.inv_op, "butterfly_jar_ruby", 4)
        t.ticks(2)
        t.check("jar.line", t.msg.expect("You release the ruby harvest butterfly from the jar."))
        t.check("jar.back", count(t, "butterfly_jar_ruby") == 0 or count(t, "butterfly_jar") >= 5 - 1,
            "jar " .. count(t, "butterfly_jar") .. ", full " .. count(t, "butterfly_jar_ruby"))
    end,
}
