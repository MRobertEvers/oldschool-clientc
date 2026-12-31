/*
 * PluginExec, of the interface. What a plugin reads there is pluginsnapshots/widget_snapshots.h's;
 * what it makes and changes is the interface's own affair (interface/widgets.h). Here a request
 * goes to the one or the other, with what other modules know: a sprite is one of Scene's ids, and
 * an option of a component runs like a click on it.
 */
#include "configs/configs.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/pointer_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "interface/component_roles.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "interface/widgets.h"
#include "mem/torirs_mem.h"
#include "playerdata/variables.h"
#include "plugins/plugins.h"
#include "pluginsnapshots/widget_snapshots.h"
#include "revision/revision.h"
#include "ui/uitree_minimenu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef enum ToriRS_ContractResult Result;
typedef struct PluginWidgetRequest Request;

_Static_assert(
    (int)TORIRS_WIDGET_RELATION_NATIVE == (int)UITREE_WIDGET_RELATION_NATIVE &&
        (int)TORIRS_WIDGET_RELATION_OVER == (int)UITREE_WIDGET_RELATION_OVER &&
        (int)TORIRS_WIDGET_RELATION_BEHIND == (int)UITREE_WIDGET_RELATION_BEHIND &&
        (int)TORIRS_WIDGET_RELATION_REPLACE == (int)UITREE_WIDGET_RELATION_REPLACE,
    "a plugin's relations are the tree's");
_Static_assert(
    TORIRS_WIDGET_OP_LABEL_MAX == UITREE_MENU_OPTION_LEN,
    "a plugin's label fits an option");

/* ---- what is read ---- */

/* The gameframe's varbits and varps by the revision's names. */
static struct GameframeState
read_gameframe_state(struct GameCore const* core)
{
    struct RevConfigRefs const* const refs = &core->revision->refs;
    int const cutscene = RevConfigRefs_Get(refs, "varbit", "varbit_cutscene_status");
    int const flashing_tab = RevConfigRefs_Get(refs, "varbit", "varb3756_sidebar_flash_tab");
    int const run_mode = RevConfigRefs_Get(refs, "varp", "varp173_run_mode");
    int const special = RevConfigRefs_Get(refs, "varp", "varp301_special_attack_armed");

    return (struct GameframeState){
        .in_cutscene = cutscene >= 0 && PlayerData_GetVarbit(core->player_data, cutscene),
        .flashing_tab =
            flashing_tab >= 0 ? PlayerData_GetVarbit(core->player_data, flashing_tab) - 1 : -1,
        .shows_minimap = MiniMap_IsMapVisible(&core->minimap),
        .shows_compass = MiniMap_IsCompassVisible(&core->minimap),
        .is_running = run_mode >= 0 && PlayerData_GetVarp(core->player_data, run_mode),
        .is_special_attack_armed = special >= 0 && PlayerData_GetVarp(core->player_data, special),
    };
}

static struct WidgetSource
make_widget_source(
    struct GameCore* core,
    enum PluginWidgetRequestKind kind)
{
    struct RS_CS2Host const* const host = core->cs2;
    struct WidgetSource source = {
        .interface = core->interface,
        .tree_host = &core->tree_host,
        .hovered_component = core->pointer.interaction.published_hover_com_id,
        .var_hooks = host->var_transmit_hooks,
        .var_hook_count = host->var_transmit_hook_count,
        .inventory_hooks = host->inv_transmit_hooks,
        .inventory_hook_count = host->inv_transmit_hook_count,
        .overlays = &host->tables->overlay,
        .ground_item_label_script = host->script_ground_items_overlay,
    };

    /* Looked up by name, and asked for by nothing else. */
    if( kind == PLUGIN_WIDGET_STATE )
        source.gameframe = read_gameframe_state(core);
    return source;
}

