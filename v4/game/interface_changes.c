/* What a packet and a script do to the interface: one function for each kind
 * (interface_changes.h). */
#include "game/interface_changes.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h" /* v3's names of what is no model of the cache */
#include "game/core.h"
#include "game/scripts_changes.h"
#include "interface/component_values.h"
#include "interface/gameframe.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "recipes/recipes.h"
#include "revision/text_markup.h"
#include "scene/scene.h"

#include <assert.h>

enum
{
    LOC_SHAPE_SHOWN = 10 /* scenery: that a component can show of a loc */
};

static bool
ensure_unpacked(
    struct GameCore* core,
    int group)
{
    if( Interface_IsUnpacked(core->interface, group) )
        return true;
    if( group <= 0 )
        return false;
    Interface_StartUnpacking(core->interface, group);
    GameCore_HandleInterfaceRequests(core);
    if( !Interface_IsUnpacked(core->interface, group) )
        return false;
    GameCore_InitPlayerModels(core, group);
    Interface_UpdateLayout(core->interface);
    return true;
}

int32_t
GameCore_FindComponent(
    struct GameCore* core,
    int component)
{
    int32_t node;

    assert(core);
    if( component < 0 )
        return -1;
    node = Interface_FindNode(core->interface, component);
    return node < 0 && ensure_unpacked(core, component >> 16)
               ? Interface_FindNode(core->interface, component)
               : node;
}

/* ---- open and close ---- */

static void
handle_closed_interfaces(
    struct GameCore* core,
    struct InterfaceClosed const* closed)
{
    for( int i = 0; i < closed->count; i++ )
    {
        GameCore_FreePlayerModels(core, closed->groups[i]);
        GameCore_RemoveClosedHooks(core, closed->groups[i]);
        GameCore_NotifyPluginsInterfaceChanged(core, closed->groups[i], false);
    }
}

void
GameCore_OpenInterface(
    struct GameCore* core,
    int slot,
    int group,
    int type)
{
    struct InterfaceClosed closed = { .count = 0 };

    assert(core);
    if( slot < 0 && group == Interface_TopGroup(core->interface) )
        return;
    if( !ensure_unpacked(core, group) )
    {
        TORIRS_ERR("interface: the cache has no %d\n", group);
        return;
    }
    Interface_Open(core->interface, slot, group, type, &closed);
    handle_closed_interfaces(core, &closed);
    Interface_UpdateLayout(core->interface);
    GameCore_RunOpenedHooks(core, group);
    GameCore_NotifyPluginsInterfaceChanged(core, group, true);
    if( slot >= 0 )
    {
        Interface_UpdateLayout(core->interface);
        GameCore_RunSubChangeHooks(core);
    }
    GameCore_ResetPlayerModelAnimations(core);
    Interface_UpdateLayout(core->interface);
}

static void
handle_slots_changed(
    struct GameCore* core,
    struct InterfaceClosed const* closed)
{
    handle_closed_interfaces(core, closed);
    GameCore_RunSubChangeHooks(core);
    Interface_UpdateLayout(core->interface);
}

void
GameCore_CloseInterface(
    struct GameCore* core,
    int slot)
{
    struct InterfaceClosed closed = { .count = 0 };

    assert(core);
    if( Interface_Close(core->interface, slot, &closed) )
        handle_slots_changed(core, &closed);
}

void
GameCore_MoveInterface(
    struct GameCore* core,
    int from_slot,
    int to_slot)
{
    struct InterfaceClosed closed = { .count = 0 };
    struct InterfaceResized resized;

    assert(core);
    if( !Interface_MoveToSlot(core->interface, from_slot, to_slot, &closed, &resized) )
        return;
    /* As the real client: a move is a layout that tells of new sizes, and an open is not (rev-239
     * class415, method9481 and method9507). */
    GameCore_QueueResizeHooks(core, resized.components, resized.count);
    handle_slots_changed(core, &closed);
}

/* ---- values: each has its one home, its node ---- */

/* `<` is a letter in it (revision/text_markup.h). */
static void
set_text_of_2004(
    struct GameCore* core,
    int32_t node,
    char const* text)
{
    size_t const size = TEXT_MARKUP_ESCAPED_SIZE(strlen(text));
    char* const escaped = ToriMem_Alloc(ToriMem_Session(), size);

    assert(escaped);
    TextMarkup_EscapeAngleBrackets(text, escaped, size);
    Interface_SetText(core->interface, node, escaped);
    ToriMem_Free(ToriMem_Session(), escaped);
}

