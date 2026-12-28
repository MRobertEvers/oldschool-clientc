#include "render/minimap_bake.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_minimap_tile_rotation_map[4][16] = {
    { 0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15 },
    { 12, 8,  4,  0,  13, 9,  5,  1,  14, 10, 6,  2,  15, 11, 7,  3  },
    { 15, 14, 13, 12, 11, 10, 9,  8,  7,  6,  5,  4,  3,  2,  1,  0  },
    { 3,  7,  11, 15, 2,  6,  10, 14, 1,  5,  9,  13, 0,  4,  8,  12 },
};

static int g_minimap_tile_mask[16][16] = {
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },
    { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 0, 0, 0, 1, 1, 0, 0, 1, 1, 1, 0, 1, 1, 1, 1 },
    { 1, 1, 0, 0, 1, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 },
    { 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1 },
    { 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1, 1, 1, 1, 1, 1 },
    { 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0, 1, 1, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0 },
    { 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1, 1, 0, 0, 1, 1 },
    { 1, 1, 1, 1, 1, 1, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0 },
    { 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 0, 1, 1, 1 },
    { 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 1, 1, 1 }
};

static void
minimap_fill_tile(
    uint32_t* pixel_buffer,
    int stride,
    int x,
    int y,
    int background_rgb,
    int foreground_rgb,
    int angle,
    int shape,
    int clip_width,
    int clip_height)
{
    assert(shape >= 0 && shape < 16);
    assert(angle >= 0 && angle < 4);

    if( x + 3 < 0 || x >= clip_width || y + 3 < 0 || y >= clip_height )
        return;

    int* mask = g_minimap_tile_mask[shape];
    int* rotation = g_minimap_tile_rotation_map[angle];

    int offset = x + y * stride;

    /* Which of the two colours a tile can even show is decided by its overlay
     * shape, before any masking: World.setGround (World.ts:259/275/291) stores a
     * PLAIN tile as a QuickGround carrying ONLY the underlay colour, a DIAGONAL
     * (full-tile overlay) as a QuickGround carrying ONLY the overlay colour, and
     * everything else as a Ground carrying both. The distinction is invisible
     * while both colours are set — the shape masks are all-0 and all-1 — and
     * decides the tile when one is 0. A 0xFF00FF overlay resolves to no colour
     * and must leave the tile empty rather than fall through to the underlay,
     * which is what buried the Inferno's lava under its own floor. */
    if( shape == MINIMAP_TILE_SHAPE_PLAIN || shape == MINIMAP_TILE_SHAPE_DIAGONAL )
    {
        int const rgb = shape == MINIMAP_TILE_SHAPE_PLAIN ? background_rgb : foreground_rgb;
        if( rgb == 0 )
            return;
        for( int i = 0; i < 4; i++ )
        {
            int current_y = y + i;
            if( current_y >= 0 && current_y < clip_height )
            {
                for( int px = 0; px < 4; px++ )
                    if( x + px >= 0 && x + px < clip_width )
                        pixel_buffer[offset + px] = (uint32_t)rgb;
            }
            offset += stride;
        }
        return;
    }

    int shape_vertex_index = 0;
    if( background_rgb != 0 )
    {
        for( int i = 0; i < 4; i++ )
        {
            int current_y = y + i;
            if( current_y >= 0 && current_y < clip_height )
            {
                int color0 =
                    mask[rotation[shape_vertex_index++]] == 0 ? background_rgb : foreground_rgb;
                int color1 =
                    mask[rotation[shape_vertex_index++]] == 0 ? background_rgb : foreground_rgb;
                int color2 =
                    mask[rotation[shape_vertex_index++]] == 0 ? background_rgb : foreground_rgb;
                int color3 =
                    mask[rotation[shape_vertex_index++]] == 0 ? background_rgb : foreground_rgb;

                if( x >= 0 && x < clip_width )
                    pixel_buffer[offset] = (uint32_t)color0;
                if( x + 1 >= 0 && x + 1 < clip_width )
                    pixel_buffer[offset + 1] = (uint32_t)color1;
                if( x + 2 >= 0 && x + 2 < clip_width )
                    pixel_buffer[offset + 2] = (uint32_t)color2;
                if( x + 3 >= 0 && x + 3 < clip_width )
                    pixel_buffer[offset + 3] = (uint32_t)color3;
            }
            else
            {
                shape_vertex_index += 4;
            }
            offset += stride;
        }
        return;
    }

    for( int i = 0; i < 4; i++ )
    {
        int current_y = y + i;
        if( current_y >= 0 && current_y < clip_height )
        {
            if( mask[rotation[shape_vertex_index++]] != 0 )
            {
                if( x >= 0 && x < clip_width )
                    pixel_buffer[offset] = (uint32_t)foreground_rgb;
            }
            if( mask[rotation[shape_vertex_index++]] != 0 )
            {
                if( x + 1 >= 0 && x + 1 < clip_width )
                    pixel_buffer[offset + 1] = (uint32_t)foreground_rgb;
            }
            if( mask[rotation[shape_vertex_index++]] != 0 )
            {
                if( x + 2 >= 0 && x + 2 < clip_width )
                    pixel_buffer[offset + 2] = (uint32_t)foreground_rgb;
            }
            if( mask[rotation[shape_vertex_index++]] != 0 )
            {
                if( x + 3 >= 0 && x + 3 < clip_width )
                    pixel_buffer[offset + 3] = (uint32_t)foreground_rgb;
            }
        }
        else
        {
            shape_vertex_index += 4;
        }
        offset += stride;
    }
}

