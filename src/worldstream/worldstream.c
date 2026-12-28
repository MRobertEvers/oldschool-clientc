/*
 * The world stream (worldstream.h).
 *
 * One table of zones, `zone`, and two grids of indexes into it: the window that
 * is committed (`now`) and the one that is wanted (`next`, filled when its
 * region is made). A place of `now` has the version it shows and the version
 * that is coming, or one of them; a place of `next` has the version it will
 * have, which is the same zone as `now`'s where it is carried. A zone in no
 * grid goes.
 */

#include "worldstream/worldstream.h"

#include "ledger/ledger_kinds.h"

#include <stdlib.h>

/* An id: which slot, and how many it has had before. */
#define SLOT_BITS 15
#define SLOT_MASK ((1u << SLOT_BITS) - 1u)
#define SERIAL_MASK (UINT32_MAX >> SLOT_BITS)

/* Zones for every place of a window: shown, coming, coming for the next, and
 * going. */
#define ZONES_A_PLACE 4
#define REGION_SLOTS 8

enum ZoneState
{
    ZONE_FREE = 0,
    ZONE_WANTED,
    ZONE_MAKING,
    ZONE_LANDING, /* made: `landed` of its units are read */
    ZONE_SENDING, /* landed: `sent` of its parts are sent, `up` are up */
    ZONE_UP,
    ZONE_GOING,
    ZONE_STATES
};

enum
{
    SIDE_WEST = 1,
    SIDE_EAST = 2,
    SIDE_SOUTH = 4,
    SIDE_NORTH = 8,
};

#define PARTS_UNSAID (-1)

struct Zone
{
    uint32_t serial;
    int32_t x;
    int32_t z;
    /* The window it is made for: what its ring lacks. */
    uint8_t state;
    uint8_t sides;
    /* The grids that name it, and as what. */
    uint8_t refs;
    uint8_t tries;
    bool changed;
    bool again;
    /* Being made and to be let go; it is wanted again after, if a grid still
     * names it. */
    bool cancel;
    bool buffered;
    /* The region it is made of. */
    int8_t region;
    int16_t next_free;
    int16_t part_count; /* PARTS_UNSAID until the renderer has cut it */
    int16_t sent;
    int16_t up;
    uint32_t units;
    uint32_t landed;
    uint32_t freed;
    uint32_t baked;
    /* The frame after which no picture uses it. */
    uint32_t free_from;
    uint32_t bytes;
    struct WorldStreamPart const* parts;
};

enum RegionState
{
    REGION_FREE = 0,
    REGION_WANTED,
    REGION_MAKING,
    REGION_CANCEL,
    REGION_LANDING,
    REGION_USED,
    REGION_GOING,
};

struct Region
{
    uint32_t serial;
    enum RegionState state;
    struct WorldStreamWindow window;
    uint32_t units;
    uint32_t done; /* landed, or freed */
    int making;    /* zones being made of it */
    int tries;
};

struct Grid
{
    struct WorldStreamWindow window;
    int region; /* -1: there is no window */
    /* It has its places. */
    bool filled;
    int16_t* shown;
    int16_t* coming;
    /* The places, those to go first first. */
    int16_t* order;
    bool order_stale;
};

struct WorldStream
{
    struct WorldStreamLimits limits;
    struct Zone* zone;
    int zones;
    int zone_free;
    int zones_free;
    int in_state[ZONE_STATES];
    int cancels;
    int agains;
    struct Region region[REGION_SLOTS];
    struct Grid now;
    struct Grid next;
    int coming; /* places of `now` with a version to come */
    /* Whose part is being baked and sent; -1. */
    int sending;
    uint32_t frame;
    /* The ledger's kinds that got nothing this frame. */
    uint32_t refused;
    /* Something came up, or a grid changed: a place may show another. */
    bool show_check;
    bool failed;
    uint32_t packets;
    int32_t player_x;
    int32_t player_z;
    int32_t facing_x;
    int32_t facing_z;
    /* Of the zones made last: their number and bytes, halved now and then. */
    uint32_t seen;
    uint64_t seen_bytes;
    struct WorldStreamStats stats;
    /* The wanted window's, till it is the window. */
    int next_carried;
    int next_made;
    /* Bytes of the zones shown, of those shown before the last commit until the
     * window is whole, and of those that go. */
    uint64_t drawn;
    uint64_t drawn_before;
    uint64_t going;
    struct WorldStreamShow* shows;
    uint64_t* keys;
};

_Static_assert(LEDGER_KIND_COUNT <= 32, "a bit a kind in WorldStream::refused");
_Static_assert(
    WORLD_STREAM_SIDE_MAX * WORLD_STREAM_SIDE_MAX * ZONES_A_PLACE + REGION_SLOTS <= SLOT_MASK,
    "a slot fits its bits");
_Static_assert(
    SLOT_MASK <= INT16_MAX,
    "and an int16_t");

/* ---- the state ------------------------------------------------------------- */

static size_t
aligned(size_t bytes)
{
    size_t const to = _Alignof(max_align_t);
    return (bytes + to - 1) / to * to;
}

/* Where each array begins: with a base, given out as well. */
static size_t
layout(
    struct WorldStream* ws,
    struct WorldStreamLimits const* limits)
{
    size_t const places = (size_t)limits->side_max * (size_t)limits->side_max;
    char* const base = (char*)ws;
    size_t at = aligned(sizeof(struct WorldStream));
    int16_t** const small[] = {
        ws ? &ws->now.shown : NULL,  ws ? &ws->now.coming : NULL,  ws ? &ws->now.order : NULL,
        ws ? &ws->next.shown : NULL, ws ? &ws->next.coming : NULL, ws ? &ws->next.order : NULL,
    };

    if( ws )
        ws->zone = (struct Zone*)(void*)(base + at);
    at += aligned(places * ZONES_A_PLACE * sizeof(struct Zone));
    if( ws )
        ws->shows = (struct WorldStreamShow*)(void*)(base + at);
    at += aligned(places * sizeof(struct WorldStreamShow));
    if( ws )
        ws->keys = (uint64_t*)(void*)(base + at);
    at += aligned(places * sizeof(uint64_t));
    for( size_t i = 0; i < sizeof(small) / sizeof(small[0]); i++ )
    {
        if( ws )
            *small[i] = (int16_t*)(void*)(base + at);
        at += aligned(places * sizeof(int16_t));
    }
    return at;
}

size_t
WorldStream_Bytes(struct WorldStreamLimits const* limits)
{
    assert(limits);
    assert(limits->side_max > 0);
    assert(limits->side_max <= WORLD_STREAM_SIDE_MAX);
    return layout(NULL, limits);
}

struct WorldStream*
WorldStream_Init(
    void* memory,
    struct WorldStreamLimits const* limits)
{
    struct WorldStream* const ws = memory;

