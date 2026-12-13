-- combat_tab_text: the combat tab's weapon name and "Category: <type>" text, which the server writes on
-- every change of worn gear (RSProx 4459 [313]: rune scimitar -> title "Rune scimitar", "Category: Slash
-- Sword"; 4322 [10047]: a cape -> the same frame again; 4753 [950]: the preform handed in -> "Category:
-- Unarmed" alone). Also varbit 357 for a warhammer: 2 (combat_interface_blunt), 182 of 182 rev 241+ equips.
--
-- Run: TORIRSSERVER_DEV=1 TORIRSSERVER_CONTENT=$PWD/OSRS-Content/osrs-content
--      torirsserver --scriptrun test/combat/combat_tab_text.lua --bots 1 --name ct --ticks 400
--      --session DIR --fixture test/minigames/fixtures/fresh_lumbridge.ini

local function sv(t, name) local _, v = t.var.server(name); return tonumber(v) or -1 end

return {
    id = "combat_tab_text",
    fixture = "fresh_lumbridge.ini",
    max_frames = 60000,
    setup = {
        "::clearinv",
        "::setlevel attack 99",
        "::setlevel strength 99",
        "::give rune_scimitar 1",
        "::give dragon_warhammer 1",
        "::give abyssal_bludgeon 1",
    },
    run = function(t)
        t.ticks(2)
        t.exec("login.category", t.ui.expect_text, "combat_interface:category", "Category: Unarmed", 5)

        t.player.inv_op("rune_scimitar", 2)
        t.exec("scimitar.title", t.ui.expect_text, "combat_interface:title", "Rune scimitar", 5)
        t.exec("scimitar.category", t.ui.expect_text, "combat_interface:category", "Category: Slash Sword", 5)
        t.check("scimitar.type", sv(t, "varbit_combat_weapon_category") == 9,
                "varbit 357 = " .. sv(t, "varbit_combat_weapon_category"))

        t.player.inv_op("dragon_warhammer", 2)
        t.exec("warhammer.title", t.ui.expect_text, "combat_interface:title", "Dragon warhammer", 5)
        t.exec("warhammer.category", t.ui.expect_text, "combat_interface:category", "Category: Blunt", 5)
        t.check("warhammer.type", sv(t, "varbit_combat_weapon_category") == 2,
                "varbit 357 = " .. sv(t, "varbit_combat_weapon_category"))

        t.player.inv_op("abyssal_bludgeon", 2)
        t.exec("bludgeon.category", t.ui.expect_text, "combat_interface:category", "Category: Bludgeon", 5)
        t.check("bludgeon.type", sv(t, "varbit_combat_weapon_category") == 27,
                "varbit 357 = " .. sv(t, "varbit_combat_weapon_category"))

        -- Off again: the category goes back to Unarmed (the title is not sent, as Jagex sends none).
        t.ui.tab("equipment")
        t.ticks(2)
        local _, slot = t.ui.widget("wornitems:slot3")
        t.check("unarmed.slot", slot ~= nil, "wornitems:slot3 " .. tostring(slot))
        if slot then t.ui.invoke(slot, 1) end
        t.exec("unarmed.category", t.ui.expect_text, "combat_interface:category", "Category: Unarmed", 5)
        t.check("unarmed.type", sv(t, "varbit_combat_weapon_category") == 0,
                "varbit 357 = " .. sv(t, "varbit_combat_weapon_category"))
    end,
}