static Result
read_widget(
    struct GameCore const* core,
    struct WidgetSource const* source,
    int32_t node,
    Request* r)
{
    Result const result = PluginSnapshots_ReadWidget(source, node, r);

    if( result == TORIRS_CONTRACT_OK && r->kind == PLUGIN_WIDGET_DETAIL &&
        r->detail->sprite_id > 0 )
        r->detail->sprite_id = Scene_FindSpriteCacheId(core->scene, r->detail->sprite_id);
    return result;
}

/* ---- its options ---- */

/* A plugin that hides a part may still use it. */
static Result
run_widget_option(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    struct UIMinimenu* menu;
    Result result = TORIRS_CONTRACT_STALE_REFERENCE;
    int row;

    if( !Interface_IsWidgetUsable(core->interface, &core->tree_host, node) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    menu = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*menu)); /* too large for a stack */
    assert(menu);
    GameCore_BuildComponentMenu(core, node, menu);
    if( r->kind == PLUGIN_WIDGET_ACTIONS )
    {
        *r->count = (size_t)menu->option_count;
        for( size_t i = 0; i < *r->count && i < r->capacity; i++ )
        {
            r->actions[i].ref = (struct ToriRS_WidgetActionRef){
                r->ref, i + 1, RS_Minimenu_WidgetActionRevision(&menu->options[i])
            };
            snprintf(r->actions[i].label, sizeof(r->actions[i].label), "%s", menu->options[i].text);
        }
        result = *r->count > r->capacity ? TORIRS_CONTRACT_BUDGET_EXCEEDED : TORIRS_CONTRACT_OK;
    }
    else if(
        (row = RS_Minimenu_WidgetActionIndex(menu, r->action.operation, r->action.revision)) >= 0 )
    {
        menu->options[row].pick.allow_plugin_hidden = 1;
        GameCore_RunMenuOption(core, &menu->options[row], 0, 0);
        result = TORIRS_CONTRACT_OK;
    }
    ToriMem_Free(ToriMem_Plugins(), menu);
    return result;
}

static int
click_node(
    struct GameCore* core,
    int32_t node,
    int op)
{
    struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);
    struct UIMinimenuOption row = {
        .action =
            op >= 1 ? REVCONFIG_MINIMENU_IF_BUTTON : RS_Minimenu_IfButtonActionForType(is.button),
        .action_index = op >= 1          ? op - 1
                        : is.button != 0 ? -1
                                         : 0,
        .pick = { .kind = UI_MINIMENU_PICK_UI,
                 .id = is.component,
                 .has_node_identity = 1,
                 .node_index = node,
                 .node_incarnation = Interface_NodeRef(core->interface, node).incarnation,
                 .allow_plugin_hidden = 1 },
    };

    GameCore_RunMenuOption(core, &row, 0, 0);
    return 1;
}

static int
if_click(
    void* user,
    int component,
    int op)
{
    struct GameCore* const core = user;
    int32_t const node = Interface_FindNode(core->interface, component);

    return node >= 0 ? click_node(core, node, op) : 0;
}

/* ---- pictures, items and models on a node ---- */

void
GameCore_RemovePluginSprite(
    struct GameCore* core,
    int image)
{
    if( !core->interface )
        return;
    Interface_RemoveSpriteEverywhere(core->interface, image);
    GameCore_SetSpriteBorrowed(core, image, false);
}

/* v3's modes of the number on an icon, from the contract's. */
static int
to_number_mode(int quantity)
{
    return quantity < 0 ? -1 : quantity == 0 ? 2 : quantity == 1 ? 1 : 0;
}

static Result
to_contract_result(enum InterfaceWidgetResult answer)
{
    static Result const results[] = {
        [WIDGET_CHANGED] = TORIRS_CONTRACT_OK,
        [WIDGET_FAILED] = TORIRS_CONTRACT_FAILED,
        [WIDGET_NOT_FOUND] = TORIRS_CONTRACT_STALE_REFERENCE,
        [WIDGET_NOT_ALLOWED] = TORIRS_CONTRACT_NATIVE_BLOCKED,
        [WIDGET_BAD_ARGUMENT] = TORIRS_CONTRACT_INVALID_ARGUMENT,
        [WIDGET_TOO_MANY_OWNERS] = TORIRS_CONTRACT_BUDGET_EXCEEDED,
        [WIDGET_NOT_IN_WORLD_LAYER] = TORIRS_CONTRACT_UNSUPPORTED_LAYOUT,
    };

    return results[answer];
}