    assert(memory);
    assert(limits);
    assert(limits->side_max > 0);
    assert(limits->side_max <= WORLD_STREAM_SIDE_MAX);
    assert(limits->zone_bytes_guess > 0);
    assert(limits->sends || !limits->bakes);
    memset(ws, 0, WorldStream_Bytes(limits));
    ws->limits = *limits;
    (void)layout(ws, limits);
    ws->zones = limits->side_max * limits->side_max * ZONES_A_PLACE;
    ws->zone_free = -1;
    for( int i = ws->zones - 1; i >= 0; i-- )
    {
        ws->zone[i].next_free = (int16_t)ws->zone_free;
        ws->zone_free = i;
    }
    ws->zones_free = ws->zones;
    ws->in_state[ZONE_FREE] = ws->zones;
    ws->now.region = -1;
    ws->next.region = -1;
    ws->sending = -1;
    return ws;
}

/* ---- ids ------------------------------------------------------------------- */

static WorldStreamId
zone_id(
    struct WorldStream const* ws,
    int slot)
{
    return slot < 0 ? WORLD_STREAM_NONE : ws->zone[slot].serial << SLOT_BITS | (uint32_t)slot;
}

static WorldStreamId
region_id(
    struct WorldStream const* ws,
    int r)
{
    return r < 0 ? WORLD_STREAM_NONE
                 : ws->region[r].serial << SLOT_BITS | (uint32_t)(ws->zones + r);
}

static uint32_t
serial_after(uint32_t serial)
{
    return (serial + 1u) & SERIAL_MASK ? (serial + 1u) & SERIAL_MASK : 1u;
}

/* The zone an event names: it must be one there is. */
static int
zone_named(
    struct WorldStream const* ws,
    WorldStreamId id)
{
    int const slot = (int)(id & SLOT_MASK);
    assert(slot < ws->zones);
    assert(ws->zone[slot].state != ZONE_FREE);
    assert(zone_id(ws, slot) == id);
    return slot;
}

static int
region_named(
    struct WorldStream const* ws,
    WorldStreamId id)
{
    int const r = (int)(id & SLOT_MASK) - ws->zones;
    assert(r >= 0);
    assert(r < REGION_SLOTS);
    assert(ws->region[r].state != REGION_FREE);
    assert(region_id(ws, r) == id);
    return r;
}

/* ---- windows --------------------------------------------------------------- */

static int
places(struct Grid const* grid)
{
    return grid->window.side * grid->window.side;
}

/* The place of a window a zone of the world is, or -1. */
static int
place_at(
    struct Grid const* grid,
    int32_t x,
    int32_t z)
{
    int32_t const dx = x - grid->window.base_x;
    int32_t const dz = z - grid->window.base_z;
    if( dx < 0 || dz < 0 || dx >= grid->window.side || dz >= grid->window.side )
        return -1;
    return dx + dz * grid->window.side;
}

/* The sides a zone of the world has no neighbours on, in this window. */
static uint8_t
sides_in(
    struct WorldStreamWindow const* window,
    int32_t x,
    int32_t z)
{
    int32_t const last = window->side - 1;
    int32_t const dx = x - window->base_x;
    int32_t const dz = z - window->base_z;
    return (uint8_t)((dx == 0 ? SIDE_WEST : 0) | (dx == last ? SIDE_EAST : 0) |
                     (dz == 0 ? SIDE_SOUTH : 0) | (dz == last ? SIDE_NORTH : 0));
}

/* What it was built without is there now: it would not meet its neighbours. */
static bool
lacks(
    struct Zone const* zone,
    struct WorldStreamWindow const* window)
{
    return (zone->sides & ~sides_in(window, zone->x, zone->z)) != 0;
}

static int
compare_keys(
    void const* a,
    void const* b)
{
    uint64_t const x = *(uint64_t const*)a;
    uint64_t const y = *(uint64_t const*)b;
    return x < y ? -1 : x > y;
}

/* The zones round the player, then those in front of the camera, then those
 * behind; the nearest of each first. */
static int16_t const*
order_of(
    struct WorldStream* ws,
    struct Grid* grid)
{
    int const count = places(grid);
    int const side = grid->window.side;

    if( !grid->order_stale )
        return grid->order;
    grid->order_stale = false;
    for( int i = 0; i < count; i++ )
    {
        int64_t const dx = (int64_t)grid->window.base_x + i % side - ws->player_x;
        int64_t const dz = (int64_t)grid->window.base_z + i / side - ws->player_z;
        bool const round = dx >= -1 && dx <= 1 && dz >= -1 && dz <= 1;
        bool const behind = dx * ws->facing_x + dz * ws->facing_z < 0;
        uint64_t const far = (uint64_t)(dx * dx + dz * dz);
        uint64_t const key = far < (1u << 30) ? far : (1u << 30);
        ws->keys[i] = (uint64_t)(round ? 0 : behind ? 2 : 1) << 60 | key << 16 | (uint64_t)i;
    }
    qsort(ws->keys, (size_t)count, sizeof(ws->keys[0]), compare_keys);
    for( int i = 0; i < count; i++ )
        grid->order[i] = (int16_t)(ws->keys[i] & 0xffffu);
    return grid->order;
}

/* ---- a zone's life --------------------------------------------------------- */

static void
zone_enter(
    struct WorldStream* ws,
    int slot,
    enum ZoneState state)
{
    struct Zone* zone = &ws->zone[slot];

    if( zone->state == ZONE_MAKING )
    {
        assert(ws->region[zone->region].making > 0);
        ws->region[zone->region].making--;
    }
    ws->in_state[zone->state]--;
    zone->state = (uint8_t)state;
    ws->in_state[state]++;
}

static void
zone_again(
    struct WorldStream* ws,
    int slot,
    bool again)
{
    ws->agains += (int)again - (int)ws->zone[slot].again;
    ws->zone[slot].again = again;
}

static int
zone_new(
    struct WorldStream* ws,
    struct WorldStreamWindow const* window,
    int place)
{
    int const slot = ws->zone_free;
    struct Zone* zone;
    uint32_t serial;

    assert(slot >= 0);
    zone = &ws->zone[slot];
    serial = zone->serial;
    ws->zone_free = zone->next_free;
    ws->zones_free--;
    memset(zone, 0, sizeof(*zone));
    zone->serial = serial_after(serial);
    zone->x = window->base_x + place % window->side;
    zone->z = window->base_z + place / window->side;
    zone->sides = sides_in(window, zone->x, zone->z);
    zone_enter(ws, slot, ZONE_WANTED);
    return slot;
}

/* Its maker is no more: another will be, under another id. */
static void
zone_wanted_again(
    struct WorldStream* ws,
    int slot)
{
    ws->zone[slot].serial = serial_after(ws->zone[slot].serial);
    zone_enter(ws, slot, ZONE_WANTED);
}

