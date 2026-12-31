#include "pluginsnapshots/widget_snapshots.h"

#include "engine/uitree_scene_bridge.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_overlay.h"
#include "interface/component_roles.h"
#include "interface/hooks.h"
#include "interface/interface.h"
#include "interface/layers.h"
#include "interface/nodes.h"
#include "interface/widgets.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* What was asked for: v3 leaves it at that where it is written. */
typedef struct PluginWidgetRequest Request;
typedef enum ToriRS_ContractResult Result;

/* ---- references and lists ---- */

struct ToriRS_WidgetRef
PluginSnapshots_MakeWidgetRef(
    struct Interface const* ui,
    int32_t node)
{
    struct UITreeNodeRef const ref = Interface_NodeRef(ui, node);

    return ref.incarnation
               ? (struct ToriRS_WidgetRef){ { ref.tree_instance,
                                              (uint64_t)ref.index + 1,
                                              ref.incarnation } }
               : (struct ToriRS_WidgetRef){ 0 };
}

struct UITreeNodeRef
PluginSnapshots_GetNodeRef(struct ToriRS_WidgetRef ref)
{
    return ref.opaque[1] && ref.opaque[1] <= INT32_MAX
               ? (struct UITreeNodeRef){ .tree_instance = ref.opaque[0],
                                         .index = (int32_t)ref.opaque[1] - 1,
                                         .incarnation = ref.opaque[2] }
               : (struct UITreeNodeRef){ 0 };
}

Result
PluginSnapshots_WriteWidgetRef(
    struct Interface const* ui,
    int32_t node,
    Request* request)
{
    assert(request);
    *request->refs = PluginSnapshots_MakeWidgetRef(ui, node);
    return request->refs->opaque[2] ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_UNAVAILABLE;
}

static void
append_widget_ref(
    struct WidgetSource const* source,
    Request* request,
    int32_t node)
{
    if( *request->count < request->capacity )
        request->refs[*request->count] = PluginSnapshots_MakeWidgetRef(source->interface, node);
    ++*request->count;
}

static Result
get_list_result(Request const* request)
{
    return *request->count > request->capacity ? TORIRS_CONTRACT_BUDGET_EXCEEDED
                                               : TORIRS_CONTRACT_OK;
}

/* ---- finding ---- */

static Result
list_ground_item_labels(
    struct WidgetSource const* source,
    Request* request)
{
    struct Interface* const ui = source->interface;

    if( source->ground_item_label_script <= 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const overlay = RS_OverlayGet(source->overlays, i);
        bool const is_item_layer = overlay && overlay->anchor == RS_OVERLAY_ANCHOR_STATIC &&
                                   overlay->static_type == RS_OVERLAY_TYPE_COORD &&
                                   overlay->slot == 0;
        int32_t const layer = is_item_layer ? Interface_FindNode(ui, overlay->component_id) : -1;
        int32_t label = -1;

        while( layer >= 0 && (label = Interface_NextGroundItemLabel(ui, layer, label)) >= 0 )
            append_widget_ref(source, request, label);
    }
    return get_list_result(request);
}

