/*
 * PluginExec, of the interface. v3's tree keeps for each plugin what it has changed of a node and
 * the nodes that it has made (UITree_Widget...), and takes all of it back when the plugin ends;
 * here a plugin's reference becomes a node, and what it wants shown becomes one of Scene's ids.
 */
#include "configs/configs.h"
#include "engine/uitree_scene_bridge.h"
#include "game/core.h"
#include "game/input_part.h"
#include "game/interface_changes.h"
#include "game/plugin_part.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_overlay.h"
#include "game/rs_minimenu_build.h"
#include "interface/cells.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
#include "revision/revision.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_layout.h"
#include "ui/uitree_minimenu.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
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

static struct UITree*
tree_of(struct GameCore* core)
{
    return Interface_Tree(core->interface);
}

/* ---- references ---- */

static struct ToriRS_WidgetRef
ref_of(
    struct UITree const* tree,
    int32_t node)
{
    struct UITreeNodeRef const ref = UITree_RefAt(tree, node);

    return ref.incarnation
               ? (struct ToriRS_WidgetRef){ { ref.tree_instance,
                                              (uint64_t)ref.index + 1,
                                              ref.incarnation } }
               : (struct ToriRS_WidgetRef){ 0 };
}

struct ToriRS_WidgetRef
GameCore_PluginWidget(
    struct GameCore* core,
    int32_t node)
{
    return ref_of(tree_of(core), node);
}

static struct UITreeNodeRef
node_ref(struct ToriRS_WidgetRef ref)
{
    return (struct UITreeNodeRef){ .tree_instance = ref.opaque[0],
                                   .index = (int32_t)ref.opaque[1] - 1,
                                   .incarnation = ref.opaque[2] };
}

/* Less than 0: the node is gone. */
static int32_t
node_of(
    struct UITree const* tree,
    struct ToriRS_WidgetRef ref)
{
    return ref.opaque[1] && ref.opaque[1] <= INT32_MAX ? UITree_ResolveRef(tree, node_ref(ref))
                                                       : -1;
}

/* A list that a plugin gets: as many as it has room for, and how many there are. */
static void
list_node(
    struct UITree const* tree,
    Request* r,
    int32_t node)
{
    if( *r->count < r->capacity )
        r->refs[*r->count] = ref_of(tree, node);
    ++*r->count;
}

static Result
listed(Request const* r)
{
    return *r->count > r->capacity ? TORIRS_CONTRACT_BUDGET_EXCEEDED : TORIRS_CONTRACT_OK;
}

static Result
one(
    struct UITree const* tree,
    Request* r,
    int32_t node)
{
    *r->refs = ref_of(tree, node);
    return r->refs->opaque[2] ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_UNAVAILABLE;
}

static Result
done(bool good)
{
    return good ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_FAILED;
}

static Result
fits(bool good)
{
    return good ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_BUDGET_EXCEEDED;
}

/* ---- finding ---- */

