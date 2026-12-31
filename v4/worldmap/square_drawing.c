#include "worldmap/square_drawing.h"

#include "mem/torirs_mem.h"
#include "toridraw_sprite.h"

#include <assert.h>
#include <rscache.h>

/* v3's: a door or a gate, and any other wall. */
#define DOOR 0xcc0000
#define WALL 0xcccccc

enum
{
    COLOUR_NOT_SET = -2, /* a floor's colour */
    FLOOR_COLUMNS_PER_STEP = 8,
    LOC_COLUMNS_PER_STEP = 1 /* its locs are asked for before, so it is one */
};

/* ---- the shape of an overlay on its tile ---- */

enum OverlayCut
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
static struct OverlayCutRow
{
    uint8_t rows_reversed;
    uint8_t columns_reversed;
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
is_overlay_pixel(
    enum OverlayCut cut,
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
static struct OverlayCutRow const*
find_cut(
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

static int
get_floor_colour(
    struct FloorColours const* floors,
    int id)
{
    return id < floors->count ? floors->rgb[id] : COLOUR_NOT_SET;
}

/* The cache has a picture of the ground with its colours already mixed. Without it: the underlay's
 * own. */
static int
get_underlay_rgb(
    struct SquareDrawing const* d,
    int x,
    int y)
{
    int const id = (int)d->tiles->underlay[RSCache_WorldMapTileIndex(x, y)] - 1;
    uint32_t const mixed =
        d->tiles->has_ground ? d->tiles->ground[y * RSCACHE_WORLDMAP_TILE_COUNT + x] : 0;
    int rgb;

    if( id < 0 )
        return d->background;
    if( mixed )
        return (int)(mixed & 0xFFFFFF);
    rgb = get_floor_colour(&d->underlays, id);
    return rgb < 0 ? d->background : rgb;
}

static int
get_overlay_rgb(
    struct SquareDrawing const* d,
    int id)
{
    int const rgb = get_floor_colour(&d->overlays, id);

    return rgb < 0 ? d->background : rgb;
}

/* ---- tiles ---- */

static uint32_t*
get_tile_pixels(
    struct SquareDrawing const* d,
    int x,
    int y)
{
    return d->pixels + ((SQUARE_TILES - 1 - y) * d->scale * SQUARE_TILES + x) * d->scale;
}

static void
fill_tile(
    struct SquareDrawing const* d,
    int x,
    int y,
    int rgb)
{
    uint32_t* out = get_tile_pixels(d, x, y);

    for( int row = 0; row < d->scale; row++, out += SQUARE_TILES * d->scale )
        for( int col = 0; col < d->scale; col++ )
            out[col] = 0xFF000000u | (uint32_t)rgb;
}

/* `rgb`, but where the overlay is. */
static void
fill_cut_tile(
    struct SquareDrawing const* d,
    int x,
    int y,
    int rgb,
    int over,
    struct OverlayCutRow const* spec)
{
    int const last = d->scale - 1;
    uint32_t* out = get_tile_pixels(d, x, y);

    for( int row = 0; row < d->scale; row++, out += SQUARE_TILES * d->scale )
        for( int col = 0; col < d->scale; col++ )
        {
            bool const inside = is_overlay_pixel(
                (enum OverlayCut)spec->cut,
                spec->rows_reversed ? last - row : row,
                spec->columns_reversed ? last - col : col,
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
    int const id = (int)d->tiles->overlay[plane][index] - 1;
    int const shape = d->tiles->overlay_shape[plane][index];
    struct OverlayCutRow const* const spec =
        shape ? find_cut(shape, d->tiles->overlay_rotation[plane][index]) : NULL;

    if( id < 0 && plane == 0 )
        fill_tile(d, x, y, get_underlay_rgb(d, x, y));
    else if( id >= 0 && plane == 0 && spec )
        fill_cut_tile(d, x, y, get_underlay_rgb(d, x, y), get_overlay_rgb(d, id), spec);
    else if( id >= 0 )
        fill_tile(d, x, y, get_overlay_rgb(d, id));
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
    uint32_t* const out = get_tile_pixels(d, x, y);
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
draw_loc_sprite(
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
add_mark(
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
draw_loc(
    struct SquareDrawing* d,
    struct RSCache_WorldMapDecor const* thing,
    struct WorldMapLoc const* loc,
    int x,
    int y,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    int const rgb = loc->is_door ? DOOR : WALL;

    if( loc->element >= 0 )
        add_mark(d, loc->element, x, y);
    if( thing->shape == RSCACHE_LOC_SHAPE_SCENERY ||
        thing->shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ||
        thing->shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION )
    {
        if( loc->sprite_index >= 0 && loc->sprite_index < drawing_count &&
            drawings[loc->sprite_index] )
        {
            int const deep =
                thing->rotation == 1 || thing->rotation == 3 ? loc->size_x : loc->size_z;

            draw_loc_sprite(d, x, y + (deep < 1 ? 1 : deep), drawings[loc->sprite_index]);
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

/* ---- what is asked ---- */

void
SquareDrawing_Begin(
    struct SquareDrawing* d,
    struct RSCache_WorldMapGeography const* tiles,
    int scale,
    int background)
{
    int const count = SQUARE_TILES * SQUARE_TILES * scale * scale;

    assert(d);
    assert(tiles);
    assert(!d->tiles);
    assert(scale > 0);
    if( count > d->pixels_cap )
    {
        ToriMem_Free(ToriMem_Ui(), d->pixels);
        d->pixels = ToriMem_Alloc(ToriMem_Ui(), (size_t)count * sizeof(*d->pixels));
        assert(d->pixels);
        d->pixels_cap = count;
    }
    d->tiles = tiles;
    d->scale = scale;
    d->background = background;
    d->mark_count = 0;
    d->next_floor = 0;
    d->plane = 0;
    d->draws_locs = false;
    d->column = 0;
    d->loc_count = 0;
}

void
SquareDrawing_Free(struct SquareDrawing* d)
{
    assert(d);
    ToriMem_Free(ToriMem_Ui(), d->pixels);
    ToriMem_Free(ToriMem_Ui(), d->marks);
    ToriMem_Free(ToriMem_Ui(), d->underlays.rgb);
    ToriMem_Free(ToriMem_Ui(), d->overlays.rgb);
    ToriMem_Free(ToriMem_Ui(), d->locs);
    *d = (struct SquareDrawing){ 0 };
}

/* First come the underlays, then the overlays of each plane. */
bool
SquareDrawing_NextMissingFloor(
    struct SquareDrawing* d,
    bool* overlay,
    int* id)
{
    int planes;

    assert(d);
    assert(d->tiles);
    assert(overlay);
    assert(id);
    planes = d->tiles->planes > 0 ? d->tiles->planes : 1;
    for( ; d->next_floor < SQUARE_TILES * SQUARE_TILES * (1 + planes); d->next_floor++ )
    {
        int const plane = d->next_floor / (SQUARE_TILES * SQUARE_TILES) - 1;
        int const index = d->next_floor % (SQUARE_TILES * SQUARE_TILES);

        *overlay = plane >= 0;
        *id = (int)(plane < 0 ? d->tiles->underlay[index] : d->tiles->overlay[plane][index]) - 1;
        if( *id >= 0 &&
            get_floor_colour(*overlay ? &d->overlays : &d->underlays, *id) == COLOUR_NOT_SET )
            return true;
    }
    return false;
}

void
SquareDrawing_SetFloorColour(
    struct SquareDrawing* d,
    bool overlay,
    int id,
    int rgb)
{
    struct FloorColours* const floors = overlay ? &d->overlays : &d->underlays;

    assert(id >= 0);
    assert(rgb >= SQUARE_NO_COLOUR);
    if( id >= floors->count )
    {
        int const count = id * 2 > 256 ? id * 2 : 256;

        floors->rgb = ToriMem_Realloc(ToriMem_Ui(), floors->rgb, (size_t)count * sizeof(int));
        assert(floors->rgb);
        for( int i = floors->count; i < count; i++ )
            floors->rgb[i] = COLOUR_NOT_SET;
        floors->count = count;
    }
    floors->rgb[id] = rgb;
}

int
SquareDrawing_NextMissingLoc(struct SquareDrawing const* d)
{
    assert(d);
    assert(d->tiles);
    for( int seen = 0, y = 0; d->draws_locs && y < SQUARE_TILES; y++ )
    {
        struct RSCache_WorldMapDecorList const* const list =
            &d->tiles->decor[d->plane][RSCache_WorldMapTileIndex(d->column, y)];

        if( d->loc_count < seen + list->count )
            return list->items[d->loc_count - seen].loc_id;
        seen += list->count;
    }
    return -1;
}

void
SquareDrawing_AddLocType(
    struct SquareDrawing* d,
    struct WorldMapLoc const* loc)
{
    assert(d);
    assert(loc);
    if( d->loc_count == d->loc_cap )
    {
        d->loc_cap = d->loc_cap ? d->loc_cap * 2 : 64;
        d->locs = ToriMem_Realloc(ToriMem_Ui(), d->locs, (size_t)d->loc_cap * sizeof(*d->locs));
        assert(d->locs);
    }
    d->locs[d->loc_count++] = *loc;
}

/* ---- a piece at a time ---- */

/* First the floors of all planes, then what stands on them. */
bool
SquareDrawing_DrawColumns(
    struct SquareDrawing* d,
    struct ToriDraw_Sprite* const* drawings,
    int drawing_count)
{
    int const columns = d->draws_locs ? LOC_COLUMNS_PER_STEP : FLOOR_COLUMNS_PER_STEP;
    int const planes = d->tiles->planes > 0 ? d->tiles->planes : 1;
    int loc = 0;

    assert(drawings || drawing_count == 0);
    assert(SquareDrawing_NextMissingLoc(d) < 0);
    for( int i = 0; i < columns; i++, d->column++ )
        for( int y = 0; y < SQUARE_TILES; y++ )
        {
            struct RSCache_WorldMapDecorList const* const list =
                &d->tiles->decor[d->plane][RSCache_WorldMapTileIndex(d->column, y)];

            if( !d->draws_locs )
                draw_floor(d, d->column, y, d->plane);
            for( int k = 0; d->draws_locs && k < list->count; k++ )
                draw_loc(
                    d, &list->items[k], &d->locs[loc++], d->column, y, drawings, drawing_count);
        }
    d->loc_count = 0;
    if( d->column < SQUARE_TILES )
        return true;
    d->column = 0;
    if( ++d->plane < planes )
        return true;
    d->plane = 0;
    if( d->draws_locs )
        return false;
    d->draws_locs = true;
    return true;
}