Result
PluginSnapshots_FindWidgets(
    struct WidgetSource const* source,
    Request* request)
{
    int32_t members[UITREE_FRAME_SLOT_NODES_MAX];
    int32_t node;
    int count;

    assert(source);
    assert(request);
    *request->count = 0;
    if( strcmp(request->name, "ground_item_labels") == 0 )
        return list_ground_item_labels(source, request);
    count = Interface_ListRegionMembers(source->interface, request->name, members);
    for( int i = 0; i < count; i++ )
        append_widget_ref(source, request, members[i]);
    if( count )
        return get_list_result(request);
    node = Interface_FindRegion(source->interface, request->name);
    if( node < 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    append_widget_ref(source, request, node);
    return get_list_result(request);
}

static Result
list_children(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    struct InterfaceChild const* children;
    int const count = Interface_ListChildren(
        source->interface,
        node,
        request->kind == PLUGIN_WIDGET_CHILDREN           ? CHILDREN_ALL
        : request->kind == PLUGIN_WIDGET_DYNAMIC_CHILDREN ? CHILDREN_FROM_SCRIPTS
        : request->kind == PLUGIN_WIDGET_STATIC_CHILDREN  ? CHILDREN_FROM_CACHE
                                                          : CHILDREN_FROM_OPEN_INTERFACES,
        &children);

    for( int i = 0; i < count; i++ )
        append_widget_ref(source, request, children[i].node);
    return get_list_result(request);
}

/* ---- its state ---- */

/* Which tab of the sidebar it is, as a stone or as a page, and whether that one is open. */
static uint32_t
find_sidebar_facets(
    struct Interface* ui,
    int32_t node,
    int flashing_tab)
{
    uint32_t facets = 0;

    for( int tab = 0; tab < UITREE_FRAME_SLOT_NODES_MAX; tab++ )
    {
        char stone[UITREE_ROLE_NAME_MAX];
        int32_t const page = Interface_FindRegionMember(ui, UITREE_FRAME_SLOT_SIDEBAR, tab);

        snprintf(stone, sizeof(stone), "sidetab_%d", tab);
        if( page < 0 || (page != node && Interface_FindRegion(ui, stone) != node) )
            continue;
        facets |= Interface_HasChildren(ui, page) ? TORIRS_WIDGET_FACET_GIVEN : 0;
        facets |= !Interface_IsHidden(ui, page) ? TORIRS_WIDGET_FACET_SELECTED : 0;
        facets |= tab == flashing_tab ? TORIRS_WIDGET_FACET_FLASHING : 0;
    }
    return facets;
}

/* How the game uses this component of the gameframe now. */
static uint32_t
find_facets(
    struct WidgetSource const* source,
    int32_t node)
{
    struct Interface* const ui = source->interface;
    struct GameframeState const* const now = &source->gameframe;
    int const type = Interface_DescribeNode(ui, node).type;
    uint32_t facets = find_sidebar_facets(ui, node, now->flashing_tab);

    if( now->in_cutscene )
        facets |= TORIRS_WIDGET_FACET_HIDDEN_BY_CUTSCENE;
    if( type == UIELEM_BUILTIN_MINIMAP || type == UIELEM_BUILTIN_COMPASS )
    {
        bool const is_drawn =
            type == UIELEM_BUILTIN_MINIMAP ? now->shows_minimap : now->shows_compass;

        facets |= is_drawn ? TORIRS_WIDGET_FACET_DRAWN : 0;
        facets |= now->shows_compass ? TORIRS_WIDGET_FACET_ORIENTED : 0;
        facets |= now->shows_minimap ? TORIRS_WIDGET_FACET_WALKABLE : 0;
    }
    if( (now->is_running && Interface_FindRegion(ui, "orb_run") == node) ||
        (now->is_special_attack_armed && Interface_FindRegion(ui, "orb_spec") == node) )
        facets |= TORIRS_WIDGET_FACET_ACTIVE;
    return facets;
}

static struct ToriRS_WidgetBounds
make_bounds(struct InterfaceBox box)
{
    return (struct ToriRS_WidgetBounds){ box.x, box.y, box.width, box.height };
}

static void
fill_state(
    struct WidgetSource const* source,
    int32_t node,
    struct ToriRS_WidgetState* out)
{
    struct InterfaceWidgetState now;

    Interface_ReadWidgetState(
        source->interface, source->tree_host, source->hovered_component, node, &now);
    out->bounds = make_bounds(now.drawn);
    out->local = make_bounds(now.in_parent);
    out->presented = now.is_visible;
    out->own_hidden = now.is_hidden;
    out->native_hidden = now.is_hidden_by_game;
    out->input_present = now.is_usable;
    out->graphic_token = (uint32_t)now.sprite << 8 ^ ((uint32_t)now.frame & 0xff);
    out->paints_own_art = now.has_sprite;
    out->text_hash = now.text_hash;
    out->facets = find_facets(source, node);
    out->incarnation = now.incarnation;
}

/* ---- its details, with RuneLite's numbers ---- */

/* `model`: v3's name of the model that is shown, whose range says what it is of. */
static struct ToriRS_WidgetModel
describe_model(
    int obj,
    int model)
{
    if( obj >= 0 )
        return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_OBJ, obj };
    if( model < 0 || model >= UITREE_SCENE_LOC_MODEL_BASE )
        return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_NONE, -1 };
    if( model >= UITREE_SCENE_OBJ_MODEL_BASE )
        return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_OBJ,
                                            model - UITREE_SCENE_OBJ_MODEL_BASE };
    if( model >= UITREE_SCENE_NPC_HEAD_BASE )
        return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_NPC,
                                            model - UITREE_SCENE_NPC_HEAD_BASE };
    if( model >= UITREE_SCENE_PLAYER_MODEL_ID )
        return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_PLAYER, -1 };
    return (struct ToriRS_WidgetModel){ TORIRS_WIDGET_MODEL_MODEL, model };
}