/* The labels of what lies on the ground: the scripts make them in layers of their own. */
static Result
find_labels(
    struct GameCore* core,
    Request* r)
{
    struct UITree const* const tree = tree_of(core);
    struct RS_CS2Host* const host = core->cs2;

    if( host->script_ground_items_overlay <= 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    for( int i = 0; i < RS_OVERLAY_MAX; i++ )
    {
        struct RS_Overlay const* const over = RS_OverlayGet(&host->tables->overlay, i);
        int32_t const layer = over && over->anchor == RS_OVERLAY_ANCHOR_STATIC &&
                                      over->static_type == RS_OVERLAY_TYPE_COORD && over->slot == 0
                                  ? UITree_FindByComponentId(tree, over->component_id)
                                  : -1;

        for( int32_t in = layer >= 0 ? UITree_CompFirstChild(tree, layer) : -1; in >= 0;
             in = UITree_CompNextSibling(tree, in) )
            if( !UITree_CompFreed(tree, in) && UITree_CompType(tree, in) == UIELEM_RS_TEXT &&
                UITree_CompWidthMode(tree, in) == 1 && UITree_CompWidth(tree, in) == 108 )
                list_node(tree, r, in);
    }
    return listed(r);
}

/* A part of the frame that has members: each in the place of its number. */
static Result
find_all(
    struct GameCore* core,
    Request* r)
{
    struct UITree const* const tree = tree_of(core);
    int const slot = UITree_RoleSlotFromName(r->name);
    int32_t node;

    *r->count = 0;
    if( strcmp(r->name, "ground_item_labels") == 0 )
        return find_labels(core, r);
    for( int i = 0; slot >= 0 && i < UITREE_FRAME_SLOT_NODES_MAX; i++ )
    {
        node = GameCore_InterfacePartMember(core, slot, i);
        if( (size_t)i < r->capacity )
            r->refs[i] = node < 0 ? (struct ToriRS_WidgetRef){ 0 } : ref_of(tree, node);
        if( node >= 0 )
            *r->count = (size_t)i + 1;
    }
    if( *r->count )
        return listed(r);
    node = GameCore_InterfacePart(core, r->name);
    if( node < 0 )
        return TORIRS_CONTRACT_UNAVAILABLE;
    list_node(tree, r, node);
    return listed(r);
}

/* ---- the children, as RuneLite tells them apart ---- */

static bool
is_child_of_kind(
    struct UITree const* tree,
    int32_t parent,
    int32_t child,
    enum PluginWidgetRequestKind kind)
{
    bool nested;

    if( UITree_CompFreed(tree, child) )
        return false;
    if( kind == PLUGIN_WIDGET_CHILDREN )
        return true;
    if( UITree_CompPluginOwner(tree, child) )
        return false;
    if( UITree_CompDynamic(tree, child) )
        return kind == PLUGIN_WIDGET_DYNAMIC_CHILDREN;
    nested =
        UITree_CompComponentId(tree, child) >= 0 && UITree_CompComponentId(tree, parent) >= 0 &&
        UITree_CompComponentId(tree, child) >> 16 != UITree_CompComponentId(tree, parent) >> 16;
    return kind == (nested ? PLUGIN_WIDGET_NESTED_CHILDREN : PLUGIN_WIDGET_STATIC_CHILDREN);
}

struct ByIndex
{
    int index;
    int32_t node;
};

static int
by_index(
    void const* a,
    void const* b)
{
    return ((struct ByIndex const*)a)->index - ((struct ByIndex const*)b)->index;
}

/* Those that scripts made come by their number, not as they lie. */
static Result
children(
    struct UITree const* tree,
    int32_t node,
    Request* r)
{
    struct ByIndex* found = NULL;
    int count = 0;
    int cap = 0;

    for( int32_t in = UITree_CompFirstChild(tree, node); in >= 0;
         in = UITree_CompNextSibling(tree, in) )
    {
        if( !is_child_of_kind(tree, node, in, r->kind) )
            continue;
        if( count == cap )
        {
            cap = cap ? cap * 2 : 64;
            found = ToriMem_Realloc(ToriMem_Plugins(), found, (size_t)cap * sizeof(*found));
            assert(found);
        }
        found[count] = (struct ByIndex){ r->kind == PLUGIN_WIDGET_DYNAMIC_CHILDREN
                                             ? UITree_CompDynamicChildIndex(tree, in)
                                             : count,
                                         in };
        count++;
    }
    if( count > 0 )
        qsort(found, (size_t)count, sizeof(*found), by_index);
    for( int i = 0; i < count; i++ )
        list_node(tree, r, found[i].node);
    ToriMem_Free(ToriMem_Plugins(), found);
    return listed(r);
}

/* ---- what a node is ---- */

static void
bounds_in_parent(
    struct UITree const* tree,
    int32_t node,
    struct ToriRS_WidgetBounds* out)
{
    int32_t const in = UITree_CompParent(tree, node);

    *out = (struct ToriRS_WidgetBounds){
        UITree_CompAbsX(tree, node) - (in >= 0 ? UITree_CompAbsX(tree, in) : 0),
        UITree_CompAbsY(tree, node) - (in >= 0 ? UITree_CompAbsY(tree, in) : 0),
        UITree_CompAbsW(tree, node),
        UITree_CompAbsH(tree, node)
    };
}

static bool
is_seen(
    struct GameCore* core,
    int32_t node)
{
    struct UITree* const tree = tree_of(core);

    return !UITree_NodeOrAncestorDisplayHidden(tree, node) &&
           UITree_NodeNativeVisible(
               tree, &core->tree_asks, node, core->pointer.published_hover_com_id);
}

/* What the picture on it is: Scene's id, and its frame. */
static SceneId
picture_of(
    struct UITree const* tree,
    int32_t node,
    int* frame)
{
    int const type = UITree_CompType(tree, node);

    *frame = 0;
    if( type == UIELEM_RS_GRAPHIC )
    {
        *frame = UITree_CompRsGraphic(tree, node)->atlas_index;
        return UITree_CompRsGraphic(tree, node)->scene_id;
    }
    if( type == UIELEM_BUILTIN_SPRITE || type == UIELEM_BUILTIN_COMPASS )
    {
        *frame = UITree_CompSprite(tree, node)->atlas_index;
        return UITree_CompSprite(tree, node)->scene_id;
    }
    return 0;
}

/* How the game uses a part of the frame just now. */
static uint32_t
facets(
    struct GameCore* core,
    int32_t node)
{
    struct UITree const* const tree = tree_of(core);
    struct RevConfigRefs const* const refs = &core->revision->refs;
    int const cutscene = RevConfigRefs_Get(refs, "varbit", "varbit_cutscene_status");
    int const flashing = RevConfigRefs_Get(refs, "varbit", "varb3756_sidebar_flash_tab");
    int const running = RevConfigRefs_Get(refs, "varp", "varp173_run_mode");
    int const special = RevConfigRefs_Get(refs, "varp", "varp301_special_attack_armed");
    int const type = UITree_CompType(tree, node);
    uint32_t out = 0;

    if( cutscene >= 0 && VarPManager_GetVarbit(&core->varps, cutscene) )
        out |= TORIRS_WIDGET_FACET_HIDDEN_BY_CUTSCENE;
    for( int tab = 0; tab < UITREE_FRAME_SLOT_NODES_MAX; tab++ )
    {
        char name[UITREE_ROLE_NAME_MAX];
        int32_t const page = GameCore_InterfacePartMember(core, UITREE_FRAME_SLOT_SIDEBAR, tab);

        snprintf(name, sizeof(name), "sidetab_%d", tab);
        if( page < 0 || (page != node && GameCore_InterfacePart(core, name) != node) )
            continue;
        out |= UITree_CompFirstChild(tree, page) >= 0 ? TORIRS_WIDGET_FACET_GIVEN : 0;
        out |= !UITree_CompHide(tree, page) ? TORIRS_WIDGET_FACET_SELECTED : 0;
        if( flashing >= 0 && VarPManager_GetVarbit(&core->varps, flashing) == tab + 1 )
            out |= TORIRS_WIDGET_FACET_FLASHING;
    }
    if( type == UIELEM_BUILTIN_MINIMAP || type == UIELEM_BUILTIN_COMPASS )
    {
        out |= (type == UIELEM_BUILTIN_MINIMAP ? MiniMap_ShowsMap(&core->minimap)
                                               : MiniMap_ShowsCompass(&core->minimap))
                   ? TORIRS_WIDGET_FACET_DRAWN
                   : 0;
        out |= MiniMap_ShowsCompass(&core->minimap) ? TORIRS_WIDGET_FACET_ORIENTED : 0;
        out |= MiniMap_ShowsMap(&core->minimap) ? TORIRS_WIDGET_FACET_WALKABLE : 0;
    }
    if( running >= 0 && VarPManager_GetVarp(&core->varps, running) &&
        GameCore_InterfacePart(core, "orb_run") == node )
        out |= TORIRS_WIDGET_FACET_ACTIVE;
    if( special >= 0 && VarPManager_GetVarp(&core->varps, special) &&
        GameCore_InterfacePart(core, "orb_spec") == node )
        out |= TORIRS_WIDGET_FACET_ACTIVE;
    return out;
}

static void
state_of(
    struct GameCore* core,
    int32_t node,
    struct ToriRS_WidgetState* out)
{
    struct UITree* const tree = tree_of(core);
    int frame;
    SceneId const picture = picture_of(tree, node, &frame);

    UITree_EnsureLayoutFor(tree, node);
    UITree_NodeDrawnBounds(
        tree, node, &out->bounds.x, &out->bounds.y, &out->bounds.width, &out->bounds.height);
    bounds_in_parent(tree, node, &out->local);
    out->presented = is_seen(core, node);
    out->own_hidden = UITree_CompHide(tree, node) != 0;
    out->native_hidden = UITree_CompNativeHide(tree, node) != 0;
    out->input_present = UITree_NodeNativeInputPresent(tree, &core->tree_asks, node) &&
                         !UITree_NodeOrAncestorDisplayHiddenEx(tree, node, 1);
    out->graphic_token = (uint32_t)picture << 8 ^ ((uint32_t)frame & 0xff);
    out->paints_own_art =
        out->presented && UITree_NodeSubtreePaintsArt(
                              tree, &core->tree_asks, node, core->pointer.published_hover_com_id);
    out->text_hash = UITree_NodeTextHash(tree, node);
    out->facets = facets(core, node);
    out->incarnation = UITree_CompIncarnation(tree, node);
}

/* A model on a component is known by the number that v3's names are made of. */
static void
model_of(
    struct UITree const* tree,
    int32_t node,
    int* kind,
    int* id)
{
    int const name = UITree_CompType(tree, node) == UIELEM_RS_MODEL
                         ? UITree_CompRsModel(tree, node)->gamecache_model_id
                         : -1;

    *kind = TORIRS_WIDGET_MODEL_NONE;
    *id = -1;
    if( UITree_CompItemId(tree, node) >= 0 )
    {
        *kind = TORIRS_WIDGET_MODEL_OBJ;
        *id = UITree_CompItemId(tree, node);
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
runelite_type(int type)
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
runelite_id(
    struct UITree const* tree,
    int32_t node)
{
    int32_t const in = UITree_CompParent(tree, node);

    return UITree_CompComponentId(tree, UITree_CompDynamic(tree, node) && in >= 0 ? in : node);
}

static void
detail_of(
    struct GameCore* core,
    int32_t node,
    struct ToriRS_WidgetDetail* d)
{
    struct UITree* const tree = tree_of(core);
    int const type = UITree_CompType(tree, node);
    int const item = UITree_CompItemId(tree, node);
    int32_t const in = UITree_CompParent(tree, node);
    /* RuneLite's numbers of a model's kind. */
    static int const model_types[] = { [TORIRS_WIDGET_MODEL_NONE] = 0,
                                       [TORIRS_WIDGET_MODEL_NPC] = 2,
                                       [TORIRS_WIDGET_MODEL_OBJ] = 4,
                                       [TORIRS_WIDGET_MODEL_MODEL] = 1,
                                       [TORIRS_WIDGET_MODEL_PLAYER] = 3 };
    struct ToriRS_WidgetBounds local;
    struct UITreeMenuView options;
    char const* text = type == UIELEM_RS_TEXT ? UITree_CompRsText(tree, node)->text : NULL;
    int frame;
    int kind;

    *d = (struct ToriRS_WidgetDetail){
        .struct_size = d->struct_size,
        .id = runelite_id(tree, node),
        .index = UITree_CompDynamic(tree, node) ? UITree_CompDynamicChildIndex(tree, node) : -1,
        .type = runelite_type(type),
        .content_type = UITree_CompClientCode(tree, node),
        .item_id = item >= 0 ? item : -1,
        .item_quantity = item >= 0 ? UITree_CompItemCount(tree, node) : 0,
        .sprite_id = -1,
        .model_id = -1,
        .animation_id = -1,
        .font_id = -1,
        .text_color = type == UIELEM_RS_TEXT   ? UITree_CompRsText(tree, node)->color
                      : type == UIELEM_RS_RECT ? UITree_CompRsRect(tree, node)->color
                                               : UITree_CompColour(tree, node),
        .hidden = !is_seen(core, node),
        .self_hidden = UITree_CompHide(tree, node) != 0,
        .original_x = UITree_CompX(tree, node),
        .original_y = UITree_CompY(tree, node),
        .original_width = UITree_CompWidth(tree, node),
        .original_height = UITree_CompHeight(tree, node),
        .scroll_x = UITree_CompScrollX(tree, node),
        .scroll_y = UITree_CompScrollY(tree, node),
        .opacity = UITree_CompTrans(tree, node),
        .parent_id = in >= 0 ? runelite_id(tree, in) : -1,
    };
    if( item < 0 && picture_of(tree, node, &frame) > 0 && type != UIELEM_BUILTIN_COMPASS )
        d->sprite_id = Scene_GraphicId(core->scene, picture_of(tree, node, &frame));
    model_of(tree, node, &kind, &d->model_id);
    d->model_type = model_types[kind];
    if( type == UIELEM_RS_MODEL )
        d->animation_id = UITree_CompRsModel(tree, node)->anim_seq_id;
    if( type == UIELEM_RS_TEXT && UITree_CompRsText(tree, node)->font_id >= 0 )
        d->font_id = UITree_CompRsText(tree, node)->font_id;
    if( type == UIELEM_RS_LAYER )
    {
        d->scroll_width = UITree_CompRsLayer(tree, node)->scroll_width;
        d->scroll_height = UITree_CompRsLayer(tree, node)->scroll_height;
    }
    text = text ? text : UITree_CompDataText(tree, node);
    snprintf(d->text, sizeof(d->text), "%s", text ? text : "");
    UITree_MenuOptionsView(tree, node, &options);
    snprintf(d->name, sizeof(d->name), "%s", options.option.text);
    for( int i = 0; i < TORIRS_WIDGET_DETAIL_ACTIONS && i < UITREE_MENU_OPTION_SLOTS; i++ )
    {
        snprintf(d->actions[i], sizeof(d->actions[i]), "%s", options.ops[i].text);
        d->action_count = options.ops[i].len ? i + 1 : d->action_count;
    }
    UITree_EnsureLayoutFor(tree, node);
    UITree_NodeDrawnBounds(tree, node, &d->x, &d->y, &d->width, &d->height);
    bounds_in_parent(tree, node, &local);
    d->relative_x = local.x;
    d->relative_y = local.y;
}

/* ---- a script that listens on it, and its arguments ---- */

static void
list_argument(
    Request* r,
    struct ToriRS_WidgetListenerArg const* arg)
{
    if( *r->count < r->capacity )
        r->listener_args[*r->count] = *arg;
    ++*r->count;
}

static Result
listener_of(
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
    struct UITree const* const tree = tree_of(core);
    int const component = UITree_CompComponentId(tree, node);
    struct RS_CS2TransmitHook const* sent = NULL;
    struct UITreeRuntimeScriptHook hook;
    int kind = -2;
    int count;
    int strings = 0;

    for( size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++ )
        if( strcmp(table[i].name, r->name) == 0 )
            kind = table[i].hook;
    if( kind == -2 )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    if( kind < 0 || UITree_CompPluginOwner(tree, node) )
        return TORIRS_CONTRACT_UNAVAILABLE;
    /* Those of varps and inventories are in the scripts' own tables. */
    for( int i = 0; kind == UITREE_HOOK_ON_INV_TRANSMIT && i < host->inv_transmit_hook_count; i++ )
        if( host->inv_transmit_hooks[i].component_id == component &&
            host->inv_transmit_hooks[i].script_id > 0 && !sent )
            sent = &host->inv_transmit_hooks[i];
    for( int i = 0; kind == UITREE_HOOK_ON_VAR_TRANSMIT && i < host->var_transmit_hook_count; i++ )
        if( host->var_transmit_hooks[i].component_id == component &&
            host->var_transmit_hooks[i].script_id > 0 && !sent )
            sent = &host->var_transmit_hooks[i];
    hook = UITree_Hook(tree, node, (enum UITreeHookKind)kind);
    if( !sent && !UITree_HookIsSet(&hook) )
        return TORIRS_CONTRACT_UNAVAILABLE;
    count = sent ? sent->int_arg_count : hook.argc;
    list_argument(
        r,
        &(struct ToriRS_WidgetListenerArg){ .int_value = sent ? sent->script_id : hook.script_id });
    for( int i = 0; i < count; i++ )
    {
        uint64_t const mask = sent ? sent->str_arg_mask : hook.str_mask;
        struct ToriRS_WidgetListenerArg arg = { .is_string = i < 64 && (mask >> i & 1) };

        if( !arg.is_string )
            arg.int_value = sent ? sent->int_args[i] : UITree_HookArg(&hook, i);
        else if( strings < (sent ? sent->str_arg_count : hook.str_argc) )
            snprintf(
                arg.string_value,
                sizeof(arg.string_value),
                "%s",
                sent ? sent->str_args[strings] : UITree_HookStr(&hook, strings));
        strings += arg.is_string;
        list_argument(r, &arg);
    }
    return listed(r);
}

/* ---- its options ---- */

static int
events_for(
    void* core,
    int component,
    int sub)
{
    return Interface_FindEvents(((struct GameCore*)core)->interface, component, sub);
}

/* As the menu would have them. A plugin that hides a part may still use it. */
static Result
use_option(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    struct RS_MinimenuBuildCtx ctx = {
        .tree = tree,
        .ui_host = &core->tree_asks,
        .provider = Configs_Provider(core->configs),
        .invs = &core->invs,
        .events_for_component = events_for,
        .events_user = core,
    };
    struct UIMinimenu* menu;
    Result result = TORIRS_CONTRACT_STALE_REFERENCE;
    int row;

    if( UITree_NodeOrAncestorDisplayHiddenEx(tree, node, 1) ||
        !UITree_NodeNativeInputPresent(tree, &core->tree_asks, node) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    menu = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*menu)); /* too large for a stack */
    assert(menu);
    UIMinimenu_Reset(menu);
    RS_Minimenu_AddWidgetRows(&ctx, node, menu);
    UIMinimenu_SortPriorityActions(menu);
    Interface_StampMenuRows(core->interface, menu);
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
        result = listed(r);
    }
    else if(
        (row = RS_Minimenu_WidgetActionIndex(menu, r->action.operation, r->action.revision)) >= 0 )
    {
        menu->options[row].pick.allow_plugin_hidden = 1;
        GameCore_RunMenuRow(core, &menu->options[row], 0, 0);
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
    struct UITree const* const tree = tree_of(core);
    int const button = UITree_CompButtonType(tree, node);
    struct UIMinimenuOption row = {
        .action =
            op >= 1 ? REVCONFIG_MINIMENU_IF_BUTTON : RS_Minimenu_IfButtonActionForType(button),
        .action_index = op >= 1       ? op - 1
                        : button != 0 ? -1
                                      : 0,
        .pick = { .kind = UI_MINIMENU_PICK_UI,
                 .id = UITree_CompComponentId(tree, node),
                 .has_node_identity = 1,
                 .node_index = node,
                 .node_incarnation = UITree_CompIncarnation(tree, node),
                 .allow_plugin_hidden = 1 },
    };

    GameCore_RunMenuRow(core, &row, 0, 0);
    return 1;
}

static int
if_click(
    void* core,
    int component,
    int op)
{
    int32_t const node = UITree_FindByComponentId(tree_of(core), component);

    return node >= 0 ? click_node(core, node, op) : 0;
}

/* ---- pictures, items and models on a node ---- */

static Result
set_picture(
    struct UITree* tree,
    uint64_t owner,
    int32_t node,
    Request const* r,
    SceneId picture)
{
    struct UITreeNodeRef const ref = node_ref(r->ref);
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) == owner && type == UIELEM_RS_GRAPHIC )
    {
        if( r->kind == PLUGIN_WIDGET_SET_IMAGE )
            return done(UITree_WidgetSetGraphic(tree, ref, owner, picture, r->a, r->b));
        if( !UITree_SetGraphicAt(tree, node, picture, 0) )
            return TORIRS_CONTRACT_FAILED;
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_IF3, 1);
        return TORIRS_CONTRACT_OK;
    }
    if( UITree_CompPluginOwner(tree, node) ||
        (type != UIELEM_BUILTIN_SPRITE && type != UIELEM_RS_GRAPHIC &&
         type != UIELEM_BUILTIN_COMPASS) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( r->kind == PLUGIN_WIDGET_SET_IMAGE && (r->a || r->b) )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    return done(UITree_WidgetSetArt(tree, ref, owner, picture));
}

