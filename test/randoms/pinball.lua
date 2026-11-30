-- pinball: the Pinball random event end to end, against RSProx index 4520 [1509..1669]
-- (rev 242) and 4690 [3000..3043] (docs/rsprox-analysis/skilling/skilling_2026-11-30.md
-- "Pinball"): Flippa's page and menu, the cave (a copy), Tilt's instructions, one wrong
-- pillar ("Wrong! Your score has been reset."), ten right ones (the win lines), Tilt's
-- parting talk, the exit straight out after a win, home with five (or two) noted gems.
--
--   TORIRSSERVER_DEV=1 TORIRSSERVER_SCRIPTS=<pack> TORIRSSERVER_PACK_DIR=<servpack> \
--   ./src/build_opt/torirsserver --scriptrun test/randoms/pinball.lua --bots 1 \
--       --name pinball --ticks 3000 --session /tmp/pinball --fixture test/raids/fixtures/fresh_lumbridge.ini

local POSTS = { [0] = "pinball_post_tree_inactive", "pinball_post_iron_inactive",
    "pinball_post_coal_inactive", "pinball_post_fishing_inactive", "pinball_post_essence_inactive" }

local function varbit(t, name)
    local r, v = t.var.varbit(name)
    if r ~= "ok" then return nil end
    return v
end

local function tile(t)
    local _, p = t.world.tile()
    return p or { x = -1, z = -1 }
end

-- A right tag answers with varbits only, which the press's settle does not watch: the
-- score row after it is the check.
local function tag(t, idx)
    t.player.click_loc(POSTS[idx], 1)
    t.ticks(3)
end

return {
    id = "pinball",
    fixture = "fresh_lumbridge.ini",
    max_frames = 400000,
    setup = {
        "::clearinv",
    },
    run = function(t)
        t.ticklog.start()
        local home = tile(t)
        t.cheat("::pinball", false)
        t.ticks(12)
        local r, d = t.player.talk_to("pinball_invitation", 1)
        t.check("invite.op", r == "ok", tostring(r) .. " " .. tostring(d))
        t.exec("invite.pages", t.chat.play, {
            "npc:You want play game of pinball",
            "choose:/Yes, pinball is fun/",
            "player:Yes, pinball is fun.",
        })
        t.ticks(2)
        local p = tile(t)
        t.check("cave.copy", p.x > 6400 or p.z > 12800, "in the cave at " .. p.x .. "," .. p.z)
        t.exec("cave.tilt", t.chat.play, { "npc:You poke 10 flashing pillars, right?" })
        t.ticks(2)

        local lit = varbit(t, "varb2119_macro_pinball_current")
        t.check("game.lit", lit ~= nil, "lit pillar " .. tostring(lit))
        tag(t, ((lit or 0) + 1) % 5)
        t.check("game.wrong", t.msg.expect("Wrong! Your score has been reset."))
        t.check("game.moved", varbit(t, "varb2119_macro_pinball_current") ~= lit, "the lit pillar moved")

        for i = 1, 10 do
            lit = varbit(t, "varb2119_macro_pinball_current") or 0
            tag(t, lit)
            local score = varbit(t, "varb2121_macro_pinball_score")
            t.check("game.score" .. i, score == i, "score " .. tostring(score))
        end
        t.check("game.won", t.msg.expect("Congratulations, you have won!"))
        t.check("game.complete", varbit(t, "varb2122_macro_pinball_complete") == 1)

        t.exec("troll.talk", t.player.talk_to, "pinball_troll_rht", 1)
        t.exec("troll.pages", t.chat.play, {
            "player:So...I'm free to go now, right?",
            "npc:Yer, get going. We get break now.",
            "player:Ok. Err...have a nice break.",
        })

        t.exec("exit.press", t.player.click_loc, "pinball_exit", 1)
        t.ticks(6)
        p = tile(t)
        t.check("exit.home", math.abs(p.x - home.x) <= 2 and math.abs(p.z - home.z) <= 2,
            "home " .. p.x .. "," .. p.z .. " (left from " .. home.x .. "," .. home.z .. ")")
        local got = t.msg.expect("You were awarded five") == "ok" or t.msg.expect("You were awarded two diamonds!") == "ok"
        t.check("exit.reward", got, "the award line")
        t.check("exit.cleared", varbit(t, "varb2121_macro_pinball_score") == 0)
    end,
}
