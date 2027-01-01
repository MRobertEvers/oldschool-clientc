/*
 * The menu (pointer_changes.h). A left click runs the default row of the menu that a right click
 * would show: so there is one builder, v3's RS_Minimenu_Build, and one way to run a row.
 */
#include "pointer/menu.h"

#include "configs/configs.h"
#include "duelisteners/due_listeners.h"
#include "engine/torirs_types.h"
#include "game/combat_area_2004.h"
#include "game/component_buttons_2004.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/player_names_2004.h"
#include "game/plugin_changes.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_player_ops.h"
#include "interface/component_values.h"
#include "interface/drawn_values.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "net/net_out.h"
#include "playerdata/menu_options.h"
#include "playerdata/player_data.h"
#include "playerdata/settings_2004.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "text/text_markup.h"
#include "toridraw.h"
#include "toridraw_font.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    INVENTORY_TAB = 3, /* of 2004 */
    MANY = 100000,     /* of an item: it says how many there are */
    NAME_AND_COUNT = 160
};

static void
invalidate_menu(struct GameCore* core)
{
    Interface_NotifyPointerChanged(&core->tree_host);
    Interface_NotifyInventoriesChanged(&core->tree_host);
}

/* ---- what is armed ---- */

static void
run_target_hook(
    struct GameCore* core,
    enum UITreeHookKind kind)
{
    int32_t const node =
        Interface_FindNode(core->interface, core->pointer.armed.target.component_id);
    struct RS_CS2Call call;

    if( node >= 0 && DueListeners_FindHook(core->due_listeners, node, kind, &call) )
        GameCore_RunScript(core, &call);
}

void
GameCore_ClearSelectedTarget(struct GameCore* core)
{
    struct UITargetSelect* const armed = &core->pointer.armed;

    if( !UITargetSelect_Armed(armed) )
        return;
    UITargetSelect_ClearObj(armed);
    invalidate_menu(core);
    if( !armed->target.active )
        return;
    run_target_hook(core, UITREE_HOOK_ON_TARGET_LEAVE);
    UITargetSelect_ClearTarget(armed);
}

static void
select_item_to_use(
    struct GameCore* core,
    struct UIMinimenuPick const* pick)
{
    char const* const name = Configs_Obj(core->configs, pick->tertiary_id)->name;

    GameCore_ClearSelectedTarget(core);
    UITargetSelect_ArmObj(
        &core->pointer.armed,
        pick->tertiary_id,
        pick->secondary_id,
        pick->id,
        name[0] ? name : "item");
    invalidate_menu(core);
}

static void
select_spell_to_cast(
    struct GameCore* core,
    int component)
{
    struct UITargetSelect* const armed = &core->pointer.armed;
    struct InterfaceTarget spell;

    GameCore_ClearSelectedTarget(core);
    if( !Interface_GetSpellTarget(core->interface, component, &spell) )
        return;
    UITargetSelect_ArmTarget(armed, component);
    UITargetSelect_SetTargetMask(armed, spell.target_mask);
    if( spell.name_in_verb )
        UITargetSelect_SetTargetOpClassic(armed, spell.verb, spell.name);
    else
        UITargetSelect_SetTargetOpIf3(armed, spell.verb, spell.name);
    invalidate_menu(core);
    if( spell.name_in_verb && spell.target_mask == TORIRS_TARGET_MASK_HELD_CLASSIC )
        GameCore_SelectTab(core, INVENTORY_TAB); /* what it can be cast on is there */
    run_target_hook(core, UITREE_HOOK_ON_TARGET_ENTER);
}

/* ---- the rows ---- */

static int
find_component_events(
    void* core,
    int component,
    int sub)
{
    return Interface_GetSlotEvents(((struct GameCore*)core)->interface, component, sub);
}

static struct World*
find_view_world(
    void* core,
    int view)
{
    return GameWorld_GetV3World(((struct GameCore*)core)->world).views->views[view].world;
}

/* At the helm a click says where the boat goes. With one of the crew there the player may walk on
 * the deck, and does so with a click on it. */
static void
fill_helm_rows(
    struct GameCore* core,
    int x,
    int y,
    struct RS_MinimenuBuildCtx* ctx)
{
    bool const is_held =
        SailingHelm_IsPlayerAtHelm(&core->sailing_helm, PlayerData_GetVarps(core->player_data));

