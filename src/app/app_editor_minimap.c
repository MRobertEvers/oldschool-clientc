/*
 * The Minimap view's App glue (editor/panels/edpanel_minimap.c,
 * editor/editor_minimap.h): the client's own minimap bake of the loaded
 * window, run WITHOUT a local player, cut into one scene sprite per 64-tile
 * block, with the collision layers drawn into the pixels.
 *
 * ONE BAKE. The pixels come from app_minimap_bake_level and
 * app_minimap_redraw_tile (app_world_load.c), the functions the game's own
 * minimap bakes through: nothing here decides a colour.
 *
 * DIRTY TILES. An edit's world rebuild (world_edit.u.c) restamps the tiles it
 * touched into world->minimap, which lists them (minimap_dirty_*) and bumps
 * world->minimap_seq. The list has one consumer. With a local player that is
 * the game's minimap (app_world_map_poll), and this view then rebakes; without
 * one -- every editor window -- the game's poll returns before it reads the
 * list, so this view consumes it: it redraws those tiles alone and clears it.
 * Past MINIMAP_DIRTY_MAX tiles the list says "overflowed", and the view
 * rebakes. A rebuild of the window (WorldEdit_BakeSerial), another window or
 * another level rebakes too.
 *
 * COLLISION. Drawn into the block's pixels, after the bake, from the same
 * rasters the World view's overlay reads (editor_collision_view.h through
 * app_coll_tile): no overlay item budget applies. A block is recomposed when
 * its bake changed, the layers changed, or any raster was rebuilt.
 *
 * One translation unit of the App layer, so the panel names no App.
 */

#include "app/app_internal.h"
#include "editor/editor_collision_view.h"
#include "editor/editor_minimap.h"
#include "editor/editor_ui.h"
#include "editor/editor_view_state.h"
#include "engine/world_builder/edit/world_edit.h"
#include "mem/torimem_toridraw.h"
#include "world/map/collision_map.h"
#include "world/map/minimap.h"

#include "miniz.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

/* One World per process, so file statics. */
static struct
{
    /* What the kept bake is of. */
    struct World const* world;
    int base_x;
    int base_z;
    int size;
    int level;
    uint32_t bake_serial;
    unsigned minimap_seq;
    /* The whole window's bake, pw x ph (TORIDRAW_MALLOC). */
    uint32_t* bake;
    int pw;
    int ph;
    /* Per block: its bake changed since it was composed; its version. */
    int block_dirty[EDITOR_MINIMAP_BLOCKS_MAX];
    uint32_t version[EDITOR_MINIMAP_BLOCKS_MAX];
    uint32_t composed_layers;
    uint32_t composed_coll_builds;
    struct AppMinimapStats stats;
} s_mm;

static uint32_t
app_mm_now_us(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint32_t)((uint64_t)now.tv_sec * 1000000u + (uint64_t)now.tv_nsec / 1000u);
}

static int
app_mm_blocks_side(int size)
{
    return (size + EDITOR_MINIMAP_BLOCK - 1) / EDITOR_MINIMAP_BLOCK;
}

static void
app_mm_mark_all(void)
{
    for( int i = 0; i < EDITOR_MINIMAP_BLOCKS_MAX; i++ )
        s_mm.block_dirty[i] = 1;
}