static Result
set_widget_sprite(
    struct GameCore* core,
    uint64_t owner,
    Request const* r,
    SceneId picture)
{
    bool const sized = r->kind == PLUGIN_WIDGET_SET_IMAGE;

    if( picture > 0 )
        GameCore_SetSpriteBorrowed(core, picture, true);
    return to_contract_result(Interface_ChangeWidget(
        core->interface,
        &(struct InterfaceWidgetChange){ .kind = r->kind == PLUGIN_WIDGET_SET_MASK ? WIDGET_SET_MASK
                                                 : sized ? WIDGET_SET_SIZED_SPRITE
                                                         : WIDGET_SET_SPRITE,
                                         .node = PluginSnapshots_GetNodeRef(r->ref),
                                         .owner = owner,
                                         .a = picture,
                                         .b = sized ? r->a : 0,
                                         .c = sized ? r->b : 0 }));
}

static Result
set_item(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request const* r)
{
    struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);
    int const obj = r->a < 0 ? -1 : r->a;
    int const count = r->a < 0 ? 0 : r->b;
    int const mode = to_number_mode(r->id);

    if( is.type != UIELEM_RS_GRAPHIC && (is.type != UIELEM_CC_OBJ || is.owner) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( is.owner )
    {
        GameCore_SetComponentObj(core, node, obj, count, mode < 0 ? 0 : mode);
        return TORIRS_CONTRACT_OK;
    }
    return to_contract_result(Interface_ChangeWidget(
        core->interface,
        &(struct InterfaceWidgetChange){
            .kind = WIDGET_SET_GAME_ITEM,
            .node = PluginSnapshots_GetNodeRef(r->ref),
            .owner = owner,
            .a = obj,
            .b = count,
            .c = GameCore_LockItemIcon(core, obj, count > 0 ? count : 1, SCENE_ICON_SHADOW),
            .d = mode }));
}

/* Of a model that this plugin has made. */
static Result
change_widget_model(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request const* r)
{
    struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);

    if( is.owner != owner || is.type != UIELEM_RS_MODEL )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( r->kind == PLUGIN_WIDGET_SET_MODEL_POSE )
        Interface_SetPose(
            core->interface,
            node,
            &(struct InterfacePose){ .pitch = r->a, .yaw = r->b, .roll = r->id, .zoom = r->op });
    else if( r->kind == PLUGIN_WIDGET_SET_MODEL_ANIM )
        GameCore_SetComponentAnim(core, node, r->a);
    else if( r->a == TORIRS_WIDGET_MODEL_NONE )
        Interface_SetModel(core->interface, node, -1);
    else if( r->a == TORIRS_WIDGET_MODEL_OBJ )
        GameCore_SetComponentObj(core, node, r->b, 1, 0);
    else
        GameCore_ShowModelOnComponent(
            core,
            node,
            r->a == TORIRS_WIDGET_MODEL_NPC     ? COMPONENT_MODEL_NPC_HEAD
            : r->a == TORIRS_WIDGET_MODEL_MODEL ? COMPONENT_MODEL_CACHE
                                                : COMPONENT_MODEL_PLAYER_HEAD,
            r->b);
    return TORIRS_CONTRACT_OK;
}

/* ---- the requests ---- */