    ctx->sailing_navigating = SailingHelm_CanSteer(
        &core->sailing_helm,
        PlayerData_GetVarps(core->player_data),
        GameWorld_GetBoat(core->world, GameWorld_GetPlayerBoat(core->world)));
    for( int i = 0; !is_held && i < core->pointer.picked.set.count; i++ )
        if( core->pointer.picked.set.items[i].type == WORLD_PICK_TERRAIN &&
            core->pointer.picked.set.items[i].view_id == GameWorld_GetPlayerBoat(core->world) )
            ctx->sailing_navigating = false;
    ctx->sailing_heading_valid =
        ctx->sailing_navigating && GameCore_FindHeadingAtPoint(core, x, y, &ctx->sailing_heading);
}

/* For v3's builder. */
static struct RS_MinimenuSelection
make_menu_selection(struct GameCore* core)
{
    struct UITargetSelect const* const armed = &core->pointer.armed;
    struct PlayerData const* const player = core->player_data;
    struct InteractionModes const modes = PlayerData_GetInteractionModes(player, WORLDVIEW_ROOT);
    struct RS_MinimenuSelection s = {
        .mode = RS_MINIMENU_SELECT_NONE,
        .hide_npc_ops = PlayerData_AreOptionsHidden(player, OPTIONS_OF_NPCS),
        .hide_loc_ops = PlayerData_AreOptionsHidden(player, OPTIONS_OF_LOCS),
        .hide_obj_ops = PlayerData_AreOptionsHidden(player, OPTIONS_OF_ITEMS)
    };

    if( armed->obj.active )
    {
        s.mode = RS_MINIMENU_SELECT_USE_ITEM;
        snprintf(s.obj_name, sizeof(s.obj_name), "%s", armed->obj.name);
        s.obj_slot = armed->obj.slot;
        s.obj_com_id = armed->obj.component_id;
    }
    else if( armed->target.active )
    {
        s.mode = RS_MINIMENU_SELECT_TARGET;
        snprintf(s.target_op, sizeof(s.target_op), "%s", armed->target.op);
        s.target_mask = armed->target.mask;
        s.target_mask_held_bit = core->rules.features.target_mask_held;
    }
    RS_Minimenu_SetInteractionModes(
        &s, modes.tile, modes.entity, GameWorld_GetPlayerBoat(core->world) == WORLDVIEW_ROOT);
    return s;
}

static void
build_menu(
    struct GameCore* core,
    int x,
    int y,
    bool in_world,
    bool opening,
    struct UIMinimenu* out)
{
    struct RS_PlayerOps const* const ops = PlayerData_GetPlayerOptions(core->player_data);
    struct V3World const world = GameWorld_GetV3World(core->world);
    struct RS_MinimenuBuildCtx ctx = {
        .tree = Interface_GetTree(core->interface),
        .ui_host = &core->tree_host,
        .provider = Configs_Provider(core->configs),
        .invs = PlayerData_GetV3Data(core->player_data).inventories,
        .selection = make_menu_selection(core),
        .events_for_component = find_component_events,
        .events_user = core,
        .player_ops = (char const(*)[40])ops->text,
        .player_ops_primary = ops->primary,
        .player_attack_option = ops->player_attack_option,
        .npc_attack_option = ops->npc_attack_option,
        .attack_option_model = core->rules.features.attack_option_model,
        .world = world.root,
        .world_pickset = in_world ? &core->pointer.picked.set : NULL,
        .click_in_world = in_world,
        .wevs = world.boats,
        .view_world_fn = find_view_world,
        .view_world_user = core,
        .plugin_io_down = !core->plugin_page, /* then no row "Manage Plugins" */
    };
    int const font = out->font_id;

    GameCore_SetFixedPlayerOps(core);
    fill_helm_rows(core, x, y, &ctx);
    UIMinimenu_Reset(out);
    out->font_id = font;
    PointerPicks_UseV3LocIds(&core->pointer.picked, core->world);
    RS_Minimenu_Build(&ctx, x, y, out);
    PointerPicks_RestoreLocIds(&core->pointer.picked, core->world);
    PointerPicks_ReplaceMenuLocIds(&core->pointer.picked, out);
    GameCore_OrderFixedPlayerRows(core, out);
    GameCore_AddSpeakerOptions(core, x, y, out);
    GameCore_FilterMenu(core, out, opening);
    Interface_StampMenuOptions(core->interface, out);
}