static void
minimap_draw_wall_bits(
    uint32_t* pixel_buffer,
    int stride,
    int x,
    int y,
    int wall,
    uint32_t rgb,
    int clip_width,
    int clip_height)
{
    int offset = y * stride + x;

    if( wall & MINIMAP_WALL_WEST )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_y = y + p;
            if( current_y >= 0 && current_y < clip_height && x >= 0 && x < clip_width )
                pixel_buffer[offset + p * stride] = rgb;
        }
    }

    if( wall & MINIMAP_WALL_NORTH )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_x = x + p;
            if( current_x >= 0 && current_x < clip_width && y >= 0 && y < clip_height )
                pixel_buffer[offset + p] = rgb;
        }
    }

    if( wall & MINIMAP_WALL_EAST )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_y = y + p;
            int current_x = x + 3;
            if( current_y >= 0 && current_y < clip_height && current_x >= 0 &&
                current_x < clip_width )
                pixel_buffer[offset + 3 + p * stride] = rgb;
        }
    }

    if( wall & MINIMAP_WALL_SOUTH )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_x = x + p;
            int current_y = y + 3;
            if( current_x >= 0 && current_x < clip_width && current_y >= 0 &&
                current_y < clip_height )
                pixel_buffer[offset + p + 3 * stride] = rgb;
        }
    }

    if( wall & MINIMAP_WALL_NORTHEAST_SOUTHWEST )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_x = x + (3 - p);
            int current_y = y + p;
            if( current_x >= 0 && current_x < clip_width && current_y >= 0 &&
                current_y < clip_height )
                pixel_buffer[offset + p * stride + (3 - p)] = rgb;
        }
    }

    if( wall & MINIMAP_WALL_NORTHWEST_SOUTHEAST )
    {
        for( int p = 0; p < 4; p++ )
        {
            int current_x = x + p;
            int current_y = y + p;
            if( current_x >= 0 && current_x < clip_width && current_y >= 0 &&
                current_y < clip_height )
                pixel_buffer[offset + p * stride + p] = rgb;
        }
    }

    /* Rect-corner walls: one pixel in the tile's corner. */
    static const struct
    {
        int bit;
        int dx;
        int dy;
    } corners[4] = {
        { MINIMAP_WALL_CORNER_NORTHWEST, 0, 0 },
        { MINIMAP_WALL_CORNER_NORTHEAST, 3, 0 },
        { MINIMAP_WALL_CORNER_SOUTHEAST, 3, 3 },
        { MINIMAP_WALL_CORNER_SOUTHWEST, 0, 3 },
    };
    for( int c = 0; c < 4; c++ )
    {
        if( !(wall & corners[c].bit) )
            continue;
        int current_x = x + corners[c].dx;
        int current_y = y + corners[c].dy;
        if( current_x >= 0 && current_x < clip_width && current_y >= 0 &&
            current_y < clip_height )
            pixel_buffer[offset + corners[c].dy * stride + corners[c].dx] = rgb;
    }
}