static void
zone_free(
    struct WorldStream* ws,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];
    assert(zone->refs == 0);
    assert(!zone->again);
    if( zone->state == ZONE_GOING )
        ws->going -= zone->bytes;
    zone->parts = NULL;
    zone_enter(ws, slot, ZONE_FREE);
    zone->next_free = (int16_t)ws->zone_free;
    ws->zone_free = slot;
    ws->zones_free++;
}

static void
zone_cancel(
    struct WorldStream* ws,
    int slot,
    bool cancel)
{
    ws->cancels += (int)cancel - (int)ws->zone[slot].cancel;
    ws->zone[slot].cancel = cancel;
}

static void
held_less(
    struct WorldStream* ws,
    struct Zone const* zone)
{
    assert(ws->stats.held_bytes >= zone->bytes);
    ws->stats.held_bytes -= zone->bytes;
}

/* No grid names it any more. */
static void
zone_goes(
    struct WorldStream* ws,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];

    if( ws->sending == slot )
        ws->sending = -1;
    if( zone->state == ZONE_WANTED )
        zone_free(ws, slot);
    else if( zone->state == ZONE_MAKING )
        zone_cancel(ws, slot, true);
    else
    {
        zone_enter(ws, slot, ZONE_GOING);
        ws->going += zone->bytes;
    }
}

static void
zone_unref(
    struct WorldStream* ws,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];
    assert(zone->refs > 0);
    zone->refs--;
    if( zone->refs > 0 )
        return;
    zone_again(ws, slot, false);
    /* Made and never shown. */
    if( zone->state >= ZONE_LANDING && zone->state <= ZONE_UP && zone->free_from == 0 )
        held_less(ws, zone);
    zone_goes(ws, slot);
}

/* A place shows `slot` no longer: the last picture that did is the last one. */
static void
zone_unshown(
    struct WorldStream* ws,
    int slot)
{
    ws->zone[slot].free_from = ws->frame + ws->limits.free_after_frames + 1u;
    ws->drawn -= ws->zone[slot].bytes;
    zone_unref(ws, slot);
}

/* Landed or sent as far as it goes? */
static void
zone_moves_on(
    struct WorldStream* ws,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];

    if( zone->state == ZONE_LANDING && zone->landed == zone->units )
        zone_enter(ws, slot, ZONE_SENDING);
    if( zone->state == ZONE_SENDING && (!ws->limits.sends || zone->up == zone->part_count) )
    {
        zone_enter(ws, slot, ZONE_UP);
        ws->show_check = true;
    }
}

/* The version `slot` comes to place `place` of the committed window; -1: what
 * it shows is what it will. */
static void
now_coming(
    struct WorldStream* ws,
    int place,
    int slot)
{
    ws->coming += (slot >= 0) - (ws->now.coming[place] >= 0);
    ws->now.coming[place] = (int16_t)slot;
}

/* ---- regions --------------------------------------------------------------- */

static int
regions_free(struct WorldStream const* ws)
{
    int n = 0;
    for( int r = 0; r < REGION_SLOTS; r++ )
        n += ws->region[r].state == REGION_FREE;
    return n;
}

static int
region_in(
    struct WorldStream const* ws,
    enum RegionState state)
{
    for( int r = 0; r < REGION_SLOTS; r++ )
        if( ws->region[r].state == state )
            return r;
    return -1;
}

static void
region_goes(
    struct WorldStream* ws,
    int r)
{
    struct Region* region = &ws->region[r];
    region->state = REGION_GOING;
    region->done = 0;
    if( region->units == 0 )
        region->units = 1;
}

/* The wanted window is not wanted any more. */
static void
next_drop(struct WorldStream* ws)
{
    struct Grid* next = &ws->next;

    if( next->region < 0 )
        return;
    for( int i = 0; next->filled && i < places(next); i++ )
    {
        int const slot = next->coming[i];
        zone_unref(ws, slot);
        /* Carried, and made for the window that is not to be: it lacks what the
         * one it is in has. */
        if( ws->zone[slot].refs > 0 && ws->zone[slot].state != ZONE_WANTED &&
            lacks(&ws->zone[slot], &ws->now.window) )
            zone_again(ws, slot, true);
    }
    next->filled = false;
    if( ws->region[next->region].state == REGION_WANTED )
        ws->region[next->region].state = REGION_FREE;
    else if( ws->region[next->region].state == REGION_MAKING )
        ws->region[next->region].state = REGION_CANCEL;
    else
        region_goes(ws, next->region);
    next->region = -1;
}

/* ---- events ---------------------------------------------------------------- */

WorldStreamId
WorldStream_Want(
    struct WorldStream* ws,
    struct WorldStreamWindow window)
{
    int r;

    assert(ws);
    assert(window.side > 0);
    assert(window.side <= ws->limits.side_max);
    next_drop(ws);
    r = region_in(ws, REGION_FREE);
    /* MAKE_REGION leaves one for the next. */
    assert(r >= 0);
    ws->region[r].serial = serial_after(ws->region[r].serial);
    ws->region[r].state = REGION_WANTED;
    ws->region[r].window = window;
    ws->region[r].units = 0;
    ws->region[r].done = 0;
    ws->region[r].tries = 0;
    assert(ws->region[r].making == 0);
    ws->next.region = r;
    ws->next.window = window;
    ws->next.order_stale = true;
    ws->failed = false;
    return region_id(ws, r);
}

void
WorldStream_Unwant(struct WorldStream* ws)
{
    assert(ws);
    next_drop(ws);
    ws->failed = false;
}

/* The version of the committed window that place `place` of the next one can
 * take as it is, or -1. */
static int
carried_to(
    struct WorldStream const* ws,
    int place,
    uint8_t const* same)
{
    struct WorldStreamWindow const* window = &ws->next.window;
    int const from = ws->now.region < 0 ? -1
                                        : place_at(
                                              &ws->now,
                                              window->base_x + place % window->side,
                                              window->base_z + place / window->side);
    int slot;

    if( !same || !same[place] || from < 0 )
        return -1;
    slot = ws->now.coming[from] >= 0 ? ws->now.coming[from] : ws->now.shown[from];
    assert(slot >= 0);
    return ws->zone[slot].changed || lacks(&ws->zone[slot], window) ? -1 : slot;
}