void
GameCore_BuildComponentMenu(
    struct GameCore* core,
    int32_t node,
    struct UIMinimenu* menu)
{
    struct RS_MinimenuBuildCtx const ctx = {
        .tree = Interface_GetTree(core->interface),
        .ui_host = &core->tree_host,
        .provider = Configs_Provider(core->configs),
        .invs = PlayerData_GetV3Data(core->player_data).inventories,
        .events_for_component = find_component_events,
        .events_user = core,
    };

    UIMinimenu_Reset(menu);
    RS_Minimenu_AddWidgetRows(&ctx, node, menu);
    UIMinimenu_SortPriorityActions(menu);
    Interface_StampMenuOptions(core->interface, menu);
}

bool
GameCore_IsPointerOverWorld(
    struct GameCore* core,
    int x,
    int y)
{
    /* The world map is one entry of the list, and all of it is drawn there. */
    struct UITreeEmitDesc const* const map = core->entries.world_map;

    if( map && x >= map->x && y >= map->y && x < map->x + map->w && y < map->y + map->h )
        return false;
    return core->picture.world_order && !GameCore_IsWorldCovered(core) &&
           Interface_IsWorldUncovered(
               core->interface, &core->tree_host, &core->picture.world_entry, x, y);
}

void
GameCore_BuildHoverText(
    struct GameCore* core,
    int x,
    int y,
    bool points)
{
    struct UIMinimenu* const menu = &core->pointer.left_click;

    bool const over_world = points && GameCore_IsPointerOverWorld(core, x, y);

    if( points )
    {
        build_menu(core, x, y, over_world, false, menu);
        GameCore_LetPluginsEditMenu(core, menu, true);
    }
    if( Interface_HasGameframe(core->interface) &&
        Pointer_WriteHoverText(
            &core->pointer, points ? menu : NULL, &core->picture.world_entry.clip) )
        Interface_NotifyPointerChanged(&core->tree_host);
    /* Where the boat would go with a click. */
    core->picture_dirty |= SailingHelm_SetHoveredHeading(
        &core->sailing_helm, Menu_FindDefaultHeading(points ? menu : NULL));
    GameCore_NotifyScriptsHoveredTile(core, over_world);
    GameCore_NotifyScriptsMenuEntry(core, points ? menu : NULL);
}

/* v3's builder asks its rs_ui_slots.c, which knows the App, how many modes a button of the old
 * privacy bar has. */
int
RS_UISlots_ChatFilterModeCount(int filter)
{
    static int const modes[RS_UI_CHAT_FILTER_COUNT] = { 4, 3, 3, 1 };

    return filter < 0 || filter >= RS_UI_CHAT_FILTER_COUNT ? 0 : modes[filter];
}

/* ---- running a row ---- */

/* The hook of the component, or of the nearest over it that has one. */
static bool
run_click_hook(
    struct GameCore* core,
    int32_t leaf,
    struct ScriptsEvent const* event)
{
    int32_t const node = Pointer_FindClickHook(core->interface, leaf);
    struct RS_CS2Call call;

    if( node < 0 )
        return false;
    if( !DueListeners_FindHook(core->due_listeners, node, UITREE_HOOK_ON_OP, &call) &&
        !DueListeners_FindHook(core->due_listeners, node, UITREE_HOOK_ON_CLICK, &call) )
        return false;
    GameCore_RunScriptWithEvent(core, &call, event);
    return true;
}

static void
send_operation(
    struct GameCore* core,
    int op,
    struct InterfaceCell const* on)
{
    GameCore_SendComponentOperation(
        core,
        &(struct DueOperation){
            .op = op, .target = on->component, .sub = on->sub, .obj = on->obj });
}

static void
send_use_on_item(
    struct GameCore* core,
    struct InterfaceCell const* on)
{
    struct UITargetSelect const* const armed = &core->pointer.armed;

    if( armed->obj.active )
        SESSION_SEND(
            core->session,
            net_out_opheldu(
                net->rev,
                net->opcode_cipher,
                buf,
                sizeof(buf),
                on->obj,
                on->sub,
                on->component,
                armed->obj.obj_id,
                armed->obj.slot,
                armed->obj.component_id));
    else if( armed->target.active )
        SESSION_SEND(
            core->session,
            net_out_opheldt(
                net->rev,
                net->opcode_cipher,
                buf,
                sizeof(buf),
                on->obj,
                on->sub,
                on->component,
                Interface_FindItemCell(core->interface, armed->target.component_id).component));
}

