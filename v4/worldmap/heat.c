#include "worldmap/heat.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <math.h>
#include <string.h>

enum
{
    LASTS_STEPS = 50,
    SQUARE_TILES = 64,
    RADIUS_TILES = 18, /* of a spot */
    RADIUS_MOST = 64,  /* in pixels */
    WHOLE = 256,       /* the heat of one player, in the middle of his spot */
    HEAT_MOST = 2000,
    /* A colour for each of the first sixteen, from blue to yellow; then one for so many again as
     * there were, to red and on. */
    SINGLE = 16,
    DOUBLINGS = 7,
    COLOURS = SINGLE + DOUBLINGS
};

/* One part of it: `hue` is a third on or back for red and blue. Of the whole circle. */
static uint32_t
part_of(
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
rgb_of(
    int degrees,
    double lightness)
{
    double const hue = degrees / 360.0;
    double const full = 0.9999;
    double const q =
        lightness < 0.5 ? lightness * (1.0 + full) : lightness + full - lightness * full;
    double const p = 2.0 * lightness - q;

    return 0xFF000000u | part_of(hue + 1.0 / 3.0, p, q) << 16 | part_of(hue, p, q) << 8 |
           part_of(hue - 1.0 / 3.0, p, q);
}

static void
make_colours(uint32_t colours[COLOURS])
{
    for( int i = 0; i < SINGLE; i++ )
        colours[i] = rgb_of(240 - 12 * i, i * 0.425 / 16.0 + 0.075);
    for( int i = 0; i < DOUBLINGS; i++ )
        colours[SINGLE + i] = rgb_of(48 - 8 * i, 0.5);
}

static uint32_t
colour_of(
    uint32_t const colours[COLOURS],
    int heat)
{
    int at = (heat + 63) / WHOLE;
    int doublings = 0;

    if( at <= 0 )
        return 0xFF000000u;
    at = at > HEAT_MOST ? HEAT_MOST - 1 : at - 1;
    if( at < SINGLE )
        return colours[at];
    while( at >= SINGLE * 2 << doublings )
        doublings++;
    return colours[SINGLE + doublings];
}

bool
Heat_IsStale(
    struct Heat const* h,
    struct HeatPlace const* place,
    uint64_t step)
{
    assert(h);
    assert(place);
    return !h->is_drawn || step - h->step >= LASTS_STEPS ||
           memcmp(&h->place, place, sizeof(*place)) != 0;
}

static void
add_spot(
    int* heat,
    struct HeatPlace const* place,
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
Heat_Draw(
    struct Heat* h,
    struct HeatPlace const* place,
    uint64_t step,
    struct HeatPoint const* people,
    int count)
{
    size_t const size = (size_t)place->box_width * (size_t)place->box_height;
    int const wide = place->square_px * RADIUS_TILES / SQUARE_TILES;
    int const radius = wide < 1 ? 1 : wide > RADIUS_MOST ? RADIUS_MOST : wide;
    double const sigma = radius / 3.0 > 0.5 ? radius / 3.0 : 0.5;
    int spot[(RADIUS_MOST + 1) * (RADIUS_MOST + 1)];
    uint32_t colours[COLOURS];
    int* heat;

    assert(h);
    assert(count == 0 || people);
    assert(size > 0);
    make_colours(colours);
    for( int y = 0; y <= radius; y++ )
        for( int x = 0; x <= radius; x++ )
            spot[y * (radius + 1) + x] =
                (int)(exp(-(double)(x * x + y * y) / (2.0 * sigma * sigma)) * WHOLE);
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
    Heat_FreePixels(h);
    h->pixels = ToriMem_Alloc(ToriMem_Ui(), size * sizeof(*h->pixels));
    assert(h->pixels);
    for( size_t i = 0; i < size; i++ )
        h->pixels[i] = colour_of(colours, heat[i]);
    ToriMem_Free(ToriMem_Ui(), heat);
    h->place = *place;
    h->step = step;
    h->is_drawn = true;
}

void
Heat_FreePixels(struct Heat* h)
{
    assert(h);
    ToriMem_Free(ToriMem_Ui(), h->pixels);
    h->pixels = NULL;
}
