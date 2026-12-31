/* What is under the pointer in the world (player_input.h). */
#include "engine/world_builder/world_paint.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/world_changes.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "render/torirs_render.h"
#include "scene/scene.h"
#include "toridraw_raster_kernel.h"
#include "toridraw_scene.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

struct Found
{
    struct ToriRS_PickHits hits;
    int locs[TORIRS_PICK_HITS_MAX];
    int far[TORIRS_PICK_HITS_MAX]; /* for a list in no order */
};

static bool
is_moving(struct PaintersElementCommand const* command)
{
    return command->_bf_kind == PNTR_CMD_ELEMENT &&
           command->_entity._bf_entity_kind == WORLD_PAINTER_ENTITY >> TORIDRAW_ELEMENT_KIND_SHIFT;
}

/* What moves: the look that the Painter met. Who wears a graphic is hit by it. `*box`: v3's rule
 * for players, items and small npcs, which are hard to hit: anywhere in the box round them. */
static int
entity_of_look(
    struct GameCore const* core,
    int number,
    int* loc_at,
    bool* box)
{
    struct WorldLook const* const look = Looks_ByNumber(&core->world->looks, number);
    struct World_EntityList* const all = &core->world->root->entities;

    *box = look->of == LOOK_OF_PLAYER || look->of == LOOK_OF_ITEM;
    if( look->of == LOOK_OF_PLAYER )
        return ((struct WorldEntity_Player*)World_EntityPoolGet(&all->player, look->at))
            ->element_id;
    if( look->of == LOOK_OF_NPC )
    {
        struct WorldEntity_NPC const* const npc = World_EntityPoolGet(&all->npc, look->at);

        *box = npc->size == 1;
        return npc->element_id;
    }
    if( look->of == LOOK_OF_LOC )
        *loc_at = look->at;
    return look->entity;
}

static struct WorldEntity_Scenery*
loc_at(
    struct GameCore const* core,
    int view,
    int at)
{
    struct World* const world = core->world->views.views[view].world;
    struct World_EntityPool* const locs = world ? &world->entities.scenery : NULL;

    return locs && at < locs->count && World_EntityPoolIsActive(locs, at)
               ? World_EntityPoolAt(locs, at)
               : NULL;
}

static int
number_of_loc(int at)
{
    return ElementId_Raw(ElementId_Make(TORIDRAW_ELEMENT_KIND_SCENERY, at));
}

/* Is the point on it? */
static bool
is_hit(
    struct ToriDraw_Scene* scene,
    struct ToriRS_RenderCommand_Begin3D* world,
    struct ToriRS_RenderCommand_Model const* model,
    int const point[2])
{
    struct ToriRS_PickHits one = { .count = 0 };

    ToriRS_PickHitsTestModel(
        &one, scene, model, &world->view_port, &world->camera, point, ToriDraw_KernelGetStock());
    return one.count > 0;
}

/* One of the list. */
static void
test(
    struct GameCore* core,
    struct ToriRS_RenderCommand_Begin3D* world,
    struct PaintersElementCommand const* command,
    int view,
    int const point[2],
    struct Found* found)
{
    struct ToriRS_PickHits* const hits = &found->hits;
    bool const ground = command->_bf_kind != PNTR_CMD_ELEMENT;
    struct ToriRS_RenderCommand_Model model = { .element_id = 1,
                                                .pickable = true,
                                                .pick_terrain = ground };
    struct ToriRS_PickHit hit = {
        .is_terrain = ground, .tile_x = -1, .tile_z = -1, .tile_level = -1, .view_id = view
    };
    int loc = -1;

