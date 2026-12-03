-- spell_teleports: the standard spellbook's teleports land where RSProx lands
-- them (every cached session, 2026-12-03; magic_spells.dbrow and
-- teleport.rs2 carry the counts). A cast lands within 2 of its tile.
--
--   op1 is the town; op2 is the second destination the unlock varbit opens
--   ("Grand Exchange" 3163,3478, "Seers'" 2726,3484, "Yanille" 2584,3098).
local CASTS = {
    { com = "magic_spellbook:ardougne_teleport", op = 1, x = 2661, z = 3302, level = 0 },
    { com = "magic_spellbook:varrock_teleport", op = 1, x = 3213, z = 3424, level = 0 },
    { com = "magic_spellbook:varrock_teleport", op = 2, x = 3163, z = 3478, level = 0 },
    { com = "magic_spellbook:camelot_teleport", op = 2, x = 2726, z = 3484, level = 0 },
    { com = "magic_spellbook:camelot_teleport", op = 3, x = 2757, z = 3478, level = 0 },
    { com = "magic_spellbook:watchtower_teleport", op = 2, x = 2584, z = 3098, level = 0 },
    { com = "magic_spellbook:fortis_teleport", op = 1, x = 1681, z = 3133, level = 0 },
}

return {
    id = "spell_teleports",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel magic 99",
        "::give lawrune 100", "::give airrune 100", "::give earthrune 100",
        "::give firerune 100", "::give waterrune 100",
        "::setvar varp165_elenaquest 30",
        "::setvar varb9649_vmq2 50",
        "::setvar varb4585_varrock_ge_teleport 1",
        "::setvar varb4560_seers_camelot_teleport 1",
        "::setvar varb4548_yanille_teleport_location 1",
    },
    run = function(t)
        t.ticklog.start()
        t.ticks(3)
        t.ui.tab("magic")
        t.ticks(1)
        for i, c in ipairs(CASTS) do
            local name = c.com:gsub("magic_spellbook:", "") .. ".op" .. c.op
            local _, w = t.ui.widget(c.com)
            t.ui.invoke(w, c.op)
            t.ticks(6)
            local r, v = t.world.tile()
            local ok = r == "ok" and type(v) == "table" and v.level == c.level
                and math.abs(v.x - c.x) <= 2 and math.abs(v.z - c.z) <= 2
            t.check(name .. ".landed", ok, "want within 2 of " .. c.x .. "," .. c.z .. "," .. c.level
                .. ", read " .. ((type(v) == "table" and v.x) and (v.x .. "," .. v.z .. "," .. v.level) or tostring(r)))
            -- Leave the landing before the next cast: some casts are refused
            -- from where the last one put the player (none here), and a cast
            -- landing on its own tile would prove nothing.
            t.exec("home." .. i, t.player.goto_tile, 3222, 3222, 0)
            t.ticks(1)
        end
        t.finish(0)
    end,
}
