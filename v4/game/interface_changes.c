/* What a packet and a script do to the interface: one function for each kind (interface_part.h). */
#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h" /* v3's names of what is no model of the cache */
#include "game/core.h"
#include "game/interface_part.h"
#include "game/recipes.h"
#include "game/scripts_part.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "scene/scene.h"
#include "ui/uitree_layout.h"

#include <assert.h>

enum
{
    LOC_SHAPE_SHOWN = 10 /* scenery: that a component can show of a loc */
};

/* ---- the ids of what it shows ---- */

int
GameCore_SpriteForComponent(
    struct GameCore* core,
    int graphic)
{
    assert(core);
    return graphic < 0
               ? -1
               : GameCore_LockNodePicture(core, Scene_Lock(core->scene, SCENE_SPRITE, graphic));
}

int
GameCore_FontForComponent(
    struct GameCore* core,
    int font)
{
    assert(core);
    return font < 0 ? -1
                    : GameCore_NameNodePicture(
                          core, SCENE_FONT, font, Scene_Lock(core->scene, SCENE_FONT, font));
}

static int
model(
    struct GameCore* core,
    int id)
{
    return id < 0 ? -1
                  : GameCore_NameNodePicture(
                        core, SCENE_MODEL, id, Scene_Lock(core->scene, SCENE_MODEL, id));
}

int
GameCore_SetComponentBody(
    struct GameCore* core,
    int name,
    struct SceneRecipe const* recipe)
{
    assert(core);
    return GameCore_NameNodePicture(core, SCENE_MODEL, name, Scene_LockBody(core->scene, recipe));
}

void
GameCore_LockComponentAnimation(
    struct GameCore* core,
    int sequence)
{
    assert(core);
    if( sequence >= 0 )
        (void)GameCore_NameNodePicture(
            core, SCENE_ANIMATION, sequence, Scene_Lock(core->scene, SCENE_ANIMATION, sequence));
}

/* The bake writes the cache's numbers of models as they are: here they are locked. */
static void
lock_models(
    struct GameCore* core,
    int group)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UITreeNodeSet const* const nodes = UITree_GroupNodes(tree, group);

    for( int i = 0; nodes && i < nodes->count; i++ )
    {
        int32_t const node = nodes->slots[i];

        if( UITree_CompType(tree, node) != UIELEM_RS_MODEL )
            continue;
        (void)model(core, UITree_CompRsModel(tree, node)->gamecache_model_id);
        (void)model(core, UITree_CompRsModel(tree, node)->active_model_id);
        GameCore_LockComponentAnimation(core, UITree_CompRsModel(tree, node)->anim_seq_id);
    }
}

/* ---- unpacked ---- */

static int
sprite_of(
    void* core,
    int graphic)
{
    return GameCore_SpriteForComponent(core, graphic);
}

static int
font_of(
    void* core,
    int font)
{
    return GameCore_FontForComponent(core, font);
}

static bool
unpack(
    struct GameCore* core,
    int group)
{
    struct InterfaceAssets const assets = { .sprite = sprite_of, .font = font_of, .user = core };

    if( UITree_GroupPresent(Interface_Tree(core->interface), group) )
        return true;
    if( !Interface_Unpack(core->interface, group, &assets) )
        return false;
    lock_models(core, group);
    GameCore_InitPlayerFigures(core, group);
    Interface_Layout(core->interface);
    return true;
}

int32_t
GameCore_FindComponent(
    struct GameCore* core,
    int component)
{
    struct UITree* tree;
    int32_t node;

    assert(core);
    tree = Interface_Tree(core->interface);
    if( component < 0 )
        return -1;
    node = UITree_FindByComponentId(tree, component);
    return node < 0 && unpack(core, component >> 16) ? UITree_FindByComponentId(tree, component)
                                                     : node;
}

/* ---- open and close ---- */

static void
tell_closed(
    struct GameCore* core,
    struct InterfaceClosed const* closed)
{
    for( int i = 0; i < closed->count; i++ )
    {
        GameCore_FreePlayerFigures(core, closed->groups[i]);
        GameCore_RunInterfaceClosed(core, closed->groups[i]);
        GameCore_TellPluginsInterfaceChanged(core, closed->groups[i], false);
    }
    core->shows.closed |= closed->count > 0;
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
    if( !unpack(core, group) )
    {
        TORIRS_ERR("interface: the cache has no %d\n", group);
        return;
    }
    Interface_Open(core->interface, slot, group, type, &closed);
    tell_closed(core, &closed);
    Interface_Layout(core->interface);
    GameCore_RunInterfaceOpened(core, group);
    GameCore_TellPluginsInterfaceChanged(core, group, true);
    if( slot >= 0 )
    {
        Interface_Layout(core->interface);
        GameCore_RunSlotsChanged(core);
    }
    GameCore_ResetFigureAnimations(core);
    Interface_Layout(core->interface);
}