void
WorldStream_RegionMade(
    struct WorldStream* ws,
    WorldStreamId id,
    uint32_t units,
    uint8_t const* same)
{
    struct Grid* next;
    int r;

    assert(ws);
    r = region_named(ws, id);
    ws->region[r].units = units;
    ws->region[r].done = 0;
    if( ws->region[r].state == REGION_CANCEL )
    {
        region_goes(ws, r);
        return;
    }
    assert(ws->region[r].state == REGION_MAKING);
    next = &ws->next;
    assert(next->region == r);
    ws->region[r].state = REGION_LANDING;
    ws->next_carried = 0;
    ws->next_made = 0;
    for( int i = 0; i < places(next); i++ )
    {
        int slot = carried_to(ws, i, same);
        ws->next_carried += slot >= 0;
        if( slot < 0 )
            slot = zone_new(ws, &next->window, i);
        ws->zone[slot].refs++;
        next->coming[i] = (int16_t)slot;
    }
    next->filled = true;
    /* What is being made for the last window only has no use. */
    for( int i = 0; ws->now.region >= 0 && i < places(&ws->now); i++ )
    {
        int const slot = ws->now.coming[i];
        if( slot >= 0 && ws->zone[slot].refs == 1 && ws->zone[slot].state == ZONE_MAKING )
            zone_cancel(ws, slot, true);
    }
}

void
WorldStream_RegionFailed(
    struct WorldStream* ws,
    WorldStreamId id)
{
    struct Region* region;
    int r;

    assert(ws);
    r = region_named(ws, id);
    region = &ws->region[r];
    if( region->state == REGION_CANCEL )
    {
        region->state = REGION_FREE;
        return;
    }
    assert(region->state == REGION_MAKING);
    region->state = REGION_WANTED;
    if( ++region->tries < WORLD_STREAM_TRIES )
        return;
    next_drop(ws);
    ws->failed = true;
}

void
WorldStream_Held(
    struct WorldStream* ws,
    uint32_t packets)
{
    assert(ws);
    ws->packets = packets;
}

void
WorldStream_ZoneMade(
    struct WorldStream* ws,
    WorldStreamId id,
    uint32_t units,
    uint32_t bytes)
{
    struct Zone* zone;
    int slot;

    assert(ws);
    slot = zone_named(ws, id);
    zone = &ws->zone[slot];
    assert(zone->state == ZONE_MAKING);
    zone_cancel(ws, slot, false);
    zone->units = units;
    zone->bytes = bytes;
    zone->parts = NULL;
    zone->part_count = bytes > 0 ? PARTS_UNSAID : 0;
    zone_enter(ws, slot, ZONE_LANDING);
    if( ws->seen >= 128 )
    {
        ws->seen /= 2;
        ws->seen_bytes /= 2;
    }
    ws->seen++;
    ws->seen_bytes += bytes;
    if( zone->refs == 0 )
    {
        zone_goes(ws, slot);
        return;
    }
    ws->stats.held_bytes += bytes;
    if( ws->stats.held_bytes > ws->stats.held_bytes_max )
        ws->stats.held_bytes_max = ws->stats.held_bytes;
    /* Nothing to read, or nothing at all. */
    zone_moves_on(ws, slot);
}

bool
WorldStream_ZoneFailed(
    struct WorldStream* ws,
    WorldStreamId id)
{
    int slot;

    assert(ws);
    slot = zone_named(ws, id);
    assert(ws->zone[slot].state == ZONE_MAKING);
    if( ws->zone[slot].refs == 0 )
    {
        zone_cancel(ws, slot, false);
        zone_free(ws, slot);
        return true;
    }
    if( ++ws->zone[slot].tries >= WORLD_STREAM_TRIES )
    {
        WorldStream_ZoneMade(ws, id, 0, 0);
        return false;
    }
    zone_cancel(ws, slot, false);
    zone_wanted_again(ws, slot);
    return true;
}

/* `count` parts to send. */
static void
parts_said(
    struct WorldStream* ws,
    int slot,
    struct WorldStreamPart const* parts,
    int count)
{
    struct Zone* zone = &ws->zone[slot];

    assert(zone->state == ZONE_LANDING || zone->state == ZONE_SENDING);
    /* Once: a second table could cut what was sent already another way. */
    assert(zone->part_count == PARTS_UNSAID);
    zone->parts = parts;
    zone->part_count = (int16_t)count;
    zone_moves_on(ws, slot);
}

void
WorldStream_Parts(
    struct WorldStream* ws,
    WorldStreamId id,
    struct WorldStreamPart const* parts,
    int count)
{
    int slot;

    assert(ws);
    assert(ws->limits.sends);
    assert(count >= 0);
    assert(count <= INT16_MAX);
    assert(parts || count == 0);
    for( int i = 0; i < count; i++ )
    {
        assert(parts[i].bytes > 0);
        assert(parts[i].vertices <= WORLD_STREAM_PART_VERTICES);
    }
    slot = zone_named(ws, id);
    /* Of one that goes, nobody waits for them. */
    if( ws->zone[slot].state != ZONE_GOING )
        parts_said(ws, slot, parts, count);
}

void
WorldStream_PartsHeld(
    struct WorldStream* ws,
    WorldStreamId id)
{
    int slot;

    assert(ws);
    assert(ws->limits.sends);
    slot = zone_named(ws, id);
    if( ws->zone[slot].state == ZONE_GOING )
        return;
    ws->stats.found++;
    parts_said(ws, slot, NULL, 0);
}

void
WorldStream_PartUp(
    struct WorldStream* ws,
    WorldStreamId id,
    int part)
{
    int slot;

    assert(ws);
    slot = zone_named(ws, id);
    /* Of one that goes, nobody waits for it. */
    if( ws->zone[slot].state == ZONE_GOING )
        return;
    assert(ws->zone[slot].state == ZONE_SENDING);
    assert(part == ws->zone[slot].up);
    assert(part < ws->zone[slot].sent);
    ws->zone[slot].up++;
    zone_moves_on(ws, slot);
}

void
WorldStream_PlayerAt(
    struct WorldStream* ws,
    int32_t zone_x,
    int32_t zone_z)
{
    assert(ws);
    if( ws->player_x == zone_x && ws->player_z == zone_z )
        return;
    ws->player_x = zone_x;
    ws->player_z = zone_z;
    ws->now.order_stale = true;
    ws->next.order_stale = true;
}

void
WorldStream_Facing(
    struct WorldStream* ws,
    int32_t dx,
    int32_t dz)
{
    assert(ws);
    if( ws->facing_x == dx && ws->facing_z == dz )
        return;
    ws->facing_x = dx;
    ws->facing_z = dz;
    ws->now.order_stale = true;
    ws->next.order_stale = true;
}

void
WorldStream_ZoneChanged(
    struct WorldStream* ws,
    int32_t zone_x,
    int32_t zone_z,
    bool again)
{
    struct Grid* next;
    int place;
    int slot;

    assert(ws);
    if( ws->now.region < 0 || (place = place_at(&ws->now, zone_x, zone_z)) < 0 )
        return;
    slot = ws->now.coming[place] >= 0 ? ws->now.coming[place] : ws->now.shown[place];
    ws->zone[slot].changed = true;
    if( again && ws->zone[slot].state != ZONE_WANTED )
        zone_again(ws, slot, true);
    /* Carried already: the next window makes its own. */
    next = &ws->next;
    place = next->region >= 0 && next->filled ? place_at(next, zone_x, zone_z) : -1;
    if( place >= 0 && next->coming[place] == slot && ws->zones_free > 0 )
    {
        int const own = zone_new(ws, &next->window, place);
        ws->zone[own].refs++;
        next->coming[place] = (int16_t)own;
        zone_unref(ws, slot);
    }
}

