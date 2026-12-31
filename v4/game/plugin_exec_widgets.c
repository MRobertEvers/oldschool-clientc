/*
 * PluginExec, of the interface. What a plugin makes and changes there is the interface's own affair
 * (interface/widgets.h): here a plugin's reference becomes a node, its request a change in the
 * interface's words, and what it wants shown one of Scene's ids; and what is asked of a node is
 * told in RuneLite's words, with what other modules know of it.
 */
#include "configs/configs.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/plugin_changes.h"
#include "game/pointer_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_overlay.h"
#include "game/rs_minimenu_build.h"
#include "interface/component_roles.h"
#include "interface/component_values.h"
#include "interface/hooks.h"
#include "interface/interface.h"
#include "interface/layers.h"
#include "interface/nodes.h"
#include "interface/widgets.h"
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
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

/* ---- references ---- */

struct ToriRS_WidgetRef
GameCore_MakeWidgetRef(
    struct GameCore* core,
    int32_t node)
{
    struct UITreeNodeRef const ref = Interface_NodeRef(core->interface, node);

    return ref.incarnation
               ? (struct ToriRS_WidgetRef){ { ref.tree_instance,
                                              (uint64_t)ref.index + 1,
                                              ref.incarnation } }
               : (struct ToriRS_WidgetRef){ 0 };
}

/* What is no node becomes one that has gone. */
static struct UITreeNodeRef
node_ref(struct ToriRS_WidgetRef ref)
{
    return ref.opaque[1] && ref.opaque[1] <= INT32_MAX
               ? (struct UITreeNodeRef){ .tree_instance = ref.opaque[0],
                                         .index = (int32_t)ref.opaque[1] - 1,
                                         .incarnation = ref.opaque[2] }
               : (struct UITreeNodeRef){ 0 };
}

/* A list that a plugin gets: as many as it has room for, and how many there are. */
static void
add_node_result(
    struct GameCore* core,
    Request* r,
    int32_t node)
{
    if( *r->count < r->capacity )
        r->refs[*r->count] = GameCore_MakeWidgetRef(core, node);
    ++*r->count;
}

static Result
get_list_result(Request const* r)
{
    return *r->count > r->capacity ? TORIRS_CONTRACT_BUDGET_EXCEEDED : TORIRS_CONTRACT_OK;
}

static Result
return_node(
    struct GameCore* core,
    Request* r,
    int32_t node)
{
    *r->refs = GameCore_MakeWidgetRef(core, node);
    return r->refs->opaque[2] ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_UNAVAILABLE;
}

static struct ToriRS_WidgetBounds
to_widget_bounds(struct InterfaceBox box)
{
    return (struct ToriRS_WidgetBounds){ box.x, box.y, box.width, box.height };
}

/* ---- finding ---- */

/* The labels of what lies on the ground: the scripts make them in layers of their own. */
static Result
list_ground_item_labels(
    struct GameCore* core,
    Request* r)
{
    struct RS_CS2Host* const host = core->cs2;

    if( host->script_ground_items_overlay <= 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        int32_t const layer = over && over->anchor == RS_OVERLAY_ANCHOR_STATIC &&
                                      over->static_type == RS_OVERLAY_TYPE_COORD && over->slot == 0
                                  ? Interface_FindNode(core->interface, over->component_id)
                                  : -1;
        int32_t label = -1;

        while( layer >= 0 &&
               (label = Interface_NextGroundItemLabel(core->interface, layer, label)) >= 0 )
            add_node_result(core, r, label);
    }
    return get_list_result(r);
}