/** Bring the kept bake up to date with the world: 1 when there is one. */
static int
app_mm_update(
    struct App* app,
    int level)
{
    struct World* world = app->world;
    uint32_t bake_serial;
    int rebake;

    if( !world || !world->load_complete || !world->minimap || world->_scene_size <= 0 )
        return 0;
    /* A window larger than the blocks hold is not one the editor loads. */
    assert(app_mm_blocks_side(world->_scene_size) * app_mm_blocks_side(world->_scene_size)
           <= EDITOR_MINIMAP_BLOCKS_MAX);
    bake_serial = app->world_builder ? WorldEdit_BakeSerial(app->world_builder) : 0;
    rebake = !s_mm.bake || s_mm.world != world || s_mm.base_x != world->_base_tile_x
             || s_mm.base_z != world->_base_tile_z || s_mm.size != world->_scene_size || s_mm.level != level
             || s_mm.bake_serial != bake_serial;
    if( !rebake && s_mm.minimap_seq != world->minimap_seq )
    {
        /* An edit restamped some tiles. Without a local player the list is
         * ours (see the top of the file); with one, the game's poll owns
         * it, and a rebake is the only safe answer. */
        int const dirty = minimap_dirty_count(world->minimap);
        if( app_local_player(app) || dirty < 0 )
            rebake = 1;
        else
        {
            struct Minimap* mm = world->minimap;
            int const side = app_mm_blocks_side(world->_scene_size);
            for( int i = 0; i < dirty; i++ )
            {
                int const sx = mm->dirty_x[i];
                int const sz = mm->dirty_z[i];
                app_minimap_redraw_tile(app, s_mm.bake, s_mm.pw, s_mm.ph, level, sx, sz);
                s_mm.block_dirty[(sz / EDITOR_MINIMAP_BLOCK) * side + sx / EDITOR_MINIMAP_BLOCK] = 1;
            }
            s_mm.stats.tile_redraws += (uint32_t)dirty;
            minimap_dirty_clear(mm);
            s_mm.minimap_seq = world->minimap_seq;
        }
    }
    if( rebake )
    {
        uint32_t const t0 = app_mm_now_us();
        if( s_mm.bake )
            TORIDRAW_FREE(s_mm.bake);
        s_mm.bake = app_minimap_bake_level(app, level, &s_mm.pw, &s_mm.ph);
        /* Ours to clear only when no player's minimap reads the list. */
        if( !app_local_player(app) )
            minimap_dirty_clear(world->minimap);
        s_mm.world = world;
        s_mm.base_x = world->_base_tile_x;
        s_mm.base_z = world->_base_tile_z;
        s_mm.size = world->_scene_size;
        s_mm.level = level;
        s_mm.bake_serial = bake_serial;
        s_mm.minimap_seq = world->minimap_seq;
        s_mm.stats.full_bakes++;
        s_mm.stats.bake_us = (int)(app_mm_now_us() - t0);
        app_mm_mark_all();
    }
    return 1;
}

/* A tile's collision drawn into its 4x4 pixels at (px, py) of a block: a
 * blend for the fill layers, the edge pixels for the wall layers. */
static uint32_t
app_mm_blend(
    uint32_t under,
    uint32_t rgb,
    int keep)
{
    uint32_t r = ((under >> 16) & 0xff) * (uint32_t)keep / 4 + ((rgb >> 16) & 0xff) * (uint32_t)(4 - keep) / 4;
    uint32_t g = ((under >> 8) & 0xff) * (uint32_t)keep / 4 + ((rgb >> 8) & 0xff) * (uint32_t)(4 - keep) / 4;
    uint32_t b = (under & 0xff) * (uint32_t)keep / 4 + (rgb & 0xff) * (uint32_t)(4 - keep) / 4;
    return 0xFF000000u | (r << 16) | (g << 8) | b;
}

static void
app_mm_coll_edges(
    uint32_t* px,
    int stride,
    int walls,
    uint32_t rgb)
{
    uint32_t const c = 0xFF000000u | rgb;
    for( int i = 0; i < 4; i++ )
    {
        if( walls & COLL_FLAG_WALL_NORTH )
            px[i] = c;
        if( walls & COLL_FLAG_WALL_SOUTH )
            px[3 * stride + i] = c;
        if( walls & COLL_FLAG_WALL_WEST )
            px[i * stride] = c;
        if( walls & COLL_FLAG_WALL_EAST )
            px[i * stride + 3] = c;
    }
    if( walls & COLL_FLAG_WALL_NORTH_WEST )
        px[0] = c;
    if( walls & COLL_FLAG_WALL_NORTH_EAST )
        px[3] = c;
    if( walls & COLL_FLAG_WALL_SOUTH_WEST )
        px[3 * stride] = c;
    if( walls & COLL_FLAG_WALL_SOUTH_EAST )
        px[3 * stride + 3] = c;
}