void
WorldStream_GpuLost(struct WorldStream* ws)
{
    assert(ws);
    assert(ws->limits.sends);
    ws->sending = -1;
    if( ws->drawn > ws->drawn_before )
        ws->drawn_before = ws->drawn;
    for( int i = 0; ws->now.region >= 0 && i < places(&ws->now); i++ )
    {
        int const shown = ws->now.shown[i];
        if( shown < 0 )
            continue;
        ws->now.shown[i] = -1;
        if( ws->now.coming[i] >= 0 )
        {
            /* Nothing to stand in with any more. */
            zone_unshown(ws, shown);
            continue;
        }
        ws->zone[shown].free_from = 0;
        ws->stats.shown--;
        ws->stats.held_bytes += ws->zone[shown].bytes;
        ws->drawn -= ws->zone[shown].bytes;
        now_coming(ws, i, shown);
    }
    if( ws->stats.held_bytes > ws->stats.held_bytes_max )
        ws->stats.held_bytes_max = ws->stats.held_bytes;
    for( int s = 0; s < ws->zones; s++ )
    {
        struct Zone* zone = &ws->zone[s];
        if( zone->state != ZONE_LANDING && zone->state != ZONE_SENDING && zone->state != ZONE_UP )
            continue;
        zone->sent = 0;
        zone->up = 0;
        zone->baked = 0;
        zone->buffered = false;
        zone->parts = NULL;
        if( zone->bytes == 0 )
            continue;
        zone->part_count = PARTS_UNSAID;
        if( zone->state != ZONE_LANDING )
            zone_enter(ws, s, ZONE_SENDING);
    }
    ws->show_check = true;
}

void
WorldStream_Renderer(
    struct WorldStream* ws,
    bool sends,
    bool bakes)
{
    assert(ws);
    assert(sends || !bakes);
    ws->limits.sends = sends;
    ws->limits.bakes = bakes;
    if( sends )
    {
        WorldStream_GpuLost(ws);
        return;
    }
    ws->sending = -1;
    for( int s = 0; s < ws->zones; s++ )
        zone_moves_on(ws, s);
}

/* The window in use is no more: nothing is shown. */
static void
now_leave(struct WorldStream* ws)
{
    for( int i = 0; i < places(&ws->now); i++ )
    {
        int const shown = ws->now.shown[i];
        int const coming = ws->now.coming[i];
        now_coming(ws, i, -1);
        ws->now.shown[i] = -1;
        if( coming >= 0 )
            zone_unref(ws, coming);
        if( shown >= 0 )
            zone_unshown(ws, shown);
    }
    region_goes(ws, ws->now.region);
    ws->now.region = -1;
}

void
WorldStream_Leave(struct WorldStream* ws)
{
    assert(ws);
    next_drop(ws);
    ws->packets = 0;
    ws->failed = false;
    if( ws->now.region >= 0 )
        now_leave(ws);
}

/* ---- commands -------------------------------------------------------------- */

void
WorldStream_Frame(struct WorldStream* ws)
{
    assert(ws);
    ws->frame++;
    ws->refused = 0;
}

/* `least` to `most` of `kind`, as much as the frame has room for; 0: none, and
 * none of that kind before the next. */
static uint32_t
ask(struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out,
    enum WorldStreamCommandType type,
    int kind,
    uint32_t least,
    uint32_t most,
    uint32_t gpu_bytes)
{
    uint32_t amount;

    if( ws->refused & 1u << kind )
        return 0;
    amount = Ledger_AskUpTo(ledger, kind, least < most ? least : most, most, gpu_bytes);
    if( amount == 0 )
    {
        ws->refused |= 1u << kind;
        return 0;
    }
    *out = (struct WorldStreamCommand){ .type = type,
                                        .kind = kind,
                                        .amount = amount,
                                        .gpu_bytes = gpu_bytes,
                                        .part = -1 };
    return amount;
}

static uint32_t
smaller(
    uint32_t a,
    uint32_t b)
{
    return a < b ? a : b;
}

static void
name_zone(
    struct WorldStream const* ws,
    struct WorldStreamCommand* out,
    int slot)
{
    out->id = zone_id(ws, slot);
    out->zone_x = ws->zone[slot].x;
    out->zone_z = ws->zone[slot].z;
}

static bool
give_cancel(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    int const r = region_in(ws, REGION_CANCEL);

    if( r >= 0 )
    {
        if( !ask(ws, ledger, out, WORLD_STREAM_CANCEL_REGION, LEDGER_START, 1, 1, 0) )
            return false;
        out->id = region_id(ws, r);
        out->window = ws->region[r].window;
        ws->region[r].state = REGION_FREE;
        return true;
    }
    for( int s = 0; ws->cancels > 0 && s < ws->zones; s++ )
    {
        if( !ws->zone[s].cancel )
            continue;
        if( !ask(ws, ledger, out, WORLD_STREAM_CANCEL, LEDGER_START, 1, 1, 0) )
            return false;
        name_zone(ws, out, s);
        zone_cancel(ws, s, false);
        if( ws->zone[s].refs > 0 )
            zone_wanted_again(ws, s);
        else
            zone_free(ws, s);
        return true;
    }
    return false;
}

/* The picture before the commit is over, if this one has all it will have. */
static void
picture_is_whole(struct WorldStream* ws)
{
    if( ws->coming == 0 )
        ws->drawn_before = 0;
}

/* The next window becomes the window. */
static void
commit(struct WorldStream* ws)
{
    struct Grid const old = ws->now;
    struct Grid const next = ws->next;
    int const next_places = places(&next);
    uint64_t const held = ws->stats.held_bytes;
    int16_t* const next_shown = next.shown;

    ws->stats = (struct WorldStreamStats){ .zones = next_places,
                                           .carried = ws->next_carried,
                                           .made = ws->next_made,
                                           .held_bytes = held,
                                           .held_bytes_max = held };
    if( ws->drawn > ws->drawn_before )
        ws->drawn_before = ws->drawn;
    for( int i = 0; i < next_places; i++ )
        next_shown[i] = -1;
    /* Each old version goes, or stays where the place is in both. */
    for( int i = 0; old.region >= 0 && i < places(&old); i++ )
    {
        struct WorldStreamWindow const* w = &old.window;
        int const to =
            place_at(&next, w->base_x + i % w->side, w->base_z + i / w->side);
        int const shown = old.shown[i];
        int const coming = old.coming[i];

        if( coming >= 0 )
            zone_unref(ws, coming);
        if( shown < 0 )
            continue;
        if( to < 0 )
            zone_unshown(ws, shown);
        else if( next.coming[to] == shown )
        {
            /* As it is: one grid less names it. */
            next_shown[to] = (int16_t)shown;
            next.coming[to] = -1;
            ws->zone[shown].refs--;
        }
        else
            next_shown[to] = (int16_t)shown;
    }
    if( old.region >= 0 )
        region_goes(ws, old.region);
    ws->region[next.region].state = REGION_USED;
    ws->now = next;
    ws->next = old;
    ws->next.region = -1;
    ws->next.filled = false;
    ws->coming = 0;
    for( int i = 0; i < next_places; i++ )
    {
        int const coming = ws->now.coming[i];
        int const shown = ws->now.shown[i];

        ws->coming += coming >= 0;
        ws->stats.shown += coming < 0;
        if( coming >= 0 && shown >= 0 )
        {
            ws->stats.older++;
            ws->stats.seams += lacks(&ws->zone[shown], &ws->now.window);
        }
    }
    picture_is_whole(ws);
    ws->show_check = true;
}