/* A part of the frame that has members: each in the place of its number. */
static Result
list_region_members(
    struct GameCore* core,
    Request* r)
{
    int32_t members[UITREE_FRAME_SLOT_NODES_MAX];
    int32_t node;
    int count;

    *r->count = 0;
    if( strcmp(r->name, "ground_item_labels") == 0 )
        return list_ground_item_labels(core, r);
    count = Interface_ListRegionMembers(core->interface, r->name, members);
    for( int i = 0; i < count; i++ )
        add_node_result(core, r, members[i]);
    if( count )
        return get_list_result(r);
    node = Interface_FindRegion(core->interface, r->name);
    if( node < 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    add_node_result(core, r, node);
    return get_list_result(r);
}

static Result
list_children(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    struct InterfaceChild const* found;
    int const count = Interface_ListChildren(
        core->interface,
        node,
        r->kind == PLUGIN_WIDGET_CHILDREN           ? CHILDREN_ALL
        : r->kind == PLUGIN_WIDGET_DYNAMIC_CHILDREN ? CHILDREN_FROM_SCRIPTS
        : r->kind == PLUGIN_WIDGET_STATIC_CHILDREN  ? CHILDREN_FROM_CACHE
                                                    : CHILDREN_FROM_OPEN_INTERFACES,
        &found);

    for( int i = 0; i < count; i++ )
        add_node_result(core, r, found[i].node);
    return get_list_result(r);
}

/* ---- what a node is ---- */

/* How the game uses a part of the frame just now. */
static uint32_t
get_region_facets(
    struct GameCore* core,
    int32_t node)
{
    struct RevConfigRefs const* const refs = &core->revision->refs;
    int const cutscene = RevConfigRefs_Get(refs, "varbit", "varbit_cutscene_status");
    int const flashing = RevConfigRefs_Get(refs, "varbit", "varb3756_sidebar_flash_tab");
    int const running = RevConfigRefs_Get(refs, "varp", "varp173_run_mode");
    int const special = RevConfigRefs_Get(refs, "varp", "varp301_special_attack_armed");
    int const type = Interface_DescribeNode(core->interface, node).type;
    uint32_t out = 0;

    if( cutscene >= 0 && VarPManager_GetVarbit(&core->varps, cutscene) )
        out |= TORIRS_WIDGET_FACET_HIDDEN_BY_CUTSCENE;
    for( int tab = 0; tab < UITREE_FRAME_SLOT_NODES_MAX; tab++ )
    {
        char name[UITREE_ROLE_NAME_MAX];
        int32_t const page =
            Interface_FindRegionMember(core->interface, UITREE_FRAME_SLOT_SIDEBAR, tab);

        snprintf(name, sizeof(name), "sidetab_%d", tab);
        if( page < 0 || (page != node && Interface_FindRegion(core->interface, name) != node) )
            continue;
        out |= Interface_HasChildren(core->interface, page) ? TORIRS_WIDGET_FACET_GIVEN : 0;
        out |= !Interface_IsHidden(core->interface, page) ? TORIRS_WIDGET_FACET_SELECTED : 0;
        if( flashing >= 0 && VarPManager_GetVarbit(&core->varps, flashing) == tab + 1 )
            out |= TORIRS_WIDGET_FACET_FLASHING;
    }
    if( type == UIELEM_BUILTIN_MINIMAP || type == UIELEM_BUILTIN_COMPASS )
    {
        out |= (type == UIELEM_BUILTIN_MINIMAP ? MiniMap_IsMapVisible(&core->minimap)
                                               : MiniMap_IsCompassVisible(&core->minimap))
                   ? TORIRS_WIDGET_FACET_DRAWN
                   : 0;
        out |= MiniMap_IsCompassVisible(&core->minimap) ? TORIRS_WIDGET_FACET_ORIENTED : 0;
        out |= MiniMap_IsMapVisible(&core->minimap) ? TORIRS_WIDGET_FACET_WALKABLE : 0;
    }
    if( running >= 0 && VarPManager_GetVarp(&core->varps, running) &&
        Interface_FindRegion(core->interface, "orb_run") == node )
        out |= TORIRS_WIDGET_FACET_ACTIVE;
    if( special >= 0 && VarPManager_GetVarp(&core->varps, special) &&
        Interface_FindRegion(core->interface, "orb_spec") == node )
        out |= TORIRS_WIDGET_FACET_ACTIVE;
    return out;
}

static void
fill_widget_state(
    struct GameCore* core,
    int32_t node,
    struct ToriRS_WidgetState* out)
{
    struct InterfaceWidgetState now;

    Interface_ReadWidgetState(
        core->interface,
        &core->tree_host,
        core->pointer.interaction.published_hover_com_id,
        node,
        &now);
    out->bounds = to_widget_bounds(now.drawn);
    out->local = to_widget_bounds(now.in_parent);
    out->presented = now.is_visible;
    out->own_hidden = now.is_hidden;
    out->native_hidden = now.is_hidden_by_game;
    out->input_present = now.is_usable;
    out->graphic_token = (uint32_t)now.sprite << 8 ^ ((uint32_t)now.frame & 0xff);
    out->paints_own_art = now.has_sprite;
    out->text_hash = now.text_hash;
    out->facets = get_region_facets(core, node);
    out->incarnation = now.incarnation;
}

/* A model is known by the number that v3's names are made of. */
static void
decode_model_name(
    int obj,
    int name,
    int* kind,
    int* id)
{
    *kind = TORIRS_WIDGET_MODEL_NONE;
    *id = -1;
    if( obj >= 0 )
    {
        *kind = TORIRS_WIDGET_MODEL_OBJ;
        *id = obj;
    }
    else if( name >= UITREE_SCENE_LOC_MODEL_BASE )
        return;
    else if( name >= UITREE_SCENE_OBJ_MODEL_BASE )
    {
        *kind = TORIRS_WIDGET_MODEL_OBJ;
        *id = name - UITREE_SCENE_OBJ_MODEL_BASE;
    }
    else if( name >= UITREE_SCENE_NPC_HEAD_BASE )
    {
        *kind = TORIRS_WIDGET_MODEL_NPC;
        *id = name - UITREE_SCENE_NPC_HEAD_BASE;
    }
    else if( name >= UITREE_SCENE_PLAYER_MODEL_ID )
        *kind = TORIRS_WIDGET_MODEL_PLAYER;
    else if( name >= 0 )
    {
        *kind = TORIRS_WIDGET_MODEL_MODEL;
        *id = name;
    }
}

static int
to_runelite_widget_type(int type)
{
    switch( type )
    {
    case UIELEM_RS_LAYER:
        return 0;
    case UIELEM_RS_INV:
        return 2;
    case UIELEM_RS_RECT:
        return 3;
    case UIELEM_RS_TEXT:
        return 4;
    case UIELEM_RS_GRAPHIC:
    case UIELEM_CC_OBJ:
        return 5;
    case UIELEM_RS_MODEL:
        return 6;
    case UIELEM_RS_INV_TEXT:
        return 7;
    case UIELEM_RS_LINE:
        return 9;
    default:
        return -1;
    }
}

/* One that a script made goes by the component that it is in. */
static int
to_runelite_widget_id(struct InterfaceNode const* node)
{
    return node->child >= 0 ? node->parent : node->component;
}

static void
fill_widget_detail(
    struct GameCore* core,
    int32_t node,
    struct ToriRS_WidgetDetail* d)
{
    struct Interface* const ui = core->interface;
    struct InterfaceNode const is = Interface_DescribeNode(ui, node);
    int32_t const in = Interface_FindParent(ui, node);
    struct InterfaceNode const above = in >= 0
                                           ? Interface_DescribeNode(ui, in)
                                           : (struct InterfaceNode){ .component = -1, .child = -1 };
    /* RuneLite's numbers of a model's kind. */
    static int const model_types[] = { [TORIRS_WIDGET_MODEL_NONE] = 0,
                                       [TORIRS_WIDGET_MODEL_NPC] = 2,
                                       [TORIRS_WIDGET_MODEL_OBJ] = 4,
                                       [TORIRS_WIDGET_MODEL_MODEL] = 1,
                                       [TORIRS_WIDGET_MODEL_PLAYER] = 3 };
    struct InterfaceWidgetDetail has;
    struct InterfaceBox drawn;
    struct InterfaceBox in_parent;
    int kind;

    Interface_ReadWidgetDetail(ui, node, &has);
    *d = (struct ToriRS_WidgetDetail){
        .struct_size = d->struct_size,
        .id = to_runelite_widget_id(&is),
        .index = is.child,
        .type = to_runelite_widget_type(is.type),
        .content_type = is.client_code,
        .item_id = is.obj >= 0 ? is.obj : -1,
        .item_quantity = is.obj >= 0 ? has.obj_count : 0,
        .sprite_id = is.obj < 0 && has.sprite > 0 && is.type != UIELEM_BUILTIN_COMPASS
                         ? Scene_FindSpriteCacheId(core->scene, has.sprite)
                         : -1,
        .model_id = -1,
        .animation_id = has.animation,
        .font_id = has.font >= 0 ? has.font : -1,
        .text_color = has.colour,
        .hidden = !Interface_IsWidgetVisible(
            ui, &core->tree_host, core->pointer.interaction.published_hover_com_id, node),
        .self_hidden = Interface_IsHidden(ui, node),
        .original_x = has.x,
        .original_y = has.y,
        .original_width = has.width,
        .original_height = has.height,
        .scroll_x = has.scroll_x,
        .scroll_y = has.scroll_y,
        .scroll_width = has.scroll_width,
        .scroll_height = has.scroll_height,
        .opacity = has.transparency,
        .parent_id = to_runelite_widget_id(&above),
    };
    decode_model_name(is.obj, has.model, &kind, &d->model_id);
    d->model_type = model_types[kind];
    snprintf(d->text, sizeof(d->text), "%s", has.text);
    snprintf(d->name, sizeof(d->name), "%s", has.option);
    for( int i = 0; i < TORIRS_WIDGET_DETAIL_ACTIONS && i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        snprintf(d->actions[i], sizeof(d->actions[i]), "%s", has.operations[i]);
        d->action_count = has.operations[i][0] ? i + 1 : d->action_count;
    }
    /* Last: a layout may move the words. */
    Interface_GetBoxes(ui, node, &drawn, &in_parent);
    d->x = drawn.x;
    d->y = drawn.y;
    d->width = drawn.width;
    d->height = drawn.height;
    d->relative_x = in_parent.x;
    d->relative_y = in_parent.y;
}

/* ---- a script that listens on it, and its arguments ---- */

static void
add_listener_argument(
    Request* r,
    struct ToriRS_WidgetListenerArg const* arg)
{
    if( *r->count < r->capacity )
        r->listener_args[*r->count] = *arg;
    ++*r->count;
}

static Result
fill_listener(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    static struct
    {
        char const* name;
        int hook;
    } const table[] = {
        { "onClick",        UITREE_HOOK_ON_CLICK         },
        { "onHold",         UITREE_HOOK_ON_HOLD          },
        { "onMouseOver",    UITREE_HOOK_ON_MOUSE_OVER    },
        { "onMouseLeave",   UITREE_HOOK_ON_MOUSE_LEAVE   },
        { "onMouseRepeat",  UITREE_HOOK_ON_MOUSE_REPEAT  },
        { "onRelease",      UITREE_HOOK_ON_RELEASE       },
        { "onTargetEnter",  UITREE_HOOK_ON_TARGET_ENTER  },
        { "onTargetLeave",  UITREE_HOOK_ON_TARGET_LEAVE  },
        { "onDrag",         UITREE_HOOK_ON_DRAG          },
        { "onDragComplete", UITREE_HOOK_ON_DRAG_COMPLETE },
        { "onScrollWheel",  UITREE_HOOK_ON_SCROLL_WHEEL  },
        { "onKey",          UITREE_HOOK_ON_KEY           },
        { "onOp",           UITREE_HOOK_ON_OP            },
        { "onTimer",        UITREE_HOOK_ON_TIMER         },
        { "onVarTransmit",  UITREE_HOOK_ON_VAR_TRANSMIT  },
        { "onInvTransmit",  UITREE_HOOK_ON_INV_TRANSMIT  },
        { "onDialogAbort",  UITREE_HOOK_ON_DIALOG_ABORT  },
        { "onLoad",         -1                           },
    };
    struct RS_CS2Host const* const host = core->cs2;
    struct InterfaceNode const is = Interface_DescribeNode(core->interface, node);
    struct RS_CS2TransmitHook const* sent = NULL;
    struct InterfaceHook hook;
    bool found;
    int kind = -2;
    int count;
    int strings = 0;

    for( size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++ )
        if( strcmp(table[i].name, r->name) == 0 )
            kind = table[i].hook;
    if( kind == -2 )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( kind < 0 || is.owner )
        return TORIRS_CONTRACT_UNAVAILABLE;
    /* Those of varps and inventories are in the scripts' own tables. */
    for( int i = 0; kind == UITREE_HOOK_ON_INV_TRANSMIT && i < host->inv_transmit_hook_count; i++ )
        if( host->inv_transmit_hooks[i].component_id == is.component &&
            host->inv_transmit_hooks[i].script_id > 0 && !sent )
            sent = &host->inv_transmit_hooks[i];
    for( int i = 0; kind == UITREE_HOOK_ON_VAR_TRANSMIT && i < host->var_transmit_hook_count; i++ )
        if( host->var_transmit_hooks[i].component_id == is.component &&
            host->var_transmit_hooks[i].script_id > 0 && !sent )
            sent = &host->var_transmit_hooks[i];
    found = Interface_FindHook(core->interface, node, (enum UITreeHookKind)kind, &hook);
    if( !sent && !found )
        return TORIRS_CONTRACT_UNAVAILABLE;
    count = sent ? sent->int_arg_count : hook.count;
    add_listener_argument(
        r, &(struct ToriRS_WidgetListenerArg){ .int_value = sent ? sent->script_id : hook.script });
    for( int i = 0; i < count; i++ )
    {
        uint64_t const mask = sent ? sent->str_arg_mask : hook.strings;
        struct ToriRS_WidgetListenerArg arg = { .is_string = i < 64 && (mask >> i & 1) };

        if( !arg.is_string )
            arg.int_value = sent ? sent->int_args[i] : hook.ints[i];
        else if( strings < (sent ? sent->str_arg_count : hook.text_count) )
            snprintf(
                arg.string_value,
                sizeof(arg.string_value),
                "%s",
                sent ? sent->str_args[strings] : hook.texts[strings]);
        strings += arg.is_string;
        add_listener_argument(r, &arg);
    }
    return get_list_result(r);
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
        result = get_list_result(r);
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
                                         .node = node_ref(r->ref),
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
            .node = node_ref(r->ref),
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

static Result
read_node(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    struct InterfaceWidgetDetail has;
    struct InterfaceBox drawn;
    struct InterfaceBox in_parent;
    int kind;

    switch( r->kind )
    {
    case PLUGIN_WIDGET_PARENT:
        return return_node(core, r, Interface_FindParent(core->interface, node));
    case PLUGIN_WIDGET_CHILDREN:
    case PLUGIN_WIDGET_DYNAMIC_CHILDREN:
    case PLUGIN_WIDGET_STATIC_CHILDREN:
    case PLUGIN_WIDGET_NESTED_CHILDREN:
        return list_children(core, node, r);
    case PLUGIN_WIDGET_BOUNDS:
    case PLUGIN_WIDGET_LOCAL_BOUNDS:
        Interface_GetBoxes(core->interface, node, &drawn, &in_parent);
        *r->bounds = to_widget_bounds(r->kind == PLUGIN_WIDGET_BOUNDS ? drawn : in_parent);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_VISIBLE:
        *r->flag = Interface_IsWidgetVisible(
            core->interface,
            &core->tree_host,
            core->pointer.interaction.published_hover_com_id,
            node);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_STATE:
        fill_widget_state(core, node, r->state);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_DETAIL:
        fill_widget_detail(core, node, r->detail);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_MODEL:
        Interface_ReadWidgetDetail(core->interface, node, &has);
        decode_model_name(
            Interface_DescribeNode(core->interface, node).obj, has.model, &kind, &r->model->id);
        r->model->kind = kind == TORIRS_WIDGET_MODEL_PLAYER ? TORIRS_WIDGET_MODEL_NONE : kind;
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_LISTENER:
        return fill_listener(core, node, r);
    case PLUGIN_WIDGET_TEXT:
        if( Interface_DescribeNode(core->interface, node).type != UIELEM_RS_TEXT )
            return TORIRS_CONTRACT_UNAVAILABLE;
        Interface_ReadWidgetDetail(core->interface, node, &has);
        *r->count = strlen(has.text) + 1;
        if( r->capacity )
            snprintf(r->text, r->capacity, "%s", has.text);
        return get_list_result(r);
    case PLUGIN_WIDGET_ACTIONS:
        return run_widget_option(core, node, r);
    default:
        return TORIRS_CONTRACT_UNAVAILABLE;
    }
}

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
    int32_t const made =
        Interface_CreateWidget(core->interface, node_ref(r->ref), owner, kind, r->name, font);

    return return_node(core, r, made) == TORIRS_CONTRACT_OK ? TORIRS_CONTRACT_OK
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
                                             .node = node_ref(r->ref),
                                             .target = node_ref(r->target),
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
    struct InterfaceNode is;
    int32_t node;

    if( r->kind == PLUGIN_WIDGET_RESET_OWNER )
    {
        Interface_ResetPluginChanges(core->interface, owner);
        return TORIRS_CONTRACT_OK;
    }
    if( r->kind == PLUGIN_WIDGET_FIND_ALL )
        return list_region_members(core, r);
    if( r->kind == PLUGIN_WIDGET_FIND )
        return return_node(core, r, Interface_FindRegion(core->interface, r->name));
    if( r->kind == PLUGIN_WIDGET_GET )
        return return_node(core, r, Interface_FindNode(core->interface, r->id));
    node = Interface_ResolveNode(core->interface, node_ref(r->ref));
    if( node < 0 )
        return TORIRS_CONTRACT_STALE_REFERENCE;
    if( r->kind < PLUGIN_WIDGET_POSITION )
        return read_node(core, node, r);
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
