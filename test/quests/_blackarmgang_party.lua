-- Shield of Arrav's hand-overs between two real players (RSProx index 4384 and
-- 4385, the same two hand-overs from each side: [798..802] the key, [933..935]
-- and [1112..1114] the halves): seat 1 is the Black Arm Gang's, seat 2 the
-- Phoenix Gang's. Run with two bots:
--   sr.sh <me> test/quests/_blackarmgang_party.lua --bots 2
--
-- No driver presses "Use" on a player, so `::soagive` starts the script that
-- press would (quest_blackarmgang.rs2 ~soa_give_to_player); the question, the
-- drop on the other player's tile, both lines, the pickup and the certificate
-- are the real ones.

return {
    id = "blackarmgang_party",
    fixture = "fresh_lumbridge.ini",
    party = 2,
    setup = { "::clearinv" },
    max_frames = 60000,

    run = function(t)
        local role = t.party.role()
        local names = t.party.names()
        local other = names[3 - role]
        local function count(item)
            local r, n = t.inv.count(item)
            return r == "ok" and n or nil
        end
        local function meet(name)
            t.expect("party." .. name, t.party.barrier(name, 300))
        end
        local function give(name, item, noun, left)
            local r, d = t.cheat("::soagive")
            t.check(name .. ".use", r == "ok", tostring(r) .. " " .. tostring(d))
            t.ticks(1)
            local tr, title = t.chat.options_title()
            t.check(name .. ".question", tr == "ok" and tostring(title):lower():find("drop your " .. noun .. " for " .. other:lower() .. " to take?", 1, true) ~= nil,
                tostring(tr) .. " " .. tostring(title))
            t.exec(name .. ".yes", t.chat.play, { "choose:Yes", "end" })
            t.ticks(1)
            t.exec(name .. ".line", t.msg.expect, " can now take the item from the ground.")
            t.check(name .. ".left", count(item) == left, item .. " " .. tostring(count(item)) .. " (want " .. left .. ")")
        end
        local function take(name, item)
            t.exec(name .. ".line", t.msg.expect, " has dropped something for you to take.")
            t.exec(name .. ".take", t.player.click_obj, item, 3)
            t.ticks(1)
            t.check(name .. ".held", count(item) == 1, item .. " " .. tostring(count(item)) .. " (want 1)")
        end

        t.cheat("setvar varbit_shieldofarrav 1")
        if role == 1 then
            t.cheat("setvar varp_blackarmgang 2")
            t.cheat("setvar varp_phoenixgang 3")
        else
            t.cheat("setvar varp_phoenixgang 9")
            t.cheat("setvar varp_blackarmgang 1")
            t.cheat("give phoenixkey2 1")
        end
        t.exec("street", t.player.goto_tile, role == 1 and 3213 or 3212, 3392, 0)
        meet("street")

        -- The key [798..802], [634..636].
        if role == 2 then give("key", "phoenixkey2", "key", 0) end
        meet("key_dropped")
        if role == 1 then take("key", "phoenixkey2") end
        meet("key_taken")

        -- The curator's two halves each (his talk is the route tests').
        if role == 1 then
            t.cheat("setvar varp_blackarmgang 3")
            t.cheat("setvar varbit_soa_shield_given 2")
            t.cheat("give arravcertificate_rht 2")
        else
            t.cheat("setvar varbit_soa_shield_given 1")
            t.cheat("give arravcertificate_lft 2")
        end
        t.ticks(2)
        meet("halves")
        if role == 1 then give("half1", "arravcertificate_rht", "certificate", 1) end
        meet("half1_dropped")
        if role == 2 then take("half1", "arravcertificate_rht") end
        meet("half1_taken")
        if role == 2 then give("half2", "arravcertificate_lft", "certificate", 1) end
        meet("half2_dropped")
        if role == 1 then take("half2", "arravcertificate_lft") end
        meet("half2_taken")

        -- Each makes one certificate of the pair.
        t.exec("combine", t.player.inv_op, role == 1 and "arravcertificate_rht" or "arravcertificate_lft", 1)
        t.exec("combine.box", t.chat.play, { "choose:Yes.",
            "objbox:You combine the two halves to make a complete certificate.", "end" })
        t.ticks(1)
        t.check("combine.items", count("arravcertificate") == 1 and count("arravcertificate_lft") == 0 and count("arravcertificate_rht") == 0,
            "certificate " .. tostring(count("arravcertificate")) .. ", halves " .. tostring(count("arravcertificate_lft")) .. " " .. tostring(count("arravcertificate_rht")))
        meet("done")
        t.finish(0)
    end,
}