/** Wall lines: WALL_* bits draw white; DOOR_* bits (interactive wall locs —
 * doors) draw the same line positions red (reference drawDetail inactiveRgb /
 * activeRgb, Client.ts:5548/5636). */
static void
minimap_draw_wall(
    uint32_t* pixel_buffer,
    int stride,
    int x,
    int y,
    int wall,
    int clip_width,
    int clip_height)
{
    if( x + 3 < 0 || x >= clip_width || y + 3 < 0 || y >= clip_height )
        return;

    minimap_draw_wall_bits(
        pixel_buffer, stride, x, y, wall & MINIMAP_WALL_MASK, 0xFFFFFFFFu, clip_width, clip_height);
    minimap_draw_wall_bits(
        pixel_buffer,
        stride,
        x,
        y,
        (wall >> MINIMAP_DOOR_SHIFT) & MINIMAP_WALL_MASK,
        0xFFEE0000u,
        clip_width,
        clip_height);
}

/* Ground and detail are two independent passes in the reference
 * (minimapBuildBuffer runs render2DGround over every square, then drawDetail
 * over every square, Client.ts:5530/5551), and a tile can take part in the
 * second without the first: World.setWall creates the Square itself, so a
 * wall on a tile with no floor still draws its line. Bailing out of the whole
 * tile when it has no colour dropped every such wall — the Inferno's outer
 * arena wall stands on floorless tiles and vanished entirely. */

/** Ground colour of one tile of one source level onto the shared pixel grid. */
static void
minimap_bake_tile_ground(
    struct Minimap* minimap,
    uint32_t* pixels,
    int pw,
    int ph,
    int sx,
    int sz,
    int level)
{
    int rgb_background = minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_BACKGROUND);
    int rgb_foreground = minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_FOREGROUND);

    if( rgb_foreground != 0 || rgb_background != 0 )
        minimap_fill_tile(
            pixels,
            pw,
            sx * 4,
            (minimap->height - sz) * 4,
            rgb_background,
            rgb_foreground,
            minimap_tile_rotation(minimap, sx, sz, level),
            minimap_tile_shape(minimap, sx, sz, level),
            pw,
            ph);
}

/** Wall/door lines of one tile of one source level onto the shared pixel grid. */
static void
minimap_bake_tile_detail(
    struct Minimap* minimap,
    uint32_t* pixels,
    int pw,
    int ph,
    int sx,
    int sz,
    int level)
{
    int wall = minimap_tile_wall(minimap, sx, sz, level);
    if( wall != 0 )
        minimap_draw_wall(pixels, pw, sx * 4, (minimap->height - sz) * 4, wall, pw, ph);
}

/* One pass of one tile of the bake: pass 0 its ground, pass 1 its lines,
 * for the level itself and the VisBelow layer above it (see
 * minimap_bake_argb). Writes only the tile's own 4x4 pixels. */
