#include "tb_draw.h"

#include "toridraw_hsl16.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Views ------------------------------------------------------------- */

static struct TbDraw*
draw_array(int count)
{
    struct TbDraw* p = malloc((size_t)(count ? count : 1) * sizeof(*p));
    assert(p);
    return p;
}

static struct TbDraw
make_draw(
    const struct TbView* view,
    const struct TbCamera* camera,
    const struct TbItem* item)
{
    struct TbDraw d;
    memset(&d, 0, sizeof(d));
    d.handle.kind = view->scene->mode == TB_SCENE_HD && item->model->texture_render_types
                        ? TORIDRAWMK_MODEL_HD
                        : TORIDRAWMK_MODEL;
    d.handle.u.model.model = item->model;
    d.depth_handle = d.handle;
    d.position.x = item->x - camera->x;
    d.position.y = item->y - camera->y;
    d.position.z = item->z - camera->z;
    d.position.yaw = item->yaw;
    d.viewport.width = view->width;
    d.viewport.height = view->height;
    d.viewport.stride = view->width;
    d.viewport.x_center = view->width / 2;
    d.viewport.y_center = view->height / 2;
    d.viewport.clip_right = view->width;
    d.viewport.clip_bottom = view->height;
    return d;
}

static void
order_near_first(struct TbView* view)
{
    /* The painter's list backwards: nearest model first. */
    for( int i = 0; i < view->draw_count; i++ )
        view->draws[TB_ORDER_NEAR_FIRST][i] =
            view->draws[TB_ORDER_PAINTER][view->draw_count - 1 - i];
}

static void
make_depth_twins(
    struct TbView* view,
    const int* items)
{
    const struct TbScene* s = view->scene;
    int count = 0;
    for( int i = 0; i < view->draw_count; i++ )
        count += s->items[items[i]].depth_tested;
    view->depth_twins = calloc((size_t)(count ? count : 1), sizeof(*view->depth_twins));
    assert(view->depth_twins);
    for( int i = 0; i < view->draw_count; i++ )
    {
        const struct TbItem* item = &s->items[items[i]];
        struct ToriDraw_Model* twin;
        if( !item->depth_tested )
            continue;
        /* Shares every array with the original; only the flag differs. */
        twin = &view->depth_twins[view->depth_twin_count++];
        *twin = *item->model;
        twin->flags |= TORIDRAW_MODEL_FLAG_ZBUFFER;
        view->draws[TB_ORDER_PAINTER][i].depth_handle.u.model.model = twin;
    }
}

/* Icons: each model alone in a cell, turned a little and seen from above. */
#define ICON_CELL_WIDTH 45
#define ICON_CELL_HEIGHT 42

static void
layout_icons(struct TbView* view)
{
    int const columns = view->width / ICON_CELL_WIDTH, rows = view->height / ICON_CELL_HEIGHT;
    for( int i = 0; i < view->draw_count; i++ )
    {
        struct TbDraw* d = &view->draws[TB_ORDER_PAINTER][i];
        const struct ToriDraw_BoundsCylinder* bounds = &d->handle.u.model.model->bounds_cylinder;
        int const reach = bounds->min_z_depth_any_rotation;
        int const left = i % columns * ICON_CELL_WIDTH;
        int const top = i / columns % rows * ICON_CELL_HEIGHT;
        /* Straight down the view, so that the model turns upright. */
        float const tilt = (float)view->camera.pitch * 6.28318530718f / 2048;
        float const away = (float)(300 + reach * 13);
        d->position.x = 0;
        d->position.y = (int)(away * sinf(tilt)) - (bounds->min_y + bounds->max_y) / 2;
        d->position.z = (int)(away * cosf(tilt));
        d->viewport.x_center = left + ICON_CELL_WIDTH / 2;
        d->viewport.y_center = top + ICON_CELL_HEIGHT / 2;
        d->viewport.clip_left = left;
        d->viewport.clip_top = top;
        d->viewport.clip_right = left + ICON_CELL_WIDTH;
        d->viewport.clip_bottom = top + ICON_CELL_HEIGHT;
        d->depth_handle = d->handle;
    }
}

