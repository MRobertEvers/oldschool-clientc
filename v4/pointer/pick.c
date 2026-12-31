#include "pointer/pick.h"

#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "picture/deck_place.h"
#include "render/torirs_render.h"
#include "scene/scene.h"
#include "toridraw_raster_kernel.h"
#include "toridraw_scene.h"
#include "ui/uitree_minimenu.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

struct PickCandidates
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
find_moving_entity(
    struct GameWorld* world,
    struct WorldPainter const* painter,
    int number,
    int* loc_at,
    bool* box)
{
    struct EntityModel const* const look = EntityModels_FindByNumber(&world->entity_models, number);
    struct PaintedEntity const where = WorldPainter_GetPaintedEntity(painter, look);

    *box = where.kind == ENTITY_MODEL_PLAYER || where.kind == ENTITY_MODEL_ITEM;
    if( where.kind == ENTITY_MODEL_PLAYER )
        return GameWorld_GetPlayer(world, where.pool_index)->element_id;
    if( where.kind == ENTITY_MODEL_NPC )
    {
        struct WorldEntity_NPC const* const npc = GameWorld_GetNpc(world, where.pool_index);

        *box = npc->size == 1;
        return npc->element_id;
    }
    if( where.kind == ENTITY_MODEL_LOC )
        *loc_at = where.pool_index;
    return look->entity;
}

static struct WorldEntity_Scenery const*
find_loc_at_place(
    struct GameWorld const* world,
    int view,
    int at)
{
    struct World const* const map = GameWorld_GetMap(world, view);

    return map ? GameWorld_GetLoc(map, at) : NULL;
}

static int
make_loc_place_id(int at)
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
hit_test_command(
    struct GameWorld* world,
    struct PickView const* seen,
    struct PaintersElementCommand const* command,
    int view,
    int const point[2],
    struct PickCandidates* found)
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
        !Scene_FindInstance(seen->scene, command->_element_id, &model.model, &model.position) )
        return;
    if( view != WORLDVIEW_ROOT )
        model.position = PictureDeck_TransformPosition(&seen->decks[view], &model.position);
    if( is_moving(command) )
        hit.element_id = find_moving_entity(
            world, seen->painter, command->_entity._bf_entity, &loc, &model.pick_aabb);
    model.position.x -= seen->eye_x;
    model.position.y -= seen->eye_y;
    model.position.z -= seen->eye_z;
    if( !is_hit(Scene_GetToriDrawScene(seen->scene), seen->world, &model, point) )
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
        loc = PainterMap_FindLoc(seen->drawn[view], command->_element_id);
    if( loc >= 0 )
        hit.element_id = make_loc_place_id(loc);
    else if( !ground && !is_moving(command) )
        return; /* the map has changed under it: another loc is there, and not to be seen yet */
    found->locs[hits->count] = loc >= 0 && find_loc_at_place(world, view, loc)
                                   ? find_loc_at_place(world, view, loc)->element_id
                                   : 0;
    /* A thing is nearer than the ground that it stands on. */
    found->far[hits->count] = 2 * ((model.position.x >> 7) * (model.position.x >> 7) +
                                   (model.position.z >> 7) * (model.position.z >> 7)) +
                              ground;
    hits->items[hits->count++] = hit;
}

/* The list of a renderer that tests depth has no order: the farthest first. */
static void
sort_far_to_near(struct PickCandidates* found)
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
hit_test_draw_list(
    struct GameWorld* world,
    struct PickView const* seen,
    int const point[2],
    struct PickCandidates* found)
{
    struct ToriDraw_Scene* const scene = Scene_GetToriDrawScene(seen->scene);
    int view = WORLDVIEW_ROOT;

    ToriDraw_ScenePrepareProjectionCamera(scene, &seen->world->camera);
    for( int i = 0; i < seen->listed->command_count; i++ )
    {
        struct PaintersElementCommand const* const at = &seen->listed->commands[i];

        if( at->_bf_kind == PNTR_CMD_BEGIN_WORLD )
            view = (int)at->_entity._bf_entity;
        else if( at->_bf_kind == PNTR_CMD_END_WORLD )
            view = seen->decks[view].parent;
        else
            hit_test_command(world, seen, at, view, point, found);
    }
    ToriDraw_SceneClearProjectionCamera(scene);
}

struct WorldEntity_Scenery const*
PointerPicks_FindLoc(
    struct PointerPicks const* picked,
    struct GameWorld* world,
    int entity,
    int* view)
{
    struct WorldEntity_Scenery const* loc;

    assert(view);

    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const item = &picked->set.items[i];

        if( item->type != WORLD_PICK_SCENERY || picked->locs[i] != entity )
            continue;
        loc = find_loc_at_place(world, item->view_id, ToriDraw_ElementIndexOfRaw(item->element_id));
        *view = item->view_id;
        return loc && loc->element_id == entity ? loc : NULL;
    }
    return GameWorld_FindLocByEntityId(world, entity, view);
}

