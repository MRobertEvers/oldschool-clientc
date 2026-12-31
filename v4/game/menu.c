/*
 * The menu (player_input.h). A left click runs the default row of the menu that a right click would
 * show: so there is one builder, v3's RS_Minimenu_Build, and one way to run a row.
 */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/frame_changes.h"
#include "game/interface_changes.h"
#include "game/old_buttons.h"
#include "game/old_names.h"
#include "game/rs_chat.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "interface/cells.h"
#include "interface/frame.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/values.h"
#include "net/net_out.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "toridraw.h"
#include "toridraw_font.h"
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
menu_changed(struct GameCore* core)
{
    UITree_HostInputsChanged(
        &core->tree_asks,
        UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER) |
            UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_INVENTORY));
}

/* ---- what is armed ---- */

static void
run_target_hook(
    struct GameCore* core,
    enum UITreeHookKind kind)
{
    int32_t const node = Interface_FindNode(core->interface, core->armed.target.component_id);
    struct RS_CS2Call call;

    if( node >= 0 && GameCore_FindHook(core, node, kind, &call) )
        GameCore_RunScript(core, &call);
}

void
GameCore_ClearTarget(struct GameCore* core)
{
    struct UITargetSelect* const armed = &core->armed;

    if( !UITargetSelect_Armed(armed) )
        return;
    UITargetSelect_ClearObj(armed);
    menu_changed(core);
    if( !armed->target.active )
        return;
    run_target_hook(core, UITREE_HOOK_ON_TARGET_LEAVE);
    UITargetSelect_ClearTarget(armed);
}

static void
arm_item(
    struct GameCore* core,
    struct UIMinimenuPick const* pick)
{
    char const* const name = Configs_Obj(core->configs, pick->tertiary_id)->name;

    GameCore_ClearTarget(core);
    UITargetSelect_ArmObj(
        &core->armed, pick->tertiary_id, pick->secondary_id, pick->id, name[0] ? name : "item");
    menu_changed(core);
}

static void
arm_spell(
    struct GameCore* core,
    int component)
{
    struct UITargetSelect* const armed = &core->armed;
    struct InterfaceTarget spell;

    GameCore_ClearTarget(core);
    if( !Interface_FindTarget(core->interface, component, &spell) )
        return;
    UITargetSelect_ArmTarget(armed, component);
    UITargetSelect_SetTargetMask(armed, spell.kinds);
    if( spell.is_old )
        UITargetSelect_SetTargetOpClassic(armed, spell.verb, spell.name);
    else
        UITargetSelect_SetTargetOpIf3(armed, spell.verb, spell.name);
    menu_changed(core);
    if( spell.is_old && spell.kinds == TORIRS_TARGET_MASK_HELD_CLASSIC )
        GameCore_SelectTab(core, INVENTORY_TAB); /* what it can be cast on is there */
    run_target_hook(core, UITREE_HOOK_ON_TARGET_ENTER);
}

/* ---- the rows ---- */

static int
events_for(
    void* core,
    int component,
    int sub)
{
    return Interface_FindEvents(((struct GameCore*)core)->interface, component, sub);
}

static struct World*
world_of_view(
    void* core,
    int view)
{
    return ((struct GameCore*)core)->world->views.views[view].world;
}

/* At the helm a click says where the boat goes. With one of the crew there he may walk on his
 * deck, and does so with a click on it. */
static void
note_helm(
    struct GameCore* core,
    int x,
    int y,
    struct RS_MinimenuBuildCtx* ctx)
{
    bool const is_held = Helm_IsHeld(&core->helm, &core->varps);

    ctx->sailing_navigating = Helm_CanSteer(&core->helm, &core->varps, &core->world->boats);
    for( int i = 0; !is_held && i < core->picked.set.count; i++ )
        if( core->picked.set.items[i].type == WORLD_PICK_TERRAIN &&
            core->picked.set.items[i].view_id == Wevs_AboardView(&core->world->boats) )
            ctx->sailing_navigating = false;
    ctx->sailing_heading_valid =
        ctx->sailing_navigating && GameCore_HeadingAt(core, x, y, &ctx->sailing_heading);
}