static void
slots_changed(
    struct GameCore* core,
    struct InterfaceClosed const* closed)
{
    tell_closed(core, closed);
    GameCore_RunSlotsChanged(core);
    Interface_Layout(core->interface);
}

void
GameCore_CloseInterface(
    struct GameCore* core,
    int slot)
{
    struct InterfaceClosed closed = { .count = 0 };

    assert(core);
    if( Interface_Close(core->interface, slot, &closed) )
        slots_changed(core, &closed);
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
    if( !Interface_Move(core->interface, from_slot, to_slot, &closed, &resized) )
        return;
    /* As the real client: a move is a layout that tells of new sizes, and an open is not (rev-239
     * class415, method9481 and method9507). */
    GameCore_RunComponentsResized(core, resized.components, resized.count);
    slots_changed(core, &closed);
}

/* ---- values: each has its one home, its node ---- */

void
GameCore_SetComponentText(
    struct GameCore* core,
    int component,
    char const* text)
{
    int32_t const node = GameCore_FindComponent(core, component);

    assert(text);
    if( node >= 0 )
        (void)UITree_SetTextAt(Interface_Tree(core->interface), node, text);
}

void
GameCore_SetComponentHide(
    struct GameCore* core,
    int component,
    bool hide)
{
    int32_t const node = GameCore_FindComponent(core, component);
    struct UITree* const tree = Interface_Tree(core->interface);
    bool shown;

    if( node < 0 )
        return;
    shown = UITree_CompHide(tree, node) && !hide;
    (void)UITree_SetHideAt(tree, node, hide);
    if( shown )
        GameCore_RunComponentShown(core);
}

void
GameCore_SetComponentColour(
    struct GameCore* core,
    int component,
    int rgb)
{
    int32_t const node = GameCore_FindComponent(core, component);

    if( node >= 0 )
        (void)UITree_SetColourAt(Interface_Tree(core->interface), node, rgb);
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
    if( GameCore_FindComponent(core, component) >= 0 )
        (void)UITree_ApplyPosition(Interface_Tree(core->interface), component, x, y);
}

void
GameCore_SetComponentScroll(
    struct GameCore* core,
    int component,
    int y)
{
    if( GameCore_FindComponent(core, component) >= 0 )
        (void)UITree_ApplyScrollPos(Interface_Tree(core->interface), component, 0, y);
}

void
GameCore_SetComponentAngle(
    struct GameCore* core,
    int component,
    int pitch,
    int yaw,
    int zoom)
{
    if( GameCore_FindComponent(core, component) >= 0 )
        (void)UITree_ApplyModelAngle(Interface_Tree(core->interface), component, pitch, yaw, zoom);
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
    type = Configs_Obj(core->configs, Recipe_CountedObj(Configs_Obj(core->configs, obj), count));
    if( type->inventory_model_id <= 0 && type->placeholder_template >= 0 &&
        type->placeholder_link >= 0 )
        type = Configs_Obj(core->configs, type->placeholder_link);
    if( type->inventory_model_id <= 0 && type->cert_template > 0 )
    {
        paper = Configs_Obj(core->configs, type->cert_template);
        type = Configs_Obj(
            core->configs, Recipe_CountedObj(Configs_Obj(core->configs, type->cert_link), 10));
    }
    return Recipe_ObjIcon(&recipe, type, paper, border)
               ? GameCore_LockNodePicture(core, Scene_LockBody(core->scene, &recipe))
               : -1;
}

static int
obj_in_hand(
    struct GameCore* core,
    struct ToriRS_Objtype const* type,
    int obj)
{
    static struct SceneRecipe recipe;

    if( type->inventory_model_id <= 0 )
        return -1;
    Recipe_ShownObj(&recipe, type);
    return GameCore_SetComponentBody(core, UITREE_SCENE_OBJ_MODEL_BASE | obj, &recipe);
}