static void
minimap_bake_tile_pass(
    struct Minimap* minimap,
    uint32_t* pixels,
    int pw,
    int ph,
    int level,
    uint8_t const* tile_flags,
    int sx,
    int sz,
    int pass)
{
    int const plane = minimap->width * minimap->height;
    int const idx = sx + sz * minimap->width;
    int const own = tile_flags ? tile_flags[idx + level * plane] : 0;
    bool const draw_own = (own & (MINIMAP_FLAG_VIS_BELOW | MINIMAP_FLAG_FORCE_HIGH_DETAIL)) == 0;
    bool const draw_above = level + 1 < minimap->levels && tile_flags &&
                            (tile_flags[idx + (level + 1) * plane] & MINIMAP_FLAG_VIS_BELOW) != 0;

    if( pass == 0 )
    {
        if( draw_own )
            minimap_bake_tile_ground(minimap, pixels, pw, ph, sx, sz, level);
        if( draw_above )
            minimap_bake_tile_ground(minimap, pixels, pw, ph, sx, sz, level + 1);
    }
    else
    {
        if( draw_own )
            minimap_bake_tile_detail(minimap, pixels, pw, ph, sx, sz, level);
        if( draw_above )
            minimap_bake_tile_detail(minimap, pixels, pw, ph, sx, sz, level + 1);
    }
}

/* TORIRS_MINIMAP_DUMP=1: per-level tile counts, then the grid as one char per
 * tile — ' ' nothing, '.' underlay only, 'O' overlay, 'W'/'D' a wall/door line
 * (which wins the cell, since a wall is what a bare outline looks like).
 * Separates "no colour reached the minimap" from "the colour is there and the
 * bake or the blit drops it" — the two look identical on screen. */
static void
minimap_dump_level(
    struct Minimap* minimap,
    int level)
{
    int n_bg = 0;
    int n_fg = 0;
    int n_wall = 0;
    uint32_t sample_bg = 0;
    uint32_t sample_fg = 0;
    for( int i = 0; i < minimap->width * minimap->height; i++ )
    {
        int const sx = i % minimap->width;
        int const sz = i / minimap->width;
        uint32_t const bg = (uint32_t)minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_BACKGROUND);
        uint32_t const fg = (uint32_t)minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_FOREGROUND);
        if( bg )
        {
            n_bg++;
            sample_bg = bg;
        }
        if( fg )
        {
            n_fg++;
            sample_fg = fg;
        }
        if( minimap_tile_wall(minimap, sx, sz, level) )
            n_wall++;
    }
    fprintf(
        stderr,
        "minimap level=%d: bg=%d (e.g. %06X) fg=%d (e.g. %06X) wall=%d\n",
        level,
        n_bg,
        sample_bg,
        n_fg,
        sample_fg,
        n_wall);

    fprintf(stderr, "minimap dump level=%d %dx%d\n", level, minimap->width, minimap->height);
    for( int sz = minimap->height - 1; sz >= 0; sz-- )
    {
        fprintf(stderr, "%3d ", sz);
        for( int sx = 0; sx < minimap->width; sx++ )
        {
            int const wall = minimap_tile_wall(minimap, sx, sz, level);
            char cell = ' ';
            if( minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_FOREGROUND) )
                cell = 'O';
            else if( minimap_tile_rgb(minimap, sx, sz, level, MINIMAP_BACKGROUND) )
                cell = '.';
            if( wall )
                cell = (wall >> MINIMAP_DOOR_SHIFT) ? 'D' : 'W';
            fputc(cell, stderr);
        }
        fputc('\n', stderr);
    }
}