/* For v3's builder. */
static struct RS_MinimenuSelection
selection_of(struct GameCore* core)
{
    struct UITargetSelect const* const armed = &core->armed;
    struct RS_MinimenuSelection s = { .mode = RS_MINIMENU_SELECT_NONE,
                                      .hide_npc_ops = core->hidden_ops.npc,
                                      .hide_loc_ops = core->hidden_ops.loc,
                                      .hide_obj_ops = core->hidden_ops.obj };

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
        &s,
        RS_InteractionMode_Tile(&core->interaction_modes, WORLDVIEW_ROOT),
        RS_InteractionMode_Entity(&core->interaction_modes, WORLDVIEW_ROOT),
        Wevs_AboardView(&core->world->boats) == WORLDVIEW_ROOT);
    return s;
}

static void
build(
    struct GameCore* core,
    int x,
    int y,
    bool in_world,
    bool opening,
    struct UIMinimenu* out)
{
    struct RS_PlayerOps const* const ops = &core->player_ops;
    struct RS_MinimenuBuildCtx ctx = {
        .tree = Interface_Tree(core->interface),
        .ui_host = &core->tree_asks,
        .provider = Configs_Provider(core->configs),
        .invs = &core->invs,
        .selection = selection_of(core),
        .events_for_component = events_for,
        .events_user = core,
        .player_ops = (char const(*)[40])ops->text,
        .player_ops_primary = ops->primary,
        .player_attack_option = ops->player_attack_option,
        .npc_attack_option = ops->npc_attack_option,
        .attack_option_model = core->rules.features.attack_option_model,
        .world = core->world->root,
        .world_pickset = in_world ? &core->picked.set : NULL,
        .click_in_world = in_world,
        .wevs = &core->world->boats,
        .view_world_fn = world_of_view,
        .view_world_user = core,
        .plugin_io_down = true, /* there are no plugins: no row that opens their window */
    };
    int const font = out->font_id;

    note_helm(core, x, y, &ctx);
    UIMinimenu_Reset(out);
    out->font_id = font;
    GameCore_BeginPickedLocs(core);
    core->world->root->local_pid = GameWorld_LocalPid(core->world); /* v3 looks for him there */
    RS_Minimenu_Build(&ctx, x, y, out);
    GameCore_EndPickedLocs(core);
    for( int i = 0; i < out->option_count; i++ ) /* a loc by its EntityId again */
        for( int j = 0; j < core->picked.set.count; j++ )
            if( out->options[i].pick.kind == UI_MINIMENU_PICK_SCENERY &&
                core->picked.set.items[j].type == WORLD_PICK_SCENERY &&
                out->options[i].pick.view_id == core->picked.set.items[j].view_id &&
                out->options[i].pick.id == core->picked.set.items[j].element_id )
            {
                out->options[i].pick.id = core->picked.locs[j];
                break;
            }
    GameCore_AddChatRows(core, x, y, out);
    GameCore_FilterMenu(core, out, opening);
    Interface_StampMenuRows(core->interface, out);
}

void
GameCore_BuildComponentMenu(
    struct GameCore* core,
    int32_t node,
    struct UIMinimenu* menu)
{
    struct RS_MinimenuBuildCtx const ctx = {
        .tree = Interface_Tree(core->interface),
        .ui_host = &core->tree_asks,
        .provider = Configs_Provider(core->configs),
        .invs = &core->invs,
        .events_for_component = events_for,
        .events_user = core,
    };

