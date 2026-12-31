#include "worldmap/square.h"

#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "engine/world_builder/world_decode_tile.h"
#include "graphics/shared_tables.h"
#include "mem/torimem_toridraw.h"
#include "mem/torirs_mem.h"
#include "osrs/palette.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <rscache.h>

/* v3's: a door or a gate, and any other wall. */
#define DOOR 0xcc0000
#define WALL 0xcccccc

enum
{
    GROUND_COLUMNS = 8,
    THING_COLUMNS = 1 /* their types may have to be decoded first */
};

/* ---- the shape of an overlay on its tile ---- */

enum Cut
{
    COL_LE_ROW,
    COL_GE_ROW,
    COL_LE_HALF_ROW,
    COL_GE_TWICE_ROW,
    COL_GE_HALF_ROW,
    COL_LE_TWICE_ROW,
    COL_LE_MIDDLE,
    ROW_LE_MIDDLE,
    COL_GE_MIDDLE,
    ROW_GE_MIDDLE,
    COL_LE_ROW_LESS_MIDDLE,
    COL_GE_ROW_LESS_MIDDLE
};

/* The reference's own (WorldMapScaleHandler.initTemplates), by shape - 1 and rotation: whether its
 * rows and its columns are counted from the other end, and what of the tile is the overlay's. */
static struct CutSpec
{
    uint8_t row_back;
    uint8_t col_back;
    uint8_t cut;
} const k_cuts[8][4] = {
    { { 0, 0, COL_LE_ROW },             { 1, 0, COL_LE_ROW }, { 0, 0, COL_GE_ROW }, { 1, 0, COL_GE_ROW } },
    { { 1, 0, COL_LE_HALF_ROW },
     { 0, 0, COL_GE_TWICE_ROW },
     { 0, 1, COL_LE_HALF_ROW },
     { 1, 1, COL_GE_TWICE_ROW }                                                                          },
    { { 1, 1, COL_LE_HALF_ROW },
     { 1, 0, COL_GE_TWICE_ROW },
     { 0, 0, COL_LE_HALF_ROW },
     { 0, 1, COL_GE_TWICE_ROW }                                                                          },
    { { 1, 0, COL_GE_HALF_ROW },
     { 0, 0, COL_LE_TWICE_ROW },
     { 0, 1, COL_GE_HALF_ROW },
     { 1, 1, COL_LE_TWICE_ROW }                                                                          },
    { { 1, 1, COL_GE_HALF_ROW },
     { 1, 0, COL_LE_TWICE_ROW },
     { 0, 0, COL_GE_HALF_ROW },
     { 0, 1, COL_LE_TWICE_ROW }                                                                          },
    { { 0, 0, COL_LE_MIDDLE },
     { 0, 0, ROW_LE_MIDDLE },
     { 0, 0, COL_GE_MIDDLE },
     { 0, 0, ROW_GE_MIDDLE }                                                                             },
    { { 0, 0, COL_LE_ROW_LESS_MIDDLE },
     { 1, 0, COL_LE_ROW_LESS_MIDDLE },
     { 1, 1, COL_LE_ROW_LESS_MIDDLE },
     { 0, 1, COL_LE_ROW_LESS_MIDDLE }                                                                    },
    { { 0, 0, COL_GE_ROW_LESS_MIDDLE },
     { 1, 0, COL_GE_ROW_LESS_MIDDLE },
     { 1, 1, COL_GE_ROW_LESS_MIDDLE },
     { 0, 1, COL_GE_ROW_LESS_MIDDLE }                                                                    },
};