struct TbView*
tb_view_new(
    const struct TbScene* scene,
    struct TbWorld* world,
    int camera,
    int width,
    int height)
{
    struct TbView* view;
    const struct TbCamera* at;
    int* items;
    int const capacity = scene->item_count * 2;

    assert(scene);
    assert(camera >= 0);
    assert(camera < scene->camera_count);
    at = &scene->cameras[camera];
    view = calloc(1, sizeof(*view));
    assert(view);
    items = malloc((size_t)capacity * sizeof(*items));
    assert(items);
    view->scene = scene;
    view->width = width;
    view->height = height;
    view->camera.projection_mode = scene->mode == TB_SCENE_PARALLEL
                                       ? TORIDRAW_PROJECTION_MODE_PARALLEL
                                       : TORIDRAW_PROJECTION_MODE_SCALE;
    view->camera.projection_scale =
        (scene->projection_scale ? scene->projection_scale : TORIDRAW_PROJECTION_SCALE_DEFAULT) *
        width / TB_WIDTH;
    view->camera.parallel_zoom16 = 18000;
    view->camera.near_plane_z = 50;
    /* Without a divide by depth there is nothing for a perspective texture to
     * correct: affine is exact. */
    view->camera.texture_affine = scene->mode == TB_SCENE_PARALLEL;
    view->camera.pitch = at->pitch;
    view->camera.yaw = at->yaw;

    if( scene->mode == TB_SCENE_ICONS )
    {
        view->draw_count = scene->item_count;
        for( int i = 0; i < scene->item_count; i++ )
            items[i] = i;
    }
    else
    {
        assert(world);
        tb_world_set_camera(world, at, view->camera.projection_scale, width, height);
        tb_world_order(world, TB_TRAVERSAL_BUCKET);
        view->draw_count = tb_world_read(world, items, capacity);
    }
    for( int o = 0; o < TB_ORDER_COUNT; o++ )
        view->draws[o] = draw_array(view->draw_count);
    for( int i = 0; i < view->draw_count; i++ )
        view->draws[TB_ORDER_PAINTER][i] = make_draw(view, at, &scene->items[items[i]]);
    make_depth_twins(view, items);
    if( scene->mode == TB_SCENE_ICONS )
        layout_icons(view);
    order_near_first(view);

    view->translucent = draw_array(view->draw_count);
    for( int i = 0; i < view->draw_count; i++ )
        if( view->draws[TB_ORDER_PAINTER][i].handle.u.model.model->face_alphas )
            view->translucent[view->translucent_count++] = view->draws[TB_ORDER_PAINTER][i];

    if( scene->mode == TB_SCENE_ICONS )
        memcpy(
            view->draws[TB_ORDER_VISIBLE],
            view->draws[TB_ORDER_PAINTER],
            (size_t)view->draw_count * sizeof(struct TbDraw));
    else
    {
        int count;
        tb_world_order(world, TB_TRAVERSAL_VISIBLE);
        count = tb_world_read(world, items, capacity);
        assert(count == view->draw_count);
        for( int i = 0; i < count; i++ )
            view->draws[TB_ORDER_VISIBLE][i] = make_draw(view, at, &scene->items[items[i]]);
    }
    free(items);
    return view;
}

void
tb_view_free(struct TbView* view)
{
    if( !view )
        return;
    for( int o = 0; o < TB_ORDER_COUNT; o++ )
        free(view->draws[o]);
    free(view->translucent);
    free(view->depth_twins);
    free(view);
}

/* ---- Pipelines --------------------------------------------------------- */

#define SD_TABLE(id, projection_, sort_, raster_)                                                  \
    static void id(const struct TbLaneApi* lane, struct ToriDraw_Kernel* t)                        \
    {                                                                                              \
        t->projection = lane->projection_;                                                         \
        t->face_sort = lane->sort_;                                                                \
        t->raster = lane->raster_;                                                                 \
        t->frame = lane->frame_per_model;                                                          \
    }
SD_TABLE(
    painter,
    projection_prepared,
    sort_bitonic_radix,
    sd_branching)
SD_TABLE(
    painter_bucket,
    projection_prepared,
    sort_bucket,
    sd_branching)
SD_TABLE(
    painter_perface,
    projection_prepared,
    sort_bitonic_radix,
    sd_branching_perface)
SD_TABLE(
    painter_portable,
    projection_portable,
    sort_bitonic_radix,
    sd_branching)
SD_TABLE(
    painter_smooth,
    projection_prepared,
    sort_bitonic_radix,
    sd_smooth_branching)
SD_TABLE(
    segment,
    projection_prepared,
    sort_bitonic_radix,
    sd_segment)