static int
get_runelite_type(int node_type)
{
    switch( node_type )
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

static int
get_runelite_model_type(int model_kind)
{
    static int const types[] = { [TORIRS_WIDGET_MODEL_NONE] = 0,
                                 [TORIRS_WIDGET_MODEL_NPC] = 2,
                                 [TORIRS_WIDGET_MODEL_OBJ] = 4,
                                 [TORIRS_WIDGET_MODEL_MODEL] = 1,
                                 [TORIRS_WIDGET_MODEL_PLAYER] = 3 };

    return types[model_kind];
}

/* A component that a script made has the id of the one that it is in. */
static int
get_runelite_id(struct InterfaceNode const* node)
{
    return node->child >= 0 ? node->parent : node->component;
}

static int
find_parent_id(
    struct Interface* ui,
    int32_t node)
{
    int32_t const parent = Interface_FindParent(ui, node);
    struct InterfaceNode described;

    if( parent < 0 )
        return -1;
    described = Interface_DescribeNode(ui, parent);
    return get_runelite_id(&described);
}

static void
fill_detail(
    struct WidgetSource const* source,
    int32_t node,
    struct ToriRS_WidgetDetail* out)
{
    struct Interface* const ui = source->interface;
    struct InterfaceNode const described = Interface_DescribeNode(ui, node);
    bool const has_item = described.obj >= 0;
    struct InterfaceWidgetDetail detail;
    struct ToriRS_WidgetModel model;
    struct InterfaceBox drawn;
    struct InterfaceBox in_parent;

    Interface_ReadWidgetDetail(ui, node, &detail);
    model = describe_model(described.obj, detail.model);
    *out = (struct ToriRS_WidgetDetail){
        .struct_size = out->struct_size,
        .id = get_runelite_id(&described),
        .index = described.child,
        .type = get_runelite_type(described.type),
        .content_type = described.client_code,
        .item_id = has_item ? described.obj : -1,
        .item_quantity = has_item ? detail.obj_count : 0,
        .sprite_id = !has_item && detail.sprite > 0 && described.type != UIELEM_BUILTIN_COMPASS
                         ? detail.sprite
                         : -1,
        .model_id = model.id,
        .model_type = get_runelite_model_type(model.kind),
        .animation_id = detail.animation,
        .font_id = detail.font >= 0 ? detail.font : -1,
        .text_color = detail.colour,
        .hidden =
            !Interface_IsWidgetVisible(ui, source->tree_host, source->hovered_component, node),
        .self_hidden = Interface_IsHidden(ui, node),
        .original_x = detail.x,
        .original_y = detail.y,
        .original_width = detail.width,
        .original_height = detail.height,
        .scroll_x = detail.scroll_x,
        .scroll_y = detail.scroll_y,
        .scroll_width = detail.scroll_width,
        .scroll_height = detail.scroll_height,
        .opacity = detail.transparency,
        .parent_id = find_parent_id(ui, node),
    };
    snprintf(out->text, sizeof(out->text), "%s", detail.text);
    snprintf(out->name, sizeof(out->name), "%s", detail.option);
    for( int i = 0; i < TORIRS_WIDGET_DETAIL_ACTIONS && i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        snprintf(out->actions[i], sizeof(out->actions[i]), "%s", detail.operations[i]);
        out->action_count = detail.operations[i][0] ? i + 1 : out->action_count;
    }
    /* Last: the layout that this may start can free the strings above. */
    Interface_GetBoxes(ui, node, &drawn, &in_parent);
    out->x = drawn.x;
    out->y = drawn.y;
    out->width = drawn.width;
    out->height = drawn.height;
    out->relative_x = in_parent.x;
    out->relative_y = in_parent.y;
}

/* ---- the script that listens on it, and its arguments ---- */

enum
{
    HOOK_UNKNOWN = -2,
    HOOK_NOT_KEPT = -1 /* the client has run it, and forgets it */
};

/* By RuneLite's name. */
static int
find_hook_kind(char const* name)
{
    static struct
    {
        char const* name;
        int kind;
    } const hooks[] = {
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
        { "onLoad",         HOOK_NOT_KEPT                },
    };

    for( size_t i = 0; i < sizeof(hooks) / sizeof(hooks[0]); i++ )
        if( strcmp(hooks[i].name, name) == 0 )
            return hooks[i].kind;
    return HOOK_UNKNOWN;
}

/* NULL: no script of that component listens. */
static struct RS_CS2TransmitHook const*
find_transmit_hook(
    struct RS_CS2TransmitHook const* hooks,
    int count,
    int component)
{
    for( int i = 0; i < count; i++ )
        if( hooks[i].component_id == component && hooks[i].script_id > 0 )
            return &hooks[i];
    return NULL;
}

static void
append_listener_argument(
    Request* request,
    struct ToriRS_WidgetListenerArg const* argument)
{
    if( *request->count < request->capacity )
        request->listener_args[*request->count] = *argument;
    ++*request->count;
}

/* The script first, then its arguments. Bit i of `string_mask`: argument i is a string. */
static Result
list_listener(
    Request* request,
    int script,
    int const* ints,
    int count,
    uint64_t string_mask,
    char const* const* strings,
    int string_count)
{
    int next_string = 0;

    append_listener_argument(request, &(struct ToriRS_WidgetListenerArg){ .int_value = script });
    for( int i = 0; i < count; i++ )
    {
        struct ToriRS_WidgetListenerArg argument = { .is_string =
                                                         i < 64 && (string_mask >> i & 1) };

        if( !argument.is_string )
            argument.int_value = ints[i];
        else if( next_string < string_count )
            snprintf(
                argument.string_value, sizeof(argument.string_value), "%s", strings[next_string]);
        next_string += argument.is_string;
        append_listener_argument(request, &argument);
    }
    return get_list_result(request);
}

static Result
list_transmit_listener(
    Request* request,
    struct RS_CS2TransmitHook const* hook)
{
    char const* strings[CS2VM_SETON_STR_ARG_MAX];

    for( int i = 0; i < hook->str_arg_count; i++ )
        strings[i] = hook->str_args[i];
    return list_listener(
        request,
        hook->script_id,
        hook->int_args,
        hook->int_arg_count,
        hook->str_arg_mask,
        strings,
        hook->str_arg_count);
}

static Result
read_listener(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    struct InterfaceNode const described = Interface_DescribeNode(source->interface, node);
    int const kind = find_hook_kind(request->name);
    struct RS_CS2TransmitHook const* transmit = NULL;
    struct InterfaceHook hook;

    if( kind == HOOK_UNKNOWN )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( kind == HOOK_NOT_KEPT || described.owner )
        return TORIRS_CONTRACT_UNAVAILABLE;
    if( kind == UITREE_HOOK_ON_INV_TRANSMIT )
        transmit = find_transmit_hook(
            source->inventory_hooks, source->inventory_hook_count, described.component);
    else if( kind == UITREE_HOOK_ON_VAR_TRANSMIT )
        transmit =
            find_transmit_hook(source->var_hooks, source->var_hook_count, described.component);
    if( transmit )
        return list_transmit_listener(request, transmit);
    if( !Interface_FindHook(source->interface, node, (enum UITreeHookKind)kind, &hook) )
        return TORIRS_CONTRACT_UNAVAILABLE;
    return list_listener(
        request, hook.script, hook.ints, hook.count, hook.strings, hook.texts, hook.text_count);
}

/* ---- the requests ---- */

static Result
read_bounds(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    struct InterfaceBox drawn;
    struct InterfaceBox in_parent;

    Interface_GetBoxes(source->interface, node, &drawn, &in_parent);
    *request->bounds = make_bounds(request->kind == PLUGIN_WIDGET_BOUNDS ? drawn : in_parent);
    return TORIRS_CONTRACT_OK;
}

static Result
read_model(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    struct InterfaceWidgetDetail detail;

    Interface_ReadWidgetDetail(source->interface, node, &detail);
    *request->model =
        describe_model(Interface_DescribeNode(source->interface, node).obj, detail.model);
    if( request->model->kind == TORIRS_WIDGET_MODEL_PLAYER )
        request->model->kind = TORIRS_WIDGET_MODEL_NONE;
    return TORIRS_CONTRACT_OK;
}

static Result
read_text(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    struct InterfaceWidgetDetail detail;

    if( Interface_DescribeNode(source->interface, node).type != UIELEM_RS_TEXT )
        return TORIRS_CONTRACT_UNAVAILABLE;
    Interface_ReadWidgetDetail(source->interface, node, &detail);
    *request->count = strlen(detail.text) + 1;
    if( request->capacity )
        snprintf(request->text, request->capacity, "%s", detail.text);
    return get_list_result(request);
}

Result
PluginSnapshots_ReadWidget(
    struct WidgetSource const* source,
    int32_t node,
    Request* request)
{
    assert(source);
    assert(request);
    assert(node >= 0);
    switch( request->kind )
    {
    case PLUGIN_WIDGET_PARENT:
        return PluginSnapshots_WriteWidgetRef(
            source->interface, Interface_FindParent(source->interface, node), request);
    case PLUGIN_WIDGET_CHILDREN:
    case PLUGIN_WIDGET_DYNAMIC_CHILDREN:
    case PLUGIN_WIDGET_STATIC_CHILDREN:
    case PLUGIN_WIDGET_NESTED_CHILDREN:
        return list_children(source, node, request);
    case PLUGIN_WIDGET_BOUNDS:
    case PLUGIN_WIDGET_LOCAL_BOUNDS:
        return read_bounds(source, node, request);
    case PLUGIN_WIDGET_VISIBLE:
        *request->flag = Interface_IsWidgetVisible(
            source->interface, source->tree_host, source->hovered_component, node);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_STATE:
        fill_state(source, node, request->state);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_DETAIL:
        fill_detail(source, node, request->detail);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_MODEL:
        return read_model(source, node, request);
    case PLUGIN_WIDGET_LISTENER:
        return read_listener(source, node, request);
    case PLUGIN_WIDGET_TEXT:
        return read_text(source, node, request);
    default:
        return TORIRS_CONTRACT_UNAVAILABLE;
    }
}