    UIMinimenu_Reset(menu);
    RS_Minimenu_AddWidgetRows(&ctx, node, menu);
    UIMinimenu_SortPriorityActions(menu);
    Interface_StampMenuRows(core->interface, menu);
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
    return core->picture.world && !GameCore_IsWorldCovered(core) &&
           Interface_IsWorldUncovered(core->interface, &core->tree_asks, &core->picture.view, x, y);
}

/* Where the boat would go with a click. */
static void
point_arrow(
    struct GameCore* core,
    struct UIMinimenu const* menu)
{
    struct UIMinimenuPick const* const pick =
        menu && menu->option_count > 0 ? &menu->options[menu->option_count - 1].pick : NULL;
    int const heading = pick && pick->kind == UI_MINIMENU_PICK_HEADING ? pick->id : -1;

    core->seen_changed |= Helm_PointAt(&core->helm, heading);
}

/* v3 writes it in the corner of the world. */
static void
write_hover_text(
    struct GameCore* core,
    struct UIMinimenu const* menu)
{
    enum
    {
        INSET_X = 4,
        INSET_Y = 2
    };
    struct UIHoverText* const hover = &core->hover_text;
    struct UITreeEmitClip const* const world = &core->picture.view.clip;
    struct UIHoverText const was = *hover;

