#include "worldmap/player_heatmap.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <math.h>
#include <string.h>

enum
{
    LIFETIME_STEPS = 50,
    SQUARE_TILES = 64,
    RADIUS_TILES = 18,     /* of a spot */
    MAX_RADIUS = 64,       /* in pixels */
    HEAT_PER_PLAYER = 256, /* the heat of one player, in the middle of his spot */
    MAX_HEAT = 2000,
    /* A colour for each of the first sixteen, from blue to yellow; then one for so many again as
     * there were, to red and on. */
    SINGLE_COLOURS = 16,
    DOUBLING_COLOURS = 7,
    COLOURS = SINGLE_COLOURS + DOUBLING_COLOURS
};

/* One part of it: `hue` is a third on or back for red and blue. Of the whole circle. */
static uint32_t
hue_to_channel(
    double hue,
    double p,
    double q)
{
    double value = p;

    if( hue < 0.0 )
        hue += 1.0;
    if( hue > 1.0 )
        hue -= 1.0;
    if( hue < 1.0 / 6.0 )
        value = p + (q - p) * 6.0 * hue;
    else if( hue < 0.5 )
        value = q;
    else if( hue < 2.0 / 3.0 )
        value = p + (q - p) * (2.0 / 3.0 - hue) * 6.0;
    return (uint32_t)(value * 255.0);
}

static uint32_t
hsl_to_rgb(
    int degrees,
    double lightness)
{
    double const hue = degrees / 360.0;
    double const full = 0.9999;
    double const q =
        lightness < 0.5 ? lightness * (1.0 + full) : lightness + full - lightness * full;
    double const p = 2.0 * lightness - q;

    return 0xFF000000u | hue_to_channel(hue + 1.0 / 3.0, p, q) << 16 |
           hue_to_channel(hue, p, q) << 8 | hue_to_channel(hue - 1.0 / 3.0, p, q);
}

static void
make_colours(uint32_t colours[COLOURS])
{
    for( int i = 0; i < SINGLE_COLOURS; i++ )
        colours[i] = hsl_to_rgb(240 - 12 * i, i * 0.425 / 16.0 + 0.075);
    for( int i = 0; i < DOUBLING_COLOURS; i++ )
        colours[SINGLE_COLOURS + i] = hsl_to_rgb(48 - 8 * i, 0.5);
}

static uint32_t
get_heat_colour(
    uint32_t const colours[COLOURS],
    int heat)
{
    int at = (heat + 63) / HEAT_PER_PLAYER;
    int doublings = 0;

    if( at <= 0 )
        return 0xFF000000u;
    at = at > MAX_HEAT ? MAX_HEAT - 1 : at - 1;
    if( at < SINGLE_COLOURS )
        return colours[at];
    while( at >= SINGLE_COLOURS * 2 << doublings )
        doublings++;
    return colours[SINGLE_COLOURS + doublings];
}

bool
Heatmap_IsStale(
    struct Heatmap const* h,
    struct HeatmapView const* place,
    uint64_t step)
{
    assert(h);
    assert(place);
    return !h->is_drawn || step - h->step >= LIFETIME_STEPS ||
           memcmp(&h->place, place, sizeof(*place)) != 0;
}

static void
add_spot(
    int* heat,
    struct HeatmapView const* place,
    int const* spot, /* a quarter of it, for all four are alike */
    int radius,
    int x,
    int y)
{
    for( int dy = -radius; dy <= radius; dy++ )
        for( int dx = -radius; dx <= radius; dx++ )
            if( x + dx >= 0 && x + dx < place->box_width && y + dy >= 0 &&
                y + dy < place->box_height )
                heat[(y + dy) * place->box_width + x + dx] +=
                    spot[(dy < 0 ? -dy : dy) * (radius + 1) + (dx < 0 ? -dx : dx)];
}

void
Heatmap_DrawImage(
    struct Heatmap* h,
    struct HeatmapView const* place,
    uint64_t step,
    struct HeatmapPoint const* people,
    int count)
{
    size_t const size = (size_t)place->box_width * (size_t)place->box_height;
    int const wide = place->square_px * RADIUS_TILES / SQUARE_TILES;
    int const radius = wide < 1 ? 1 : wide > MAX_RADIUS ? MAX_RADIUS : wide;
    double const sigma = radius / 3.0 > 0.5 ? radius / 3.0 : 0.5;
    int spot[(MAX_RADIUS + 1) * (MAX_RADIUS + 1)];
    uint32_t colours[COLOURS];
    int* heat;

    assert(h);
    assert(count == 0 || people);
    assert(size > 0);
    make_colours(colours);
    for( int y = 0; y <= radius; y++ )
        for( int x = 0; x <= radius; x++ )
            spot[y * (radius + 1) + x] =
                (int)(exp(-(double)(x * x + y * y) / (2.0 * sigma * sigma)) * HEAT_PER_PLAYER);
    heat = ToriMem_Calloc(ToriMem_Ui(), size, sizeof(*heat));
    assert(heat);
    for( int i = 0; i < count; i++ )
        add_spot(
            heat,
            place,
            spot,
            radius,
            place->box_width / 2 +
                (people[i].x - place->middle_x) * place->square_px / SQUARE_TILES,
            place->box_height / 2 -
                (people[i].y - place->middle_y) * place->square_px / SQUARE_TILES);
    Heatmap_FreePixels(h);
    h->pixels = ToriMem_Alloc(ToriMem_Ui(), size * sizeof(*h->pixels));
    assert(h->pixels);
    for( size_t i = 0; i < size; i++ )
        h->pixels[i] = get_heat_colour(colours, heat[i]);
    ToriMem_Free(ToriMem_Ui(), heat);
    h->place = *place;
    h->step = step;
    h->is_drawn = true;
}

void
Heatmap_FreePixels(struct Heatmap* h)
{
    assert(h);
    ToriMem_Free(ToriMem_Ui(), h->pixels);
    h->pixels = NULL;
}