    if( command->_element_id <= 0 || hits->count == TORIRS_PICK_HITS_MAX ||
        !Scene_FindThing(core->scene, command->_element_id, &model.model, &model.position) )
        return;
    if( view != WORLDVIEW_ROOT )
        model.position = PictureDeck_Place(&core->picture.decks[view], &model.position);
    if( is_moving(command) )
        hit.element_id = entity_of_look(core, command->_entity._bf_entity, &loc, &model.pick_aabb);
    model.position.x -= core->picture.zone_x * 1024 + core->picture.frame.cam_x;
    model.position.y -= core->picture.frame.cam_y;
    model.position.z -= core->picture.zone_z * 1024 + core->picture.frame.cam_z;
    if( !is_hit(Scene_ToriDraw(core->scene), world, &model, point) )
        return;
    if( ground )
    {
        /* A number of its own, or v3 takes two tiles for one. */
        hit.element_id =
            ElementId_Raw(ElementId_Make(TORIDRAW_ELEMENT_KIND_TERRAIN, command->_element_id));
        hit.tile_x = (int)command->_terrain._bf_terrain_x;
        hit.tile_z = (int)command->_terrain._bf_terrain_z;
        hit.tile_level = (int)command->_terrain._bf_terrain_y;
    }
    else if( !is_moving(command) )
        /* What stands still is in the list by its SceneId, and the map knows whose that is. */
        loc = DrawnMap_LocOf(core->drawn[view], command->_element_id);
    if( loc >= 0 )
        hit.element_id = number_of_loc(loc);
    else if( !ground && !is_moving(command) )
        return; /* the map has changed under it: another loc is there, and not to be seen yet */
    found->locs[hits->count] =
        loc >= 0 && loc_at(core, view, loc) ? loc_at(core, view, loc)->element_id : 0;
    /* A thing is nearer than the ground that it stands on. */
    found->far[hits->count] = 2 * ((model.position.x >> 7) * (model.position.x >> 7) +
                                   (model.position.z >> 7) * (model.position.z >> 7)) +
                              ground;
    hits->items[hits->count++] = hit;
}

/* The list of a renderer that tests depth has no order: the farthest first. */
static void
put_in_order(struct Found* found)
{
    for( int i = 1; i < found->hits.count; i++ )
        for( int j = i; j > 0 && found->far[j - 1] < found->far[j]; j-- )
        {
            struct ToriRS_PickHit const hit = found->hits.items[j];
            int const loc = found->locs[j];
            int const far = found->far[j];

            found->hits.items[j] = found->hits.items[j - 1];
            found->locs[j] = found->locs[j - 1];
            found->far[j] = found->far[j - 1];
            found->hits.items[j - 1] = hit;
            found->locs[j - 1] = loc;
            found->far[j - 1] = far;
        }
}

static void
walk(
    struct GameCore* core,
    int const point[2],
    struct Found* found)
{
    struct ToriDraw_Scene* const scene = Scene_ToriDraw(core->scene);
    struct ToriRS_Frame frame = core->picture.frame; /* a walk moves its cursors */
    struct ToriRS_RenderCommand command;
    struct ToriRS_RenderCommand_Begin3D world;
    int view = WORLDVIEW_ROOT;

    ToriRS_FrameSetScene(&frame, scene);
    ToriRS_FrameBegin(&frame);
    do
        if( !ToriRS_FrameNextCommand(&frame, &command) )
            return;
    while( command.kind != TORIRSRC_BEGIN_3D );
    world = command.u.begin_3d;
    ToriDraw_ScenePrepareProjectionCamera(scene, &world.camera);
    for( int i = 0; i < core->picture.world->command_count; i++ )
    {
        struct PaintersElementCommand const* const at = &core->picture.world->commands[i];

        if( at->_bf_kind == PNTR_CMD_BEGIN_WORLD )
            view = (int)at->_entity._bf_entity;
        else if( at->_bf_kind == PNTR_CMD_END_WORLD )
            view = core->picture.decks[view].parent;
        else
            test(core, &world, at, view, point, found);
    }
    ToriDraw_SceneClearProjectionCamera(scene);
}

struct WorldEntity_Scenery const*
GameCore_FindLoc(
    struct GameCore* core,
    int entity,
    int* view)
{
    struct WorldEntity_Scenery const* loc;

    assert(view);

    for( int i = 0; i < core->picked.set.count; i++ )
    {
        struct World_Picked const* const item = &core->picked.set.items[i];

        if( item->type != WORLD_PICK_SCENERY || core->picked.locs[i] != entity )
            continue;
        loc = loc_at(core, item->view_id, ToriDraw_ElementIndexOfRaw(item->element_id));
        *view = item->view_id;
        return loc && loc->element_id == entity ? loc : NULL;
    }
    for( *view = 0; *view < WORLDVIEW_MAX; ++*view )
    {
        struct World* const world = core->world->views.views[*view].world;

        for( int i = world ? World_EntityPoolHead(&world->entities.scenery) : WORLD_ENTITY_NIL;
             i != WORLD_ENTITY_NIL;
             i = World_EntityPoolNext(&world->entities.scenery, i) )
            if( (loc = World_EntityPoolAt(&world->entities.scenery, i))->element_id == entity )
                return loc;
    }
    return NULL;
}

void
GameCore_BeginPickedLocs(struct GameCore* core)
{
    struct Picked* const picked = &core->picked;

    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const item = &picked->set.items[i];
        struct WorldEntity_Scenery* const loc =
            item->type == WORLD_PICK_SCENERY
                ? loc_at(core, item->view_id, ToriDraw_ElementIndexOfRaw(item->element_id))
                : NULL;

        if( loc && loc->element_id == picked->locs[i] )
            loc->element_id = item->element_id;
    }
}