/* Of the windows before the one wanted. */
static bool
nothing_left(struct WorldStream const* ws)
{
    return ws->in_state[ZONE_GOING] == 0 && ws->cancels == 0 && regions_free(ws) == REGION_SLOTS - 1;
}

static bool
give_region(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    int const r = ws->next.region;
    struct Region* region;
    uint32_t n;

    if( r < 0 )
    {
        if( ws->packets == 0 || ws->now.region < 0 )
            return false;
        n = ask(ws, ledger, out, WORLD_STREAM_PACKETS, LEDGER_PACKETS, 1,
            smaller(ws->packets, WORLD_STREAM_PACKETS_MOST), 0);
        ws->packets -= n;
        out->last = n > 0 && ws->packets == 0;
        return n > 0;
    }
    region = &ws->region[r];
    if( region->state == REGION_WANTED && ws->limits.alone && ws->now.region >= 0 )
    {
        if( !ask(ws, ledger, out, WORLD_STREAM_LEAVE, LEDGER_COMMIT, 1, 1, 0) )
            return false;
        out->id = region_id(ws, ws->now.region);
        out->window = ws->now.window;
        now_leave(ws);
        return true;
    }
    if( region->state == REGION_WANTED )
    {
        if( ws->limits.alone && !nothing_left(ws) )
            return false;
        /* Not before there is a slot for each zone it may need, and a region
         * for the window that may be wanted meanwhile. */
        if( ws->zones_free < places(&ws->next) || regions_free(ws) < 2 ||
            !ask(ws, ledger, out, WORLD_STREAM_MAKE_REGION, LEDGER_START, 1, 1, 0) )
            return false;
        region->state = REGION_MAKING;
    }
    else if( region->state == REGION_MAKING )
        return false;
    else if( region->done < region->units )
    {
        n = ask(ws, ledger, out, WORLD_STREAM_LAND_REGION, LEDGER_PLACE, WORLD_STREAM_REGION_LEAST,
            smaller(region->units - region->done, WORLD_STREAM_REGION_UNITS), 0);
        if( n == 0 )
            return false;
        out->from = region->done;
        out->total = region->units;
        region->done += n;
        out->last = region->done == region->units;
    }
    else
    {
        if( !ask(ws, ledger, out, WORLD_STREAM_COMMIT, LEDGER_COMMIT, 1, 1, 0) )
            return false;
        commit(ws);
    }
    out->id = region_id(ws, r);
    out->window = region->window;
    return true;
}

/* What a zone being made will take, by what the last ones did. */
static uint64_t
zone_guess(struct WorldStream const* ws)
{
    return ws->seen > 0 ? ws->seen_bytes / ws->seen : ws->limits.zone_bytes_guess;
}

/* One zone more, and all there are take no more than MEMORY says. */
static bool
room_beside_the_old(struct WorldStream const* ws)
{
    uint64_t const picture = ws->drawn > ws->drawn_before ? ws->drawn : ws->drawn_before;
    uint64_t const zones = ws->drawn + ws->stats.held_bytes + ws->going +
                           zone_guess(ws) * (uint64_t)(ws->in_state[ZONE_MAKING] + 1);
    return zones <= picture + ws->limits.ahead_bytes;
}

/* Is there room for one more zone that is not shown? Those that are up do not
 * count: they are shown with the next picture, or wait for a seam, which only
 * the zones still to come can meet. So once nothing is left to free, these may
 * take it over what MEMORY says. */
static bool
room_ahead(struct WorldStream const* ws)
{
    uint64_t ahead;

    if( ws->in_state[ZONE_GOING] > 0 && !room_beside_the_old(ws) )
        return false;
    if( ws->in_state[ZONE_MAKING] + ws->in_state[ZONE_LANDING] + ws->in_state[ZONE_SENDING] == 0 )
        return true;
    ahead = zone_guess(ws) * (uint64_t)(ws->in_state[ZONE_MAKING] + 1);
    for( int s = 0; s < ws->zones; s++ )
        if( ws->zone[s].state == ZONE_LANDING || ws->zone[s].state == ZONE_SENDING )
            ahead += ws->zone[s].bytes;
    return ahead <= ws->limits.ahead_bytes;
}

static bool
give_make(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    bool const for_next = ws->next.region >= 0 && ws->next.filled;
    struct Grid* grid = for_next ? &ws->next : &ws->now;
    int16_t const* order;

    if( ws->in_state[ZONE_WANTED] == 0 || grid->region < 0 || ws->refused & 1u << LEDGER_START ||
        !room_ahead(ws) )
        return false;
    order = order_of(ws, grid);
    for( int k = 0; k < places(grid); k++ )
    {
        int const slot = grid->coming[order[k]];
        struct Zone* zone;

        if( slot < 0 || ws->zone[slot].state != ZONE_WANTED )
            continue;
        zone = &ws->zone[slot];
        /* The window that is wanted will not have it, or not as it is made
         * for this one. */
        if( !for_next && ws->next.region >= 0 &&
            (place_at(&ws->next, zone->x, zone->z) < 0 || lacks(zone, &ws->next.window)) )
            continue;
        if( !ask(ws, ledger, out, WORLD_STREAM_MAKE, LEDGER_START, 1, 1, 0) )
            return false;
        /* Carried before it was begun: made for the window it is in now. */
        zone->sides = sides_in(&grid->window, zone->x, zone->z);
        zone_enter(ws, slot, ZONE_MAKING);
        zone->region = (int8_t)grid->region;
        ws->region[grid->region].making++;
        name_zone(ws, out, slot);
        out->region = region_id(ws, grid->region);
        out->window = grid->window;
        ws->stats.made += !for_next;
        ws->next_made += for_next;
        return true;
    }
    return false;
}