void
GameCore_ReleasePluginImage(
    struct GameCore* core,
    int image)
{
    if( !core->interface )
        return;
    (void)UITree_WidgetClearGraphic(tree_of(core), image);
    (void)UITree_WidgetClearSkin(tree_of(core), image);
    GameCore_LendPluginPicture(core, image, false);
}

/* v3's modes of the number on an icon, from the contract's. */
static int
number_mode(int quantity)
{
    return quantity < 0 ? -1 : quantity == 0 ? 2 : quantity == 1 ? 1 : 0;
}

static Result
set_item(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request const* r)
{
    struct UITree* const tree = tree_of(core);
    int const type = UITree_CompType(tree, node);
    int const obj = r->a;
    int const count = r->b;
    int const mode = number_mode(r->id);
    SceneId icon = -1;

    if( type != UIELEM_RS_GRAPHIC &&
        !(type == UIELEM_CC_OBJ && !UITree_CompPluginOwner(tree, node)) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( UITree_CompPluginOwner(tree, node) == owner )
    {
        GameCore_SetComponentObj(
            core, node, obj < 0 ? -1 : obj, obj < 0 ? 0 : count, mode < 0 ? 0 : mode);
        return TORIRS_CONTRACT_OK;
    }
    if( UITree_CompPluginOwner(tree, node) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( obj >= 0 )
    {
        icon = GameCore_LockItemIcon(core, obj, count > 0 ? count : 1, SCENE_ICON_SHADOW);
        if( icon > 0 )
            GameCore_LendPluginPicture(core, icon, true);
    }
    return fits(UITree_WidgetSetNativeObject(
        tree, node_ref(r->ref), owner, obj < 0 ? -1 : obj, obj < 0 ? 0 : count, icon, mode));
}

static Result
set_model(
    struct GameCore* core,
    int32_t node,
    int kind,
    int id)
{
    if( kind == TORIRS_WIDGET_MODEL_NONE )
        (void)UITree_SetModelAt(tree_of(core), node, -1);
    else if( kind == TORIRS_WIDGET_MODEL_OBJ )
        GameCore_SetComponentObj(core, node, id, 1, 0);
    else
        GameCore_ShowModelOnComponent(
            core,
            node,
            kind == TORIRS_WIDGET_MODEL_NPC     ? COMPONENT_SHOWS_NPC_HEAD
            : kind == TORIRS_WIDGET_MODEL_MODEL ? COMPONENT_SHOWS_MODEL
                                                : COMPONENT_SHOWS_OWN_HEAD,
            id);
    return TORIRS_CONTRACT_OK;
}

/* ---- the requests ---- */

static Result
read_node(
    struct GameCore* core,
    int32_t node,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    int kind;

    switch( r->kind )
    {
    case PLUGIN_WIDGET_PARENT:
        return one(tree, r, UITree_CompParent(tree, node));
    case PLUGIN_WIDGET_CHILDREN:
    case PLUGIN_WIDGET_DYNAMIC_CHILDREN:
    case PLUGIN_WIDGET_STATIC_CHILDREN:
    case PLUGIN_WIDGET_NESTED_CHILDREN:
        return children(tree, node, r);
    case PLUGIN_WIDGET_BOUNDS:
        UITree_EnsureLayoutFor(tree, node);
        UITree_NodeDrawnBounds(
            tree, node, &r->bounds->x, &r->bounds->y, &r->bounds->width, &r->bounds->height);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_LOCAL_BOUNDS:
        UITree_EnsureLayoutFor(tree, node);
        bounds_in_parent(tree, node, r->bounds);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_VISIBLE:
        *r->flag = is_seen(core, node);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_STATE:
        state_of(core, node, r->state);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_DETAIL:
        detail_of(core, node, r->detail);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_MODEL:
        model_of(tree, node, &kind, &r->model->id);
        r->model->kind = kind == TORIRS_WIDGET_MODEL_PLAYER ? TORIRS_WIDGET_MODEL_NONE : kind;
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_LISTENER:
        return listener_of(core, node, r);
    case PLUGIN_WIDGET_TEXT:
    {
        char const* text;

        if( UITree_CompType(tree, node) != UIELEM_RS_TEXT )
            return TORIRS_CONTRACT_UNAVAILABLE;
        text = UITree_CompRsText(tree, node)->text;
        text = text ? text : "";
        *r->count = strlen(text) + 1;
        if( r->capacity )
            snprintf(r->text, r->capacity, "%s", text);
        return listed(r);
    }
    case PLUGIN_WIDGET_ACTIONS:
        return use_option(core, node, r);
    default:
        return TORIRS_CONTRACT_UNAVAILABLE;
    }
}

/* A node that this plugin makes in `node`. */
static Result
create(
    struct GameCore* core,
    uint64_t owner,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    struct UITreeNodeRef const in = node_ref(r->ref);
    int32_t made;

    if( r->kind == PLUGIN_WIDGET_CREATE_TEXT )
        made = UITree_WidgetCreateText(
            tree,
            in,
            owner,
            r->name,
            GameCore_FontForComponent(
                core, RevConfigRefs_FontCacheId(&core->revision->refs, "p11", false)));
    else if( r->kind == PLUGIN_WIDGET_CREATE_RECT )
        made = UITree_WidgetCreateRect(tree, in, owner, r->name);
    else if( r->kind == PLUGIN_WIDGET_CREATE_MODEL )
        made = UITree_WidgetCreateModel(tree, in, owner, r->name);
    else
        made = UITree_WidgetCreateGraphic(tree, in, owner, r->name);
    return one(tree, r, made) == TORIRS_CONTRACT_OK ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_FAILED;
}

/* Of a node that this plugin has made. */
static Result
change_own(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    struct UITreeNodeRef const ref = node_ref(r->ref);
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) != owner )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    switch( r->kind )
    {
    case PLUGIN_WIDGET_SET_ON_OP:
        return done(UITree_WidgetSetOperation(tree, ref, owner, r->registration, r->op, r->name));
    case PLUGIN_WIDGET_REMOVE:
        return done(UITree_WidgetRemove(tree, ref, owner));
    case PLUGIN_WIDGET_CANVAS_POSITION:
        return done(UITree_WidgetSetCanvasPosition(tree, ref, owner, r->a, r->b));
    case PLUGIN_WIDGET_MOVE_AFTER:
        if( node_of(tree, r->target) < 0 )
            return TORIRS_CONTRACT_STALE_REFERENCE;
        return UITree_WidgetMoveAfter(tree, ref, owner, node_ref(r->target))
                   ? TORIRS_CONTRACT_OK
                   : TORIRS_CONTRACT_INVALID_ARGUMENT;
    case PLUGIN_WIDGET_SET_TEXT:
    case PLUGIN_WIDGET_TEXT_COLOR:
    case PLUGIN_WIDGET_TEXT_ALIGN:
        if( type != UIELEM_RS_TEXT )
            return TORIRS_CONTRACT_NATIVE_BLOCKED;
        if( r->kind == PLUGIN_WIDGET_SET_TEXT )
            (void)UITree_SetTextAt(tree, node, r->name);
        else if( r->kind == PLUGIN_WIDGET_TEXT_COLOR )
            (void)UITree_SetColourAt(tree, node, r->a);
        else
            (void)UITree_SetTextAlignAt(tree, node, r->a, r->b, 0);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_SET_RECT:
        if( type != UIELEM_RS_RECT )
            return TORIRS_CONTRACT_NATIVE_BLOCKED;
        (void)UITree_SetColourAt(tree, node, r->a);
        (void)UITree_SetNativeIntAt(tree, node, UITREE_NATIVE_FILL, r->b);
        return TORIRS_CONTRACT_OK;
    default:
        break;
    }
    if( type != UIELEM_RS_MODEL )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    if( r->kind == PLUGIN_WIDGET_SET_MODEL )
        return set_model(core, node, r->a, r->b);
    if( r->kind == PLUGIN_WIDGET_SET_MODEL_POSE )
        (void)UITree_SetModelPoseAt(tree, node, 0, 0, r->a, r->b, r->id, r->op);
    else
        GameCore_SetComponentAnim(core, node, r->a);
    return TORIRS_CONTRACT_OK;
}