/* The script first, then the server (rev-239 Statics.method3476): what the script sends is there
 * when the server hears of the click. "Look up name" sends the name that was typed so. */
static void
run_item_option(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    struct UIMinimenuPick const* const pick = &row->pick;
    struct InterfaceCell const cell = { pick->id, pick->secondary_id, pick->tertiary_id };
    int const op = row->action_index + 1;
    unsigned events;

    if( row->action == REVCONFIG_MINIMENU_USEHELD_ONHELD ||
        row->action == REVCONFIG_MINIMENU_TGT_HELD )
    {
        send_use_on_item(core, &cell); /* no hook: the cell's first operation is another one */
        return;
    }
    if( GameCore_RunItemOption2004(core, row) || row->action != REVCONFIG_MINIMENU_IF_BUTTON ||
        op < 1 || op > 10 )
        return;
    events = (unsigned)Interface_GetSlotEvents(core->interface, cell.component, cell.sub);
    if( !events )
        events = Interface_GetEvents(core->interface, cell.component);
    (void)run_click_hook(
        core,
        Interface_FindMenuOptionNode(core->interface, pick),
        &(struct ScriptsEvent){ .op = op, .key_code = -1 });
    if( events & (1u << op) )
        send_operation(core, op, &cell);
}

static void
run_component_option(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int x,
    int y)
{
    int const component = row->pick.id;
    int32_t const node = Interface_FindNode(core->interface, component);
    int const op = row->action_index + 1;
    struct ScriptsEvent const event = {
        .op = op >= 1 ? op : 1, .mouse_x = x, .mouse_y = y, .key_code = -1
    };
    struct InterfaceCell cell;
    unsigned events;
    bool sends;
    bool has_run;

    if( node < 0 )
        return;
    cell = Interface_FindItemCell(core->interface, component);
    events = Interface_GetEvents(core->interface, component);
    /* A row of a choice is armed for the click alone, and named by its place. */
    sends = op >= 1 && op <= 10 &&
            ((events & (1u << op)) || (row->action == REVCONFIG_MINIMENU_IF_BUTTON && op == 1 &&
                                       (events & RS_MINIMENU_EVENT_CLICK) && cell.sub >= 0));
    has_run = run_click_hook(core, node, &event);
    if( sends )
        send_operation(core, op, &cell);
    if( has_run || sends || GameCore_PressButton2004(core, row, node) ||
        row->action != REVCONFIG_MINIMENU_RESUME_PAUSEBUTTON ||
        Interface_IsPausePending(core->interface) )
        return;
    SESSION_SEND(
        core->session,
        net_out_resume_pausebutton(
            net->rev, net->opcode_cipher, buf, sizeof(buf), cell.component, cell.sub));
    Interface_SetPausePending(core->interface, component);
}

void
GameCore_AddExamineText(
    struct GameCore* core,
    char const* words,
    char const* name)
{
    char line[TORIRS_DESC_MAX + 32];
    char escaped[TEXT_MARKUP_ESCAPED_SIZE(sizeof(line))];

    if( words[0] )
        snprintf(line, sizeof(line), "%s", words);
    else
        snprintf(line, sizeof(line), "It's a %s.", name[0] ? name : "mystery");
    TextMarkup_EscapeAll(line, escaped, sizeof(escaped));
    GameCore_AddChatLine(
        core,
        RS_CHAT_TYPE_GAME,
        NULL,
        NULL,
        Interface_HasGameframe(core->interface) ? escaped
                                                : line); /* only 2004 has no markup in it */
}

/* An item says it itself; of a loc and an npc the server does. */
static void
examine_item(
    struct GameCore* core,
    int obj,
    int count)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, obj);
    char const* const name = type->name[0] ? type->name : "item";
    char line[NAME_AND_COUNT];

    snprintf(line, sizeof(line), "%d x %s", count, name);
    GameCore_AddExamineText(core, count >= MANY ? line : type->desc, name);
}