void
GameCore_SetComponentText(
    struct GameCore* core,
    int component,
    char const* text)
{
    int32_t const node = GameCore_FindComponent(core, component);

    assert(text);
    if( node < 0 )
        return;
    if( Interface_HasGameframe(core->interface) )
        set_text_of_2004(core, node, text);
    else
        Interface_SetText(core->interface, node, text);
}

void
GameCore_SetComponentHide(
    struct GameCore* core,
    int component,
    bool hide)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 && Interface_SetHidden(core->interface, node, hide) )
        GameCore_MarkComponentShown(core);
}

void
GameCore_SetComponentColour(
    struct GameCore* core,
    int component,
    int rgb)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 )
        Interface_SetColour(core->interface, node, rgb);
}

void
GameCore_SetComponentEvents(
    struct GameCore* core,
    int component,
    int from,
    int to,
    int events)
{
    assert(core);
    Interface_SetEvents(core->interface, component, from, to, events);
}

void
GameCore_SetComponentPosition(
    struct GameCore* core,
    int component,
    int x,
    int y)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 )
        Interface_SetPosition(core->interface, node, x, y);
}

void
GameCore_SetComponentScroll(
    struct GameCore* core,
    int component,
    int y)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 )
        Interface_SetScroll(core->interface, node, 0, y);
}

void
GameCore_SetComponentAngle(
    struct GameCore* core,
    int component,
    int pitch,
    int yaw,
    int zoom)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 )
        Interface_SetModelAngleAndZoom(core->interface, node, pitch, yaw, zoom);
}

/* ---- an obj ---- */

SceneId
GameCore_LockItemIcon(
    struct GameCore* core,
    int obj,
    int count,
    enum SceneIconBorder border)
{
    static struct SceneRecipe recipe;
    struct ToriRS_Objtype const* type;
    struct ToriRS_Objtype const* paper = NULL;

    assert(core);
    if( obj < 0 )
        return -1;
    type = Configs_Obj(core->configs, Recipe_GetStackedObj(Configs_Obj(core->configs, obj), count));
    if( type->inventory_model_id <= 0 && type->placeholder_template >= 0 &&
        type->placeholder_link >= 0 )
        type = Configs_Obj(core->configs, type->placeholder_link);
    if( type->inventory_model_id <= 0 && type->cert_template > 0 )
    {
        paper = Configs_Obj(core->configs, type->cert_template);
        type = Configs_Obj(
            core->configs, Recipe_GetStackedObj(Configs_Obj(core->configs, type->cert_link), 10));
    }
    return Recipe_ObjIcon(&recipe, type, paper, border)
               ? GameCore_HandOverSprite(core, Scene_LockRecipe(core->scene, &recipe))
               : -1;
}

static int
lock_obj_model(
    struct GameCore* core,
    struct ToriRS_Objtype const* type,
    int obj)
{
    static struct SceneRecipe recipe;

    if( type->inventory_model_id <= 0 )
        return -1;
    Recipe_ObjModel(&recipe, type);
    return GameCore_LockComponentRecipe(core, UITREE_SCENE_OBJ_MODEL_BASE | obj, &recipe);
}

void
GameCore_SetComponentObj(
    struct GameCore* core,
    int32_t node,
    int obj,
    int count,
    int num_mode)
{
    int shown;
    int name;

    assert(node >= 0);
    if( obj < 0 )
    {
        Interface_SetItem(core->interface, node, UITREE_NO_OBJ, 0, -1, 0);
        return;
    }
    if( Interface_DescribeNode(core->interface, node).type != UIELEM_RS_MODEL )
    {
        Interface_SetItem(
            core->interface,
            node,
            obj,
            count,
            GameCore_LockItemIcon(core, obj, count, SCENE_ICON_SHADOW),
            num_mode);
        return;
    }
    shown = Recipe_GetStackedObj(Configs_Obj(core->configs, obj), count);
    name = lock_obj_model(core, Configs_Obj(core->configs, shown), shown);
    Interface_SetItem(core->interface, node, obj, count, -1, num_mode);
    Interface_SetModel(core->interface, node, name);
    GameCore_SetItemModelPose(core, node, obj);
}