/* A node that this plugin makes in another one. */
static Result
create_widget(
    struct GameCore* core,
    uint64_t owner,
    Request* r)
{
    enum InterfaceWidgetKind const kind = r->kind == PLUGIN_WIDGET_CREATE_TEXT    ? WIDGET_TEXT
                                          : r->kind == PLUGIN_WIDGET_CREATE_RECT  ? WIDGET_RECT
                                          : r->kind == PLUGIN_WIDGET_CREATE_MODEL ? WIDGET_MODEL
                                                                                  : WIDGET_IMAGE;
    int const font =
        kind == WIDGET_TEXT
            ? GameCore_LockComponentFont(core, Revision_FindFont(core->revision, "p11"))
            : -1;
    int32_t const made = Interface_CreateWidget(
        core->interface, PluginSnapshots_GetNodeRef(r->ref), owner, kind, r->name, font);

    return PluginSnapshots_WriteWidgetRef(core->interface, made, r) == TORIRS_CONTRACT_OK
               ? TORIRS_CONTRACT_OK
               : TORIRS_CONTRACT_FAILED;
}

/* Those that are the interface's alone. */
static enum InterfaceWidgetChangeKind const k_changes[] = {
    [PLUGIN_WIDGET_POSITION] = WIDGET_SET_POSITION,
    [PLUGIN_WIDGET_SIZE] = WIDGET_SET_SIZE,
    [PLUGIN_WIDGET_HIDDEN] = WIDGET_SET_HIDDEN,
    [PLUGIN_WIDGET_TEXT_OUTLINE] = WIDGET_SET_OUTLINE,
    [PLUGIN_WIDGET_PROJECTION_HEIGHT] = WIDGET_SET_EXTRA_HEIGHT,
    [PLUGIN_WIDGET_OPACITY] = WIDGET_SET_OPACITY,
    [PLUGIN_WIDGET_ANCHOR] = WIDGET_SET_ANCHOR,
    [PLUGIN_WIDGET_RESET] = WIDGET_RESET,
    [PLUGIN_WIDGET_SET_ON_OP] = WIDGET_SET_OPERATION,
    [PLUGIN_WIDGET_REMOVE] = WIDGET_REMOVE,
    [PLUGIN_WIDGET_CANVAS_POSITION] = WIDGET_SET_CANVAS_POSITION,
    [PLUGIN_WIDGET_MOVE_AFTER] = WIDGET_MOVE_AFTER,
    [PLUGIN_WIDGET_SET_TEXT] = WIDGET_SET_TEXT,
    [PLUGIN_WIDGET_TEXT_COLOR] = WIDGET_SET_TEXT_COLOUR,
    [PLUGIN_WIDGET_TEXT_ALIGN] = WIDGET_SET_TEXT_ALIGN,
    [PLUGIN_WIDGET_SET_RECT] = WIDGET_SET_RECT,
    [PLUGIN_WIDGET_NATIVE_HIDDEN] = WIDGET_SET_GAME_HIDDEN,
    [PLUGIN_WIDGET_SCROLL_SIZE] = WIDGET_SET_SCROLL_SIZE,
    [PLUGIN_WIDGET_NATIVE_TEXT] = WIDGET_SET_GAME_TEXT,
    [PLUGIN_WIDGET_NATIVE_TEXT_COLOR] = WIDGET_SET_GAME_TEXT_COLOUR,
};

static Result
change_widget(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request* r)
{
    size_t const kind = (size_t)r->kind;
    SceneId picture;

    if( kind < sizeof(k_changes) / sizeof(k_changes[0]) && k_changes[kind] != WIDGET_CHANGE_NONE )
        return to_contract_result(Interface_ChangeWidget(
            core->interface,
            &(struct InterfaceWidgetChange){ .kind = k_changes[kind],
                                             .node = PluginSnapshots_GetNodeRef(r->ref),
                                             .target = PluginSnapshots_GetNodeRef(r->target),
                                             .owner = owner,
                                             .a = r->kind == PLUGIN_WIDGET_SET_ON_OP ? r->op : r->a,
                                             .b = r->b,
                                             .text = r->name,
                                             .operation = r->registration }));
    switch( r->kind )
    {
    case PLUGIN_WIDGET_REVALIDATE:
        Interface_UpdateLayout(core->interface);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_INVOKE:
        return run_widget_option(core, node, r);
    case PLUGIN_WIDGET_SET_ITEM:
        return set_item(core, owner, node, r);
    case PLUGIN_WIDGET_SET_MODEL:
    case PLUGIN_WIDGET_SET_MODEL_POSE:
    case PLUGIN_WIDGET_SET_MODEL_ANIM:
        return change_widget_model(core, owner, node, r);
    case PLUGIN_WIDGET_SET_MASK:
        return set_widget_sprite(core, owner, r, r->id < 0 ? 0 : core->plugins->images[r->id]);
    case PLUGIN_WIDGET_SET_IMAGE:
        return set_widget_sprite(core, owner, r, core->plugins->images[r->id]);
    default:
        assert(r->kind == PLUGIN_WIDGET_SET_SPRITE);
        picture = GameCore_LoadSprite(core, r->a);
        return picture <= 0 ? TORIRS_CONTRACT_UNAVAILABLE
                            : set_widget_sprite(core, owner, r, picture);
    }
}

