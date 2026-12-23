-- teleport_tablets: breaking every tablet the 2026-10-29 recordings break
-- (index 4404..4430), for the tick log. Every break is the same (4394, 4424,
-- 4426, 4427, ...): on the click poh_smash_magic_tablet (4069) delay 16 and
-- poh_tablet_break_teleport delay 15; two ticks on poh_absorb_tablet_magic
-- and poh_absorb_tablet_teleport (4071) with the tablet gone; two more, the
-- teleport, onto the 3x3 around the tablet's tile (teleport_tablet.rs2's
-- header has the landings behind each tile). The Lumberyard scroll reads
-- (teleport_scroll.rs2): three ticks into the 3x3 round 3302,3487 (9 reads).
local TABLETS = {
    { obj = "poh_tablet_varrockteleport", x = 3213, z = 3424 },
    { obj = "poh_tablet_ardougneteleport", x = 2661, z = 3302 },
    { obj = "poh_tablet_faladorteleport", x = 2965, z = 3378 },
    { obj = "poh_tablet_lumbridgeteleport", x = 3221, z = 3218 },
    { obj = "poh_tablet_camelotteleport", x = 2757, z = 3478 },
    { obj = "poh_tablet_kourendteleport", x = 1641, z = 3673 },
    { obj = "lunar_tablet_catherby_teleport", x = 2801, z = 3449 },
    { obj = "teletab_battlefront", x = 1348, z = 3739 },
    { obj = "teleportscroll_lumberyard", x = 3302, z = 3487 },
    -- 2026-12-03, every cached session (magic_spells.dbrow names the breaks).
    { obj = "poh_tablet_fortisteleport", x = 1681, z = 3133 },
    { obj = "tablet_kharyll", x = 3493, z = 3472 },
    { obj = "tablet_lassar", x = 3002, z = 3470 },
    { obj = "tablet_annakarl", x = 3288, z = 3888 },
    { obj = "tablet_ghorrock", x = 2975, z = 3874 },
    { obj = "lunar_tablet_waterbirth_teleport", x = 2545, z = 3755 },
    { obj = "lunar_tablet_ice_plateau_teleport", x = 2976, z = 3938 },
    { obj = "teletab_fenk", x = 3548, z = 3529 },
    { obj = "teletab_harmony", x = 3797, z = 2866 },
    { obj = "teletab_mind_altar", x = 2979, z = 3509 },
    { obj = "teletab_barrows", x = 3565, z = 3313 },
    -- "Outside" (op 3) with a Rimmington house: RSProx index 4365 [223..227].
    { obj = "poh_tablet_teleporttohouse", x = 2953, z = 3224, op = 3 },
}

return {
    id = "teleport_tablets",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::give poh_tablet_varrockteleport 1", "::give poh_tablet_ardougneteleport 1",
        "::give poh_tablet_faladorteleport 1", "::give poh_tablet_lumbridgeteleport 1",
        "::give poh_tablet_camelotteleport 1", "::give poh_tablet_kourendteleport 1",
        "::give lunar_tablet_catherby_teleport 1", "::give teletab_battlefront 1",
        "::give teleportscroll_lumberyard 2",
        "::give poh_tablet_fortisteleport 1", "::give tablet_kharyll 1", "::give tablet_lassar 1",
        "::give tablet_annakarl 1", "::give tablet_ghorrock 1",
        "::give lunar_tablet_waterbirth_teleport 1", "::give lunar_tablet_ice_plateau_teleport 1",
        "::give teletab_fenk 1", "::give teletab_harmony 1", "::give teletab_mind_altar 1",
        "::give teletab_barrows 1", "::give poh_tablet_teleporttohouse 1",
        "::setvar varbit_poh_house_location 1",
        "::setvar varbit_deserttreasure 15",
    },
    run = function(t)
        t.ticklog.start()
        t.ticks(3)
        for _, tab in ipairs(TABLETS) do
            local before_r, before = t.inv.count(tab.obj)
            t.ticklog.mark(tab.obj)
            t.exec(tab.obj .. ".break", t.player.inv_op, tab.obj, tab.op or 1)
            t.ticks(6)
            local r, v = t.world.tile()
            local reach = 1
            local landed = r == "ok" and type(v) == "table" and v.level == 0
                and math.abs(v.x - tab.x) <= reach and math.abs(v.z - tab.z) <= reach
            t.check(tab.obj .. ".landed", landed, "want within " .. reach .. " of " .. tab.x .. "," .. tab.z
                .. ", read " .. tostring(r) .. " " .. ((type(v) == "table" and v.x) and (v.x .. "," .. v.z .. "," .. v.level) or "?"))
            local after_r, after = t.inv.count(tab.obj)
            t.check(tab.obj .. ".used", before_r == "ok" and after_r == "ok" and after == before - 1,
                tab.obj .. " " .. tostring(before) .. " -> " .. tostring(after))
            -- Back out of the Wilderness (Annakarl and Ghorrock land past
            -- level 20, where the next break is refused).
            t.exec(tab.obj .. ".home", t.player.goto_tile, 3222, 3222, 0)
            t.ticks(1)
        end
        t.finish(0)
    end,
}