void
GameCore_SetComponentObj(
    struct GameCore* core,
    int32_t node,
    int obj,
    int count,
    int num_mode)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    int shown;
    int name;

    assert(node >= 0);
    if( obj < 0 )
    {
        (void)UITree_SetObjectAt(tree, node, UITREE_NO_OBJ, 0, -1, 0, 0);
        return;
    }
    if( UITree_CompType(tree, node) != UIELEM_RS_MODEL )
    {
        (void)UITree_SetObjectAt(
            tree,
            node,
            obj,
            count,
            GameCore_LockItemIcon(core, obj, count, SCENE_ICON_SHADOW),
            0,
            num_mode);
        return;
    }
    shown = Recipe_CountedObj(Configs_Obj(core->configs, obj), count);
    name = obj_in_hand(core, Configs_Obj(core->configs, shown), shown);
    (void)UITree_SetObjectAt(tree, node, obj, count, -1, 0, num_mode);
    (void)UITree_SetModelAt(tree, node, name);
    GameCore_PoseComponentAsItem(core, node, obj);
}

void
GameCore_PoseComponentAsItem(
    struct GameCore* core,
    int32_t node,
    int obj)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, obj);

    (void)UITree_SetModelPoseAt(
        Interface_Tree(core->interface),
        node,
        type->offset_x2d,
        type->offset_y2d,
        type->xan2d,
        type->yan2d,
        type->zan2d,
        type->zoom2d > 0 ? type->zoom2d : 2000);
}

/* ---- on a component of the kind "model" ---- */

/* What npc it is by the varps. */
static int
npc_by_varps(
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
GameCore_LockNpcHead(
    struct GameCore* core,
    int id)
{
    static struct SceneRecipe recipe;
    struct ToriRS_Npctype const* type;

    id = npc_by_varps(core, id);
    if( id < 0 )
        return -1;
    type = Configs_Npc(core->configs, id);
    if( type->heads_count <= 0 )
        return -1;
    Recipe_NpcHead(&recipe, type, NULL);
    return GameCore_SetComponentBody(core, UITREE_SCENE_NPC_HEAD_BASE | id, &recipe);
}

static int
loc_shown(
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
    return GameCore_SetComponentBody(core, UITREE_SCENE_LOC_MODEL_BASE | id, &recipe);
}

void
GameCore_ShowModelOnComponent(
    struct GameCore* core,
    int32_t node,
    enum ComponentShows what,
    int id)
{
    int name;

    assert(core);
    assert(node >= 0);
    if( what == COMPONENT_SHOWS_MODEL )
        name = model(core, id);
    else if( what == COMPONENT_SHOWS_LOC )
        name = id < 0 ? -1 : loc_shown(core, id);
    else
    {
        name = what == COMPONENT_SHOWS_OWN_HEAD ? GameCore_LockPlayerHead(core)
                                                : GameCore_LockNpcHead(core, id);
        if( name < 0 )
            return;
    }
    (void)UITree_SetModelAt(Interface_Tree(core->interface), node, name);
}

void
GameCore_SetComponentAnim(
    struct GameCore* core,
    int32_t node,
    int sequence)
{
    struct UITree* const tree = Interface_Tree(core->interface);

    assert(node >= 0);
    GameCore_LockComponentAnimation(core, sequence);
    (void)UITree_ApplyModelAnim(tree, UITree_CompComponentId(tree, node), sequence);
}

/* ---- */

void
GameCore_StartInterface(struct GameCore* core)
{
    assert(core);
    assert(!core->interface);
    core->interface = Interface_New(
        Configs_Provider(core->configs), core->config.canvas_width, core->config.canvas_height);
    UITree_HostInit(&core->tree_asks);
    core->tree_asks.user = core;
    core->tree_asks.request = GameCore_AnswerTreeRequest;
}

void
GameCore_FreeInterface(struct GameCore* core)
{
    assert(core);
    GameCore_HideComponentModels(core);
    Interface_Free(core->interface);
    ToriMem_Free(ToriMem_Ui(), core->shows.held);
    ToriMem_Free(ToriMem_Ui(), core->shows.named);
    ToriMem_Free(ToriMem_Ui(), core->shows.on_nodes);
    ToriMem_Free(ToriMem_Ui(), core->shows.late);
    ToriMem_Free(ToriMem_Ui(), core->shows.figures);
}

void
GameCore_ForgetInterface(struct GameCore* core)
{
    assert(core);
    if( !core->interface )
        return;
    Interface_Clear(core->interface);
    core->shows.figure_count = 0;
    core->shows.closed = true;
}

void
GameCore_ResizeInterface(struct GameCore* core)
{
    struct InterfaceResized resized;

    assert(core);
    if( !core->interface )
        return;
    Interface_Resize(
        core->interface, core->config.canvas_width, core->config.canvas_height, &resized);
    GameCore_RunComponentsResized(core, resized.components, resized.count);
    Interface_Layout(core->interface);
}
