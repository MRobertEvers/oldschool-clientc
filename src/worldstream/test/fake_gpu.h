#ifndef WORLDSTREAM_FAKE_GPU_H
#define WORLDSTREAM_FAKE_GPU_H

/*
 * The renderer's side of GPU memory, in small: the game says which window is
 * LIVE and where the player is, and the renderer keeps every version it holds
 * on one list until it needs the room.
 *
 *   a part needs a buffer:  a free one of its class;
 *                           else a new one, while that keeps within the BUDGET;
 *                           else a free one of another class goes, and then the
 *                           version that is not live and the farthest from the
 *                           player, its buffers to the free ones; and again.
 *
 * Live: what is drawn, and what was sent or kept for the window in use or the
 * wanted one. A version another took the place of, that was given up, or whose
 * content the server changed, goes before any that only left the window. What a frame
 * in flight may read stays. The budget is one picture (this window's, or the
 * one before until this is whole) and `ahead` bytes.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define GPU_ZONES 4096
#define GPU_PARTS 96
#define GPU_FREE 8192
#define GPU_FRAMES_IN_FLIGHT 3u

struct GpuZone
{
    uint32_t id; /* 0: none */
    int32_t x;
    int32_t z;
    /* What it was made from, and of how many parts. */
    uint32_t map;
    int sides;
    int parts;
    int buffers;
    uint32_t size[GPU_PARTS];
    uint32_t drawn_last; /* the last frame that did */
    bool drawn;
    bool left; /* it was, and nobody's since: it may be found again */
    bool changed; /* by the server: not to be found again once it is left */
    bool dead;    /* replaced or given up: never drawn again */
    int next;
    int before;
};

struct GpuBuffer
{
    uint32_t size;
    uint32_t drawn_last;
};

struct Gpu
{
    struct GpuZone zone[GPU_ZONES];
    int first; /* the list, -1 */
    int spare_zone;
    struct GpuBuffer free[GPU_FREE];
    int frees;
    /* What the game said. */
    int32_t live[2][3]; /* the window in use, and the wanted: x, z, side (0 none) */
    int32_t player_x;
    int32_t player_z;
    uint32_t frame;
    uint64_t ahead;
    uint64_t picture_before;
    uint64_t bytes;
    uint64_t bytes_max;
    uint64_t picture_max;
    /* The last buffer went over the budget though something could have gone. */
    bool wrong;
    int made;
    int reused;
    int evicted;
    int found;
};

/* The size a buffer of so many bytes is made in: four classes an octave. */
static uint32_t
gpu_class(uint32_t bytes)
{
    uint32_t octave = 4096;
    uint32_t size;

    while( octave * 2 <= bytes )
        octave *= 2;
    for( size = octave; size < bytes; size += octave / 4 )
        ;
    return size;
}

static void
gpu_open(
    struct Gpu* g,
    uint64_t ahead)
{
    memset(g, 0, sizeof(*g));
    g->first = -1;
    g->ahead = ahead;
    for( int i = 0; i < GPU_ZONES; i++ )
        g->zone[i].next = i + 1 < GPU_ZONES ? i + 1 : -1;
}

static struct GpuZone*
gpu_find(
    struct Gpu* g,
    uint32_t id)
{
    for( int i = g->first; i >= 0; i = g->zone[i].next )
        if( g->zone[i].id == id )
            return &g->zone[i];
    return NULL;
}

static bool
gpu_in(
    int32_t const* w,
    int32_t x,
    int32_t z)
{
    return w[2] > 0 && x >= w[0] && z >= w[1] && x < w[0] + w[2] && z < w[1] + w[2];
}

static bool
gpu_is_live(
    struct Gpu const* g,
    struct GpuZone const* zone)
{
    return zone->drawn || (!zone->dead && (gpu_in(g->live[0], zone->x, zone->z) ||
                                              gpu_in(g->live[1], zone->x, zone->z)));
}

static uint64_t
gpu_drawn(struct Gpu const* g)
{
    uint64_t bytes = 0;
    for( int i = g->first; i >= 0; i = g->zone[i].next )
        for( int p = 0; g->zone[i].drawn && p < g->zone[i].buffers; p++ )
            bytes += g->zone[i].size[p];
    return bytes;
}

/* It is on the list no more; its buffers are free ones, or deleted. */
static void
gpu_let_go(
    struct Gpu* g,
    struct GpuZone* zone,
    bool keep)
{
    int const i = (int)(zone - g->zone);

    for( int p = 0; p < zone->buffers; p++ )
        if( keep )
        {
            assert(g->frees < GPU_FREE);
            g->free[g->frees++] = (struct GpuBuffer){ zone->size[p], zone->drawn_last };
        }
        else
            g->bytes -= zone->size[p];
    if( zone->before >= 0 )
        g->zone[zone->before].next = zone->next;
    else
        g->first = zone->next;
    if( zone->next >= 0 )
        g->zone[zone->next].before = zone->before;
    zone->id = 0;
    zone->next = g->spare_zone;
    g->spare_zone = i;
}

