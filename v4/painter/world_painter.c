#include "painter/world_painter.h"

#include "mem/torirs_mem.h"
#include "painter/painter_internal.h"
#include "painters/scene_occluders.h"
#include "world/world.h"

#include <assert.h>
#include <string.h>

struct WorldPainter*
WorldPainter_New(void)
{
    struct WorldPainter* const p = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(*p));

    assert(p);
    return p;
}

void
WorldPainter_Free(struct WorldPainter* p)
{
    if( !p )
        return;
    ToriMem_Free(ToriMem_Render(), p->occupied_in);
    ToriMem_Free(ToriMem_Render(), p->players);
    ToriMem_Free(ToriMem_Render(), p->entities);
    ToriMem_Free(ToriMem_Render(), p);
    WorldPainter_FreeScratch();
}

/* ---- which entities it has painted, and where ---- */

/* As long as `least`, the new end empty. */
static void*
grow_array(
    void* items,
    int* count,
    int least,
    size_t size)
{
    int more = *count ? *count : 64;
    char* grown = items;

    if( least <= *count )
        return items;
    while( more < least )
        more *= 2;
    grown = ToriMem_Realloc(ToriMem_Render(), items, (size_t)more * size);
    assert(grown);
    memset(grown + (size_t)*count * size, 0, (size_t)(more - *count) * size);
    *count = more;
    return grown;
}

void
WorldPainter_RecordEntity(
    struct WorldPainter* p,
    int number,
    struct PaintedEntity const* where)
{
    p->entities = grow_array(p->entities, &p->entity_count, number + 1, sizeof(*p->entities));
    p->entities[number] = (struct RecordedEntity){ p->picture, *where };
}

void
WorldPainter_RecordPlayer(
    struct WorldPainter* p,
    int at,
    int entity)
{
    p->players = grow_array(p->players, &p->player_count, at + 1, sizeof(*p->players));
    p->players[at] = (struct PaintedPlayer){ p->picture, entity };
}

struct PaintedEntity
WorldPainter_GetPaintedEntity(
    struct WorldPainter const* p,
    struct EntityModel const* look)
{
    assert(p);
    assert(look);
    if( look->number < p->entity_count && p->entities[look->number].picture == p->picture )
        return p->entities[look->number].where;
    assert(look->kind != ENTITY_MODEL_NONE);
    return (struct PaintedEntity){ look->kind, look->pool_index, -1, look->view };
}

bool
WorldPainter_IsPlayerPainted(
    struct WorldPainter const* p,
    int at,
    int entity)
{
    assert(p);
    return at < p->player_count && p->players[at].picture == p->picture &&
           p->players[at].entity == entity;
}

static void
begin_picture(
    struct WorldPainter* p,
    int side)
{
    p->picture++;
    if( p->side == side )
        return;
    ToriMem_Free(ToriMem_Render(), p->occupied_in);
    p->occupied_in =
        ToriMem_Calloc(ToriMem_Render(), (size_t)side * (size_t)side, sizeof(*p->occupied_in));
    assert(p->occupied_in);
    p->side = side;
}

/* ---- the picture ---- */

#define REMOVES_ROOF 0x4
/* From this pitch on it looks down onto the roofs, and not through what is on the way. */
#define LOOKS_THROUGH_BELOW 310
/* A cutscene's eye this high over the ground is over the roofs. */
#define OVER_ROOFS 800

/* The highest level that is drawn. */
static int
find_top_level(
    struct World const* world,
    struct WorldPainterView const* view)
{
    struct ToriDraw_Position const* const eye = &view->steady_eye.pos;
    int const level = view->player_level;
    int const x = view->player_x >> 7;
    int const z = view->player_z >> 7;
    int const eye_x = eye->x >> 7;
    int const eye_z = eye->z >> 7;
    int const size = world->_scene_size;