static bool
is_inside(
    enum Cut cut,
    int row,
    int col,
    int size)
{
    int const middle = size / 2;

    switch( cut )
    {
    case COL_LE_ROW:
        return col <= row;
    case COL_GE_ROW:
        return col >= row;
    case COL_LE_HALF_ROW:
        return col <= row >> 1;
    case COL_GE_TWICE_ROW:
        return col >= row << 1;
    case COL_GE_HALF_ROW:
        return col >= row >> 1;
    case COL_LE_TWICE_ROW:
        return col <= row << 1;
    case COL_LE_MIDDLE:
        return col <= middle;
    case ROW_LE_MIDDLE:
        return row <= middle;
    case COL_GE_MIDDLE:
        return col >= middle;
    case ROW_GE_MIDDLE:
        return row >= middle;
    case COL_LE_ROW_LESS_MIDDLE:
        return col <= row - middle;
    case COL_GE_ROW_LESS_MIDDLE:
        return col >= row - middle;
    }
    return true;
}

/* NULL: the overlay has the whole tile. 9 to 11 are 1 and 8, turned. */
static struct CutSpec const*
cut_of(
    int shape,
    int rotation)
{
    if( shape == 9 )
        rotation++;
    else if( shape == 10 || shape == 11 )
        rotation += 3;
    if( shape == 9 || shape == 10 )
        shape = 1;
    else if( shape == 11 )
        shape = 8;
    return shape < 1 || shape > 8 ? NULL : &k_cuts[shape - 1][rotation & 3];
}

/* ---- colours ---- */

/* The cache has a picture of the ground with its colours already mixed. Without it: the underlay's
 * own. */
static int
underlay_rgb(
    struct SquareDrawing const* d,
    int x,
    int y)
{
    int const id = (int)d->of->underlay[RSCache_WorldMapTileIndex(x, y)] - 1;
    uint32_t const mixed =
        d->of->has_ground ? d->of->ground[y * RSCACHE_WORLDMAP_TILE_COUNT + x] : 0;
    struct ToriRS_Flotype const* underlay;

    if( id < 0 )
        return d->background;
    if( mixed )
        return (int)(mixed & 0xFFFFFF);
    underlay = CacheProvider_UnderlayGet(d->provider, id);
    return underlay ? underlay->rgb_color & 0xFFFFFF : d->background;
}

static int
overlay_rgb(
    struct SquareDrawing const* d,
    int id)
{
    struct ToriRS_Flotype const* const overlay = CacheProvider_FlotypeGet(d->provider, id);
    struct ToriRS_Texture const* texture = NULL;
    int hsl;

    if( !overlay )
        return d->background;
    if( overlay->secondary_rgb_color < 0 && overlay->texture >= 0 )
        texture = CacheProvider_TextureGet(d->provider, overlay->texture);
    else if( overlay->secondary_rgb_color < 0 && (overlay->rgb_color & 0xFFFFFF) == 0xFF00FF )
        return d->background;
    if( texture )
        hsl = texture->average_hsl;
    else
        hsl = palette_rgb_to_hsl16(
            (overlay->secondary_rgb_color >= 0 ? overlay->secondary_rgb_color
                                               : overlay->rgb_color) &
            0xFFFFFF);
    return g_hsl16_to_pixel_table[terrain_adjust_lightness(hsl, 96) & 0xFFFF] & 0xFFFFFF;
}

/* ---- tiles ---- */

static uint32_t*
tile_at(
    struct SquareDrawing const* d,
    int x,
    int y)
{
    return d->pixels + ((SQUARE_TILES - 1 - y) * d->scale * SQUARE_TILES + x) * d->scale;
}

static void
fill(
    struct SquareDrawing const* d,
    int x,
    int y,
    int rgb)
{
    uint32_t* out = tile_at(d, x, y);

    for( int row = 0; row < d->scale; row++, out += SQUARE_TILES * d->scale )
        for( int col = 0; col < d->scale; col++ )
            out[col] = 0xFF000000u | (uint32_t)rgb;
}

/* `rgb`, but where the overlay is. */
static void
fill_cut(
    struct SquareDrawing const* d,
    int x,
    int y,
    int rgb,
    int over,
    struct CutSpec const* spec)
{
    int const last = d->scale - 1;
    uint32_t* out = tile_at(d, x, y);