SD_TABLE(
    segment_smooth,
    projection_prepared,
    sort_bitonic_radix,
    sd_smooth_segment)
SD_TABLE(
    compat,
    projection_prepared,
    sort_bitonic_radix,
    sd_compat_flat)
SD_TABLE(
    depth,
    projection_prepared,
    sort_bitonic_radix,
    sd_zbuffered)
SD_TABLE(
    depth_smooth,
    projection_prepared,
    sort_bitonic_radix,
    sd_smooth_zbuffered)

#define LIBRARY_TABLE(id, table_)                                                                  \
    static void id(const struct TbLaneApi* lane, struct ToriDraw_Kernel* t)                        \
    {                                                                                              \
        *t = *lane->table_;                                                                        \
    }
LIBRARY_TABLE(
    depth_two_pass,
    table_depth_opaque)
LIBRARY_TABLE(
    client_depth,
    table_client_opaque)
LIBRARY_TABLE(
    gpu,
    table_gpu)
LIBRARY_TABLE(
    sprite_baker,
    table_sprite_baker)

#define HD_TABLE(id, raster_)                                                                      \
    static void id(const struct TbLaneApi* lane, struct ToriDraw_Kernel* t)                        \
    {                                                                                              \
        t->projection = lane->projection_prepared;                                                 \
        t->face_sort = lane->sort_bitonic_radix;                                                   \
        t->raster_hd = lane->raster_;                                                              \
        t->frame = lane->frame_per_model;                                                          \
    }
HD_TABLE(
    hd,
    hd_branching)
HD_TABLE(
    hd_segment,
    hd_segment)
HD_TABLE(
    hd_depth,
    hd_zbuffered)

