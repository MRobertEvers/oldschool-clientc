#ifndef WORLDSTREAM_FAKE_CLIENT_H
#define WORLDSTREAM_FAKE_CLIENT_H

/*
 * A client in small for the world stream: it performs every command on tables
 * of its own, checks that it could, and keeps the accounts. What it does not
 * know from the commands it does not ask the module, so the two can disagree.
 *
 * The test drives it with events in any order; the simulation gives its
 * commands a cost.
 */
#include "ledger/ledger_kinds.h"
#include "worldstream/test/fake_gpu.h"
#include "worldstream/worldstream.h"
#include "worldstream/zone_owners.h"

#include <stdio.h>
#include <stdlib.h>

#define FAKE_PARTS 96
/* The largest window it has tables for. */
#ifndef FAKE_SIDE
#define FAKE_SIDE WORLD_STREAM_SIDE_MAX
#endif
#define FAKE_PLACES (FAKE_SIDE * FAKE_SIDE)
#define FAKE_ZONES (FAKE_PLACES * 4)
#define FAKE_REGIONS 8

#define FAKE_CHECK(c, cond, ...)                                                                   \
    do                                                                                             \
    {                                                                                              \
        (c)->checks++;                                                                             \
        if( !(cond) )                                                                              \
        {                                                                                          \
            if( (c)->failures++ < 20 )                                                             \
            {                                                                                      \
                printf("FAIL %s:%d: ", __FILE__, __LINE__);                                        \
                printf(__VA_ARGS__);                                                               \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while( 0 )

struct FakeZone
{
    WorldStreamId id; /* 0: none */
    int32_t x;
    int32_t z;
    /* What it was made from: the map there, the sides it lacks, and when. */
    uint32_t map;
    int sides;
    uint32_t begun;
    WorldStreamId region;
    int place; /* in its window */
    bool making;
    bool made;
    bool changed;
    bool late; /* and then what was carried was settled already */
    uint32_t scene; /* the scene's zone it is read onto */
    bool shown;
    uint32_t shown_until;
    uint32_t units;
    uint32_t landed;
    uint32_t freed;
    uint32_t bytes; /* as its maker says */
    int parts;
    bool cut; /* and the renderer has said so */
    int buffers;
    int sent;
    int up;
    uint32_t baked;
    double ready_us;
    double up_us;
    struct WorldStreamPart part[FAKE_PARTS];
};

struct FakeRegion
{
    WorldStreamId id;
    struct WorldStreamWindow window;
    /* Which map: the world, or an instance. */
    uint32_t map;
    int tag; /* the caller's own: FakeClient::want_tag when it was begun */
    bool making;
    bool made;
    bool used;
    uint32_t units;
    uint32_t landed;
    uint32_t freed;
    double ready_us;
    /* By place: the scene's zone there, from when its reading begins: one of its own, or
     * the one that is carried, taken over from the window in use. */
    uint32_t scene[FAKE_PLACES];
    uint8_t owns[FAKE_PLACES];
};

struct FakeClient
{
    struct WorldStream* ws;
    struct WorldStreamLimits limits;
    struct FakeZone zone[FAKE_ZONES];
    struct FakeRegion region[FAKE_REGIONS];
    int now; /* the region in use, -1 */
    /* By place of its window: what is drawn. */
    WorldStreamId shown[FAKE_PLACES];
    bool seam[FAKE_PLACES]; /* an old edge stood here at the commit */
    bool bare[FAKE_PLACES]; /* nothing stood here at the commit */
    bool seams_off;         /* a GPU loss: no older version is left */
    uint32_t want_map;
    int want_tag;
    WorldStreamId want_id;
    /* What is at a zone of a map; NULL: fake_map_at. */
    uint32_t (*map_at)(uint32_t map, int32_t x, int32_t z);
    int slots; /* of zones */
    uint32_t held;
    uint32_t seq;
    uint32_t frame;
    /* The part that is in the scratch. */
    WorldStreamId baking;
    /* Accounts. */
    int makers;
    int zones;
    struct Gpu gpu;
    bool gpu_forgets; /* it never says it holds one still */
    bool buffer_reused; /* the last BUFFER found a free one */
    /* What the game has of zones, in bytes of their parts, and the most. */
    uint64_t zone_bytes;
    uint64_t zone_bytes_max;
    uint64_t picture_before; /* till this one is whole */
    uint64_t picture_max;
    int commands[WORLD_STREAM_COMMAND_COUNT];
    uint32_t largest[WORLD_STREAM_COMMAND_COUNT];
    uint64_t hash;
    int checks;
    int failures;
    /* The scene's zones, by number: it is there; there is a version on its elements. */
    uint32_t scenes;
    uint32_t scenes_live;
    bool scene_live[1u << 20];
    bool scene_landed[1u << 20];
    struct ZoneOwners owners;
};

static uint32_t
fake_mix(uint64_t v)
{
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdull;
    v ^= v >> 33;
    v *= 0xc4ceb9fe1a85ec53ull;
    v ^= v >> 33;
    return (uint32_t)v;
}

/* What is at a zone of a map. */
static uint32_t
fake_map_at(
    uint32_t map,
    int32_t x,
    int32_t z)
{
    return fake_mix((uint64_t)map << 48 ^ (uint64_t)(uint32_t)x << 24 ^ (uint32_t)z);
}

static uint32_t
fake_map_of(
    struct FakeClient const* c,
    uint32_t map,
    int32_t x,
    int32_t z)
{
    return c->map_at ? c->map_at(map, x, z) : fake_map_at(map, x, z);
}

static int
fake_sides(
    struct WorldStreamWindow const* w,
    int32_t x,
    int32_t z)
{
    return (x == w->base_x) | (x == w->base_x + w->side - 1) << 1 | (z == w->base_z) << 2 |
           (z == w->base_z + w->side - 1) << 3;
}

static int
fake_place(
    struct WorldStreamWindow const* w,
    int32_t x,
    int32_t z)
{
    int32_t const dx = x - w->base_x;
    int32_t const dz = z - w->base_z;
    return dx < 0 || dz < 0 || dx >= w->side || dz >= w->side ? -1 : dx + dz * w->side;
}

static struct FakeZone*
fake_zone(
    struct FakeClient* c,
    WorldStreamId id)
{
    return &c->zone[WorldStream_Slot(id)];
}

static struct FakeRegion*
fake_region(
    struct FakeClient* c,
    WorldStreamId id)
{
    return &c->region[WorldStream_Slot(id) - (WorldStream_Slots(c->ws) - FAKE_REGIONS)];
}

static uint32_t
fake_scene_at(
    void* region,
    int place)
{
    return ((struct FakeRegion const*)region)->scene[place];
}

static void
fake_open(
    struct FakeClient* c,
    struct WorldStreamLimits limits)
{
    void* const memory = malloc(WorldStream_Bytes(&limits));
    assert(memory);
    memset(c, 0, sizeof(*c));
    memset(memory, 0xa5, WorldStream_Bytes(&limits));
    c->limits = limits;
    c->now = -1;
    c->owners.zone_at = fake_scene_at;
    c->ws = WorldStream_Init(memory, &limits);
    c->slots = WorldStream_Slots(c->ws) - FAKE_REGIONS;
    assert(c->slots <= FAKE_ZONES);
    assert(limits.side_max <= FAKE_SIDE);
    gpu_open(&c->gpu, limits.ahead_bytes);
}

static void
fake_close(struct FakeClient* c)
{
    free(c->ws);
    c->ws = NULL;
}

static void
fake_want(
    struct FakeClient* c,
    struct WorldStreamWindow window,
    uint32_t map)
{
    c->gpu.live[1][0] = window.base_x;
    c->gpu.live[1][1] = window.base_z;
    c->gpu.live[1][2] = window.side;
    c->want_map = map;
    c->want_id = WorldStream_Want(c->ws, window);
}

/* ---- commands --------------------------------------------------------------- */

static uint64_t
fake_drawn(struct FakeClient const* c)
{
    uint64_t bytes = 0;
    for( int i = 0; i < c->slots; i++ )
        if( c->zone[i].id && c->zone[i].shown )
            bytes += c->zone[i].bytes;
    return bytes;
}

/* A picture shows it, or does not any more. */
static void
fake_drawn_by_gpu(
    struct FakeClient* c,
    WorldStreamId id,
    bool drawn)
{
    struct GpuZone* zone = gpu_find(&c->gpu, id);
    if( !zone )
        return;
    zone->drawn = drawn;
    zone->left = !drawn;
    zone->dead |= !drawn && zone->changed;
    zone->drawn_last = c->frame;
}

/* MEMORY: a zone is begun beside what is left behind only while all there is
 * keeps within a picture and what may be ahead. */
static void
fake_check_make(struct FakeClient* c)
{
    uint64_t const drawn = fake_drawn(c);
    uint64_t const picture = drawn > c->picture_before ? drawn : c->picture_before;
    int left = 0;

    if( picture > c->picture_max )
        c->picture_max = picture;
    for( int i = 0; i < c->slots; i++ )
    {
        struct FakeZone const* zone = &c->zone[i];
        /* Made already for the window that is wanted and not in use yet: ahead, not left. */
        if( zone->region == c->want_id && (c->now < 0 || c->region[c->now].id != c->want_id) )
            continue;
        left += zone->id && zone->made && zone->bytes > 0 && !zone->shown &&
                WorldStream_Coming(c->ws, zone->x, zone->z) != zone->id &&
                WorldStream_Carried(c->ws, zone->x, zone->z) != zone->id;
    }
    FAKE_CHECK(c, left == 0 || c->zone_bytes <= picture + c->limits.ahead_bytes,
        "begun with %d left behind and %llu bytes for a picture of %llu", left,
        (unsigned long long)c->zone_bytes, (unsigned long long)picture);
}

static void
fake_show(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    struct WorldStreamWindow const* w = &c->region[c->now].window;

    FAKE_CHECK(c, c->now >= 0, "shown in no window");
    FAKE_CHECK(c, cmd->show_count > 0 && (int)cmd->amount == cmd->show_count, "each is asked for");
    for( int i = 0; i < cmd->show_count; i++ )
    {
        struct FakeZone* zone = fake_zone(c, cmd->shows[i].zone);
        int const place = fake_place(w, zone->x, zone->z);

        FAKE_CHECK(c, zone->id == cmd->shows[i].zone, "it is there");
        FAKE_CHECK(c, place >= 0, "in the window");
        FAKE_CHECK(c, !zone->shown, "shown once");
        FAKE_CHECK(c, zone->made && zone->landed == zone->units, "landed");
        FAKE_CHECK(c, !c->limits.sends || zone->up == zone->parts, "up, all of it");
        FAKE_CHECK(c, c->shown[place] == cmd->shows[i].instead_of, "in place of what is shown");
        if( cmd->shows[i].instead_of )
        {
            struct FakeZone* old = fake_zone(c, cmd->shows[i].instead_of);
            FAKE_CHECK(c, old->id == cmd->shows[i].instead_of && old->shown, "the old one is");
            old->shown = false;
            old->shown_until = c->frame;
            fake_drawn_by_gpu(c, old->id, false);
            if( gpu_find(&c->gpu, old->id) )
                gpu_find(&c->gpu, old->id)->dead = true;
        }
        zone->shown = true;
        fake_drawn_by_gpu(c, zone->id, true);
        c->shown[place] = zone->id;
    }
    /* SEAMS: the old edges go together, and what is new beside them with them. */
    if( !c->seams_off )
    {
        int stays = 0;
        int gone = 0;
        for( int p = 0; p < w->side * w->side; p++ )
        {
            struct FakeZone const* zone = c->shown[p] ? fake_zone(c, c->shown[p]) : NULL;
            bool const old = zone && (zone->sides & ~fake_sides(w, zone->x, zone->z));
            if( c->seam[p] && old )
                stays++;
            if( c->seam[p] && !old )
                gone++;
        }
        FAKE_CHECK(c, stays == 0 || gone == 0, "%d old edges stay and %d are gone", stays, gone);
        for( int p = 0; stays > 0 && p < w->side * w->side; p++ )
            for( int b = 0; c->bare[p] && c->shown[p] && b < 9; b++ )
            {
                int const x = p % w->side + b % 3 - 1;
                int const z = p / w->side + b / 3 - 1;
                if( x >= 0 && z >= 0 && x < w->side && z < w->side )
                    FAKE_CHECK(c, !c->seam[x + z * w->side], "a new zone beside an old edge");
            }
    }
}

/* The scene's zone a region has at place `i`: the one it takes over, or one of its own. */
static uint32_t
fake_scene_of(
    struct FakeClient* c,
    struct FakeRegion const* region,
    int i)
{
    int32_t const x = region->window.base_x + i % region->window.side;
    int32_t const z = region->window.base_z + i / region->window.side;
    struct FakeRegion const* const used = c->now >= 0 ? &c->region[c->now] : NULL;

    if( used && WorldStream_Carried(c->ws, x, z) )
        return used->scene[fake_place(&used->window, x, z)];
    assert(c->scenes + 1u < sizeof(c->scene_landed));
    c->scene_live[++c->scenes] = true;
    c->scenes_live++;
    return c->scenes;
}

/* Nobody uses it: it is freed, once. */
static void
fake_scene_free(
    struct FakeClient* c,
    uint32_t scene)
{
    bool used = false;

    FAKE_CHECK(c, c->scene_live[scene], "a zone of the scene is freed twice");
    c->scenes_live -= c->scene_live[scene];
    c->scene_live[scene] = false;
    for( int i = 0; i < c->slots; i++ )
        used |= c->zone[i].id && c->zone[i].scene == scene;
    FAKE_CHECK(c, !used, "it is freed under a version that is there");
}

/* Its reading begins: from here on its places name zones of the scene. */
static void
fake_region_read(
    struct FakeClient* c,
    struct FakeRegion* region)
{
    for( int i = 0; i < region->window.side * region->window.side; i++ )
    {
        uint32_t const before = c->scenes;

        region->scene[i] = fake_scene_of(c, region, i);
        if( c->scenes != before )
            ZoneOwners_Own(&c->owners, region, i);
    }
    for( int i = 0; i < c->slots; i++ )
        if( c->zone[i].id && c->zone[i].region == region->id )
        {
            c->zone[i].scene = region->scene[c->zone[i].place];
            ZoneOwners_Begin(&c->owners, region, c->zone[i].place);
        }
}

/* Places [from, to) of a region that goes. */
static void
fake_region_free(
    struct FakeClient* c,
    struct FakeRegion* region,
    int from,
    int to)
{
    for( int i = from; i < to; i++ )
        if( ZoneOwners_LetGo(&c->owners, region, i) )
            fake_scene_free(c, region->scene[i]);
}

static void
fake_commit(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    static WorldStreamId shown[FAKE_PLACES];
    struct FakeRegion* next = fake_region(c, cmd->id);
    int const side = next->window.side;

    FAKE_CHECK(c, next->id == cmd->id && next->made, "the region is made");
    FAKE_CHECK(c, next->landed == next->units, "and landed");
    FAKE_CHECK(c, cmd->id == c->want_id, "it is the one wanted");
    FAKE_CHECK(c, cmd->amount == 1, "one unit whatever the window");
    memset(shown, 0, sizeof(shown));
    {
        uint64_t const drawn = fake_drawn(c);
        uint64_t const gpu = gpu_drawn(&c->gpu);
        if( drawn > c->picture_before )
            c->picture_before = drawn;
        if( gpu > c->gpu.picture_before )
            c->gpu.picture_before = gpu;
        c->gpu.live[0][0] = next->window.base_x;
        c->gpu.live[0][1] = next->window.base_z;
        c->gpu.live[0][2] = side;
        c->gpu.live[1][2] = 0;
    }
    for( int i = 0; c->now >= 0 && i < c->region[c->now].window.side * c->region[c->now].window.side;
         i++ )
    {
        struct FakeZone* zone = c->shown[i] ? fake_zone(c, c->shown[i]) : NULL;
        int const to = zone ? fake_place(&next->window, zone->x, zone->z) : -1;
        if( zone && to < 0 )
        {
            zone->shown = false;
            zone->shown_until = c->frame;
            fake_drawn_by_gpu(c, zone->id, false);
        }
        else if( zone )
            shown[to] = zone->id;
    }
    memcpy(c->shown, shown, sizeof(shown));
    c->seams_off = false;
    for( int i = 0; i < side * side; i++ )
    {
        struct FakeZone const* zone = c->shown[i] ? fake_zone(c, c->shown[i]) : NULL;
        c->seam[i] = zone && (zone->sides & ~fake_sides(&next->window, zone->x, zone->z));
        c->bare[i] = !zone;
    }
    if( c->now >= 0 )
        c->region[c->now].used = false;
    next->used = true;
    c->now = (int)(next - c->region);
    /* What the server changed is not carried. */
    for( int i = 0; i < side * side; i++ )
    {
        int32_t const x = next->window.base_x + i % side;
        int32_t const z = next->window.base_z + i / side;
        WorldStreamId const coming = WorldStream_Coming(c->ws, x, z);
        WorldStreamId const id = coming ? coming : WorldStream_Shown(c->ws, x, z);
        FAKE_CHECK(c, fake_zone(c, id)->id != id || !fake_zone(c, id)->changed || fake_zone(c, id)->late,
            "a changed zone");
        if( id && fake_zone(c, id)->id == id )
        {
            FAKE_CHECK(c, !fake_zone(c, id)->landed || fake_zone(c, id)->scene == next->scene[i],
                "place %d has a zone that its region did not take over", i);
            fake_zone(c, id)->late = false;
        }
    }
}

/* There is no world until the next commit. */
static void
fake_leave_now(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    uint64_t const drawn = fake_drawn(c);

    FAKE_CHECK(c, c->limits.alone, "only of one that has no room");
    FAKE_CHECK(c, c->now >= 0 && c->region[c->now].id == cmd->id, "it is the one in use");
    if( drawn > c->picture_before )
        c->picture_before = drawn;
    for( int i = 0; i < FAKE_PLACES; i++ )
    {
        struct FakeZone* const zone = c->shown[i] ? fake_zone(c, c->shown[i]) : NULL;

        c->shown[i] = 0;
        if( !zone )
            continue;
        zone->shown = false;
        zone->shown_until = c->frame;
        fake_drawn_by_gpu(c, zone->id, false);
    }
    c->region[c->now].used = false;
    c->now = -1;
}

/* Beside nothing of another window, if there is no room. */
static void
fake_check_alone(struct FakeClient* c)
{
    FAKE_CHECK(c, c->now < 0 && c->zones == 0, "%d zones of the last window", c->zones);
    for( int i = 0; i < FAKE_REGIONS; i++ )
        FAKE_CHECK(c, !c->region[i].id, "another region is there");
}

static void
fake_free(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    struct FakeZone* zone = fake_zone(c, cmd->id);

    FAKE_CHECK(c, zone->id == cmd->id && zone->made, "it is there");
    FAKE_CHECK(c, !zone->shown, "no picture has it");
    FAKE_CHECK(
        c,
        zone->shown_until == 0 || c->frame > zone->shown_until + c->limits.free_after_frames,
        "nor the one before: shown until %u, freed in %u", zone->shown_until, c->frame);
    FAKE_CHECK(c, cmd->from == zone->freed, "from where it was left");
    if( cmd->from == 0 )
    {
        /* Never shown: the renderer is told that it will not be (ZONE_DROP). */
        struct GpuZone* gpu = gpu_find(&c->gpu, zone->id);
        if( gpu && !gpu->left )
            gpu->dead = true;
    }
    zone->freed += cmd->amount;
    FAKE_CHECK(c, cmd->last == (zone->freed == (zone->units ? zone->units : 1)), "the last says so");
    if( !cmd->last )
        return;
    if( c->baking == zone->id )
        c->baking = 0;
    c->zones--;
    c->zone_bytes -= zone->bytes;
    {
        uint32_t const scene = zone->scene;

        memset(zone, 0, sizeof(*zone));
        /* 0: its region went before it was read. */
        if( scene )
            fake_scene_free(c, scene);
    }
}

static void
fake_send(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    struct FakeZone* zone = fake_zone(c, cmd->id);

    FAKE_CHECK(c, zone->id == cmd->id && zone->made, "it is there");
    FAKE_CHECK(c, zone->landed == zone->units, "landed");
    FAKE_CHECK(c, cmd->part == zone->sent && cmd->part < zone->parts, "the next part");
    if( c->baking && c->baking != zone->id )
    {
        /* Let go in the middle, or still wanted? */
        struct FakeZone const* other = fake_zone(c, c->baking);
        FAKE_CHECK(c, other->id != c->baking ||
                          WorldStream_Coming(c->ws, other->x, other->z) != other->id,
            "one part at a time");
    }
    c->baking = zone->id;
    if( cmd->type == WORLD_STREAM_BAKE )
    {
        FAKE_CHECK(c, cmd->from == zone->baked, "from where it was left");
        zone->baked += cmd->amount;
        FAKE_CHECK(c, cmd->last == (zone->baked == zone->part[cmd->part].vertices), "the last");
        return;
    }
    if( c->limits.bakes )
        FAKE_CHECK(c, zone->baked == zone->part[cmd->part].vertices, "baked");
    if( cmd->type == WORLD_STREAM_BUFFER )
    {
        FAKE_CHECK(c, zone->buffers == zone->sent, "a buffer for a part");
        FAKE_CHECK(c, cmd->gpu_bytes == zone->part[cmd->part].bytes, "of its size");
        zone->buffers++;
        c->gpu.frame = c->frame;
        c->buffer_reused = gpu_buffer(&c->gpu,
            zone->buffers == 1 ? gpu_zone_begin(&c->gpu, zone->id, zone->x, zone->z,
                                     zone->map, zone->sides, zone->parts)
                               : gpu_find(&c->gpu, zone->id),
            cmd->gpu_bytes);
        gpu_find(&c->gpu, zone->id)->changed |= zone->changed;
        FAKE_CHECK(c, !c->gpu.wrong, "the GPU is over its budget with something it could let go");
        return;
    }
    FAKE_CHECK(c, zone->buffers == zone->sent + 1, "into its own buffer");
    FAKE_CHECK(c, cmd->gpu_bytes == zone->part[cmd->part].bytes, "whole");
    zone->sent++;
    zone->baked = 0;
    c->baking = 0;
}

/* All of `zone` is on the elements of its scene's zone: no other version ever was. */
static void
fake_landed(
    struct FakeClient* c,
    struct FakeZone* zone)
{
    FAKE_CHECK(c, zone->scene != 0u, "its region is read");
    FAKE_CHECK(c, !c->scene_landed[zone->scene], "two versions on the same elements");
    c->scene_landed[zone->scene] = true;
}

static void
fake_make(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    struct FakeZone* zone = fake_zone(c, cmd->id);
    struct FakeRegion* region = fake_region(c, cmd->region);

    FAKE_CHECK(c, !zone->id, "the slot is free");
    memset(zone, 0, sizeof(*zone));
    FAKE_CHECK(c, region->id == cmd->region && region->made, "of a region that is made");
    FAKE_CHECK(c, fake_place(&region->window, cmd->zone_x, cmd->zone_z) >= 0, "and in it");
    zone->id = cmd->id;
    zone->x = cmd->zone_x;
    zone->z = cmd->zone_z;
    zone->map = fake_map_of(c, region->map, zone->x, zone->z);
    zone->sides = fake_sides(&region->window, zone->x, zone->z);
    zone->region = cmd->region;
    zone->place = fake_place(&region->window, cmd->zone_x, cmd->zone_z);
    /* 0, while its region is not read. */
    zone->scene = region->scene[zone->place];
    ZoneOwners_Begin(&c->owners, region, zone->place);
    zone->begun = ++c->seq;
    zone->making = true;
    c->makers++;
    c->zones++;
}

/* `at` of `total` parts of a region's places. */
static int
fake_share(
    struct FakeRegion const* region,
    uint32_t at,
    uint32_t total)
{
    return (int)((uint64_t)(region->window.side * region->window.side) * at / total);
}

static void
fake_perform(
    struct FakeClient* c,
    struct WorldStreamCommand const* cmd)
{
    struct FakeZone* zone;
    struct FakeRegion* region;
    uint32_t most[WORLD_STREAM_COMMAND_COUNT] = {
        [WORLD_STREAM_LAND] = WORLD_STREAM_LAND_UNITS,
        [WORLD_STREAM_LAND_REGION] = WORLD_STREAM_REGION_UNITS,
        [WORLD_STREAM_FREE_REGION] = WORLD_STREAM_REGION_UNITS,
        [WORLD_STREAM_BAKE] = WORLD_STREAM_BAKE_VERTICES,
        [WORLD_STREAM_FREE] = WORLD_STREAM_FREE_UNITS,
        [WORLD_STREAM_PACKETS] = WORLD_STREAM_PACKETS_MOST,
        [WORLD_STREAM_SHOW] = FAKE_PLACES,
    };

    /* A part is as large as its largest model. */
    if( cmd->type == WORLD_STREAM_SEND )
        most[WORLD_STREAM_SEND] = fake_zone(c, cmd->id)->part[cmd->part].bytes / 1024u + 1u + 64u;
    c->commands[cmd->type]++;
    if( cmd->amount > c->largest[cmd->type] )
        c->largest[cmd->type] = cmd->amount;
    FAKE_CHECK(c, cmd->amount > 0, "something");
    FAKE_CHECK(c, cmd->amount <= (most[cmd->type] ? most[cmd->type] : 1), "a bounded unit: %s of %u",
        WorldStream_CommandName(cmd->type), cmd->amount);
    c->hash = (c->hash ^ (uint64_t)cmd->type << 56 ^ (uint64_t)cmd->id << 24 ^ cmd->amount ^
               (uint64_t)cmd->from << 12) *
              0x100000001b3ull;
    switch( cmd->type )
    {
    case WORLD_STREAM_MAKE_REGION:
        region = fake_region(c, cmd->id);
        FAKE_CHECK(c, !region->id, "the slot is free");
        FAKE_CHECK(c, cmd->id == c->want_id, "the one wanted");
        if( c->limits.alone )
            fake_check_alone(c);
        memset(region, 0, sizeof(*region));
        region->id = cmd->id;
        region->window = cmd->window;
        region->map = c->want_map;
        region->tag = c->want_tag;
        region->making = true;
        ZoneOwners_Add(&c->owners, region, region->window, region->owns);
        break;
    case WORLD_STREAM_CANCEL_REGION:
        region = fake_region(c, cmd->id);
        FAKE_CHECK(c, region->id == cmd->id && region->making, "it is being made");
        ZoneOwners_Remove(&c->owners, region);
        region->id = 0;
        break;
    case WORLD_STREAM_LAND_REGION:
        region = fake_region(c, cmd->id);
        FAKE_CHECK(c, region->id == cmd->id && region->made, "it is made");
        FAKE_CHECK(c, cmd->from == region->landed, "from where it was left");
        if( cmd->from == 0 )
            fake_region_read(c, region);
        region->landed += cmd->amount;
        FAKE_CHECK(c, cmd->last == (region->landed == region->units), "the last says so");
        break;
    case WORLD_STREAM_FREE_REGION:
        region = fake_region(c, cmd->id);
        FAKE_CHECK(c, region->id == cmd->id && region->made && !region->used, "nobody uses it");
        for( int i = 0; i < c->slots; i++ )
            FAKE_CHECK(c, !c->zone[i].making || c->zone[i].region != cmd->id, "nor a maker");
        FAKE_CHECK(c, cmd->from == region->freed, "from where it was left");
        fake_region_free(c, region, fake_share(region, cmd->from, cmd->total),
            fake_share(region, cmd->from + cmd->amount, cmd->total));
        region->freed += cmd->amount;
        if( cmd->last )
        {
            ZoneOwners_Remove(&c->owners, region);
            region->id = 0;
        }
        break;
    case WORLD_STREAM_COMMIT:
        fake_commit(c, cmd);
        break;
    case WORLD_STREAM_LEAVE:
        fake_leave_now(c, cmd);
        break;
    case WORLD_STREAM_PACKETS:
        FAKE_CHECK(c, cmd->amount <= c->held && c->now >= 0, "they are held");
        c->held -= cmd->amount;
        FAKE_CHECK(c, cmd->last == (c->held == 0), "the last says so");
        break;
    case WORLD_STREAM_MAKE:
        fake_make(c, cmd);
        fake_check_make(c);
        break;
    case WORLD_STREAM_CANCEL:
        zone = fake_zone(c, cmd->id);
        FAKE_CHECK(c, zone->id == cmd->id && zone->making, "it is being made");
        ZoneOwners_Own(&c->owners, fake_region(c, zone->region), zone->place);
        c->makers--;
        c->zones--;
        memset(zone, 0, sizeof(*zone));
        break;
    case WORLD_STREAM_LAND:
        zone = fake_zone(c, cmd->id);
        FAKE_CHECK(c, zone->id == cmd->id && zone->made, "it is made");
        FAKE_CHECK(c, cmd->from == zone->landed && cmd->total == zone->units, "where it was left");
        FAKE_CHECK(c, c->now >= 0 && fake_place(&c->region[c->now].window, zone->x, zone->z) >= 0,
            "into the world in use");
        zone->landed += cmd->amount;
        FAKE_CHECK(c, cmd->last == (zone->landed == zone->units), "the last says so");
        if( cmd->last )
            fake_landed(c, zone);
        break;
    case WORLD_STREAM_BAKE:
    case WORLD_STREAM_BUFFER:
    case WORLD_STREAM_SEND:
        fake_send(c, cmd);
        break;
    case WORLD_STREAM_SHOW:
        fake_show(c, cmd);
        break;
    case WORLD_STREAM_FREE:
        fake_free(c, cmd);
        break;
    case WORLD_STREAM_COMMAND_COUNT:
        break;
    }
}

/* ---- events ---------------------------------------------------------------- */

/* `same`: by place, what the caller says is as it is in the window in use. */
static void
fake_region_made_as(
    struct FakeClient* c,
    struct FakeRegion* region,
    uint32_t units,
    uint8_t const* same)
{
    struct WorldStreamWindow const* w = &region->window;

    region->making = false;
    region->made = true;
    region->units = units;
    WorldStream_RegionMade(c->ws, region->id, units, same);
    for( int i = 0; region->id == c->want_id && i < w->side * w->side; i++ )
    {
        WorldStreamId const id =
            WorldStream_Carried(c->ws, w->base_x + i % w->side, w->base_z + i / w->side);
        struct FakeZone const* zone = id ? fake_zone(c, id) : NULL;
        FAKE_CHECK(c, !zone || zone->id != id || (same[i] && !zone->changed), "it may be carried");
    }
}

/* What is the same, by its map alone. */
static inline void
fake_region_made(
    struct FakeClient* c,
    struct FakeRegion* region,
    uint32_t units)
{
    static uint8_t same[FAKE_PLACES];
    struct FakeRegion const* now = c->now < 0 ? NULL : &c->region[c->now];
    struct WorldStreamWindow const* w = &region->window;

    for( int i = 0; i < w->side * w->side; i++ )
    {
        int32_t const x = w->base_x + i % w->side;
        int32_t const z = w->base_z + i / w->side;
        same[i] = now && fake_place(&now->window, x, z) >= 0 &&
                  fake_map_at(now->map, x, z) == fake_map_at(region->map, x, z);
    }
    fake_region_made_as(c, region, units, same);
}

static void
fake_region_failed(
    struct FakeClient* c,
    struct FakeRegion* region)
{
    WorldStreamId const id = region->id;
    ZoneOwners_Remove(&c->owners, region);
    region->id = 0;
    WorldStream_RegionFailed(c->ws, id);
    /* Given up: what there is stays, and what was held for it is thrown away. */
    if( id == c->want_id && WorldStream_Failed(c->ws) )
    {
        c->want_id = c->now < 0 ? 0 : c->region[c->now].id;
        c->held = 0;
        WorldStream_Held(c->ws, 0);
    }
}

/* The window wanted last is not wanted: the one in use goes on, and what was held
 * for the other is thrown away. */
static void
fake_unwant(struct FakeClient* c)
{
    WorldStream_Unwant(c->ws);
    if( c->now >= 0 && c->want_id == c->region[c->now].id )
        return;
    c->want_id = c->now < 0 ? 0 : c->region[c->now].id;
    c->held = 0;
    WorldStream_Held(c->ws, 0);
}

static void
fake_zone_made(
    struct FakeClient* c,
    struct FakeZone* zone,
    uint32_t units)
{
    if( zone->bytes == 0 )
        for( int i = 0; i < zone->parts; i++ )
            zone->bytes += zone->part[i].bytes;
    zone->making = false;
    zone->made = true;
    zone->units = units;
    c->makers--;
    c->zone_bytes += zone->bytes;
    if( c->zone_bytes > c->zone_bytes_max )
        c->zone_bytes_max = c->zone_bytes;
    WorldStream_ZoneMade(c->ws, zone->id, units, zone->bytes);
}

/* A picture is out: the renderer has taken in what landed before it, and says
 * what it cut that into, or that it has it still. */
static void
fake_cut(struct FakeClient* c)
{
    for( int i = 0; c->limits.sends && i < c->slots; i++ )
    {
        struct FakeZone* zone = &c->zone[i];
        if( !zone->id || !zone->made || zone->cut || zone->bytes == 0 ||
            zone->landed < zone->units || zone->freed > 0 )
            continue;
        zone->cut = true;
        /* A part of an older one may be there and not written yet: not held. */
        if( !zone->changed && !c->gpu_forgets &&
            gpu_hold(&c->gpu, zone->id, zone->x, zone->z, zone->map, zone->sides) )
        {
            zone->buffers = zone->parts;
            zone->sent = zone->parts;
            zone->up = zone->parts;
            WorldStream_PartsHeld(c->ws, zone->id);
        }
        else
            WorldStream_Parts(c->ws, zone->id, zone->part, zone->parts);
    }
}

static void
fake_zone_failed(
    struct FakeClient* c,
    struct FakeZone* zone,
    int tries)
{
    WorldStreamId const id = zone->id;

    c->makers--;
    zone->making = false;
    if( WorldStream_ZoneFailed(c->ws, id) )
    {
        ZoneOwners_Own(&c->owners, fake_region(c, zone->region), zone->place);
        c->zones--;
        zone->id = 0;
    }
    else
    {
        FAKE_CHECK(c, tries >= WORLD_STREAM_TRIES, "it is tried so often");
        zone->made = true; /* a zone of nothing */
    }
}

static void
fake_part_up(
    struct FakeClient* c,
    struct FakeZone* zone)
{
    WorldStream_PartUp(c->ws, zone->id, zone->up);
    zone->up++;
}

/* Everything the renderer had is gone; `pictures`: what is drawn with it. */
static void
fake_gpu_gone(
    struct FakeClient* c,
    bool pictures)
{
    uint64_t const drawn = fake_drawn(c);
    if( pictures && drawn > c->picture_before )
        c->picture_before = drawn;
    gpu_clear(&c->gpu);
    c->baking = 0;
    c->seams_off |= pictures;
    for( int i = 0; pictures && i < FAKE_PLACES; i++ )
        c->shown[i] = 0;
    for( int i = 0; i < c->slots; i++ )
    {
        struct FakeZone* zone = &c->zone[i];
        if( !zone->id )
            continue;
        zone->cut = false;
        zone->buffers = 0;
        zone->sent = 0;
        zone->up = 0;
        zone->baked = 0;
        if( !pictures )
            continue;
        zone->shown_until = 0;
        zone->shown = false;
    }
}

static void
fake_lost(struct FakeClient* c)
{
    fake_gpu_gone(c, true);
    WorldStream_GpuLost(c->ws);
}

/* Another renderer draws: with a GPU, all of its own; without one, what is
 * shown stays. */
static void
fake_renderer(
    struct FakeClient* c,
    bool sends,
    bool bakes)
{
    fake_gpu_gone(c, sends);
    c->limits.sends = sends;
    c->limits.bakes = bakes;
    WorldStream_Renderer(c->ws, sends, bakes);
}

static void
fake_changed(
    struct FakeClient* c,
    int32_t x,
    int32_t z)
{
    bool settled = false;

    for( int i = 0; i < FAKE_REGIONS; i++ )
        settled |= c->region[i].id && c->region[i].id == c->want_id && c->region[i].made && !c->region[i].used &&
                   c->region[i].landed > 0;
    if( c->now >= 0 && fake_place(&c->region[c->now].window, x, z) >= 0 )
    {
        WorldStreamId const coming = WorldStream_Coming(c->ws, x, z);
        WorldStreamId const id = coming ? coming : WorldStream_Shown(c->ws, x, z);
        if( id && fake_zone(c, id)->id == id )
        {
            fake_zone(c, id)->changed = true;
            fake_zone(c, id)->late |= settled;
        }
        if( id && gpu_find(&c->gpu, id) )
            gpu_find(&c->gpu, id)->changed = true;
    }
    WorldStream_ZoneChanged(c->ws, x, z);
}

/* ---- what must hold --------------------------------------------------------- */

/* The one decision agrees with the pictures the commands made. */
static void
fake_check_shown(struct FakeClient* c)
{
    struct WorldStreamWindow const* w = c->now < 0 ? NULL : &c->region[c->now].window;
    for( int i = 0; w && i < w->side * w->side; i++ )
    {
        WorldStreamId const id =
            WorldStream_Shown(c->ws, w->base_x + i % w->side, w->base_z + i / w->side);
        FAKE_CHECK(c, id == c->shown[i], "place %d shows %u, not %u", i, id, c->shown[i]);
        if( id && c->limits.sends )
        {
            struct FakeZone const* zone = fake_zone(c, id);
            struct GpuZone const* gpu = gpu_find(&c->gpu, id);
            FAKE_CHECK(c, zone->up == zone->parts, "only what is up is shown");
            FAKE_CHECK(c, zone->parts == 0 || (gpu && gpu->buffers == zone->parts),
                "and the renderer has it");
        }
    }
    FAKE_CHECK(c, WorldStream_Stats(c->ws).shown_bytes == fake_drawn(c), "as many bytes are shown");
    if( w && WorldStream_Stats(c->ws).shown == w->side * w->side )
    {
        c->picture_before = 0;
        c->gpu.picture_before = 0;
    }
}

/* All has come: each place shows what a build of this window would give. */
static void
fake_check_whole(struct FakeClient* c)
{
    struct FakeRegion const* region = &c->region[c->now];
    struct WorldStreamWindow const* w = &region->window;

    FAKE_CHECK(c, c->now >= 0 && region->id == c->want_id, "the window wanted last");
    for( int i = 0; i < w->side * w->side; i++ )
    {
        int32_t const x = w->base_x + i % w->side;
        int32_t const z = w->base_z + i / w->side;
        struct FakeZone const* zone = c->shown[i] ? fake_zone(c, c->shown[i]) : NULL;

        FAKE_CHECK(c, zone && zone->shown, "place %d is shown", i);
        if( !zone )
            continue;
        FAKE_CHECK(c, zone->x == x && zone->z == z, "the zone that belongs there");
        FAKE_CHECK(c, zone->map == fake_map_of(c, region->map, x, z), "of this map");
        FAKE_CHECK(c, !(zone->sides & ~fake_sides(w, x, z)), "that meets its neighbours");
    }
}

static void
fake_check_nothing_left(struct FakeClient* c)
{
    struct WorldStreamStats const stats = WorldStream_Stats(c->ws);
    int regions = 0;
    for( int i = 0; i < FAKE_REGIONS; i++ )
        regions += c->region[i].id != 0;
    FAKE_CHECK(c, WorldStream_Idle(c->ws), "idle");
    FAKE_CHECK(c, c->makers == 0, "%d makers left", c->makers);
    FAKE_CHECK(c, c->zones == 0, "%d zones left", c->zones);
    FAKE_CHECK(c, c->zone_bytes == 0, "%llu bytes left", (unsigned long long)c->zone_bytes);
    gpu_clear(&c->gpu);
    FAKE_CHECK(c, regions == 0, "%d regions left", regions);
    FAKE_CHECK(c, c->scenes_live == 0, "%u zones of the scene left", c->scenes_live);
    FAKE_CHECK(c, stats.held_bytes == 0, "%llu bytes held", (unsigned long long)stats.held_bytes);
}

#endif