    for( int row = 0; row < d->scale; row++, out += SQUARE_TILES * d->scale )
        for( int col = 0; col < d->scale; col++ )
        {
            bool const inside = is_inside(
                (enum Cut)spec->cut,
                spec->row_back ? last - row : row,
                spec->col_back ? last - col : col,
                d->scale);

            out[col] = 0xFF000000u | (uint32_t)(inside ? over : rgb);
        }
}

/* What lies above the ground, on a bridge or a roof, hides its whole tile. */
static void
draw_floor(
    struct SquareDrawing const* d,
    int x,
    int y,
    int plane)
{
    int const index = RSCache_WorldMapTileIndex(x, y);
    int const id = (int)d->of->overlay[plane][index] - 1;
    int const shape = d->of->overlay_shape[plane][index];
    struct CutSpec const* const spec =
        shape ? cut_of(shape, d->of->overlay_rotation[plane][index]) : NULL;

    if( id < 0 && plane == 0 )
        fill(d, x, y, underlay_rgb(d, x, y));
    else if( id >= 0 && plane == 0 && spec )
        fill_cut(d, x, y, underlay_rgb(d, x, y), overlay_rgb(d, id), spec);
    else if( id >= 0 )
        fill(d, x, y, overlay_rgb(d, id));
}

/* ---- what stands there ---- */

/* On an edge of its tile, across it, or a post in its corner. */
static void
draw_wall(
    struct SquareDrawing const* d,
    int x,
    int y,
    int shape,
    int rotation,
    int rgb)
{
    uint32_t* const out = tile_at(d, x, y);
    int const last = d->scale - 1;
    int const stride = SQUARE_TILES * d->scale;
    uint32_t const colour = 0xFF000000u | (uint32_t)rgb;

    rotation &= 3;
    if( shape == RSCACHE_LOC_SHAPE_WALL_RECT_CORNER )
    {
        out[(rotation >= 2 ? last * stride : 0) + (rotation == 1 || rotation == 2 ? last : 0)] =
            colour;
        return;
    }
    for( int i = 0; i < d->scale; i++ )
        if( shape == RSCACHE_LOC_SHAPE_WALL_DIAGONAL )
            out[((rotation & 1) == 0 ? last - i : i) * stride + i] = colour;
        else if( rotation == 0 || rotation == 2 )
            out[i * stride + (rotation ? last : 0)] = colour;
        else
            out[(rotation == 3 ? last * stride : 0) + i] = colour;
}

/* Two tiles wide and high, down from the northern edge of its loc: `y` is the tile beyond that. */
static void
draw_drawing(
    struct SquareDrawing const* d,
    int x,
    int y,
    struct ToriDraw_Sprite const* sprite)
{
    int const side = 2 * d->scale;
    int const stride = SQUARE_TILES * d->scale;
    int const left = x * d->scale;
    int const top = (SQUARE_TILES - y) * d->scale;

    for( int row = 0; row < side && sprite->width > 0 && sprite->height > 0; row++ )
        for( int col = 0; col < side; col++ )
        {
            uint32_t const from =
                sprite->pixels_argb
                    [row * sprite->height / side * sprite->width + col * sprite->width / side];

            if( from >> 24 && top + row >= 0 && top + row < stride && left + col < stride )
                d->pixels[(top + row) * stride + left + col] = 0xFF000000u | from;
        }
}

static void
mark(
    struct SquareDrawing* d,
    int element,
    int x,
    int y)
{
    for( int i = 0; i < d->mark_count; i++ )
        if( d->marks[i].x == x && d->marks[i].y == y && d->marks[i].element == element )
            return;
    if( d->mark_count == d->mark_cap )
    {
        d->mark_cap = d->mark_cap ? d->mark_cap * 2 : 16;
        d->marks = ToriMem_Realloc(ToriMem_Ui(), d->marks, (size_t)d->mark_cap * sizeof(*d->marks));
        assert(d->marks);
    }
    d->marks[d->mark_count++] = (struct SquareMark){ (uint16_t)element, (uint8_t)x, (uint8_t)y };
}