void
GameCore_RunMenuOption(
    struct GameCore* core,
    struct UIMinimenuOption const* chosen,
    int x,
    int y)
{
    struct UIMinimenuOption row = *chosen;

    /* The bias that sorts a row to the bottom is no part of what it does. */
    row.action = UIMinimenu_ActionNormalize(row.action);
    if( row.action == REVCONFIG_MINIMENU_CANCEL ||
        !Interface_IsMenuOptionValid(core->interface, &core->tree_host, &row.pick) )
    {
        GameCore_ClearSelectedTarget(core);
        return;
    }
    if( GameCore_SendMenuOptionToPlugins(core, &row, x, y) )
        return;
    if( row.action == REVCONFIG_MINIMENU_TGT_BUTTON )
    {
        select_spell_to_cast(core, row.pick.id);
        return;
    }
    if( row.action == REVCONFIG_MINIMENU_OPHELDT_START )
    {
        select_item_to_use(core, &row.pick);
        return;
    }
    if( GameCore_RunNameOption(core, &row) || GameCore_RunChatFilterOption(core, &row) ||
        GameCore_RunManagePluginsRow(core, &row) )
        ;
    else if( row.action == RS_MINIMENU_ACTION_CLIENTOP )
        GameCore_RunScriptMenuOption(core, &row);
    else if( row.action == REVCONFIG_MINIMENU_OPHELD6 )
        examine_item(core, row.pick.tertiary_id, row.pick.quaternary_id);
    else if( row.action == REVCONFIG_MINIMENU_OPOBJ6 )
        examine_item(core, row.pick.secondary_id, 0);
    else if( row.pick.kind == UI_MINIMENU_PICK_INV_SLOT )
        run_item_option(core, &row);
    else if( row.pick.kind == UI_MINIMENU_PICK_UI )
        run_component_option(core, &row, x, y);
    else if( row.pick.kind != UI_MINIMENU_PICK_NONE )
        GameCore_RunWorldMenuOption(core, &row, x, y);
    GameCore_ClearSelectedTarget(core); /* whatever was chosen, what was armed has had its click */
}

bool
GameCore_RunDefaultOption(
    struct GameCore* core,
    int x,
    int y,
    bool in_world)
{
    struct UIMinimenu* const menu = &core->pointer.left_click;
    int row;

    build_menu(core, x, y, in_world, false, menu);
    GameCore_LetPluginsEditMenu(core, menu, false);
    if( Interface_HasGameframe(core->interface) &&
        Menu_ShouldOpenOnLeftClick(
            menu, PlayerData_GetSettings2004(core->player_data)->one_mouse_button) )
    {
        GameCore_OpenMenu(core, x, y);
        return true;
    }
    row = RS_Minimenu_DefaultOptionIndex(menu);
    if( row < 0 )
    {
        GameCore_ClearSelectedTarget(core);
        return false;
    }
    GameCore_RunMenuOption(core, &menu->options[row], x, y);
    return true;
}

/* ---- the one that is shown ---- */

/* NULL: it is not here yet. v3's builder has a guess for that. */
static struct ToriDraw_Font*
find_menu_font(
    struct GameCore* core,
    int font)
{
    union SceneData const* const data = Scene_GetAsset(core->scene, GameCore_LoadFont(core, font));

    return data ? data->font : NULL;
}

void
GameCore_OpenMenu(
    struct GameCore* core,
    int x,
    int y)
{
    struct UIMinimenu* const menu = &core->pointer.interaction.minimenu;

    build_menu(core, x, y, GameCore_IsPointerOverWorld(core, x, y), true, menu);
    GameCore_LetPluginsEditMenu(core, menu, false);
    Pointer_OpenMenu(
        &core->pointer,
        find_menu_font(core, menu->font_id),
        core->phone.has_touch,
        x,
        y,
        core->config.canvas_width,
        core->config.canvas_height);
    invalidate_menu(core);
}

void
GameCore_CloseStaleMenu(struct GameCore* core)
{
    if( Pointer_HasInvalidMenuRow(&core->pointer, core->interface, &core->tree_host) )
        GameCore_CloseMenu(core);
}

void
GameCore_RunShownMenuOption(
    struct GameCore* core,
    int row,
    int x,
    int y)
{
    /* Out of it before it runs: a script of it may open another menu. */
    struct UIMinimenuOption const chosen =
        Pointer_SelectMenuRow(&core->pointer, row, core->phone.has_touch);

    GameCore_CloseMenu(core);
    GameCore_RunMenuOption(core, &chosen, x, y);
}

void
GameCore_CloseMenu(struct GameCore* core)
{
    if( core->interface && Pointer_CloseMenu(&core->pointer) )
        invalidate_menu(core);
}