static void
app_mm_coll_tile(
    uint32_t* px,
    int stride,
    uint32_t cell,
    uint32_t layers)
{
    static const enum EditorCollLayer k_fills[] = { EDITOR_COLL_LAYER_WALK_LOCS, EDITOR_COLL_LAYER_WALK_FLOOR,
        EDITOR_COLL_LAYER_PROJ_LOCS, EDITOR_COLL_LAYER_TILE_FLAGS };

    for( size_t f = 0; f < sizeof(k_fills) / sizeof(k_fills[0]); f++ )
    {
        uint32_t const rgb = EditorColl_LayerColor(k_fills[f]);
        if( !(layers & EditorColl_LayerBit(k_fills[f])) || !EditorColl_CellIn(cell, k_fills[f]) )
            continue;
        for( int y = 0; y < 4; y++ )
            for( int x = 0; x < 4; x++ )
                px[y * stride + x] = app_mm_blend(px[y * stride + x], rgb, 3);
    }
    if( layers & EditorColl_LayerBit(EDITOR_COLL_LAYER_PROJ_WALLS) )
        app_mm_coll_edges(px, stride, (int)((cell & EDITOR_COLL_CELL_PROJ_WALLS) >> EDITOR_COLL_CELL_PROJ_WALLS_SHIFT),
            EditorColl_LayerColor(EDITOR_COLL_LAYER_PROJ_WALLS));
    if( layers & EditorColl_LayerBit(EDITOR_COLL_LAYER_WALK_WALLS) )
        app_mm_coll_edges(
            px, stride, (int)(cell & EDITOR_COLL_CELL_WALK_WALLS), EditorColl_LayerColor(EDITOR_COLL_LAYER_WALK_WALLS));
    if( (layers & EditorColl_LayerBit(EDITOR_COLL_LAYER_SIGHT)) && (cell & EDITOR_COLL_CELL_SIGHT) )
        px[stride + 1] = px[2 * stride + 2] = 0xFF000000u | EditorColl_LayerColor(EDITOR_COLL_LAYER_SIGHT);
}

/** Block `b`'s picture: its rows of the bake, then collision, published. */
static int
app_mm_compose(
    struct App* app,
    int b,
    int tile_x0,
    int tile_z0,
    uint32_t layers)
{
    struct ToriDraw_Sprite* sprite;
    struct ToriDraw_Sprite** sprites;
    uint32_t* px;
    int const scene_id = UITREE_SCENE_EDITOR_MINIMAP_BASE + b;
    int const n = EDITOR_MINIMAP_BLOCK_PX;
    int const H = s_mm.size;
    int const sx0 = tile_x0 - s_mm.base_x;
    int const sz0 = tile_z0 - s_mm.base_z;

    px = TORIDRAW_MALLOC((size_t)n * (size_t)n * sizeof(*px)); /* the sprite owns it */
    assert(px);
    for( int r = 0; r < n; r++ )
    {
        /* Row r is tile z0 + 63 - r/4, which the bake drew at
         * (H - z) * 4 + r % 4 (past the bake's foot: black). */
        int const z = sz0 + EDITOR_MINIMAP_BLOCK - 1 - r / 4;
        int const src_row = (H - z) * 4 + r % 4;
        for( int c = 0; c < n; c++ )
        {
            int const src_col = sx0 * 4 + c;
            /* Opaque: the bake writes ground as bare rgb (the game's
             * minimap blit ignores alpha), a GRAPH image honours it. */
            px[r * n + c] = (src_row >= 0 && src_row < s_mm.ph && src_col < s_mm.pw && z < H)
                                ? (s_mm.bake[src_row * s_mm.pw + src_col] | 0xFF000000u)
                                : 0xFF000000u;
        }
    }
    if( layers & EDITOR_VIEW_STATE_LAYER_COLLISION )
    {
        struct EditorCollCache* cache = EditorCollCache_Process();
        /* Blocks are cut on the scene's grid; a raster is a map square. A
         * block straddles up to four squares. */
        for( int tz = 0; tz < EDITOR_MINIMAP_BLOCK; tz++ )
            for( int tx = 0; tx < EDITOR_MINIMAP_BLOCK; tx++ )
            {
                int const ax = tile_x0 + tx;
                int const az = tile_z0 + tz;
                const struct EditorCollRaster* raster;
                uint32_t cell;
                int const r = (EDITOR_MINIMAP_BLOCK - 1 - tz) * 4;
                if( ax - s_mm.base_x >= s_mm.size || az - s_mm.base_z >= s_mm.size )
                    continue;
                raster = EditorCollCache_Get(
                    cache, ax / EDITOR_COLL_SQUARE, az / EDITOR_COLL_SQUARE, s_mm.level, app_coll_tile, app);
                cell = raster->cells[(ax % EDITOR_COLL_SQUARE) * EDITOR_COLL_SQUARE + az % EDITOR_COLL_SQUARE];
                if( cell )
                    app_mm_coll_tile(&px[r * n + tx * 4], n, cell, layers);
            }
    }
    sprite = ToriDraw_SpriteNewFromArgbOwned(px, n, n);
    assert(sprite);
    sprites = TORIDRAW_MALLOC(sizeof(*sprites)); /* SceneSpriteAdd frees it */
    assert(sprites);
    sprites[0] = sprite;
    if( ToriDraw_SceneSpriteHas(app->scene, scene_id) )
        ToriDraw_SceneSpriteRemove(app->scene, scene_id);
    ToriDraw_SceneSpriteAdd(app->scene, scene_id, sprites, 1);
    s_mm.version[b]++;
    s_mm.stats.composes++;
    return scene_id;
}