static Result
handle_widget_request(
    void* user,
    uint64_t owner,
    Request* r)
{
    struct GameCore* const core = user;
    struct WidgetSource source;
    struct InterfaceNode is;
    int32_t node;

    if( r->kind == PLUGIN_WIDGET_RESET_OWNER )
    {
        Interface_ResetPluginChanges(core->interface, owner);
        return TORIRS_CONTRACT_OK;
    }
    source = make_widget_source(core, r->kind);
    if( r->kind == PLUGIN_WIDGET_FIND_ALL )
        return PluginSnapshots_FindWidgets(&source, r);
    if( r->kind == PLUGIN_WIDGET_FIND )
        return PluginSnapshots_WriteWidgetRef(
            core->interface, Interface_FindRegion(core->interface, r->name), r);
    if( r->kind == PLUGIN_WIDGET_GET )
        return PluginSnapshots_WriteWidgetRef(
            core->interface, Interface_FindNode(core->interface, r->id), r);
    node = Interface_ResolveNode(core->interface, PluginSnapshots_GetNodeRef(r->ref));
    if( node < 0 )
        return TORIRS_CONTRACT_STALE_REFERENCE;
    if( r->kind == PLUGIN_WIDGET_ACTIONS )
        return run_widget_option(core, node, r);
    if( r->kind < PLUGIN_WIDGET_POSITION )
        return read_widget(core, &source, node, r);
    is = Interface_DescribeNode(core->interface, node);
    if( is.owner && is.owner != owner )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    switch( r->kind )
    {
    case PLUGIN_WIDGET_CREATE_TEXT:
    case PLUGIN_WIDGET_CREATE_IMAGE:
    case PLUGIN_WIDGET_CREATE_ITEM:
    case PLUGIN_WIDGET_CREATE_RECT:
    case PLUGIN_WIDGET_CREATE_MODEL:
        return create_widget(core, owner, r);
    default:
        return change_widget(core, owner, node, r);
    }
}

static int
component_rect(
    void* user,
    int component,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    struct GameCore* const core = user;
    int32_t const node = Interface_FindNode(core->interface, component);
    struct InterfaceBox drawn;

    if( node < 0 || !Interface_GetLastBox(core->interface, node, &drawn) )
        return 0;
    *out_x = drawn.x;
    *out_y = drawn.y;
    *out_w = drawn.width;
    *out_h = drawn.height;
    return 1;
}

/* Whoever watches a component is told when it comes, goes or changes. v3's host compares each that
 * is watched with what it was, for a plugin that is on has asked for that. */
void
GameCore_LayoutPlugins(struct GameCore* core)
{
    struct InterfaceTreeVersion age;

    if( !core->plugins || !core->interface || !PluginHost_Started(core->plugins->host) )
        return;
    age = Interface_GetTreeVersion(core->interface);
    PluginHost_WidgetsChanged(
        core->plugins->host, Interface_TopGroup(core->interface) >= 0 ? age.tree : 0, age.changes);
    PluginHost_WidgetStates(core->plugins->host);
}

void
PluginExec_Widgets(struct ToriRS_PluginEngine* t)
{
    t->widget_request = handle_widget_request;
    t->component_rect = component_rect;
    t->if_click = if_click;
}
