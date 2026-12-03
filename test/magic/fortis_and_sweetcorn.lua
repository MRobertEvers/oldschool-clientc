-- The Civitas illa Fortis Teleport and a sweetcorn pick, as RSProx index 4739
-- (2026-12-03, rev 243, "Picking Sweetcorn") sends them.
--
--   Fortis: the cast [23], the landing [26] inside 1679..1683,3131..3135
--     (67 casts, every one in that 5x5; magic_spells.dbrow).
--   Sweetcorn [88..90]: human_pickuptable (832), then the plant becomes its
--     `_picked` form on the same tile, one sweetcorn (or, 3 in 103, a seed),
--     synth pick (2581); the player never steps onto the plant. It grows back
--     74 ticks on (1095 [5882] -> [5956]).
return {
    id = "fortis_and_sweetcorn",
    fixture = "fresh_lumbridge.ini",
    setup = {
        "::clearinv",
        "::setlevel magic 60",
        "::setvar varb9649_vmq2 50",
        "::give lawrune 2",
        "::give earthrune 1",
        "::give firerune 1",
    },

    run = function(t)
        t.ticklog.start()
        t.ticks(2)
        local function tile()
            local r, w = t.world.tile()
            if r ~= "ok" then return nil end
            return w
        end

        -- The cast.
        t.ui.tab("magic")
        t.ticks(1)
        local _, w = t.ui.widget("magic_spellbook:fortis_teleport")
        t.ui.invoke(w, 1)
        t.await({ level = function()
            local p = tile()
            return p ~= nil and p.x >= 1600 and p.x < 1800
        end, note = "landed in Varlamore" }, 10)
        local p = tile()
        t.check("fortis.landing", p ~= nil and p.x >= 1679 and p.x <= 1683 and p.z >= 3131 and p.z <= 3135 and p.level == 0,
            "landed " .. tostring(p and p.x) .. "," .. tostring(p and p.z) .. ", want 1679..1683,3131..3135")

        -- The pick: 4739 [99], from the tile the recorder stood on.
        t.exec("goto.field", t.player.goto_tile, 1708, 3049, 0)
        t.ticks(2)
        local before = tile()
        t.exec("pick", t.player.click_loc, "avium_corn01", 2, { at = { 1707, 3049, 0 } })
        t.ticks(3)
        local after = tile()
        t.check("pick.stays_beside", after ~= nil and before ~= nil and after.x == before.x and after.z == before.z,
            "moved from " .. tostring(before and before.x) .. "," .. tostring(before and before.z)
            .. " to " .. tostring(after and after.x) .. "," .. tostring(after and after.z))
        local _, corn = t.inv.count("sweetcorn")
        local _, seed = t.inv.count("sweetcorn_seed")
        t.check("pick.item", (tonumber(corn) or 0) + (tonumber(seed) or 0) == 1, "sweetcorn " .. tostring(corn) .. ", seed " .. tostring(seed))
        t.check("pick.picked_form", t.world.loc_near("avium_corn01_picked", 3, { at = { 1707, 3049, 0 } }) == "ok",
            "no avium_corn01_picked at 1707,3049")
        local _, anims = t.ticklog.rows({ kind = "player_anim" })
        local saw = false
        for _, r in ipairs(anims or {}) do if r.seq == 832 then saw = true end end
        t.check("pick.anim", saw, "no human_pickuptable (832)")
        t.ticks(76)
        t.check("pick.regrown", t.world.loc_near("avium_corn01", 3, { at = { 1707, 3049, 0 } }) == "ok",
            "the plant has not grown back 76 ticks on")
        t.finish(0)
    end,
}