/* Of the game's own node. The tree keeps what it was, and goes on taking what the game writes. */
static Result
change_native(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    struct UITreeNodeRef const ref = node_ref(r->ref);
    int const type = UITree_CompType(tree, node);

    if( UITree_CompPluginOwner(tree, node) )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    switch( r->kind )
    {
    case PLUGIN_WIDGET_NATIVE_HIDDEN:
        return fits(UITree_WidgetSetNativeHidden(tree, ref, owner, r->a != 0));
    case PLUGIN_WIDGET_SCROLL_SIZE:
        return type != UIELEM_RS_LAYER ? TORIRS_CONTRACT_NATIVE_BLOCKED
                                       : done(UITree_SetScrollSizeAt(tree, node, r->a, r->b));
    case PLUGIN_WIDGET_SET_MASK:
        if( type != UIELEM_BUILTIN_MINIMAP && type != UIELEM_BUILTIN_COMPASS &&
            type != UIELEM_BUILTIN_SPRITE )
            return TORIRS_CONTRACT_NATIVE_BLOCKED;
        if( r->id >= 0 )
            GameCore_LendPluginPicture(core, core->plugins->images[r->id], true);
        return done(
            UITree_WidgetSetMask(tree, ref, owner, r->id < 0 ? 0 : core->plugins->images[r->id]));
    case PLUGIN_WIDGET_NATIVE_TEXT:
        return type != UIELEM_RS_TEXT ? TORIRS_CONTRACT_NATIVE_BLOCKED
                                      : fits(UITree_WidgetSetNativeText(tree, ref, owner, r->name));
    default:
        assert(r->kind == PLUGIN_WIDGET_NATIVE_TEXT_COLOR);
        return type != UIELEM_RS_TEXT
                   ? TORIRS_CONTRACT_NATIVE_BLOCKED
                   : fits(UITree_WidgetSetNativeTextColor(tree, ref, owner, r->a));
    }
}