    if( !view->has_player || view->is_on_boat )
        return 3;
    if( view->hides_roofs )
        return level;
    if( view->is_cutscene )
    {
        if( eye_x < 0 || eye_z < 0 || eye_x >= size || eye_z >= size )
            return level;
        return World_HeightAt(world, eye->x, eye->z, level) - eye->y >= OVER_ROOFS ||
                       !(World_TileFlagGet(world, eye_x, eye_z, level) & REMOVES_ROOF)
                   ? 3
                   : level;
    }
    if( World_TileFlagGet(world, x, z, level) & REMOVES_ROOF )
        return level;
    return view->steady_eye.camera.pitch < LOOKS_THROUGH_BELOW
               ? World_RoofLevelAlongLine(world, level, eye_x, eye_z, x, z)
               : 3;
}

/* The rows of tiles that the view's frustum meets. */
static void
limit_to_frustum(
    struct World const* world,
    struct Painter* grid,
    struct WorldPainterView const* view)
{
    struct WorldPictureCamera const* const eye = &view->eye;
    int const rows = view->distance + 2 < PAINTERS_CULLSPAN_MAX_DZ ? view->distance + 2
                                                                   : PAINTERS_CULLSPAN_MAX_DZ;
    struct PaintersCullSpanParams const params = {
        .pitch = eye->camera.pitch,
        .yaw = eye->camera.yaw & 0x7ff,
        .eye_height =
            World_HeightAt(world, eye->pos.x, eye->pos.z, view->player_level) - eye->pos.y,
        .y_lo = PCULL_FRUSTUM_Y_START,
        .y_hi = PCULL_FRUSTUM_Y_END,
        .near_clip = eye->camera.near_plane_z,
        .far_clip = view->distance * OCCLUDER_FAR_CLIP_PER_TILE,
        .screen_width = view->width,
        .screen_height = view->height,
        .projection_mode = eye->camera.projection_mode,
        .projection_scale = eye->camera.projection_scale,
        .fov_rpi2048 = eye->camera.fov_rpi2048,
        .dz_min = -rows,
        .dz_max = rows,
    };
    struct PaintersCullSpan span;

    painters_cullspan_build(&span, &params);
    painter_set_cullspan(grid, &span);
}

/* The eye may be past the map's edge. */
static int
clamp_to_map(
    struct World const* world,
    int fine)
{
    int const tile = fine >> 7;

    return tile < 0 ? 0 : tile >= world->_scene_size ? world->_scene_size - 1 : tile;
}

void
WorldPainter_BuildPaintOrder(
    struct WorldPainter* painter,
    struct World const* world,
    struct Painter* grid,
    struct EntityModels const* looks,
    struct WorldPainterView const* view,
    struct PaintersBuffer* list)
{
    struct WorldPictureCamera const* const eye = &view->eye;
    struct SceneOccluders* const occluders = painter_get_occluders(grid);
    int const x = clamp_to_map(world, eye->pos.x);
    int const z = clamp_to_map(world, eye->pos.z);
    int const top = find_top_level(world, view);
    struct PainterPass const put = {
        .painter = painter,
        .world = world,
        .actors = world,
        .grid = grid,
        .entity_models = looks,
        .level = view->has_player ? view->player_level : 0,
        .view_settings = view,
    };

    assert(painter);
    assert(looks);
    assert(list);
    begin_picture(painter, world->_scene_size);
    WorldPainter_AddEntities(&put);
    if( view->boats )
        WorldPainter_AttachDecks(&put, eye->pos.x, eye->pos.z);
    painter_set_camera_angles(grid, eye->camera.pitch, eye->camera.yaw);
    painter_set_level_mask(grid, (uint8_t)((1 << (top + 1)) - 1));
    painter_set_draw_distance(grid, view->distance);
    painter_set_draw_center(grid, -1, -1); /* the eye's tile */
    limit_to_frustum(world, grid, view);
    if( occluders )
        scene_occluders_select_for_camera(
            occluders,
            eye->pos.x,
            eye->pos.y,
            eye->pos.z,
            top,
            view->distance,
            painter_get_cullspan(grid),
            NULL,
            eye->camera.pitch,
            eye->camera.yaw);
    if( view->has_depth_test )
        painter_collect_visible_depth(grid, list, x, z, 0);
    else
        painter_paint_bucket(grid, list, x, z, 0);
    if( !view->has_depth_test && view->boats )
        WorldPainter_SortWaterBeforeBoats(view->boats, list);
}