uint32_t*
minimap_bake_argb(
    struct Minimap* minimap,
    int level,
    uint8_t const* tile_flags,
    int* out_width,
    int* out_height)
{
    assert(minimap);
    assert(out_width);
    assert(out_height);

    const int pw = minimap->width * 4;
    const int ph = minimap->height * 4;
    /* lib:toridraw: the one caller hands it to ToriDraw_SpriteNewFromArgbOwned. */
    uint32_t* pixels =
        (uint32_t*)TORIDRAW_MALLOC((size_t)pw * (size_t)ph * sizeof(uint32_t));
    assert(pixels);

    if( level < 0 )
        level = 0;
    if( level >= minimap->levels )
        level = minimap->levels - 1;

    if( getenv("TORIRS_MINIMAP_DUMP") )
        minimap_dump_level(minimap, level);

    const uint32_t black_argb = 0xFF000000u;
    for( int y = 0; y < ph; y++ )
    {
        uint32_t* row = pixels + y * pw;
        for( int x = 0; x < pw; x++ )
            row[x] = black_argb;
    }

    /* Reference minimapBuildBuffer (Client.ts:5519): a tile of the requested
     * level is drawn unless its land settings say VisBelow/ForceHighDetail (its
     * floor is a hole onto the level below), and the level above is drawn over
     * it wherever *that* level is VisBelow — how an upstairs balcony overhang or
     * a hole in the floor shows the level below on the map you're standing on.
     * A LinkBelow bridge deck is NOT handled here: it is pulled onto this level
     * structurally by the push-down (minimap_push_down_tiles), the same way the
     * reference shifts World tiles before baking. So this composite reads the
     * already-shifted tiles against raw mapl (tile_flags), which is why the deck
     * ends up drawn at level 0.
     * tile_flags is World.tile_flags (may be NULL: then draw the plain level).
     *
     * Every tile's ground goes down before any tile's walls, as in the
     * reference: a VisBelow tile of the level above is a full 4x4 fill, and
     * painting it per tile right after this level's walls erased the wall
     * lines under it — ToB Maiden's L-wall corners at the corridor junctions. */
    for( int pass = 0; pass < 2; pass++ )
        for( int sx = 0; sx < minimap->width; sx++ )
            for( int sz = 0; sz < minimap->height; sz++ )
                minimap_bake_tile_pass(minimap, pixels, pw, ph, level, tile_flags, sx, sz, pass);

    *out_width = pw;
    *out_height = ph;
    return pixels;
}

uint32_t*
minimap_bake_blank(struct Minimap const* minimap)
{
    size_t const count = (size_t)minimap->width * 4u * (size_t)minimap->height * 4u;
    /* lib:toridraw: as minimap_bake_argb's. */
    uint32_t* const pixels = (uint32_t*)TORIDRAW_MALLOC(count * sizeof(uint32_t));

    assert(minimap);
    assert(pixels);
    for( size_t i = 0; i < count; i++ )
        pixels[i] = 0xFF000000u;
    return pixels;
}

void
minimap_bake_redraw_tile(
    struct Minimap* minimap,
    uint32_t* pixels,
    int pw,
    int ph,
    int level,
    uint8_t const* tile_flags,
    int sx,
    int sz)
{
    int const x = sx * 4;
    int const y = (minimap->height - sz) * 4;

    assert(minimap);
    assert(pixels);
    assert(pw == minimap->width * 4);
    assert(ph == minimap->height * 4);
    assert(sx >= 0 && sx < minimap->width);
    assert(sz >= 0 && sz < minimap->height);
    if( level < 0 )
        level = 0;
    if( level >= minimap->levels )
        level = minimap->levels - 1;

    /* The bake's black, then its two passes, on this tile's pixels alone:
     * every pass writes inside its own tile, so the rest of the map is
     * exactly what the full bake left. */
    for( int row = y; row < y + 4; row++ )
    {
        if( row < 0 || row >= ph )
            continue;
        for( int col = x; col < x + 4 && col < pw; col++ )
            pixels[row * pw + col] = 0xFF000000u;
    }
    minimap_bake_tile_pass(minimap, pixels, pw, ph, level, tile_flags, sx, sz, 0);
    minimap_bake_tile_pass(minimap, pixels, pw, ph, level, tile_flags, sx, sz, 1);
}

void
minimap_compute_camera_src_anchor(
    int camera_world_x,
    int camera_world_z,
    int sprite_w,
    int sprite_h,
    int map_tile_w,
    int map_tile_h,
    int* out_src_anchor_x,
    int* out_src_anchor_y)
{
    assert(out_src_anchor_x);
    assert(out_src_anchor_y);
    if( sprite_w <= 0 || sprite_h <= 0 || map_tile_w <= 0 || map_tile_h <= 0 )
        return;

    *out_src_anchor_x = 0;
    *out_src_anchor_y = 0;

    int const px_per_tile_x = sprite_w / map_tile_w;
    int const px_per_tile_z = sprite_h / map_tile_h;
    *out_src_anchor_x = (camera_world_x * px_per_tile_x) / 128;
    *out_src_anchor_y = sprite_h - (camera_world_z * px_per_tile_z) / 128;
}

