#include "painter/world_painter.h"

#include "engine/world_builder/world_paint.h"
#include "painter/painter_internal.h"
#include "painters/scene_occluders.h"
#include "world/world.h"

#include <assert.h>

#define REMOVES_ROOF 0x4
/* From this pitch on it looks down onto the roofs, and not through what is on the way. */
#define LOOKS_THROUGH_BELOW 310
/* A cutscene's eye this high over the ground is over the roofs. */
#define OVER_ROOFS 800

/* The highest level that is drawn. */
static int
top_level(
    struct World const* world,
    struct WorldPainterView const* view)
{
    struct ToriDraw_Position const* const eye = &view->still.pos;
    int const level = view->player_level;
    int const x = view->player_x >> 7;
    int const z = view->player_z >> 7;
    int const eye_x = eye->x >> 7;
    int const eye_z = eye->z >> 7;
    int const size = world->_scene_size;

    if( !view->has_player || view->aboard )
        return 3;
    if( view->hides_roofs )
        return level;
    if( view->by_server )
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
    return view->still.camera.pitch < LOOKS_THROUGH_BELOW
               ? World_RoofLevelAlongLine(world, level, eye_x, eye_z, x, z)
               : 3;
}

/* The rows of tiles that the view's frustum meets. */
static void
set_frustum(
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
nearest_tile(
    struct World const* world,
    int fine)
{
    int const tile = fine >> 7;

    return tile < 0 ? 0 : tile >= world->_scene_size ? world->_scene_size - 1 : tile;
}

void
WorldPainter_Paint(
    struct World* world,
    struct WorldPaint* on,
    struct Looks* looks,
    struct Scene const* scene,
    struct WorldPainterView const* view,
    struct PaintersBuffer* list)
{
    struct WorldPictureCamera const* const eye = &view->eye;
    struct Painter* const grid = on->painter;
    struct SceneOccluders* const occluders = painter_get_occluders(grid);
    int const x = nearest_tile(world, eye->pos.x);
    int const z = nearest_tile(world, eye->pos.z);
    int const top = top_level(world, view);
    struct Put const put = {
        .world = world,
        .actors = world,
        .grid = grid,
        .looks = looks,
        .scene = scene,
        .level = view->has_player ? view->player_level : 0,
        .picture = view,
    };

    assert(looks);
    assert(scene);
    assert(list);
    WorldPainter_PutEntities(&put);
    if( view->boats )
        WorldPainter_AttachDecks(&put, eye->pos.x, eye->pos.z);
    painter_set_camera_angles(grid, eye->camera.pitch, eye->camera.yaw);
    painter_set_level_mask(grid, (uint8_t)((1 << (top + 1)) - 1));
    painter_set_draw_distance(grid, view->distance);
    painter_set_draw_center(grid, -1, -1); /* the eye's tile */
    set_frustum(world, grid, view);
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
    if( view->depth )
        painter_collect_visible_depth(grid, list, x, z, 0);
    else
        painter_paint_bucket(grid, list, x, z, 0);
    if( !view->depth && view->boats )
        WorldPainter_SortWater(view->boats, list);
}
