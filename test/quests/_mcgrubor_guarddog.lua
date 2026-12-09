-- McGrubor's Wood guard dogs hunt (npc 114, guarddog). The wiki's Guard dog page
-- says "aggressive = Varies": only version 2, the Xeric's Glade dogs
-- (hosidius_guarddog, 7209), wait for a thief. tools/gen_npc_aggression.py read
-- "Varies" as not aggressive, so a combat-3 player walked through the wood
-- untouched (owner report 2026-12-09).
--   hunt: a fresh character set down among the dogs is attacked.
local WOOD = "0_41_54_22_34"         -- 2646,3490, beside the dog spawned at 2645,3488

return {
    id = "mcgrubor_guarddog",
    fixture = "fresh_lumbridge.ini",
    max_frames = 20000,
    setup = {
        "::setlevel hitpoints 99",
        "::tele " .. WOOD,
    },

    run = function(t)
        local r, dog = t.npc.nearest("guarddog", 12)
        t.check("dog.near", r == "ok" and type(dog) == "table", "a guard dog within 12 tiles -> " .. tostring(r))
        local swung = t.npc.await_anim("guarddog", nil, 40) == "ok"
        t.check("dog.hunts", swung, "a guard dog attacks a combat-3 player unprovoked (wiki version 1: aggressive)")
    end,
}
