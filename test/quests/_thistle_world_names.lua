-- names-world: torirs
-- The torirs world names its own records (2026-12-12): on a boot from the
-- torirs pair, the cheat resolves thistle_pelt (obj 49002, pack/torirs/obj.pack)
-- and varp_torirs_thistlewick_quest (an unpinned line of pack/torirs/varp.pack),
-- and the Thistlewick scripts -- compiled against the same names -- read the value
-- the cheat set: Elder Bramwen at ^thistlewick_complete (5) says the completed line
-- (quest_thistlewick.rs2 [opnpc1,thistle_elder]). Run it on a torirs server cache;
-- on a boot that does not name the world's records the cheats are refused.
return {
    id = "thistle_world_names",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {
        "::give thistle_pelt 2",
        "::setvar varp_torirs_thistlewick_quest 5",
        "::tele 0_73_57_13_9",
    },

    run = function(t)
        local _, pelts = t.inv.count("thistle_pelt")
        t.check("cheat.give", pelts == 2, "thistle_pelt in the pack: " .. tostring(pelts))
        local _, stage = t.var.server("varp_torirs_thistlewick_quest")
        t.check("cheat.setvar", stage == 5, "varp_torirs_thistlewick_quest = " .. tostring(stage))
        local r, detail = t.player.talk_to("thistle_elder", 1)
        t.check("elder.talk", r == "ok", "talk_to thistle_elder: " .. tostring(r) .. " " .. tostring(detail))
        local text = nil
        for _ = 1, 12 do
            local kind = t.chat.kind()
            if kind == "npc" then
                local rr, d = t.chat.text()
                if rr == "ok" and type(d) == "string" and d ~= "" then text = d break end
            end
            t.ticks(1)
        end
        t.check("elder.reads_varp", text ~= nil and string.find(text, "Not a sheep lost", 1, true) ~= nil,
            "the Elder's line at stage 5: " .. tostring(text))
    end,
}
