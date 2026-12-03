#include "shademap.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static inline int
shademap2_coord(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int level)
{
    assert(sx >= 0 && sx < shademap->width);
    assert(sz >= 0 && sz < shademap->height);
    assert(level >= 0 && level < shademap->levels);
    return sx + sz * shademap->width + level * shademap->width * shademap->height;
}

/* A shade as the map stores it: one byte, as the reference's levelShademap. */
static inline uint8_t
shade_byte(int shade)
{
    assert(shade >= 0);
    assert(shade <= 255);
    return (uint8_t)shade;
}

struct Shademap2*
shademap2_new(
    int tile_width,
    int tile_height,
    int levels)
{
    struct Shademap2* shademap = ToriMem_Alloc(ToriMem_Scene(), sizeof(struct Shademap2));
    assert(shademap);
    shademap->map = ToriMem_Alloc(
        ToriMem_Scene(), (size_t)tile_width * (size_t)tile_height * (size_t)levels * sizeof(*shademap->map));
    assert(shademap->map);
    memset(shademap->map, 0, (size_t)tile_width * (size_t)tile_height * (size_t)levels * sizeof(*shademap->map));
    shademap->width = tile_width;
    shademap->height = tile_height;
    shademap->levels = levels;
    return shademap;
}

void
shademap2_free(struct Shademap2* shademap)
{
    if( !shademap )
        return;
    ToriMem_Free(ToriMem_Scene(), shademap->map);
    ToriMem_Free(ToriMem_Scene(), shademap);
}

void
shademap2_set(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int level,
    int shade)
{
    assert(shademap);
    shademap->map[shademap2_coord(shademap, sx, sz, level)] = shade_byte(shade);
}

bool
shademap2_in_bounds(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int level)
{
    /* The shademap is build-only (freed at build end). A runtime loc spawn
     * (WorldBuilder_ApplyLocChange) has none and needs no shade bake; that case
     * is answered by the caller (world_scenery.u.c's scenery_shade_* shims), so
     * reaching here without a map is a bug. */
    assert(shademap);
    return sx >= 0 && sx < shademap->width && sz >= 0 && sz < shademap->height && level >= 0 &&
           level < shademap->levels;
}

void
shademap2_set_wall_corner(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int orientation,
    int shade)
{
    switch( orientation )
    {
    case 0:
        if( shademap2_in_bounds(shademap, sx, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz + 1, slevel)] = shade_byte(shade);
        break;
    case 1:
        if( shademap2_in_bounds(shademap, sx + 1, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz + 1, slevel)] = shade_byte(shade);
        break;
    case 2:
        if( shademap2_in_bounds(shademap, sx + 1, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz, slevel)] = shade_byte(shade);
        break;
    case 3:
        if( shademap2_in_bounds(shademap, sx, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz, slevel)] = shade_byte(shade);
        break;
    default:
        assert(false && "Invalid orientation");
        break;
    }
}

void
shademap2_set_wall(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int orientation,
    int shade)
{
    switch( orientation )
    {
    case 0:
        if( shademap2_in_bounds(shademap, sx, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz, slevel)] = shade_byte(shade);
        if( shademap2_in_bounds(shademap, sx, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz + 1, slevel)] = shade_byte(shade);
        break;
    case 1:
        if( shademap2_in_bounds(shademap, sx, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz + 1, slevel)] = shade_byte(shade);
        if( shademap2_in_bounds(shademap, sx + 1, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz + 1, slevel)] = shade_byte(shade);
        break;
    case 2:
        if( shademap2_in_bounds(shademap, sx + 1, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz, slevel)] = shade_byte(shade);
        if( shademap2_in_bounds(shademap, sx + 1, sz + 1, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz + 1, slevel)] = shade_byte(shade);
        break;
    case 3:
        if( shademap2_in_bounds(shademap, sx, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx, sz, slevel)] = shade_byte(shade);
        if( shademap2_in_bounds(shademap, sx + 1, sz, slevel) )
            shademap->map[shademap2_coord(shademap, sx + 1, sz, slevel)] = shade_byte(shade);
        break;
    default:
        assert(false && "Invalid orientation");
        break;
    }
}

void
shademap2_set_sized(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel,
    int size_x,
    int size_z,
    int shade)
{
    for( int x = 0; x < size_x; x++ )
    {
        for( int z = 0; z < size_z; z++ )
        {
            if( shademap2_in_bounds(shademap, sx + x, sz + z, slevel) )
                shademap->map[shademap2_coord(shademap, sx + x, sz + z, slevel)] = shade_byte(shade);
        }
    }
}

int
shademap2_get(
    struct Shademap2* shademap,
    int sx,
    int sz,
    int slevel)
{
    assert(shademap2_in_bounds(shademap, sx, sz, slevel));
    return shademap->map[shademap2_coord(shademap, sx, sz, slevel)];
}