void
GameCore_SetItemModelPose(
    struct GameCore* core,
    int32_t node,
    int obj)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, obj);

    Interface_SetPose(
        core->interface,
        node,
        &(struct InterfacePose){ .x = type->offset_x2d,
                                 .y = type->offset_y2d,
                                 .pitch = type->xan2d,
                                 .yaw = type->yan2d,
                                 .roll = type->zan2d,
                                 .zoom = type->zoom2d > 0 ? type->zoom2d : 2000 });
}

/* ---- on a component of the kind "model" ---- */

/* What npc it is by the varps. */
static int
resolve_npc_by_varps(
    struct GameCore* core,
    int id)
{
    for( int i = 0; i < TORIRS_NPC_MULTI_MAX_DEPTH && id >= 0; i++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(core->configs, id);
        int next;

        if( type->transform_count <= 0 )
            return id;
        next = VarPManager_ResolveTransform(
            &core->varps,
            type->transforms,
            type->transform_count,
            type->transform_varbit,
            type->transform_varp);
        if( next == id )
            return id;
        id = next;
    }
    return id;
}

int
GameCore_LockNpcHeadModel(
    struct GameCore* core,
    int id)
{
    static struct SceneRecipe recipe;
    struct ToriRS_Npctype const* type;

    id = resolve_npc_by_varps(core, id);
    if( id < 0 )
        return -1;
    type = Configs_Npc(core->configs, id);
    if( type->heads_count <= 0 )
        return -1;
    Recipe_NpcHead(&recipe, type, NULL);
    return GameCore_LockComponentRecipe(core, UITREE_SCENE_NPC_HEAD_BASE | id, &recipe);
}

static int
lock_loc_model(
    struct GameCore* core,
    int id)
{
    static struct SceneRecipe recipe;
    struct ToriRS_Location const* const type = Configs_Loc(core->configs, id);
    int const* models;
    int yaw;

    if( UITreeSceneBridge_LocModelIds(type, &models) <= 0 ||
        !Recipe_Loc(&recipe, type, LOC_SHAPE_SHOWN, 0, 0, false, &yaw) )
        return -1;
    return GameCore_LockComponentRecipe(core, UITREE_SCENE_LOC_MODEL_BASE | id, &recipe);
}

void
GameCore_ShowModelOnComponent(
    struct GameCore* core,
    int32_t node,
    enum ComponentModelKind what,
    int id)
{
    int name;

    assert(core);
    assert(node >= 0);
    if( what == COMPONENT_MODEL_CACHE )
        name = GameCore_LockComponentModel(core, id);
    else if( what == COMPONENT_MODEL_LOC )
        name = id < 0 ? -1 : lock_loc_model(core, id);
    else
    {
        name = what == COMPONENT_MODEL_PLAYER_HEAD ? GameCore_LockPlayerHeadModel(core)
                                                   : GameCore_LockNpcHeadModel(core, id);
        if( name < 0 )
            return;
    }
    Interface_SetModel(core->interface, node, name);
}

void
GameCore_SetComponentAnim(
    struct GameCore* core,
    int32_t node,
    int sequence)
{
    assert(node >= 0);
    GameCore_LockComponentAnimation(core, sequence);
    Interface_SetAnimation(core->interface, node, sequence);
}

/* ---- */

void
GameCore_CreateInterface(struct GameCore* core)
{
    assert(core);
    assert(!core->interface);
    core->interface = Interface_New(core->config.canvas_width, core->config.canvas_height);
    UITree_HostInit(&core->tree_host);
    core->tree_host.user = core;
    core->tree_host.request = GameCore_AnswerTreeRequest;
}

void
GameCore_FreeInterface(struct GameCore* core)
{
    assert(core);
    if( core->interface )
    {
        Interface_ReleaseAllAssets(core->interface);
        GameCore_HandleInterfaceRequests(core);
    }
    Interface_Free(core->interface);
    ToriMem_Free(ToriMem_Ui(), core->component_players.items);
    ToriMem_Free(ToriMem_Ui(), core->active_npc_heads.items);
}

void
GameCore_ResetInterface(struct GameCore* core)
{
    assert(core);
    if( !core->interface )
        return;
    Interface_Clear(core->interface);
    core->component_players.count = 0;
    core->active_npc_heads.count = 0;
}

void
GameCore_ResizeInterface(struct GameCore* core)
{
    struct InterfaceResized resized;

    assert(core);
    if( !core->interface )
        return;
    Interface_SetCanvasSize(
        core->interface, core->config.canvas_width, core->config.canvas_height, &resized);
    GameCore_QueueResizeHooks(core, resized.components, resized.count);
    Interface_UpdateLayout(core->interface);
}