bool
minimap_mapscene_draws_at_level(
    uint8_t const* tile_flags,
    int scene_size,
    int level_count,
    int bake_level,
    int icon_level,
    int icon_x,
    int icon_z)
{
    int plane;
    int index;

    if( icon_x < 0 || icon_x >= scene_size || icon_z < 0 || icon_z >= scene_size )
        return false;

    plane = scene_size * scene_size;
    index = icon_x + icon_z * scene_size;

    /* This level's own icon, unless the tile is showing something else. */
    if( icon_level == bake_level )
        return !tile_flags ||
               (tile_flags[index + bake_level * plane] &
                (MINIMAP_FLAG_VIS_BELOW | MINIMAP_FLAG_FORCE_HIGH_DETAIL)) == 0;

    /* The storey above, seen through its own floor. */
    if( tile_flags && icon_level == bake_level + 1 && bake_level + 1 < level_count )
        return (tile_flags[index + (bake_level + 1) * plane] & MINIMAP_FLAG_VIS_BELOW) != 0;

    return false;
}

void
minimap_plot_mapscene(
    uint32_t* destination,
    int destination_w,
    int destination_h,
    uint32_t const* sprite_argb,
    int sprite_w,
    int sprite_h,
    int sprite_crop_x,
    int sprite_crop_y,
    int tile_x,
    int tile_z,
    int map_height,
    int loc_w,
    int loc_l)
{
    minimap_plot_mapscene_clipped(
        destination,
        destination_w,
        destination_h,
        sprite_argb,
        sprite_w,
        sprite_h,
        sprite_crop_x,
        sprite_crop_y,
        tile_x,
        tile_z,
        map_height,
        loc_w,
        loc_l,
        0,
        0,
        destination_w,
        destination_h);
}

void
minimap_plot_mapscene_clipped(
    uint32_t* destination,
    int destination_w,
    int destination_h,
    uint32_t const* sprite_argb,
    int sprite_w,
    int sprite_h,
    int sprite_crop_x,
    int sprite_crop_y,
    int tile_x,
    int tile_z,
    int map_height,
    int loc_w,
    int loc_l,
    int clip_x0,
    int clip_y0,
    int clip_x1,
    int clip_y1)
{
    int base_x;
    int base_y;

    assert(destination);
    assert(sprite_argb);
    if( clip_x0 < 0 )
        clip_x0 = 0;
    if( clip_y0 < 0 )
        clip_y0 = 0;
    if( clip_x1 > destination_w )
        clip_x1 = destination_w;
    if( clip_y1 > destination_h )
        clip_y1 = destination_h;

    base_x = tile_x * 4 + (loc_w * 4 - sprite_w) / 2 + sprite_crop_x;
    base_y = (map_height - tile_z - (loc_l - 1)) * 4 + (loc_l * 4 - sprite_h) / 2 + sprite_crop_y;

    for( int y = 0; y < sprite_h; y++ )
    {
        int destination_y = base_y + y;
        uint32_t const* source_row;
        uint32_t* destination_row;

        if( destination_y < clip_y0 || destination_y >= clip_y1 )
            continue;
        source_row = sprite_argb + (size_t)y * sprite_w;
        destination_row = destination + (size_t)destination_y * destination_w;
        for( int x = 0; x < sprite_w; x++ )
        {
            int destination_x = base_x + x;
            uint32_t pixel = source_row[x];

            if( destination_x < clip_x0 || destination_x >= clip_x1 || (pixel >> 24) == 0 )
                continue;
            destination_row[destination_x] = pixel;
        }
    }
}