static Result
anchor(
    struct UITree* tree,
    uint64_t owner,
    Request const* r)
{
    struct UITreeNodeRef target = { 0 };

    if( r->a != TORIRS_WIDGET_RELATION_NATIVE )
    {
        if( node_of(tree, r->target) < 0 )
            return TORIRS_CONTRACT_STALE_REFERENCE;
        target = node_ref(r->target);
    }
    switch( UITree_WidgetSetAnchor(
        tree, node_ref(r->ref), owner, target, (enum UITreeWidgetRelation)r->a) )
    {
    case UITREE_WIDGET_ANCHOR_OK:
        return TORIRS_CONTRACT_OK;
    case UITREE_WIDGET_ANCHOR_STALE:
        return TORIRS_CONTRACT_STALE_REFERENCE;
    case UITREE_WIDGET_ANCHOR_BLOCKED:
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    case UITREE_WIDGET_ANCHOR_BUDGET:
        return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    default:
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    }
}

/* Of either. */
static Result
change_any(
    struct GameCore* core,
    uint64_t owner,
    int32_t node,
    Request* r)
{
    struct UITree* const tree = tree_of(core);
    struct UITreeNodeRef const ref = node_ref(r->ref);
    bool const own = UITree_CompPluginOwner(tree, node) == owner;
    SceneId picture;

    switch( r->kind )
    {
    case PLUGIN_WIDGET_POSITION:
        return done(UITree_WidgetSetPosition(tree, ref, owner, r->a, r->b));
    case PLUGIN_WIDGET_SIZE:
        return done(UITree_WidgetSetSize(tree, ref, owner, r->a, r->b));
    case PLUGIN_WIDGET_HIDDEN:
        return done(UITree_WidgetSetHidden(tree, ref, owner, r->a != 0));
    case PLUGIN_WIDGET_TEXT_OUTLINE:
        return done(UITree_WidgetSetTextOutline(tree, ref, owner, r->a != 0));
    case PLUGIN_WIDGET_PROJECTION_HEIGHT:
        if( tree->entity_overlay_index < 0 ||
            UITree_CompParent(tree, node) != tree->entity_overlay_index ||
            UITree_CompType(tree, node) != UIELEM_RS_LAYER )
            return TORIRS_CONTRACT_UNSUPPORTED_LAYOUT;
        return done(UITree_WidgetSetProjectionHeight(tree, ref, owner, r->a));
    case PLUGIN_WIDGET_OPACITY:
        return own ? done(UITree_WidgetSetTransparency(tree, ref, owner, 255 - r->a))
                   : fits(UITree_WidgetSetNativeTransparency(tree, ref, owner, 255 - r->a));
    case PLUGIN_WIDGET_RESET:
        return done(UITree_WidgetReset(tree, ref, owner));
    case PLUGIN_WIDGET_REVALIDATE:
        UITree_EnsureLayout(tree);
        return TORIRS_CONTRACT_OK;
    case PLUGIN_WIDGET_ANCHOR:
        return anchor(tree, owner, r);
    case PLUGIN_WIDGET_INVOKE:
        return use_option(core, node, r);
    case PLUGIN_WIDGET_SET_ITEM:
        return set_item(core, owner, node, r);
    case PLUGIN_WIDGET_SET_IMAGE:
        picture = core->plugins->images[r->id];
        GameCore_LendPluginPicture(core, picture, true);
        return set_picture(tree, owner, node, r, picture);
    default:
        assert(r->kind == PLUGIN_WIDGET_SET_SPRITE);
        picture = GameCore_LoadGraphic(core, r->a);
        if( picture <= 0 )
            return TORIRS_CONTRACT_UNAVAILABLE;
        GameCore_LendPluginPicture(core, picture, true);
        return set_picture(tree, owner, node, r, picture);
    }
}