static bool
give_land(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];
    uint32_t const n = ask(ws, ledger, out, WORLD_STREAM_LAND, LEDGER_LAND, WORLD_STREAM_LAND_LEAST,
        smaller(zone->units - zone->landed, WORLD_STREAM_LAND_UNITS), 0);

    if( n == 0 )
        return false;
    name_zone(ws, out, slot);
    out->from = zone->landed;
    out->total = zone->units;
    zone->landed += n;
    out->last = zone->landed == zone->units;
    zone_moves_on(ws, slot);
    return true;
}

/* The next step of the zone's next part. */
static bool
give_send(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out,
    int slot)
{
    struct Zone* zone = &ws->zone[slot];
    struct WorldStreamPart const part = zone->parts[zone->sent];

    if( ws->limits.bakes && zone->baked < part.vertices )
    {
        uint32_t const n = ask(ws, ledger, out, WORLD_STREAM_BAKE, LEDGER_BAKE,
            WORLD_STREAM_BAKE_LEAST, smaller(part.vertices - zone->baked, WORLD_STREAM_BAKE_VERTICES), 0);
        if( n == 0 )
            return false;
        out->from = zone->baked;
        out->total = part.vertices;
        zone->baked += n;
        out->last = zone->baked == part.vertices;
    }
    else if( !zone->buffered )
    {
        if( !ask(ws, ledger, out, WORLD_STREAM_BUFFER, LEDGER_BUFFER, 1, 1, 0) )
            return false;
        out->gpu_bytes = part.bytes;
        zone->buffered = true;
    }
    else
    {
        uint32_t const amount = (part.bytes + 1023u) / 1024u + 64u;
        if( !ask(ws, ledger, out, WORLD_STREAM_SEND, LEDGER_UPLOAD, amount, amount, part.bytes) )
            return false;
    }
    name_zone(ws, out, slot);
    out->part = zone->sent;
    ws->sending = slot;
    if( out->type == WORLD_STREAM_SEND )
    {
        zone->sent++;
        zone->baked = 0;
        zone->buffered = false;
        ws->sending = -1;
        out->last = zone->sent == zone->part_count;
    }
    return true;
}

/* The nearest zone's next step, that has one there is room for. */
static bool
give_work(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    bool const superseded = ws->next.region >= 0 && ws->next.filled;
    int16_t const* order;

    if( ws->now.region < 0 || ws->in_state[ZONE_LANDING] + ws->in_state[ZONE_SENDING] == 0 )
        return false;
    /* A part begun is ended first: there is one scratch. */
    if( ws->sending >= 0 && give_send(ws, ledger, out, ws->sending) )
        return true;
    order = order_of(ws, &ws->now);
    for( int k = 0; k < places(&ws->now); k++ )
    {
        int const slot = ws->now.coming[order[k]];
        struct Zone const* zone;

        if( slot < 0 )
            continue;
        zone = &ws->zone[slot];
        /* It goes when the next window is committed. */
        if( superseded && zone->refs == 1 )
            continue;
        if( zone->state == ZONE_LANDING && give_land(ws, ledger, out, slot) )
            return true;
        if( zone->state == ZONE_SENDING && zone->sent < zone->part_count && ws->sending < 0 &&
            give_send(ws, ledger, out, slot) )
            return true;
    }
    return false;
}

/* What changes in the picture: every place whose new version is up, but for
 * those that would not meet what is beside them yet (SEAMS). */
static int
shows_ready(struct WorldStream* ws)
{
    struct Grid const* now = &ws->now;
    int const side = now->window.side;
    int seams = 0;
    int seams_up = 0;
    int n = 0;

    for( int pass = 0; pass < 2; pass++ )
        for( int i = 0; i < places(now); i++ )
        {
            int const coming = now->coming[i];
            int const shown = now->shown[i];
            bool const seam =
                coming >= 0 && shown >= 0 && lacks(&ws->zone[shown], &now->window);
            bool const up = coming >= 0 && ws->zone[coming].state == ZONE_UP;
            bool waits = seam;

            if( pass == 0 )
            {
                seams += seam;
                seams_up += seam && up;
                continue;
            }
            if( !up )
                continue;
            for( int b = 0; shown < 0 && !waits && b < 9; b++ )
            {
                int const x = i % side + b % 3 - 1;
                int const z = i / side + b / 3 - 1;
                int const beside = x + z * side;
                waits = x >= 0 && z >= 0 && x < side && z < side && now->coming[beside] >= 0 &&
                        now->shown[beside] >= 0 &&
                        lacks(&ws->zone[now->shown[beside]], &now->window);
            }
            if( waits && seams_up < seams )
                continue;
            ws->shows[n].zone = zone_id(ws, coming);
            ws->shows[n].instead_of = zone_id(ws, shown);
            n++;
        }
    return n;
}

static bool
give_show(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    int n;

    if( !ws->show_check || ws->now.region < 0 || ws->refused & 1u << LEDGER_SHOW )
        return false;
    n = shows_ready(ws);
    if( n == 0 )
    {
        ws->show_check = false;
        return false;
    }
    if( !ask(ws, ledger, out, WORLD_STREAM_SHOW, LEDGER_SHOW, (uint32_t)n, (uint32_t)n, 0) )
        return false;
    ws->show_check = false;
    for( int k = 0; k < n; k++ )
    {
        int const slot = zone_named(ws, ws->shows[k].zone);
        int const place = place_at(&ws->now, ws->zone[slot].x, ws->zone[slot].z);
        int const before = ws->now.shown[place];

        assert(ws->now.coming[place] == slot);
        now_coming(ws, place, -1);
        ws->now.shown[place] = (int16_t)slot;
        held_less(ws, &ws->zone[slot]);
        ws->drawn += ws->zone[slot].bytes;
        /* Not zero: it has been shown. */
        ws->zone[slot].free_from = UINT32_MAX;
        if( before >= 0 )
            zone_unshown(ws, before);
    }
    ws->stats.shown += n;
    picture_is_whole(ws);
    out->shows = ws->shows;
    out->show_count = n;
    return true;
}

/* A place to be made again for the window it is in: it shows what it has until
 * then. */
static void
make_again(struct WorldStream* ws)
{
    for( int i = 0; ws->agains > 0 && ws->now.region >= 0 && i < places(&ws->now); i++ )
    {
        int const coming = ws->now.coming[i];
        int const slot = coming >= 0 ? coming : ws->now.shown[i];

        /* Not into the slots the next window may need. */
        if( !ws->zone[slot].again || ws->zones_free <= ws->zones / ZONES_A_PLACE )
            continue;
        zone_again(ws, slot, false);
        now_coming(ws, i, zone_new(ws, &ws->now.window, i));
        ws->zone[ws->now.coming[i]].refs++;
        ws->stats.shown -= coming < 0;
        if( coming >= 0 )
            zone_unref(ws, coming);
    }
}