static bool
gpu_in_flight(
    struct Gpu const* g,
    uint32_t drawn_last)
{
    return drawn_last > 0 && g->frame <= drawn_last + GPU_FRAMES_IN_FLIGHT;
}

/* The one to go first, or NULL. */
static struct GpuZone*
gpu_farthest(struct Gpu* g)
{
    struct GpuZone* farthest = NULL;
    int64_t most = -1;

    for( int i = g->first; i >= 0; i = g->zone[i].next )
    {
        struct GpuZone* zone = &g->zone[i];
        int64_t const dx = zone->x - g->player_x;
        int64_t const dz = zone->z - g->player_z;
        int64_t const far = zone->dead ? INT64_MAX : dx * dx + dz * dz;

        if( gpu_is_live(g, zone) || gpu_in_flight(g, zone->drawn_last) )
            continue;
        if( far > most )
        {
            most = far;
            farthest = zone;
        }
    }
    return farthest;
}

/* Bytes that may not go: of what is live, and what a frame in flight reads. */
static uint64_t
gpu_must_stay(struct Gpu const* g)
{
    uint64_t bytes = 0;
    for( int i = g->first; i >= 0; i = g->zone[i].next )
        for( int p = 0; p < g->zone[i].buffers; p++ )
            if( gpu_is_live(g, &g->zone[i]) || gpu_in_flight(g, g->zone[i].drawn_last) )
                bytes += g->zone[i].size[p];
    for( int i = 0; i < g->frees; i++ )
        if( gpu_in_flight(g, g->free[i].drawn_last) )
            bytes += g->free[i].size;
    return bytes;
}

/* A buffer for the next part of `zone`. True: a free one was taken. */
static bool
gpu_buffer(
    struct Gpu* g,
    struct GpuZone* zone,
    uint32_t bytes)
{
    uint32_t const size = gpu_class(bytes);
    uint64_t const drawn = gpu_drawn(g);
    uint64_t const picture = drawn > g->picture_before ? drawn : g->picture_before;
    bool taken = false;

    assert(zone->buffers < GPU_PARTS);
    for( ;; )
    {
        struct GpuZone* far;
        int other = -1;
        for( int i = 0; i < g->frees && !taken; i++ )
        {
            if( gpu_in_flight(g, g->free[i].drawn_last) )
                continue;
            if( g->free[i].size == size )
            {
                g->free[i] = g->free[--g->frees];
                taken = true;
            }
            else if( other < 0 )
                other = i;
        }
        if( taken || g->bytes + size <= picture + g->ahead )
            break;
        if( other >= 0 )
        {
            g->bytes -= g->free[other].size;
            g->free[other] = g->free[--g->frees];
            continue;
        }
        far = gpu_farthest(g);
        if( !far )
            break;
        g->evicted++;
        gpu_let_go(g, far, true);
    }
    zone->size[zone->buffers++] = size;
    g->reused += taken;
    if( taken )
        return true;
    g->made++;
    g->bytes += size;
    if( g->bytes > g->bytes_max )
        g->bytes_max = g->bytes;
    if( picture > g->picture_max )
        g->picture_max = picture;
    g->wrong = g->bytes > picture + g->ahead && g->bytes > gpu_must_stay(g);
    return false;
}

static struct GpuZone*
gpu_zone_begin(
    struct Gpu* g,
    uint32_t id,
    int32_t x,
    int32_t z,
    uint32_t map,
    int sides,
    int parts)
{
    int const i = g->spare_zone;
    struct GpuZone* zone = &g->zone[i];

    assert(i >= 0);
    /* One that was there once was not what is there now. */
    for( int k = g->first; k >= 0; k = g->zone[k].next )
        if( g->zone[k].left && g->zone[k].x == x && g->zone[k].z == z )
            g->zone[k].dead = true;
    g->spare_zone = zone->next;
    memset(zone, 0, sizeof(*zone));
    zone->id = id;
    zone->x = x;
    zone->z = z;
    zone->map = map;
    zone->sides = sides;
    zone->parts = parts;
    zone->before = -1;
    zone->next = g->first;
    if( g->first >= 0 )
        g->zone[g->first].before = i;
    g->first = i;
    return zone;
}

/* Is the version `id` is to be held already? It lacks no side but `sides`,
 * was drawn, and is no window's now. Then it is `id` from here on. */
static bool
gpu_hold(
    struct Gpu* g,
    uint32_t id,
    int32_t x,
    int32_t z,
    uint32_t map,
    int sides)
{
    for( int i = g->first; i >= 0; i = g->zone[i].next )
    {
        struct GpuZone* zone = &g->zone[i];
        if( zone->x != x || zone->z != z || zone->dead || !zone->left || zone->map != map ||
            (zone->sides & ~sides) )
            continue;
        zone->id = id;
        zone->left = false;
        g->found++;
        return true;
    }
    return false;
}

/* Every buffer is lost, or the session is over. */
static void
gpu_clear(struct Gpu* g)
{
    while( g->first >= 0 )
        gpu_let_go(g, &g->zone[g->first], false);
    while( g->frees > 0 )
        g->bytes -= g->free[--g->frees].size;
    assert(g->bytes == 0);
}

#endif