static void
draw_thing(
    struct SquareDrawing* d,
    struct RSCache_WorldMapDecor const* thing,
    int x,
    int y,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    struct ToriRS_Location const* const type =
        CacheProvider_LocationGet(d->provider, thing->loc_id);
    int const rgb = type && type->is_interactive ? DOOR : WALL;

    if( type && type->map_function_id >= 0 )
        mark(d, type->map_function_id, x, y);
    if( thing->shape == RSCACHE_LOC_SHAPE_SCENERY ||
        thing->shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ||
        thing->shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
    {
        if( type && type->map_scene_id >= 0 && type->map_scene_id < drawing_count &&
            drawings[type->map_scene_id] )
        {
            int const deep =
                thing->rotation == 1 || thing->rotation == 3 ? type->size_x : type->size_z;

            draw_drawing(d, x, y + (deep < 1 ? 1 : deep), drawings[type->map_scene_id]);
        }
        return;
    }
    if( thing->shape == RSCACHE_LOC_SHAPE_WALL_TWO_SIDES )
    {
        draw_wall(d, x, y, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, thing->rotation, WALL);
        draw_wall(d, x, y, RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE, thing->rotation + 1, rgb);
    }
    else if(
        (thing->shape >= RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE &&
         thing->shape <= RSCACHE_LOC_SHAPE_WALL_RECT_CORNER) ||
        thing->shape == RSCACHE_LOC_SHAPE_WALL_DIAGONAL )
        draw_wall(d, x, y, thing->shape, thing->rotation, rgb);
}

/* ---- a piece at a time ---- */

void
Square_Begin(struct SquareDrawing* d)
{
    assert(d);
    assert(d->of);
    assert(!d->pixels);
    assert(d->scale > 0);
    d->pixels = TORIDRAW_MALLOC(
        (size_t)(SQUARE_TILES * SQUARE_TILES * d->scale * d->scale) * sizeof(*d->pixels));
    assert(d->pixels);
    d->plane = 0;
    d->things = false;
    d->column = 0;
}

void
Square_Forget(struct SquareDrawing* d)
{
    assert(d);
    TORIDRAW_FREE(d->pixels);
    ToriMem_Free(ToriMem_Ui(), d->marks);
    d->pixels = NULL;
    d->marks = NULL;
    d->mark_count = 0;
    d->mark_cap = 0;
}

int
Square_NextLoc(
    struct SquareDrawing const* d,
    int* at)
{
    assert(d);
    assert(at);
    for( int seen = 0, y = 0; d->things && y < SQUARE_TILES; y++ )
    {
        struct RSCache_WorldMapDecorList const* const list =
            &d->of->decor[d->plane][RSCache_WorldMapTileIndex(d->column, y)];

        if( *at < seen + list->count )
            return list->items[(*at)++ - seen].loc_id;
        seen += list->count;
    }
    return -1;
}

/* First the floors of all planes, then what stands on them. */
bool
Square_DrawPiece(
    struct SquareDrawing* d,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    int const columns = d->things ? THING_COLUMNS : GROUND_COLUMNS;
    int const planes = d->of->planes > 0 ? d->of->planes : 1;

    assert(d->pixels);
    assert(drawings || drawing_count == 0);
    for( int i = 0; i < columns; i++, d->column++ )
        for( int y = 0; y < SQUARE_TILES; y++ )
        {
            struct RSCache_WorldMapDecorList const* const list =
                &d->of->decor[d->plane][RSCache_WorldMapTileIndex(d->column, y)];

            if( !d->things )
                draw_floor(d, d->column, y, d->plane);
            for( int k = 0; d->things && k < list->count; k++ )
                draw_thing(d, &list->items[k], d->column, y, drawings, drawing_count);
        }
    if( d->column < SQUARE_TILES )
        return true;
    d->column = 0;
    if( ++d->plane < planes )
        return true;
    d->plane = 0;
    if( d->things )
        return false;
    d->things = true;
    return true;
}