    hover->visible = false;
    hover->text[0] = '\0';
    if( menu )
        UIHoverText_Compose(menu, hover);
    hover->x = world->x + INSET_X;
    hover->y = world->y + INSET_Y;
    hover->w = world->w - INSET_X;
    if( was.visible != hover->visible || strcmp(was.text, hover->text) != 0 )
        UITree_HostInputsChanged(
            &core->tree_asks, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

void
GameCore_BuildHoverText(
    struct GameCore* core,
    int x,
    int y,
    bool points)
{
    struct UIMinimenu* const menu = &core->left_click;

    bool const over_world = points && GameCore_IsPointerOverWorld(core, x, y);

    if( points )
    {
        build(core, x, y, over_world, false, menu);
        GameCore_PluginsBuildMenu(core, menu, true);
    }
    if( Interface_HasFrame(core->interface) )
        write_hover_text(core, points ? menu : NULL);
    point_arrow(core, points ? menu : NULL);
    GameCore_TellScriptsHoveredTile(core, over_world);
    GameCore_TellScriptsMenuEntry(core, points ? menu : NULL);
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
    int component = -1;
    struct UITreeRuntimeScriptHook const hook =
        UITree_ResolveClickHook(Interface_Tree(core->interface), leaf, &component);
    int32_t const node = Interface_FindNode(core->interface, component);
    struct RS_CS2Call call;

    if( hook.script_id <= 0 || node < 0 )
        return false;
    if( !GameCore_FindHook(core, node, UITREE_HOOK_ON_OP, &call) &&
        !GameCore_FindHook(core, node, UITREE_HOOK_ON_CLICK, &call) )
        return false;
    GameCore_RunEvent(core, &call, event);
    return true;
}

static void
send_operation(
    struct GameCore* core,
    int op,
    struct InterfaceCell const* on)
{
    GameCore_SendOperation(
        core,
        &(struct ScriptsPicked){
            .op = op, .target = on->component, .sub = on->sub, .obj = on->obj });
}

static void
send_use(
    struct GameCore* core,
    struct InterfaceCell const* on)
{
    struct UITargetSelect const* const armed = &core->armed;

    if( armed->obj.active )
        SESSION_SEND(
            core->session,
            net_out_opheldu(
                net->rev,
                net->random_out,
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
                net->random_out,
                buf,
                sizeof(buf),
                on->obj,
                on->sub,
                on->component,
                Interface_FindItemCell(core->interface, armed->target.component_id).component));
}

static void
run_item_row(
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
        send_use(core, &cell); /* no hook: the cell's first operation is another one */
        return;
    }
    if( GameCore_RunOldItemRow(core, row) || row->action != REVCONFIG_MINIMENU_IF_BUTTON ||
        op < 1 || op > 10 )
        return;
    events = (unsigned)Interface_FindEvents(core->interface, cell.component, cell.sub);
    if( !events )
        events = Interface_Events(core->interface, cell.component);
    if( events & (1u << op) )
        send_operation(core, op, &cell);
    (void)run_click_hook(
        core,
        Interface_MenuRowNode(core->interface, pick),
        &(struct ScriptsEvent){ .op = op, .key_code = -1 });
}

static void
run_component_row(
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
    bool sent;

    if( node < 0 )
        return;
    cell = Interface_FindItemCell(core->interface, component);
    events = Interface_Events(core->interface, component);
    /* A row of a choice is armed for the click alone, and named by its place. */
    sent = op >= 1 && op <= 10 &&
           ((events & (1u << op)) || (row->action == REVCONFIG_MINIMENU_IF_BUTTON && op == 1 &&
                                      (events & RS_MINIMENU_EVENT_CLICK) && cell.sub >= 0));
    if( sent )
        send_operation(core, op, &cell);
    if( run_click_hook(core, node, &event) || sent || GameCore_PressOldButton(core, row, node) ||
        row->action != REVCONFIG_MINIMENU_RESUME_PAUSEBUTTON ||
        Interface_IsWaiting(core->interface) )
        return;
    SESSION_SEND(
        core->session,
        net_out_resume_pausebutton(
            net->rev, net->random_out, buf, sizeof(buf), cell.component, cell.sub));
    Interface_SetWaiting(core->interface, component);
}

void
GameCore_SayExamined(
    struct GameCore* core,
    char const* words,
    char const* name)
{
    char line[TORIRS_DESC_MAX + 32];

    if( words[0] )
        snprintf(line, sizeof(line), "%s", words);
    else
        snprintf(line, sizeof(line), "It's a %s.", name[0] ? name : "mystery");
    RS_Chat_AddMessage(&core->chat, RS_CHAT_TYPE_GAME, NULL, NULL, line, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
    GameCore_TellChatBox(core);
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
    GameCore_SayExamined(core, count >= MANY ? line : type->desc, name);
}

void
GameCore_RunMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* chosen,
    int x,
    int y)
{
    struct UIMinimenuOption row = *chosen;

    /* The bias that sorts a row to the bottom is no part of what it does. */
    row.action = UIMinimenu_ActionNormalize(row.action);
    if( row.action == REVCONFIG_MINIMENU_CANCEL ||
        !Interface_IsMenuRowValid(core->interface, &core->tree_asks, &row.pick) )
    {
        GameCore_ClearTarget(core);
        return;
    }
    if( GameCore_GivePluginsMenuRow(core, &row, x, y) )
        return;
    if( row.action == REVCONFIG_MINIMENU_TGT_BUTTON )
    {
        arm_spell(core, row.pick.id);
        return;
    }
    if( row.action == REVCONFIG_MINIMENU_OPHELDT_START )
    {
        arm_item(core, &row.pick);
        return;
    }
    if( GameCore_RunNameRow(core, &row) || GameCore_RunChatButtonRow(core, &row) )
        ;
    else if( row.action == RS_MINIMENU_ACTION_CLIENTOP )
        GameCore_RunScriptMenuRow(core, &row);
    else if( row.action == REVCONFIG_MINIMENU_OPHELD6 )
        examine_item(core, row.pick.tertiary_id, row.pick.quaternary_id);
    else if( row.action == REVCONFIG_MINIMENU_OPOBJ6 )
        examine_item(core, row.pick.secondary_id, 0);
    else if( row.pick.kind == UI_MINIMENU_PICK_INV_SLOT )
        run_item_row(core, &row);
    else if( row.pick.kind == UI_MINIMENU_PICK_UI )
        run_component_row(core, &row, x, y);
    else if( row.pick.kind != UI_MINIMENU_PICK_NONE )
        GameCore_RunWorldMenuRow(core, &row, x, y);
    GameCore_ClearTarget(core); /* whatever was chosen, what was armed has had its click */
}

/* In 2004 a click opens the menu if a friend would be added, and wherever there is a choice for him
 * who has a mouse with one button. */
static bool
opens_instead(
    struct GameCore const* core,
    struct UIMinimenu const* menu)
{
    return Interface_HasFrame(core->interface) && menu->option_count > 2 &&
           (core->client_varps.one_button ||
            menu->options[menu->option_count - 1].action == REVCONFIG_MINIMENU_FRIENDLIST_ADD);
}

bool
GameCore_RunDefaultRow(
    struct GameCore* core,
    int x,
    int y,
    bool in_world)
{
    struct UIMinimenu* const menu = &core->left_click;
    int row;

    build(core, x, y, in_world, false, menu);
    GameCore_PluginsBuildMenu(core, menu, false);
    if( opens_instead(core, menu) )
    {
        GameCore_OpenMenu(core, x, y);
        return true;
    }
    row = RS_Minimenu_DefaultOptionIndex(menu);
    if( row < 0 )
    {
        GameCore_ClearTarget(core);
        return false;
    }
    GameCore_RunMenuRow(core, &menu->options[row], x, y);
    return true;
}

/* ---- the one that is shown ---- */

/* NULL: it is not here yet. v3's builder has a guess for that. */
static struct ToriDraw_Font*
font_of(
    struct GameCore* core,
    int font)
{
    union SceneData const* const data = Scene_Get(core->scene, GameCore_LoadFont(core, font));

    return data ? data->font : NULL;
}

static int
width_of(
    void* core,
    int font,
    char const* text)
{
    struct ToriDraw_Font* const f = font_of(core, font);

    return f ? ToriDraw2D_MeasureString(f, text) : 0;
}

void
GameCore_OpenMenu(
    struct GameCore* core,
    int x,
    int y)
{
    struct UIMinimenu* const menu = &core->pointer.minimenu;
    struct ToriDraw_Font* const font = font_of(core, menu->font_id);
    struct UIMinimenuLayout layout;
    int width = 0;

    build(core, x, y, GameCore_IsPointerOverWorld(core, x, y), true, menu);
    GameCore_PluginsBuildMenu(core, menu, false);
    if( UIMinimenu_PrepareShowStyled(
            menu,
            font ? ToriDraw_FontLineBoxHeight(font) : 0,
            core->phone.fingers ? UI_MINIMENU_STYLE_TOUCH : UI_MINIMENU_STYLE_DESKTOP,
            width_of,
            core,
            &layout,
            &width) )
        UIMinimenu_ShowAt(
            menu, layout, width, x, y, core->config.canvas_width, core->config.canvas_height);
    menu_changed(core);
}

void
GameCore_CloseStaleMenu(struct GameCore* core)
{
    struct UIMinimenu const* const menu = &core->pointer.minimenu;

    for( int i = 0; menu->visible && i < menu->option_count; i++ )
        if( !Interface_IsMenuRowValid(core->interface, &core->tree_asks, &menu->options[i].pick) )
            GameCore_CloseMenu(core);
}

void
GameCore_RunShownMenuRow(
    struct GameCore* core,
    int row,
    int x,
    int y)
{
    struct UIMinimenu* const menu = &core->pointer.minimenu;
    struct UIMinimenuOption chosen;

    assert(row >= 0);
    assert(row < menu->option_count);
    chosen = menu->options[row]; /* a script of it may open another menu */
    if( core->phone.fingers )    /* which has no hover: he sees which one he took */
        UIMinimenu_AfterimageShow(menu, row);
    GameCore_CloseMenu(core);
    GameCore_RunMenuRow(core, &chosen, x, y);
}

void
GameCore_CloseMenu(struct GameCore* core)
{
    if( !core->interface || !core->pointer.minimenu.visible )
        return;
    UIMinimenu_Hide(&core->pointer.minimenu);
    menu_changed(core);
}
