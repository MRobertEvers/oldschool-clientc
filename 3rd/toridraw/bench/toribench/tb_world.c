#include "tb_world.h"

#include "painter/painters.h"
#include "toridraw_model.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct TbWorld
{
    const struct TbScene* scene;
    struct Painter* painter;
    struct PaintersBuffer* buffer;
    struct PaintersCullMap* no_cull;
    struct PaintersCullSpan span;
    struct TbCamera camera;
    int32_t* terrain;
    /** Ground item of each tile. */
    int* ground;
};

static const struct
{
    const char* name;
    int (*paint)(
        struct Painter*,
        struct PaintersBuffer*,
        int,
        int,
        int);
} g_traversals[TB_TRAVERSAL_COUNT] = {
    [TB_TRAVERSAL_BUCKET] = { "bucket",            painter_paint_bucket          },
    [TB_TRAVERSAL_WORLD3D] = { "world3d",           painter_paint_world3d         },
    [TB_TRAVERSAL_PAINT3] = { "distance-metric-3", painter_paint3                },
    [TB_TRAVERSAL_PAINT4] = { "distance-metric-4", painter_paint4                },
    [TB_TRAVERSAL_VISIBLE] = { "visible-only",      painter_collect_visible_depth },
};

const char*
tb_traversal_name(enum TbTraversal traversal)
{
    assert(traversal < TB_TRAVERSAL_COUNT);
    return g_traversals[traversal].name;
}

static int
element_id(
    enum ToriDraw_ElementKind kind,
    int index)
{
    return (int)ElementId_Raw(ElementId_Make(kind, index));
}

static void
add_to_painter(
    struct TbWorld* w,
    int index)
{
    const struct TbItem* it = &w->scene->items[index];
    int const id = element_id(
        it->kind == TB_ITEM_MOVER ? TORIDRAW_ELEMENT_KIND_NPC : TORIDRAW_ELEMENT_KIND_SCENERY,
        index);
    if( it->kind == TB_ITEM_WALL )
        painter_add_wall(
            w->painter,
            it->tile_x,
            it->tile_z,
            it->level,
            id,
            it->second_wall ? WALL_B : WALL_A,
            it->wall_side);
    else
        painter_add_normal_scenery(
            w->painter,
            it->tile_x,
            it->tile_z,
            it->level,
            id,
            it->size,
            it->size,
            -it->model->bounds_cylinder.min_y);
}

struct TbWorld*
tb_world_new(const struct TbScene* scene)
{
    struct TbWorld* w;
    int n, cells;
    assert(scene);
    assert(scene->heights);
    w = calloc(1, sizeof(*w));
    assert(w);
    n = scene->tiles;
    cells = n * n * TB_SCENE_LEVELS;
    w->scene = scene;
    w->painter = painter_new(
        n,
        n,
        TB_SCENE_LEVELS,
        PAINTER_NEW_CTX_BUCKET | PAINTER_NEW_CTX_WORLD3D | PAINTER_NEW_CTX_DISTMETRIC);
    assert(w->painter);
    w->buffer = painter_buffer_new();
    w->no_cull = painters_cullmap_new_nocull();
    w->terrain = malloc((size_t)cells * sizeof(*w->terrain));
    w->ground = malloc((size_t)(n * n) * sizeof(*w->ground));
    assert(w->terrain);
    assert(w->ground);
    for( int i = 0; i < cells; i++ )
        w->terrain[i] = i < n * n ? element_id(TORIDRAW_ELEMENT_KIND_TERRAIN, i) : -1;
    painter_bind_terrain(w->painter, w->terrain, scene->heights, n + 1, n + 1);
    painter_set_cullmap(w->painter, w->no_cull);
    painter_set_draw_distance(w->painter, n);
    for( int level = 1; level < TB_SCENE_LEVELS; level++ )
        for( int z = 0; z < n; z++ )
            for( int x = 0; x < n; x++ )
                painter_tile_set_terrain_levels(w->painter, x, z, level, 0);
    for( int i = 0; i < scene->item_count; i++ )
    {
        const struct TbItem* it = &scene->items[i];
        if( it->kind == TB_ITEM_GROUND )
            w->ground[it->tile_z * n + it->tile_x] = i;
        else if( it->kind != TB_ITEM_MOVER )
            add_to_painter(w, i);
    }
    painter_mark_static_count(w->painter);
    tb_world_refresh_movers(w);
    return w;
}

void
tb_world_free(struct TbWorld* w)
{
    if( !w )
        return;
    painter_free(w->painter);
    painter_buffer_free(w->buffer);
    painters_cullmap_free(w->no_cull);
    free(w->terrain);
    free(w->ground);
    free(w);
}

void
tb_world_set_camera(
    struct TbWorld* w,
    const struct TbCamera* camera,
    int projection_scale,
    int width,
    int height)
{
    assert(w);
    assert(camera);
    w->camera = *camera;
    painter_set_camera_angles(w->painter, camera->pitch, camera->yaw);
    if( w->scene->mode == TB_SCENE_PARALLEL )
        painter_set_cullspan(w->painter, NULL);
    else
    {
        struct PaintersCullSpanParams const p = {
            .pitch = camera->pitch,
            .yaw = camera->yaw,
            .eye_height = -camera->y,
            .y_lo = PCULL_FRUSTUM_Y_START,
            .y_hi = PCULL_FRUSTUM_Y_END,
            .near_clip = 50,
            .far_clip = 1 << 14,
            .screen_width = width,
            .screen_height = height,
            .projection_mode = TORIDRAW_PROJECTION_MODE_SCALE,
            .projection_scale = projection_scale,
            .dz_min = -PAINTERS_CULLSPAN_MAX_DZ,
            .dz_max = PAINTERS_CULLSPAN_MAX_DZ,
        };
        painters_cullspan_build(&w->span, &p);
        painter_set_cullspan(w->painter, &w->span);
    }
}

void
tb_world_refresh_movers(struct TbWorld* w)
{
    assert(w);
    painter_reset_to_static(w->painter);
    painter_dynamics_begin(w->painter);
    for( int i = 0; i < w->scene->item_count; i++ )
        if( w->scene->items[i].kind == TB_ITEM_MOVER )
            add_to_painter(w, i);
    painter_dynamics_commit(w->painter);
}

void
tb_world_order(
    struct TbWorld* w,
    enum TbTraversal traversal)
{
    assert(w);
    assert(traversal < TB_TRAVERSAL_COUNT);
    g_traversals[traversal].paint(w->painter, w->buffer, w->camera.tile_x, w->camera.tile_z, 0);
}

int
tb_world_read(
    const struct TbWorld* w,
    int* items,
    int capacity)
{
    int count = 0;
    assert(w);
    assert(items);
    for( int i = 0; i < w->buffer->command_count; i++ )
    {
        const struct PaintersElementCommand* c = &w->buffer->commands[i];
        int item = -1;
        if( c->_bf_kind == PNTR_CMD_TERRAIN && c->_terrain._bf_terrain_y == 0 )
            item = w->ground
                       [(int)c->_terrain._bf_terrain_z * w->scene->tiles +
                        (int)c->_terrain._bf_terrain_x];
        else if( c->_bf_kind == PNTR_CMD_ELEMENT )
            item = (int)c->_entity._bf_entity;
        if( item < 0 )
            continue;
        assert(count < capacity);
        items[count++] = item;
    }
    return count;
}
