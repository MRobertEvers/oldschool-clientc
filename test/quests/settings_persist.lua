-- An ORDINARY player's All Settings writes are kept, and only those.
--
-- Jagex's server applies a settings row from its click for every player (RSProx
-- index 4632 [118]: IF_BUTTONX settings:settings_clickzone sub 505, answered by
-- VARP option_loottracker_disabled). Ours takes the write the client's panel
-- made, as the TORIRS_CONTROL_SETTINGS_VAR frame, and lets it through only for
-- a var an All Settings row writes, with a value a row writes there (content's
-- settings_player_vars.enum, generated from the cache's rows and apply hubs;
-- ToriRSServer_SettingsVarWrite). It used to ride CLIENT_CHEAT `::setting`,
-- which a password-checking server refuses from anyone who is not staff -- so
-- a player's settings were undone at the next login (DEFECTS
-- SERVER-SETTINGS-MIRROR-STAFF-ONLY).
--
-- Run it on a server that checks passwords, as a player who is not staff:
-- every row here would pass on a dev server for the wrong reason.
--
--     TORIRSSERVER_DEV=0 torirsserver --scriptrun test/quests/settings_persist.lua \
--         --fixture fresh_lumbridge.ini ...
--
-- Scriptrun sends the frame with api_drive.settings_var (it has no
-- clientscripts to run the row); the live lane clicks the real rows
-- (test/quests/settings_persist_live.lua).
return {
    id = "settings_persist",
    fixture = "fresh_lumbridge.ini",
    max_frames = 30000,
    setup = {},

    run = function(t)
        local api_drive = t.drive.api()
        t.ticks(3)
        local function varbit(name)
            local _, value = t.var.varbit(name)
            return value
        end
        local function varp(name)
            local _, value = t.var.varp(name)
            return value
        end
        local function id_of(kind, name)
            local result, id = api_drive.symbol(kind, name)
            assert(result == "ok", name)
            return id
        end
        local function send(kind, name, value)
            local result, detail = api_drive.settings_var(kind, id_of(kind, name), value)
            assert(result == "ok", tostring(detail))
        end

        local ESC = "varb4681_keybinding_esc_to_close"
        local IRON_ICON = "varb13039_iron_noloot_icon_disabled" -- row 182, on options_mobile (was temp)
        local SPLIT_PM = "varp287_option_pm"                     -- a whole-varp row (35)
        local QUEST = "varp29_cookquest"                         -- a quest stage
        local IRONMAN = "varb1777_ironman"                        -- account mode

        -- 0. Not staff: the cheat path a staff client has is shut to this player.
        api_drive.cheat("::setvar " .. ESC .. " 0")
        t.ticks(3)
        local esc0 = varbit(ESC)
        t.check("ordinary_player", esc0 == 1 and "ok" or "hollow",
            "a fresh account's 4681 is 1 and ::setvar from this player changed nothing: "
                .. tostring(esc0))

        -- 1. Accepted and transmitted: Esc-closes off, an Activities row on,
        -- a whole-varp row on.
        local iron0, pm0 = varbit(IRON_ICON), varp(SPLIT_PM)
        send("varbit", ESC, 0)
        send("varbit", IRON_ICON, 1 - iron0)
        send("varp", SPLIT_PM, 1 - pm0)
        t.ticks(2)
        local esc1, iron1, pm1 = varbit(ESC), varbit(IRON_ICON), varp(SPLIT_PM)
        t.check("accepted_transmitted",
            (esc1 == 0 and iron1 == 1 - iron0 and pm1 == 1 - pm0) and "ok" or "hollow",
            string.format("4681 %s, 13039 %s->%s, varp287 %s->%s", tostring(esc1),
                tostring(iron0), tostring(iron1), tostring(pm0), tostring(pm1)))

        -- 2. Refused: a var no settings row writes (a quest stage, the account's
        -- ironman mode), and a settings var with a value no row writes.
        local quest0, mode0 = varp(QUEST), varbit(IRONMAN)
        send("varp", QUEST, 2)
        send("varbit", IRONMAN, 1)
        send("varbit", ESC, 2)
        send("varbit", IRON_ICON, -1)
        t.ticks(2)
        local quest1, mode1, esc2, iron2 = varp(QUEST), varbit(IRONMAN), varbit(ESC), varbit(IRON_ICON)
        t.check("refused_not_settings", (quest1 == quest0 and mode1 == mode0) and "ok" or "hollow",
            string.format("quest varp29 %s->%s, ironman %s->%s", tostring(quest0), tostring(quest1),
                tostring(mode0), tostring(mode1)))
        t.check("refused_out_of_range", (esc2 == 0 and iron2 == iron1) and "ok" or "hollow",
            string.format("4681 after =2: %s; 13039 after =-1: %s", tostring(esc2), tostring(iron2)))

        -- 3. Saved: a relog brings every accepted value back in the login burst,
        -- and the once-only Esc migration (varp 9857) does not undo the 0.
        local relogged, detail = t.session.relog()
        t.check("relog", relogged, tostring(detail))
        t.ticks(3)
        local esc3, iron3, pm3 = varbit(ESC), varbit(IRON_ICON), varp(SPLIT_PM)
        t.check("saved_across_relog",
            (esc3 == 0 and iron3 == 1 - iron0 and pm3 == 1 - pm0) and "ok" or "hollow",
            string.format("after relog: 4681 %s, 13039 %s, varp287 %s", tostring(esc3),
                tostring(iron3), tostring(pm3)))
        local quest3, mode3 = varp(QUEST), varbit(IRONMAN)
        t.check("refused_stay_refused", (quest3 == quest0 and mode3 == mode0) and "ok" or "hollow",
            string.format("after relog: varp29 %s, ironman %s", tostring(quest3), tostring(mode3)))

        -- 4. And back: the player turns Esc-closes on again; that holds too.
        send("varbit", ESC, 1)
        t.ticks(2)
        local relogged2, detail2 = t.session.relog()
        t.check("relog_2", relogged2, tostring(detail2))
        t.ticks(3)
        local esc4 = varbit(ESC)
        t.check("back_on_saved", esc4 == 1 and "ok" or "hollow", "4681 after on + relog: " .. tostring(esc4))
    end,
}