int
EditorMinimap_AppBlocks(
    void* user_data,
    int level,
    uint32_t layers,
    struct EditorUiMinimapBlock* out,
    int capacity,
    int* out_base_x,
    int* out_base_z,
    int* out_size)
{
    struct App* app = user_data;
    int side;
    int count = 0;
    uint32_t coll_builds;
    int recompose_all;
    uint32_t t0;

    assert(app);
    assert(out);
    assert(out_base_x);
    assert(out_base_z);
    assert(out_size);
    if( level < 0 || level > 3 || !app->scene || !app_mm_update(app, level) )
    {
        s_mm.stats.valid = 0;
        return 0;
    }
    t0 = app_mm_now_us();
    layers &= EDITOR_VIEW_STATE_LAYER_COLLISION | EDITOR_VIEW_STATE_LAYER_COLL_ALL;
    if( !(layers & EDITOR_VIEW_STATE_LAYER_COLLISION) )
        layers = 0;
    coll_builds = EditorCollCache_Process()->builds;
    recompose_all = layers != s_mm.composed_layers || (layers && coll_builds != s_mm.composed_coll_builds);
    side = app_mm_blocks_side(s_mm.size);
    for( int bz = 0; bz < side; bz++ )
        for( int bx = 0; bx < side; bx++ )
        {
            int const b = bz * side + bx;
            int const tile_x0 = s_mm.base_x + bx * EDITOR_MINIMAP_BLOCK;
            int const tile_z0 = s_mm.base_z + bz * EDITOR_MINIMAP_BLOCK;
            if( s_mm.block_dirty[b] || recompose_all || !ToriDraw_SceneSpriteHas(app->scene,
                                                             UITREE_SCENE_EDITOR_MINIMAP_BASE + b) )
            {
                (void)app_mm_compose(app, b, tile_x0, tile_z0, layers);
                s_mm.block_dirty[b] = 0;
            }
            if( count < capacity )
            {
                out[count].tile_x0 = tile_x0;
                out[count].tile_z0 = tile_z0;
                out[count].scene_id = UITREE_SCENE_EDITOR_MINIMAP_BASE + b;
                out[count].version = s_mm.version[b];
                count++;
            }
        }
    /* The composes may have rebuilt rasters: what was drawn is current. */
    s_mm.composed_layers = layers;
    s_mm.composed_coll_builds = EditorCollCache_Process()->builds;
    *out_base_x = s_mm.base_x;
    *out_base_z = s_mm.base_z;
    *out_size = s_mm.size;
    s_mm.stats.valid = 1;
    s_mm.stats.level = level;
    s_mm.stats.base_x = s_mm.base_x;
    s_mm.stats.base_z = s_mm.base_z;
    s_mm.stats.size = s_mm.size;
    s_mm.stats.blocks = side * side;
    s_mm.stats.frame_us = (int)(app_mm_now_us() - t0);
    return count;
}