static Result
request(
    void* user,
    uint64_t owner,
    Request* r)
{
    struct GameCore* const core = user;
    struct UITree* const tree = tree_of(core);
    int32_t node;

    if( r->kind == PLUGIN_WIDGET_RESET_OWNER )
    {
        UITree_WidgetResetOwner(tree, owner);
        return TORIRS_CONTRACT_OK;
    }
    if( r->kind == PLUGIN_WIDGET_FIND_ALL )
        return find_all(core, r);
    if( r->kind == PLUGIN_WIDGET_FIND )
        return one(tree, r, GameCore_InterfacePart(core, r->name));
    if( r->kind == PLUGIN_WIDGET_GET )
        return one(tree, r, UITree_FindByComponentId(tree, r->id));
    node = node_of(tree, r->ref);
    if( node < 0 )
        return TORIRS_CONTRACT_STALE_REFERENCE;
    if( r->kind < PLUGIN_WIDGET_POSITION )
        return read_node(core, node, r);
    if( UITree_CompPluginOwner(tree, node) && UITree_CompPluginOwner(tree, node) != owner )
        return TORIRS_CONTRACT_NATIVE_BLOCKED;
    switch( r->kind )
    {
    case PLUGIN_WIDGET_CREATE_TEXT:
    case PLUGIN_WIDGET_CREATE_IMAGE:
    case PLUGIN_WIDGET_CREATE_ITEM:
    case PLUGIN_WIDGET_CREATE_RECT:
    case PLUGIN_WIDGET_CREATE_MODEL:
        return create(core, owner, r);
    case PLUGIN_WIDGET_SET_ON_OP:
    case PLUGIN_WIDGET_REMOVE:
    case PLUGIN_WIDGET_CANVAS_POSITION:
    case PLUGIN_WIDGET_MOVE_AFTER:
    case PLUGIN_WIDGET_SET_TEXT:
    case PLUGIN_WIDGET_TEXT_COLOR:
    case PLUGIN_WIDGET_TEXT_ALIGN:
    case PLUGIN_WIDGET_SET_RECT:
    case PLUGIN_WIDGET_SET_MODEL:
    case PLUGIN_WIDGET_SET_MODEL_POSE:
    case PLUGIN_WIDGET_SET_MODEL_ANIM:
        return change_own(core, owner, node, r);
    case PLUGIN_WIDGET_NATIVE_HIDDEN:
    case PLUGIN_WIDGET_SCROLL_SIZE:
    case PLUGIN_WIDGET_SET_MASK:
    case PLUGIN_WIDGET_NATIVE_TEXT:
    case PLUGIN_WIDGET_NATIVE_TEXT_COLOR:
        return change_native(core, owner, node, r);
    default:
        return change_any(core, owner, node, r);
    }
}

static int
component_rect(
    void* core,
    int component,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    struct UITree* const tree = tree_of(core);
    int32_t const node = UITree_FindByComponentId(tree, component);

    return node >= 0 && UITree_CompLayoutResolved(tree, node) && UITree_CompAbsW(tree, node) > 0 &&
           UITree_CompAbsH(tree, node) > 0 &&
           UITree_NodeDrawnBounds(tree, node, out_x, out_y, out_w, out_h);
}

/* Whoever watches a component is told when it comes, goes or changes. v3's host compares each that
 * is watched with what it was, for a plugin that is on has asked for that. */
void
GameCore_PluginsLayout(struct GameCore* core)
{
    struct UITree const* tree;

    if( !core->plugins || !core->interface || !PluginHost_Started(core->plugins->host) )
        return;
    tree = tree_of(core);
    PluginHost_WidgetsChanged(
        core->plugins->host,
        Interface_TopGroup(core->interface) >= 0 ? tree->instance_id : 0,
        tree->generation);
    PluginHost_WidgetStates(core->plugins->host);
}

void
PluginExec_Widgets(struct ToriRS_PluginEngine* t)
{
    t->widget_request = request;
    t->component_rect = component_rect;
    t->if_click = if_click;
}