void
GameCore_EndPickedLocs(struct GameCore* core)
{
    struct Picked* const picked = &core->picked;

    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const item = &picked->set.items[i];
        struct WorldEntity_Scenery* const loc =
            item->type == WORLD_PICK_SCENERY
                ? loc_at(core, item->view_id, ToriDraw_ElementIndexOfRaw(item->element_id))
                : NULL;

        if( loc && loc->element_id == item->element_id )
            loc->element_id = picked->locs[i];
    }
}

/* v3 says what each is, on which tile, and leaves out what the player cannot reach from his
 * floor. */
static void
name_them(
    struct GameCore* core,
    struct Found const* found)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    struct Picked* const picked = &core->picked;

    for( int i = 0; i < found->hits.count; i++ )
        if( found->locs[i] )
            loc_at(
                core,
                found->hits.items[i].view_id,
                ToriDraw_ElementIndexOfRaw(found->hits.items[i].element_id))
                ->element_id = found->hits.items[i].element_id;
    ToriRS_PickHitsClassifyViews(
        core->world->root,
        &core->world->views,
        &core->world->boats,
        Wevs_AboardView(&core->world->boats),
        &found->hits,
        me ? GameWorld_PlayerFloor(core->world) : -1,
        &picked->set,
        &picked->tile);
    for( int i = 0; i < picked->set.count; i++ )
        for( int j = 0; j < found->hits.count; j++ )
            if( found->locs[j] && found->hits.items[j].view_id == picked->set.items[i].view_id &&
                found->hits.items[j].element_id == picked->set.items[i].element_id )
                picked->locs[i] = found->locs[j];
    for( int i = 0; i < found->hits.count; i++ )
        if( found->locs[i] )
            loc_at(
                core,
                found->hits.items[i].view_id,
                ToriDraw_ElementIndexOfRaw(found->hits.items[i].element_id))
                ->element_id = found->locs[i];
}

/* An item whose picture is not here yet can be taken all the same: it lies on the tile that is
 * nearest. */
static void
add_unseen_items(struct GameCore* core)
{
    struct ToriRS_PickResult const* const tile = &core->picked.tile;
    struct World_EntityPool* const all = &core->world->root->entities.obj_stack;

    if( !tile->hover_tile_valid )
        return;
    for( int i = World_EntityPoolHead(all); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(all, i) )
    {
        struct WorldEntity_ObjStack const* const item = World_EntityPoolAt(all, i);
        struct WorldLook const* const look = Looks_Find(&core->world->looks, item->element_id);

        if( item->grid_position.x == tile->hover_tile_x &&
            item->grid_position.z == tile->hover_tile_z &&
            item->grid_position.level == GameWorld_PlayerFloor(core->world) &&
            !(look && look->thing) )
            World_PickSetAdd(
                &core->picked.set,
                item->element_id,
                WORLD_PICK_OBJSTACK,
                item->grid_position.x,
                item->grid_position.z,
                item->grid_position.level,
                WORLDVIEW_ROOT);
    }
}

void
GameCore_Pick(struct GameCore* core)
{
    struct UITreeEmitDesc const* const view = &core->picture.view;
    struct LibToriRS_Input const* const in = core->device.input;
    /* The menu is of where the button went down, however far the mouse is by now (rev-239
     * class497.mousePressed, client.method1893). */
    bool const menu = in->curr.mouse_button_down[TORIRSM_RIGHT] != 0;
    int const point[2] = { menu ? in->press_origin_x[TORIRSM_RIGHT] : in->curr.mouse_x,
                           menu ? in->press_origin_y[TORIRSM_RIGHT] : in->curr.mouse_y };
    struct Found found;

    World_PickSetReset(&core->picked.set);
    memset(&core->picked.tile, 0, sizeof(core->picked.tile));
    if( !core->interface || !core->picture.world || view->kind != UITREE_EMIT_WORLD ||
        !(Device_HasPointer(&core->device) || in->curr.mouse_button_up[TORIRSM_LEFT]) ||
        point[0] < view->x || point[1] < view->y || point[0] >= view->x + view->w ||
        point[1] >= view->y + view->h )
        return;
    found.hits.count = 0;
    walk(core, point, &found);
    if( core->features.renderer.tests_depth )
        put_in_order(&found);
    name_them(core, &found);
    add_unseen_items(core);
}