int
EditorMinimap_AppElementIcon(
    void* user_data,
    int element,
    int* out_w,
    int* out_h)
{
    struct App* app = user_data;
    struct ToriRS_MapElement* config = NULL;
    struct ToriDraw_Sprite** frames;
    int frame_count = 0;
    int scene_id;

    assert(app);
    assert(out_w);
    assert(out_h);
    if( element < 0 || !app->scene )
        return -1;
    scene_id = app_mapfunction_scene_id(app, element, &config);
    if( !config )
        return 0;
    if( scene_id <= 0 )
        return config->sprite_id >= 0 ? 0 : -1;
    frames = ToriDraw_SceneSpriteGet(app->scene, scene_id, &frame_count);
    if( !frames || frame_count <= 0 || !frames[0] )
        return 0;
    *out_w = frames[0]->width;
    *out_h = frames[0]->height;
    return scene_id;
}

static uint32_t
app_mm_hash(
    const uint32_t* px,
    size_t count)
{
    uint32_t h = 2166136261u;
    for( size_t i = 0; i < count; i++ )
    {
        h ^= px[i];
        h *= 16777619u;
    }
    return h;
}

const struct AppMinimapStats*
App_MapEditorMinimapStats(struct App* app)
{
    assert(app);
    (void)app;
    s_mm.stats.bake_hash = s_mm.bake ? app_mm_hash(s_mm.bake, (size_t)s_mm.pw * (size_t)s_mm.ph) : 0;
    return &s_mm.stats;
}

uint32_t
App_MapEditorMinimapClientHash(
    struct App* app,
    int level)
{
    uint32_t* argb;
    uint32_t h;
    int w = 0;
    int h_px = 0;

    assert(app);
    if( !app->world || !app->world->load_complete || !app->world->minimap )
        return 0;
    /* A fresh bake, as the game's minimap makes one for a player on `level`
     * (app_rebuild_world_map): what the view's kept, partly redrawn map must
     * equal. */
    argb = app_minimap_bake_level(app, level, &w, &h_px);
    h = app_mm_hash(argb, (size_t)w * (size_t)h_px);
    TORIDRAW_FREE(argb);
    return h;
}

int
App_MapEditorMinimapReferencePng(
    struct App* app,
    int level,
    const char* path,
    int* out_w,
    int* out_h)
{
    uint32_t* argb;
    unsigned char* rgb;
    void* encoded;
    size_t png_size = 0;
    FILE* file;
    int w = 0;
    int h = 0;
    int written = 0;

    assert(app);
    assert(path);
    assert(out_w);
    assert(out_h);
    if( !app->world || !app->world->load_complete || !app->world->minimap )
        return 0;
    argb = app_minimap_bake_level(app, level, &w, &h);
    assert(argb);
    rgb = ToriMem_Alloc(ToriMem_Editor(), (size_t)w * (size_t)h * 3);
    assert(rgb);
    for( size_t i = 0; i < (size_t)w * (size_t)h; i++ )
    {
        rgb[i * 3 + 0] = (unsigned char)(argb[i] >> 16);
        rgb[i * 3 + 1] = (unsigned char)(argb[i] >> 8);
        rgb[i * 3 + 2] = (unsigned char)argb[i];
    }
    TORIDRAW_FREE(argb);
    encoded = tdefl_write_image_to_png_file_in_memory_ex(rgb, w, h, 3, &png_size, 1, MZ_FALSE);
    ToriMem_Free(ToriMem_Editor(), rgb);
    assert(encoded);
    file = fopen(path, "wb");
    if( file )
    {
        written = fwrite(encoded, 1, png_size, file) == png_size;
        written = fclose(file) == 0 && written;
    }
    mz_free(encoded);
    *out_w = w;
    *out_h = h;
    return written;
}