// clang-format off
const struct TbPipeline g_tb_pipelines[] = {
    /* name, group, kind, order, kernel objects, table */
    { "painter", "painter", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.branching projection.prepared facesort.bitonic_radix table.software_painter", painter },
    { "painter, bucket sort", "painter", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "facesort.bucket", painter_bucket },
    { "painter, full-size scene", "painter", TB_PIPELINE_SD_FULL_SCENE, TB_ORDER_PAINTER,
      "facesort.bucket", painter_bucket },
    { "painter, face by face", "painter", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.branching_perface", painter_perface },
    { "painter, portable projection", "painter", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "projection.portable", painter_portable },
    { "smooth painter", "smooth", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.smooth_branching", painter_smooth },
    { "segment", "segment", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.segment table.software_segment", segment },
    { "smooth segment", "smooth-segment", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.smooth_segment", segment_smooth },
    { "flat fills", "compat", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.compat_flat table.software_compat", compat },
    { "painter, depth-tested models", "mixed", TB_PIPELINE_SD_MIXED, TB_ORDER_PAINTER,
      "sd.zbuffered", painter },
    { "depth, one pass", "depth", TB_PIPELINE_DEPTH_ONE_PASS, TB_ORDER_VISIBLE,
      "table.software_zbuffered", depth },
    { "depth, one pass, smooth", "depth", TB_PIPELINE_DEPTH_ONE_PASS, TB_ORDER_VISIBLE,
      "sd.zbuffered", depth_smooth },
    { "depth, two passes", "depth", TB_PIPELINE_DEPTH_TWO_PASS, TB_ORDER_VISIBLE,
      "sd.zbuffered", depth_two_pass },
    { "depth, two passes, near first", "depth", TB_PIPELINE_DEPTH_TWO_PASS, TB_ORDER_NEAR_FIRST,
      "sd.zbuffered", depth_two_pass },
    { "client depth", "client-depth", TB_PIPELINE_CLIENT_DEPTH, TB_ORDER_PAINTER,
      "sd.zbuffered_osrs projection.zbuf_osrs table.software_zbuffered_osrs", client_depth },
    { "client depth, near first", "client-depth", TB_PIPELINE_CLIENT_DEPTH, TB_ORDER_NEAR_FIRST,
      "sd.zbuffered_osrs", client_depth },
    { "hd painter", "hd", TB_PIPELINE_HD, TB_ORDER_PAINTER,
      "hd.branching table.hd_painter", hd },
    { "hd segment", "hd-segment", TB_PIPELINE_HD, TB_ORDER_PAINTER,
      "hd.segment", hd_segment },
    { "hd depth", "hd-depth", TB_PIPELINE_HD_DEPTH, TB_ORDER_PAINTER,
      "hd.zbuffered table.hd_zbuffered", hd_depth },
    { "no raster (GPU)", "gpu", TB_PIPELINE_NO_RASTER, TB_ORDER_PAINTER,
      "sd.gpu table.gpu", gpu },
    { "sprite baker", "icons", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "table.sprite_baker", sprite_baker },
    { "painter at icon size", "icons", TB_PIPELINE_SD, TB_ORDER_PAINTER,
      "sd.branching", painter },
};
// clang-format on
const int g_tb_pipeline_count = (int)(sizeof(g_tb_pipelines) / sizeof(g_tb_pipelines[0]));

bool
tb_pipeline_suits(
    const struct TbPipeline* p,
    const struct TbScene* scene)
{
    bool const icons = strcmp(p->group, "icons") == 0;
    bool const wants_hd = p->kind == TB_PIPELINE_HD || p->kind == TB_PIPELINE_HD_DEPTH;
    assert(scene);
    if( scene->mode == TB_SCENE_ICONS || icons )
        return scene->mode == TB_SCENE_ICONS && icons;
    if( scene->mode == TB_SCENE_HD || wants_hd )
        return scene->mode == TB_SCENE_HD && wants_hd;
    if( p->kind == TB_PIPELINE_SD_MIXED )
        return strcmp(scene->name, "lair") == 0;
    /* The client's float projection is a perspective one. */
    if( scene->mode == TB_SCENE_PARALLEL )
        return p->kind != TB_PIPELINE_CLIENT_DEPTH;
    return true;
}

static bool
uses_depth(const struct TbPipeline* p)
{
    return p->kind == TB_PIPELINE_DEPTH_ONE_PASS || p->kind == TB_PIPELINE_DEPTH_TWO_PASS ||
           p->kind == TB_PIPELINE_CLIENT_DEPTH;
}

void
tb_run_init(
    struct TbRun* run,
    const struct TbLaneApi* lane,
    const struct TbPipeline* pipeline,
    const struct TbTextures* textures,
    int width,
    int height)
{
    assert(run);
    assert(lane);
    assert(pipeline);
    assert(textures);
    memset(run, 0, sizeof(*run));
    run->lane = lane;
    run->pipeline = pipeline;
    run->textures = textures;
    run->width = width;
    run->height = height;
    run->table.name = pipeline->name;
    pipeline->assemble(lane, &run->table);
    if( pipeline->kind == TB_PIPELINE_DEPTH_TWO_PASS )
        run->translucent_table = *lane->table_depth_translucent;
    if( pipeline->kind == TB_PIPELINE_CLIENT_DEPTH )
        run->translucent_table = *lane->table_client_translucent;
    for( int i = 0; i < TB_TEXTURE_COUNT; i++ )
    {
        run->registered[i].texels = (int*)textures->base[i];
        run->registered[i].width = TB_TEXTURE_SIZE;
        run->registered[i].height = TB_TEXTURE_SIZE;
        run->registered[i].opaque = !tb_texture_has_holes(i);
        run->registered[i].borrowed_texels = true;
    }
}

static void
ensure(
    struct TbRun* run,
    const struct ToriDraw_Kernel* table)
{
    const char* why = NULL;
    bool const ready = run->lane->ensure_scratch(run->scratch, table);
    assert(ready);
    if( run->lane->validate(table, run->scratch, &why) == TORIDRAW_KERNEL_FIT_INCOMPATIBLE )
    {
        fprintf(stderr, "toribench: %s on %s: %s\n", run->pipeline->name, run->lane->name, why);
        abort();
    }
    (void)ready;
}

/*
 * The allocator behind every layout but malloc's. A lane frees through
 * whatever is installed at the time, so this one stays installed for as long as
 * it owns anything, and passes on the pointers that are not its own.
 */
#define LAYOUT_BLOCKS_MAX 4096
static struct
{
    void* given;
    void* base;
} g_blocks[LAYOUT_BLOCKS_MAX];
static int g_block_count;
static struct ToriDraw_Allocator g_before;
static enum TbLayout g_layout;
static int g_layout_index;
static uint8_t* g_arena;
static size_t g_arena_used;

#define LAYOUT_ARENA_BYTES ((size_t)48 << 20)

static void*
layout_malloc(
    size_t size,
    void* user)
{
    size_t const page = 65536;
    /* 13 cache lines on each time: 64 arrays before one repeats in 4 KB. */
    size_t const offset =
        g_layout == TB_LAYOUT_ALIGNED ? 0 : (size_t)(g_layout_index++ * 13 % 64) * 64;
    uint8_t* base;
    uintptr_t at;
    (void)user;
    if( g_layout == TB_LAYOUT_ONE_BLOCK )
    {
        /* On to the next line with the offset this array should have. */
        size_t used = (g_arena_used + 63) & ~(size_t)63;
        used += (offset - used) & 4095;
        assert(used + size <= LAYOUT_ARENA_BYTES);
        g_arena_used = used + size;
        base = NULL;
        at = (uintptr_t)(g_arena + used);
    }
    else
    {
        base = malloc(size + 2 * page);
        assert(base);
        at = (((uintptr_t)base + page - 1) & ~(uintptr_t)(page - 1)) + offset;
    }
    assert(g_block_count < LAYOUT_BLOCKS_MAX);
    g_blocks[g_block_count].given = (void*)at;
    g_blocks[g_block_count++].base = base;
    return (void*)at;
}

static void*
layout_calloc(
    size_t count,
    size_t size,
    void* user)
{
    void* p = layout_malloc(count * size, user);
    memset(p, 0, count * size);
    return p;
}

static void
layout_free(
    void* p,
    void* user)
{
    (void)user;
    for( int i = g_block_count - 1; p && i >= 0; i-- )
        if( g_blocks[i].given == p )
        {
            free(g_blocks[i].base);
            g_blocks[i] = g_blocks[--g_block_count];
            return;
        }
    g_before.free_fn(p, g_before.user);
}

static void*
layout_realloc(
    void* p,
    size_t size,
    void* user)
{
    (void)user;
    for( int i = 0; i < g_block_count; i++ )
        assert(g_blocks[i].given != p || !p);
    return g_before.realloc_fn(p, size, g_before.user);
}

static void
layout_install(const struct TbLaneApi* lane)
{
    struct ToriDraw_Allocator const ours = {
        .malloc_fn = layout_malloc,
        .calloc_fn = layout_calloc,
        .realloc_fn = layout_realloc,
        .free_fn = layout_free,
    };
    g_before = *lane->allocator;
    lane->set_allocator(&ours);
}

static void
layout_remove(const struct TbLaneApi* lane)
{
    struct ToriDraw_Allocator const before = g_before;
    lane->set_allocator(&before);
}

/** The smallest scratch that holds every model of the view. */
static enum ToriDraw_ScratchBufferSize
snug_size(const struct TbView* view)
{
    int most = 0;
    int size = TORIDRAW_SCRATCH_BUFFER_LOW_2K;
    for( int i = 0; i < view->draw_count; i++ )
    {
        const struct ToriDraw_Model* m = view->draws[0][i].handle.u.model.model;
        most = m->vertex_count > most ? m->vertex_count : most;
        most = m->face_count > most ? m->face_count : most;
    }
    while( size < TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K && most > 2048 << size )
        size++;
    return (enum ToriDraw_ScratchBufferSize)size;
}

void
tb_run_place(
    struct TbRun* run,
    const struct TbView* view,
    uint32_t random)
{
    const struct TbPipeline* p;
    bool ready;
    assert(run);
    assert(view);
    p = run->pipeline;
    tb_run_free(run);
    run->padding = malloc(64 + (random % 4096) * 16);
    assert(run->padding);
    if( run->layout != TB_LAYOUT_MALLOC )
    {
        g_layout = run->layout;
        g_layout_index = 0;
        g_arena_used = 0;
        if( run->layout == TB_LAYOUT_ONE_BLOCK && !g_arena )
        {
            uint8_t* raw = malloc(LAYOUT_ARENA_BYTES + 65536);
            assert(raw);
            g_arena = (uint8_t*)(((uintptr_t)raw + 65535) & ~(uintptr_t)65535);
        }
        layout_install(run->lane);
    }
    run->scratch = run->lane->scene_new(
        TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER |
            (p->kind == TB_PIPELINE_SD_FULL_SCENE ? TORIDRAW_SCENE_FULL : TORIDRAW_SCENE_SMALL),
        run->layout == TB_LAYOUT_SNUG || run->layout == TB_LAYOUT_ONE_BLOCK
            ? snug_size(view)
            : TORIDRAW_SCRATCH_BUFFER_VERYHIGH_16K);
    assert(run->scratch);
    for( int i = 0; i < TB_TEXTURE_COUNT; i++ )
    {
        /* The scene owns the header it is given; the texels stay ours. */
        struct ToriDraw_Texture* t = malloc(sizeof(*t));
        assert(t);
        *t = run->registered[i];
        run->lane->set_texture(run->scratch, i, t);
    }
    ensure(run, &run->table);
    if( p->kind == TB_PIPELINE_DEPTH_TWO_PASS || p->kind == TB_PIPELINE_CLIENT_DEPTH )
        ensure(run, &run->translucent_table);
    if( uses_depth(p) || p->kind == TB_PIPELINE_SD_MIXED || p->kind == TB_PIPELINE_HD_DEPTH )
    {
        ready = run->lane->zbuffer_resize(run->scratch, run->width, run->height);
        assert(ready);
        (void)ready;
    }
    run->lane->prepare_camera(run->scratch, &view->camera);
    if( run->layout != TB_LAYOUT_MALLOC )
        layout_remove(run->lane);
}

void
tb_run_free(struct TbRun* run)
{
    if( !run )
        return;
    if( run->scratch )
    {
        if( run->layout != TB_LAYOUT_MALLOC )
            layout_install(run->lane);
        run->lane->scene_free(run->scratch);
        if( run->layout != TB_LAYOUT_MALLOC )
            layout_remove(run->lane);
    }
    free(run->padding);
    run->scratch = NULL;
    run->padding = NULL;
}

void
tb_run_begin(
    struct TbRun* run,
    const struct TbView* view)
{
    if( uses_depth(run->pipeline) )
        run->lane->zbuffer_begin(run->scratch, &view->camera, run->width, run->height);
}

void
tb_run_draws(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels,
    int from,
    int to)
{
    const struct TbLaneApi* lane = run->lane;
    const struct TbDraw* draws = view->draws[run->pipeline->order];
    /* The library takes these as mutable and does not change them. The prepared
     * camera is recognised by address, so it must be the view's own. */
    struct ToriDraw_Camera* camera = (struct ToriDraw_Camera*)&view->camera;
    enum TbPipelineKind const kind = run->pipeline->kind;
    struct ToriDraw_HDMaterials const materials = { view->scene->materials, TB_TEXTURE_COUNT };

    if( kind == TB_PIPELINE_NO_RASTER )
    {
        tb_run_stages(run, view, true, from, to);
        return;
    }
    for( int i = from; i < to; i++ )
    {
        struct ToriDraw_Position position = draws[i].position;
        struct ToriDraw_ViewPort viewport = draws[i].viewport;
        if( kind == TB_PIPELINE_HD )
            lane->render_hd(
                draws[i].handle,
                run->scratch,
                &position,
                &viewport,
                camera,
                pixels,
                &materials,
                NULL,
                run->table.raster_hd);
        else if( kind == TB_PIPELINE_HD_DEPTH )
            lane->render_hd_depth(
                draws[i].handle,
                run->scratch,
                &position,
                &viewport,
                camera,
                pixels,
                &materials,
                NULL,
                run->table.raster_hd);
        else
            lane->render(
                kind == TB_PIPELINE_SD_MIXED ? draws[i].depth_handle : draws[i].handle,
                run->scratch,
                &position,
                &viewport,
                camera,
                pixels,
                &run->table);
    }
}

void
tb_run_translucent(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels)
{
    if( run->pipeline->kind != TB_PIPELINE_DEPTH_TWO_PASS &&
        run->pipeline->kind != TB_PIPELINE_CLIENT_DEPTH )
        return;
    for( int i = 0; i < view->translucent_count; i++ )
    {
        struct ToriDraw_Position position = view->translucent[i].position;
        struct ToriDraw_ViewPort viewport = view->translucent[i].viewport;
        run->lane->render(
            view->translucent[i].handle,
            run->scratch,
            &position,
            &viewport,
            (struct ToriDraw_Camera*)&view->camera,
            pixels,
            &run->translucent_table);
    }
}

void
tb_run_end(struct TbRun* run)
{
    if( uses_depth(run->pipeline) )
        run->lane->zbuffer_end(run->scratch);
}

void
tb_run_frame(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels)
{
    for( int i = 0; i < run->width * run->height; i++ )
        pixels[i] = tb_view_background(view);
    tb_run_begin(run, view);
    tb_run_draws(run, view, pixels, 0, view->draw_count);
    tb_run_translucent(run, view, pixels);
    tb_run_end(run);
}

void
tb_run_stages(
    struct TbRun* run,
    const struct TbView* view,
    bool sort,
    int from,
    int to)
{
    const struct TbDraw* draws = view->draws[TB_ORDER_PAINTER];
    struct ToriDraw_Camera* camera = (struct ToriDraw_Camera*)&view->camera;
    for( int i = from; i < to; i++ )
    {
        struct ToriDraw_Position position = draws[i].position;
        struct ToriDraw_ViewPort viewport = draws[i].viewport;
        int const cull = run->lane->project(
            draws[i].handle, run->scratch, &position, &viewport, camera, &run->table);
        if( sort && cull == TORIDRAW_CULL_VISIBLE )
            run->lane->sort(draws[i].handle, run->scratch, &run->table);
    }
}

/* ---- Recording --------------------------------------------------------- */

struct Recorder
{
    struct TbRecording* recording;
    const struct TbLaneApi* lane;
    const struct TbTextures* textures;
    enum TbCorpus corpus;
};

static double
covered_pixels(
    const struct TbTriangle* t,
    int width,
    int height)
{
    int const x0 = t->x[0], x1 = t->x[1], x2 = t->x[2];
    int const y0 = t->y[0], y1 = t->y[1], y2 = t->y[2];
    int low = y0 < y1 ? y0 : y1, high = y0 > y1 ? y0 : y1;
    double pixels = 0;
    low = y2 < low ? y2 : low;
    high = y2 > high ? y2 : high;
    low = low < 0 ? 0 : low;
    high = high > height ? height : high;
    for( int y = low; y < high; y++ )
    {
        double left = 1e9, right = -1e9;
        int const ex[4] = { x0, x1, x2, x0 }, ey[4] = { y0, y1, y2, y0 };
        for( int e = 0; e < 3; e++ )
        {
            int const a = ey[e], b = ey[e + 1];
            double x;
            if( a == b || y < (a < b ? a : b) || y >= (a < b ? b : a) )
                continue;
            x = ex[e] + (double)(ex[e + 1] - ex[e]) * (y - a) / (b - a);
            left = x < left ? x : left;
            right = x > right ? x : right;
        }
        left = left < 0 ? 0 : left;
        right = right > width ? width : right;
        if( right > left )
            pixels += right - left;
    }
    return pixels;
}

static void
record_face(
    void* user,
    const struct ToriDraw_RasterTarget* target,
    const struct ToriDraw_RasterFaceSD* face)
{
    struct Recorder* r = user;
    struct TbRecording* out = r->recording;
    bool const textured = face->face_class == TORIDRAW_RASTER_FACE_SD_TEXTURED ||
                          face->face_class == TORIDRAW_RASTER_FACE_SD_TEXTURED_FLAT;
    struct TbTriangle* t;

    if( textured != (r->corpus == TB_CORPUS_TEXTURED) || face->near_clipped )
        return;
    if( out->count == out->capacity )
    {
        out->capacity = out->capacity ? out->capacity * 2 : 8192;
        out->triangles = realloc(out->triangles, (size_t)out->capacity * sizeof(*out->triangles));
        assert(out->triangles);
    }
    t = &out->triangles[out->count];
    memset(t, 0, sizeof(*t));
    for( int k = 0; k < 3; k++ )
    {
        int const v = face->vertex[k];
        int const colour = face->shade[k] & 0xFFFF;
        t->x[k] = target->screen_vertices_x[v] + target->projection_center_x;
        t->y[k] = target->screen_vertices_y[v] + target->projection_center_y;
        t->hsl[k] = colour;
        t->rgb[k] = (int)r->lane->palette[colour];
        t->light[k] = colour & 127;
        t->camera_z[k] = target->screen_vertices_z[v] + target->model_mid_z;
        t->key[k] = r->lane->depth_key(t->camera_z[k]);
        t->client_key[k] = r->lane->client_depth_key(t->camera_z[k]);
        t->model[k][0] = target->posed_vertices_x[v];
        t->model[k][1] = target->posed_vertices_y[v];
        t->model[k][2] = target->posed_vertices_z[v];
    }
    if( textured )
    {
        int const frame[3] = { face->texture.frame.p,
                               face->texture.frame.m,
                               face->texture.frame.n };
        int* const plane = &t->plane.px;
        int const id = face->texture.texture_id;
        for( int k = 0; k < 3; k++ )
        {
            t->frame_x[k] = target->orthographic_vertices_x[frame[k]];
            t->frame_y[k] = target->orthographic_vertices_y[frame[k]];
            t->frame_z[k] = target->orthographic_vertices_z[frame[k]];
            plane[k * 3 + 0] = target->posed_vertices_x[frame[k]];
            plane[k * 3 + 1] = target->posed_vertices_y[frame[k]];
            plane[k * 3 + 2] = target->posed_vertices_z[frame[k]];
        }
        t->texels_opaque = r->textures->opaque[id];
        t->texels_keyed = r->textures->keyed[id];
        t->texels_alpha = r->textures->alpha[id];
        t->texture_width = TB_TEXTURE_SIZE;
    }
    out->count++;
}

/** A mapping about the model's middle, square to its axes. */
static struct ToriDraw_TexMapping
plain_mapping(void)
{
    struct ToriDraw_TexMapping m;
    memset(&m, 0, sizeof(m));
    m.centre_y = -60;
    m.matrix[0] = m.matrix[4] = m.matrix[8] = 1.0f / 128.0f;
    m.scale_z = 1.0f;
    m.axis_scale_x = m.axis_scale_y = m.axis_scale_z = 1.0f / 128.0f;
    return m;
}

struct TbRecording*
tb_record(
    const struct TbLaneApi* lane,
    const struct TbTextures* textures,
    const struct TbView* view,
    enum TbCorpus corpus,
    int limit)
{
    struct TbRecording* out = calloc(1, sizeof(*out));
    struct Recorder recorder = { out, lane, textures, corpus };
    struct ToriDraw_RasterKernelSDVTable const vtable = {
        .draw = { record_face, record_face, record_face, record_face }
    };
    struct ToriDraw_RasterKernelSD const kernel = {
        .name = "recorder",
        .draw_model = lane->walk_per_face,
        .vtable = &vtable,
        .user_data = &recorder,
        .flags = TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_FACE_SORTING,
    };
    struct TbRun run;
    toripixel_t* pixels = malloc((size_t)(view->width * view->height) * sizeof(*pixels));

    assert(out);
    assert(pixels);
    tb_run_init(&run, lane, &g_tb_pipelines[0], textures, view->width, view->height);
    run.table.raster = &kernel;
    tb_run_place(&run, view, 1);
    tb_run_draws(&run, view, pixels, 0, view->draw_count);
    tb_run_free(&run);
    free(pixels);

    if( out->count > limit )
    {
        /* Every nth, so the sample keeps the scene's mix and its order. */
        double const step = (double)out->count / limit;
        for( int i = 0; i < limit; i++ )
            out->triangles[i] = out->triangles[(int)(i * step)];
        out->count = limit;
    }
    out->target.stride = view->width;
    out->target.width = view->width;
    out->target.height = view->height;
    out->pixels = tb_recording_pixels(out);
    out->target.camera_cot16 = lane->projection_cot16(&view->camera);
    out->target.projection_scale = view->camera.projection_scale;
    out->target.opacity = 150;
    for( int k = 0; k < 4; k++ )
        out->target.mapping[k] = plain_mapping();
    return out;
}

double
tb_recording_pixels(const struct TbRecording* recording)
{
    double pixels = 0;
    assert(recording);
    for( int i = 0; i < recording->count; i++ )
        pixels += covered_pixels(
            &recording->triangles[i], recording->target.width, recording->target.height);
    return pixels;
}

void
tb_recording_free(struct TbRecording* recording)
{
    if( !recording )
        return;
    free(recording->triangles);
    free(recording);
}

/* ---- Comparing pictures ------------------------------------------------ */

struct TbDifference
tb_compare(
    const toripixel_t* a,
    const toripixel_t* b,
    int count)
{
    struct TbDifference d;
    long any = 0, large = 0;
    assert(a);
    assert(b);
    assert(count > 0);
    for( int i = 0; i < count; i++ )
    {
        int most = 0;
        if( ((a[i] ^ b[i]) & 0xFFFFFF) == 0 )
            continue;
        any++;
        for( int shift = 0; shift < 24; shift += 8 )
        {
            int const step = abs((int)(a[i] >> shift & 255) - (int)(b[i] >> shift & 255));
            most = step > most ? step : most;
        }
        large += most > 24;
    }
    d.percent_any = 100.0 * (double)any / count;
    d.percent_large = 100.0 * (double)large / count;
    return d;
}