void
PointerPicks_UseV3LocIds(
    struct PointerPicks const* picked,
    struct GameWorld* world)
{
    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const item = &picked->set.items[i];

        if( item->type == WORLD_PICK_SCENERY )
            GameWorld_ReplaceLocEntityId(
                world,
                item->view_id,
                ToriDraw_ElementIndexOfRaw(item->element_id),
                picked->locs[i],
                item->element_id);
    }
}

void
PointerPicks_RestoreLocIds(
    struct PointerPicks const* picked,
    struct GameWorld* world)
{
    for( int i = 0; i < picked->set.count; i++ )
    {
        struct World_Picked const* const item = &picked->set.items[i];

        if( item->type == WORLD_PICK_SCENERY )
            GameWorld_ReplaceLocEntityId(
                world,
                item->view_id,
                ToriDraw_ElementIndexOfRaw(item->element_id),
                item->element_id,
                picked->locs[i]);
    }
}

/* v3 says what each is, on which tile, and leaves out what the player cannot reach from their
 * floor. */
static void
classify_hits(
    struct PointerPicks* picked,
    struct GameWorld* world,
    struct PickCandidates const* found)
{
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(world);
    struct V3World const v3 = GameWorld_GetV3World(world);

    for( int i = 0; i < found->hits.count; i++ )
        if( found->locs[i] )
            GameWorld_ReplaceLocEntityId(
                world,
                found->hits.items[i].view_id,
                ToriDraw_ElementIndexOfRaw(found->hits.items[i].element_id),
                found->locs[i],
                found->hits.items[i].element_id);
    ToriRS_PickHitsClassifyViews(
        v3.root,
        v3.views,
        v3.boats,
        GameWorld_GetPlayerBoat(world),
        &found->hits,
        me ? GameWorld_GetPlayerLevel(world) : -1,
        &picked->set,
        &picked->tile);
    for( int i = 0; i < picked->set.count; i++ )
        for( int j = 0; j < found->hits.count; j++ )
            if( found->locs[j] && found->hits.items[j].view_id == picked->set.items[i].view_id &&
                found->hits.items[j].element_id == picked->set.items[i].element_id )
                picked->locs[i] = found->locs[j];
    for( int i = 0; i < found->hits.count; i++ )
        if( found->locs[i] )
            GameWorld_ReplaceLocEntityId(
                world,
                found->hits.items[i].view_id,
                ToriDraw_ElementIndexOfRaw(found->hits.items[i].element_id),
                found->hits.items[i].element_id,
                found->locs[i]);
}

/* An item whose picture is not here yet can be taken all the same: it lies on the tile that is
 * nearest. */
static void
add_items_without_model(
    struct PointerPicks* picked,
    struct GameWorld* world)
{
    struct ToriRS_PickResult const* const tile = &picked->tile;
    struct World const* const map = GameWorld_GetRootMap(world);
    struct WorldEntity_ObjStack const* item;

    if( !tile->hover_tile_valid )
        return;
    for( int at = -1; (item = GameWorld_NextItem(map, &at)); )
    {
        struct EntityModel const* const look =
            EntityModels_FindModel(&world->entity_models, item->element_id);

        if( item->grid_position.x == tile->hover_tile_x &&
            item->grid_position.z == tile->hover_tile_z &&
            item->grid_position.level == GameWorld_GetPlayerLevel(world) &&
            !(look && look->instance) )
            World_PickSetAdd(
                &picked->set,
                item->element_id,
                WORLD_PICK_OBJSTACK,
                item->grid_position.x,
                item->grid_position.z,
                item->grid_position.level,
                WORLDVIEW_ROOT);
    }
}

void
PointerPicks_Clear(struct PointerPicks* picked)
{
    assert(picked);
    World_PickSetReset(&picked->set);
    memset(&picked->tile, 0, sizeof(picked->tile));
}

void
PointerPicks_HitTest(
    struct PointerPicks* picked,
    struct GameWorld* world,
    struct PickView const* view,
    int x,
    int y)
{
    int const point[2] = { x, y };
    struct PickCandidates found;

    assert(picked);
    assert(world);
    assert(view);
    PointerPicks_Clear(picked);
    found.hits.count = 0;
    hit_test_draw_list(world, view, point, &found);
    if( view->in_no_order )
        sort_far_to_near(&found);
    classify_hits(picked, world, &found);
    add_items_without_model(picked, world);
}

void
PointerPicks_ReplaceMenuLocIds(
    struct PointerPicks const* picked,
    struct UIMinimenu* menu)
{
    assert(picked);
    assert(menu);
    for( int i = 0; i < menu->option_count; i++ )
    {
        struct UIMinimenuPick* const pick = &menu->options[i].pick;

        for( int j = 0; pick->kind == UI_MINIMENU_PICK_SCENERY && j < picked->set.count; j++ )
        {
            struct World_Picked const* const item = &picked->set.items[j];

            if( item->type != WORLD_PICK_SCENERY || item->view_id != pick->view_id ||
                item->element_id != pick->id )
                continue;
            pick->id = picked->locs[j];
            break;
        }
    }
}