static bool
give_free(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    int r = -1;

    /* A region some zone is still being made of stays. */
    for( int i = 0; i < REGION_SLOTS; i++ )
        if( ws->region[i].state == REGION_GOING && ws->region[i].making == 0 )
            r = i;
    for( int s = 0; ws->in_state[ZONE_GOING] > 0 && s < ws->zones; s++ )
    {
        struct Zone* zone = &ws->zone[s];
        uint32_t const total = zone->units > 0 ? zone->units : 1u;
        uint32_t n;

        /* A picture not long ago used it. */
        if( zone->state != ZONE_GOING || (int32_t)(ws->frame - zone->free_from) < 0 )
            continue;
        n = ask(ws, ledger, out, WORLD_STREAM_FREE, LEDGER_FREE, WORLD_STREAM_FREE_LEAST,
            smaller(total - zone->freed, WORLD_STREAM_FREE_UNITS), 0);
        if( n == 0 )
            return false;
        name_zone(ws, out, s);
        out->from = zone->freed;
        out->total = total;
        zone->freed += n;
        out->last = zone->freed == total;
        if( out->last )
            zone_free(ws, s);
        return true;
    }
    if( r >= 0 )
    {
        struct Region* region = &ws->region[r];
        uint32_t const n = ask(ws, ledger, out, WORLD_STREAM_FREE_REGION, LEDGER_RETIRE,
            WORLD_STREAM_REGION_LEAST,
            smaller(region->units - region->done, WORLD_STREAM_REGION_UNITS), 0);
        if( n == 0 )
            return false;
        out->id = region_id(ws, r);
        out->window = region->window;
        out->from = region->done;
        out->total = region->units;
        region->done += n;
        out->last = region->done == region->units;
        if( out->last )
            region->state = REGION_FREE;
        return true;
    }
    return false;
}

bool
WorldStream_Next(
    struct WorldStream* ws,
    struct Ledger* ledger,
    struct WorldStreamCommand* out)
{
    assert(ws);
    assert(ledger);
    assert(out);
    if( ws->agains > 0 )
        make_again(ws);
    /* What the picture waits for; what a maker is still busy with for nothing;
     * the world the game stands in; its zones: makers kept busy, then what they
     * made; and last what is left behind (which makers may be waiting for:
     * MEMORY). */
    return give_show(ws, ledger, out) || give_cancel(ws, ledger, out) ||
           give_region(ws, ledger, out) || give_make(ws, ledger, out) ||
           give_work(ws, ledger, out) || give_free(ws, ledger, out);
}

/* ---- answers --------------------------------------------------------------- */

WorldStreamId
WorldStream_Shown(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z)
{
    int place;
    assert(ws);
    place = ws->now.region < 0 ? -1 : place_at(&ws->now, zone_x, zone_z);
    return place < 0 ? WORLD_STREAM_NONE : zone_id(ws, ws->now.shown[place]);
}

WorldStreamId
WorldStream_Coming(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z)
{
    int place;
    assert(ws);
    place = ws->now.region < 0 ? -1 : place_at(&ws->now, zone_x, zone_z);
    return place < 0 ? WORLD_STREAM_NONE : zone_id(ws, ws->now.coming[place]);
}

WorldStreamId
WorldStream_Carried(
    struct WorldStream const* ws,
    int32_t zone_x,
    int32_t zone_z)
{
    int place;
    int slot;
    assert(ws);
    if( ws->next.region < 0 || !ws->next.filled ||
        (place = place_at(&ws->next, zone_x, zone_z)) < 0 )
        return WORLD_STREAM_NONE;
    slot = ws->next.coming[place];
    return ws->zone[slot].refs > 1 ? zone_id(ws, slot) : WORLD_STREAM_NONE;
}

WorldStreamId
WorldStream_Region(struct WorldStream const* ws)
{
    assert(ws);
    return region_id(ws, ws->now.region);
}

bool
WorldStream_Walkable(struct WorldStream const* ws)
{
    assert(ws);
    return ws->now.region >= 0 && ws->next.region < 0 && ws->packets == 0;
}

bool
WorldStream_Failed(struct WorldStream const* ws)
{
    assert(ws);
    return ws->failed;
}

bool
WorldStream_Near(struct WorldStream const* ws)
{
    assert(ws);
    if( ws->now.region < 0 )
        return false;
    for( int b = 0; b < 9; b++ )
    {
        int const place =
            place_at(&ws->now, ws->player_x + b % 3 - 1, ws->player_z + b / 3 - 1);
        if( place >= 0 && ws->now.shown[place] < 0 )
            return false;
    }
    return true;
}

bool
WorldStream_Whole(struct WorldStream const* ws)
{
    assert(ws);
    return ws->now.region >= 0 && ws->next.region < 0 && ws->coming == 0 && ws->agains == 0;
}

bool
WorldStream_Idle(struct WorldStream const* ws)
{
    assert(ws);
    return ws->next.region < 0 && ws->coming == 0 && ws->agains == 0 && ws->cancels == 0 &&
           ws->packets == 0 && ws->in_state[ZONE_GOING] == 0 &&
           regions_free(ws) == REGION_SLOTS - (ws->now.region >= 0);
}

int
WorldStream_Slot(WorldStreamId id)
{
    assert(id != WORLD_STREAM_NONE);
    return (int)(id & SLOT_MASK);
}

int
WorldStream_Slots(struct WorldStream const* ws)
{
    assert(ws);
    return ws->zones + REGION_SLOTS;
}

struct WorldStreamStats
WorldStream_Stats(struct WorldStream const* ws)
{
    struct WorldStreamStats stats;
    assert(ws);
    stats = ws->stats;
    stats.shown_bytes = ws->drawn;
    return stats;
}

char const*
WorldStream_CommandName(enum WorldStreamCommandType type)
{
    static char const* const names[WORLD_STREAM_COMMAND_COUNT] = {
        [WORLD_STREAM_MAKE_REGION] = "make_region",
        [WORLD_STREAM_CANCEL_REGION] = "cancel_region",
        [WORLD_STREAM_LAND_REGION] = "land_region",
        [WORLD_STREAM_COMMIT] = "commit",
        [WORLD_STREAM_LEAVE] = "leave",
        [WORLD_STREAM_PACKETS] = "packets",
        [WORLD_STREAM_FREE_REGION] = "free_region",
        [WORLD_STREAM_MAKE] = "make",
        [WORLD_STREAM_CANCEL] = "cancel",
        [WORLD_STREAM_LAND] = "land",
        [WORLD_STREAM_BAKE] = "bake",
        [WORLD_STREAM_BUFFER] = "buffer",
        [WORLD_STREAM_SEND] = "send",
        [WORLD_STREAM_SHOW] = "show",
        [WORLD_STREAM_FREE] = "free",
    };
    assert(type >= 0);
    assert(type < WORLD_STREAM_COMMAND_COUNT);
    return names[type];
}
