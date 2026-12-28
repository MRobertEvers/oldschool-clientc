/*
 * The ZoneMap: per-zone entity lists, a buffered event log, and the replay.
 *
 * Read torirs_server_zone.h first — it carries the design and the reference it was
 * ported from. This file is the mechanism.
 *
 * Three things happen here, in tick order:
 *
 *   phase 8   membership is reconciled (which npcs and objs are in which zone)
 *             and this tick's events are already sitting in each zone's buffer,
 *             put there by whoever mutated the world.
 *   phase 10  every client is walked over its 7x7 window of active zones. A
 *             zone it does not hold yet gets FULL_FOLLOWS and the zone's whole
 *             state; a zone it holds gets the tick's events.
 *   phase 11  the event buffers and the shared byte blobs are dropped. The
 *             state — loc records, obj and npc membership — is not.
 *
 * The shared blob is built on first use rather than in phase 8, which is the
 * one deliberate deviation from the reference's `computeShared()`. It is the
 * same bytes; building it lazily just means an event queued between the zone
 * phase and the client-out phase cannot be silently dropped on the floor.
 */

#include "torirs_server_zone.h"
#include "mem/torirs_mem.h"

#include "torirs_server.h"

/* For the deck rectangle a cross-frame candidate scan walks — the pool base
 * behind a vessel's instance handle. */
#include "torirs_server_mapinstance.h"
#include "torirs_server_vessel.h"
/* The script behind a loc event, for the same-tick loc_anim report. */
#include "ssvm.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Structures                                                          */
/* ------------------------------------------------------------------ */

struct ToriRSServerZone
{
    int index;
    /** Zone units, not tiles. */
    int x, z, level;

    /** Locs that are not what the map square says. The durable half. */
    struct ToriRSServerZoneLoc* locs;
    int loc_count, loc_capacity;

    /** `ToriRSServer.ground` slots standing in this zone. */
    int* objs;
    int obj_count, obj_capacity;

    /** `ToriRSServer.npcs` slots standing in this zone. */
    int* npcs;
    int npc_count, npc_capacity;

    /** `ToriRSServer.players` pids standing in this zone.
     *
     *  Players were the one kind of entity the ZoneMap did not know about, and
     *  the omission was invisible because PLAYER_INFO scanned the whole pool
     *  instead — which is affordable at TORIRSSERVER_PLAYER_MAX 8 and answers the
     *  wrong question at any size: "who is within 15 tiles" rather than "who is
     *  in a zone this client holds". See struct ToriRSServerPlayerArea. */
    int* players;
    int player_count, player_capacity;

    /** This tick's events, cleared in phase 11. */
    struct ToriRSServerZoneEvent* events;
    int event_count, event_capacity;
    /** Already on the map's dirty list this tick. */
    int listed;

    /** The encoded ENCLOSED events, shared by every client in the zone. Built
     *  on first use; `shared_tick` is the tick it was built for. */
    uint8_t* shared;
    int shared_len, shared_capacity;
    int shared_tick;
};

/*
 * Open addressing, linear probing, power-of-two capacity.
 *
 * Zones are never deleted — a zone that has been touched once is cheap to keep
 * and the alternative is tombstones — so the probe never has to step over a
 * hole, which is the only reason this is eight lines rather than forty.
 */
struct ToriRSServerZoneMap
{
    struct ToriRSServerZone** slots;
    int capacity;
    int count;

    /** Zones with events this tick. */
    struct ToriRSServerZone** dirty;
    int dirty_count, dirty_capacity;
};

/* ------------------------------------------------------------------ */
/* Growth                                                              */
/* ------------------------------------------------------------------ */

static void*
grow(
    void* base,
    int* capacity,
    int needed,
    size_t item)
{
    int want = *capacity ? *capacity : 8;
    void* grown;

    if( needed <= *capacity )
        return base;
    while( want < needed )
        want *= 2;
    grown = ToriMem_Realloc(ToriMem_ServerWorld(), base, (size_t)want * item);
    assert(grown);
    *capacity = want;
    return grown;
}

/* ------------------------------------------------------------------ */
/* The map                                                             */
/* ------------------------------------------------------------------ */

static void
list_add(
    int** list,
    int* count,
    int* capacity,
    int value);

static int
probe(
    struct ToriRSServerZone* const* slots,
    int capacity,
    int index)
{
    /* The key is already a packed grid coordinate, so its low bits vary with
     * every step in x and its high bits with level — multiplying by a large odd
     * constant is what keeps a column of zones from landing in one run. */
    unsigned int hash = (unsigned int)index * 2654435761u;
    int i = (int)(hash & (unsigned int)(capacity - 1));

    while( slots[i] && slots[i]->index != index )
        i = (i + 1) & (capacity - 1);
    return i;
}

static int
map_rehash(
    struct ToriRSServerZoneMap* map,
    int capacity)
{
    struct ToriRSServerZone** slots =
        ToriMem_Calloc(ToriMem_ServerWorld(), (size_t)capacity, sizeof(*slots));

    assert(slots);
    for( int i = 0; i < map->capacity; i++ )
    {
        if( !map->slots[i] )
            continue;
        slots[probe(slots, capacity, map->slots[i]->index)] = map->slots[i];
    }
    ToriMem_Free(ToriMem_ServerWorld(), map->slots);
    map->slots = slots;
    map->capacity = capacity;
    return 1;
}

static struct ToriRSServerZoneMap*
map_of(
    struct ToriRSServer* srv,
    int create)
{
    if( !srv->zone_map && create )
    {
        srv->zone_map = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*srv->zone_map));
        map_rehash(srv->zone_map, 256);
    }
    return srv->zone_map;
}

/** The zone containing this tile, created if nothing has happened there yet. */
static struct ToriRSServerZone*
zone_at(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 1);
    struct ToriRSServerZone* zone;
    int index;
    int i;

    if( !map )
        return NULL;
    index = ToriRSServer_ZoneIndex(x, z, level);
    i = probe(map->slots, map->capacity, index);
    if( map->slots[i] )
        return map->slots[i];

    zone = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*zone));
    assert(zone);
    zone->index = index;
    zone->x = x >> 3;
    zone->z = z >> 3;
    zone->level = level & 3;
    zone->shared_tick = -1;

    map->slots[i] = zone;
    map->count++;
    /* Half load factor: a linear probe degrades sharply past that, and the
     * whole table is a few hundred pointers. */
    if( map->count * 2 >= map->capacity )
        map_rehash(map, map->capacity * 2);
    return zone;
}

/** The zone containing this tile, or NULL when nothing has ever happened
 *  there — which is the common case and must not allocate. */
static struct ToriRSServerZone*
zone_find(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);

    if( !map )
        return NULL;
    return map->slots[probe(map->slots, map->capacity, ToriRSServer_ZoneIndex(x, z, level))];
}

static struct ToriRSServerZone*
zone_by_index(
    struct ToriRSServer* srv,
    int index)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);

    if( !map )
        return NULL;
    return map->slots[probe(map->slots, map->capacity, index)];
}

void
ToriRSServer_ZoneFree(struct ToriRSServer* srv)
{
    struct ToriRSServerZoneMap* map = srv->zone_map;

    if( !map )
        return;
    for( int i = 0; i < map->capacity; i++ )
    {
        struct ToriRSServerZone* zone = map->slots[i];

        if( !zone )
            continue;
        ToriMem_Free(ToriMem_ServerWorld(), zone->locs);
        ToriMem_Free(ToriMem_ServerWorld(), zone->objs);
        ToriMem_Free(ToriMem_ServerWorld(), zone->npcs);
        ToriMem_Free(ToriMem_ServerWorld(), zone->players);
        ToriMem_Free(ToriMem_ServerWorld(), zone->events);
        ToriMem_Free(ToriMem_ServerWorld(), zone->shared);
        ToriMem_Free(ToriMem_ServerWorld(), zone);
    }
    ToriMem_Free(ToriMem_ServerWorld(), map->slots);
    ToriMem_Free(ToriMem_ServerWorld(), map->dirty);
    ToriMem_Free(ToriMem_ServerWorld(), map);
    srv->zone_map = NULL;
}

/* ------------------------------------------------------------------ */
/* Events                                                              */
/* ------------------------------------------------------------------ */

static int
zone_pos(
    int x,
    int z)
{
    return ((x & 7) << 4) | (z & 7);
}

/*
 * The layer a loc shape occupies on its tile -- deob `client.field722`, the
 * table the official client keys both its scene lookup (Statics.method1508)
 * and its pending spawns (class69.field657) on: walls, wall decor, centrepiece
 * and roof (diagonal walls 9 included), ground decor.
 */
static int
zone_loc_layer(int shape)
{
    static const int layer_of_shape[23] = { 0, 0, 0, 0, 1, 1, 1, 1, 1, 2, 2, 2,
                                            2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3 };

    assert(shape >= 0);
    assert(shape < 23);
    return layer_of_shape[shape];
}

static int
zone_loc_kind_is_change(int kind)
{
    return kind == TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE || kind == TORIRSSERVER_ZONE_EV_LOC_DEL;
}

/*
 * A LOC_ANIM and a LOC_ADD_CHANGE / LOC_DEL for one tile and layer in one tick:
 * the official client does not animate the loc the change places.
 *
 * Deob rev 239, zone packet decode:
 *   - LOC_ADD_CHANGE and LOC_DEL only file a PENDING SPAWN (Statics.method5669,
 *     a class69 keyed on level, x, z and layer). The pending pass
 *     (Statics.method6346) builds it once its models are loaded
 *     (Statics.method8953) -- in the same client cycle, right after the packet
 *     loop. Until then the old loc stands, for every packet read beside it.
 *   - LOC_ANIM looks the pending spawn up (Statics.method5652). If its NEW
 *     loctype has `deferanimchange` (class393.field4940, loc opcode 90) the seq
 *     is stored on the pending spawn (class69.field666) and the placed loc
 *     starts on it. Otherwise the seq goes to whatever stands on the tile and
 *     layer NOW (Statics.method1508, a new class104 DynamicObject); only when
 *     nothing stands there is it stored on the pending spawn instead.
 *
 * So, read against the tick's events in packet order:
 *   - anim AFTER an add, with a loc already standing on the layer at the start
 *     of the tick and no deferanimchange: the old loc takes the seq and is then
 *     replaced. The new loc plays its config `anim=`; the seq is never seen.
 *   - anim AFTER an add onto an EMPTY layer: carried by the pending spawn.
 *     Correct on the official client, so not reported.
 *   - anim AFTER a delete: animates the loc being removed, or nothing.
 *   - anim BEFORE a change: there is no pending spawn yet, so it goes to the
 *     standing loc (which the change then replaces) or is dropped.
 *
 * "Standing at the start of the tick" is the first change's `replaced_loc_id`,
 * judged per SHAPE (the zone's loc records are keyed on shape): a tile whose
 * layer holds a different shape of the same layer is not seen. Only walls and
 * the centrepiece layer have more than one shape, and no content mixes them.
 *
 * Every one is printed (the named line below), asserted in a debug build, and
 * TORIRSSERVER_LOC_ANIM_STRICT=1 aborts an optimised one, the same lever the
 * client's UI scan meter has. The fix is in content: place the loc a tick (or
 * more) before animating it, as Near-Reality's rooms do.
 *
 * `fresh` is the event just queued; earlier events of this tick are in
 * `zone->events[0 .. fresh)`. Only loc events reach here.
 */
static void
zone_loc_anim_check(
    struct ToriRSServer* srv,
    struct ToriRSServerZone* zone,
    int fresh)
{
    static int strict = -1;
    const struct ToriRSServerZoneEvent* now = &zone->events[fresh];
    const struct ToriRSServerZoneEvent* first_change = NULL;
    const struct ToriRSServerZoneEvent* last_change = NULL;
    const struct ToriRSServerZoneEvent* anim = NULL;
    const struct ToriRSServerZoneEvent* change = NULL;
    int layer = zone_loc_layer(now->shape);
    const char* why = NULL;
    int standing;

    for( int i = 0; i < fresh; i++ )
    {
        const struct ToriRSServerZoneEvent* e = &zone->events[i];

        if( e->kind != TORIRSSERVER_ZONE_EV_LOC_ANIM && !zone_loc_kind_is_change(e->kind) )
            continue;
        if( e->pos != now->pos || zone_loc_layer(e->shape) != layer )
            continue;
        if( zone_loc_kind_is_change(e->kind) )
        {
            if( !first_change )
                first_change = e;
            last_change = e;
        }
        else if( !first_change && !anim && e->id >= 0 && e->id != 65535 )
        {
            /* An anim with no change before it this tick: it went to the loc
             * standing at the start of the tick. (Not a `loc_anim(null)`.) */
            anim = e;
        }
    }

    if( now->kind == TORIRSSERVER_ZONE_EV_LOC_ANIM )
    {
        /* `loc_anim(null)` (sent as 65535) stops an animation: on a loc the
         * change replaces anyway there is nothing for it to lose. */
        if( !last_change || now->id < 0 || now->id == 65535 )
            return;
        standing = first_change->replaced_loc_id;
        if( last_change->kind == TORIRSSERVER_ZONE_EV_LOC_DEL )
            why = "after a loc_del: it animates the loc being removed";
        else if( ToriRSServer_LocDefersAnimChange(last_change->id) )
            return;
        else if( standing < 0 )
            return;
        else
            why = "after a loc_add/loc_change onto a layer a loc already stands on: the standing "
                  "loc takes the seq (Statics.method1508) and the pending change "
                  "(Statics.method5669) then replaces it";
        anim = now;
        change = last_change;
    }
    else
    {
        /* Reported once, at the first change after the anim: a second change
         * on the tile has nothing to add. */
        if( !anim || first_change )
            return;
        standing = now->replaced_loc_id;
        why = standing >= 0 ? "before the change: the standing loc takes the seq and the change "
                              "then replaces it"
                            : "before the change: no loc stands there and no pending spawn "
                              "exists yet, so the seq is dropped";
        change = now;
    }

    {
        int x = (zone->x << 3) + ((now->pos >> 4) & 7);
        int z = (zone->z << 3) + (now->pos & 7);

        fprintf(stderr,
                "torirsserver: loc_anim same tick as a loc change, NOT SEEN on the official "
                "client: tick=%d abs=%d,%d,%d layer=%d seq=%d (%s) %s=%d standing=%d (%s) -- "
                "%s. Place the loc a tick before animating it.\n",
                srv->tick, x, z, zone->level, layer, anim->id,
                anim->script[0] ? anim->script : "no script",
                change->kind == TORIRSSERVER_ZONE_EV_LOC_DEL ? "loc_del" : "loc_add", change->id,
                standing, change->script[0] ? change->script : "no script", why);
    }
    if( strict < 0 )
    {
        const char* value = getenv("TORIRSSERVER_LOC_ANIM_STRICT");

        strict = value && value[0] == '1';
    }
    if( strict )
        abort();
    assert(!why && "loc_anim in the same tick as a loc change on its tile; see the line above");
}

static void
queue_event(
    struct ToriRSServer* srv,
    struct ToriRSServerZone* zone,
    const struct ToriRSServerZoneEvent* event)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 1);

    if( !map )
        return;
    assert(zone);

    zone->events = grow(zone->events, &zone->event_capacity, zone->event_count + 1,
                        sizeof(*zone->events));
    if( zone->event_count >= zone->event_capacity )
        return;
    zone->events[zone->event_count++] = *event;
    if( event->kind == TORIRSSERVER_ZONE_EV_LOC_ANIM || zone_loc_kind_is_change(event->kind) )
    {
        struct ToriRSServerZoneEvent* queued = &zone->events[zone->event_count - 1];
        const struct SSVM_State* state = srv->script_command_state;

        queued->script[0] = '\0';
        if( state && state->script )
        {
            /* The proc doing it, and the script it was called from when those
             * differ: `[proc,tob_xarpus_add_pool] in [timer,tob_xarpus]`. */
            const struct SSVM_Script* root =
                state->fp > 0 && state->frames[0].script ? state->frames[0].script : state->script;

            if( root != state->script )
                snprintf(queued->script, sizeof(queued->script), "%s in %s", state->script->name,
                         root->name);
            else
                snprintf(queued->script, sizeof(queued->script), "%s", state->script->name);
        }
        zone_loc_anim_check(srv, zone, zone->event_count - 1);
    }
    if( srv->verbose &&
        (event->kind == TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE ||
         event->kind == TORIRSSERVER_ZONE_EV_LOC_DEL ||
         event->kind == TORIRSSERVER_ZONE_EV_LOC_ANIM) )
    {
        const char* kind = event->kind == TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE
                               ? "LOC_ADD_CHANGE"
                           : event->kind == TORIRSSERVER_ZONE_EV_LOC_DEL ? "LOC_DEL"
                                                                    : "LOC_ANIM";
        int x = (zone->x << 3) + ((event->pos >> 4) & 7);
        int z = (zone->z << 3) + (event->pos & 7);

        fprintf(stderr,
                "torirsserver: zone event tick=%d %s x=%d z=%d level=%d id=%d "
                "shape=%d angle=%d\n",
                srv->tick, kind, x, z, zone->level, event->id, event->shape,
                event->angle);
    }
    /* Any new event invalidates a blob already built this tick. */
    zone->shared_tick = -1;

    if( zone->listed )
        return;
    map->dirty = grow(map->dirty, &map->dirty_capacity, map->dirty_count + 1,
                      sizeof(*map->dirty));
    if( map->dirty_count >= map->dirty_capacity )
        return;
    map->dirty[map->dirty_count++] = zone;
    zone->listed = 1;
}

void
ToriRSServer_ZoneReset(struct ToriRSServer* srv)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);

    if( !map )
        return;
    for( int i = 0; i < map->dirty_count; i++ )
    {
        map->dirty[i]->event_count = 0;
        map->dirty[i]->shared_len = 0;
        map->dirty[i]->shared_tick = -1;
        map->dirty[i]->listed = 0;
    }
    map->dirty_count = 0;
}

int
ToriRSServer_ZoneEventCount(
    struct ToriRSServer* srv,
    int kind,
    int id)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);
    int count = 0;

    if( !map )
        return 0;
    for( int i = 0; i < map->dirty_count; i++ )
    {
        const struct ToriRSServerZone* zone = map->dirty[i];

        for( int e = 0; e < zone->event_count; e++ )
        {
            const struct ToriRSServerZoneEvent* event = &zone->events[e];

            if( event->kind == kind && (id < 0 || event->id == id) )
                count++;
        }
    }
    return count;
}

int
ToriRSServer_ZoneEventLastId(
    struct ToriRSServer* srv,
    int kind)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);
    int id = -1;

    if( !map )
        return -1;
    for( int i = 0; i < map->dirty_count; i++ )
    {
        const struct ToriRSServerZone* zone = map->dirty[i];

        for( int e = 0; e < zone->event_count; e++ )
            if( zone->events[e].kind == kind )
                id = zone->events[e].id;
    }
    return id;
}

int
ToriRSServer_ZoneEventLast(
    struct ToriRSServer* srv,
    int kind,
    int id,
    struct ToriRSServerZoneEvent* out)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);
    int found = 0;

    assert(out);
    /* Zeroed when nothing matches, so a caller that reads it after a 0 reads
     * zeros, never the stack. */
    memset(out, 0, sizeof(*out));
    if( !map )
        return 0;
    for( int i = 0; i < map->dirty_count; i++ )
    {
        const struct ToriRSServerZone* zone = map->dirty[i];

        for( int e = 0; e < zone->event_count; e++ )
        {
            const struct ToriRSServerZoneEvent* event = &zone->events[e];

            if( event->kind != kind || (id >= 0 && event->id != id) )
                continue;
            *out = *event;
            found = 1;
        }
    }
    return found;
}

/* ------------------------------------------------------------------ */
/* Loc records                                                         */
/* ------------------------------------------------------------------ */

static struct ToriRSServerZoneLoc*
loc_in(
    struct ToriRSServerZone* zone,
    int x,
    int z,
    int shape)
{
    for( int i = 0; i < zone->loc_count; i++ )
    {
        struct ToriRSServerZoneLoc* loc = &zone->locs[i];

        if( loc->x == x && loc->z == z && loc->shape == shape )
            return loc;
    }
    return NULL;
}

struct ToriRSServerZoneLoc*
ToriRSServer_ZoneLocFind(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape)
{
    struct ToriRSServerZone* zone = zone_find(srv, x, z, level);

    return zone ? loc_in(zone, x, z, shape) : NULL;
}

struct ToriRSServerZoneLoc*
ToriRSServer_ZoneLocFindId(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int loc_id)
{
    struct ToriRSServerZone* zone = zone_find(srv, x, z, level);

    if( !zone )
        return NULL;
    for( int i = 0; i < zone->loc_count; i++ )
    {
        struct ToriRSServerZoneLoc* loc = &zone->locs[i];

        /* `loc_id < 0` records a deletion — the tile *had* this loc and no
         * longer does, which is exactly what a find must not answer with. */
        if( loc->x == x && loc->z == z && loc->loc_id == loc_id && loc->loc_id >= 0 )
            return loc;
    }
    return NULL;
}

void
ToriRSServer_ZoneLocChanged(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int loc_id,
    int angle,
    int base_loc_id,
    int base_angle,
    int over_base,
    const struct ToriRSServerLocOps* ops)
{
    struct ToriRSServerZone* zone = zone_at(srv, x, z, level);
    struct ToriRSServerZoneLoc* loc;
    struct ToriRSServerZoneEvent event;
    int fresh_record = 0;
    int replaced;

    assert(ops);
    if( !zone )
        return;

    loc = loc_in(zone, x, z, shape);
    if( !loc )
    {
        fresh_record = 1;
        zone->locs = grow(zone->locs, &zone->loc_capacity, zone->loc_count + 1,
                          sizeof(*zone->locs));
        if( zone->loc_count >= zone->loc_capacity )
            return;
        loc = &zone->locs[zone->loc_count++];
        memset(loc, 0, sizeof(*loc));
        loc->x = x;
        loc->z = z;
        loc->level = level;
        loc->shape = shape;
        /* The base is only ever read on creation: by the time a second change
         * lands, the scene is already holding the *first* change and asking it
         * what the map square says would answer with our own edit. */
        loc->base_loc_id = base_loc_id;
        loc->base_angle = base_angle;
    }
    replaced = fresh_record ? base_loc_id : loc->loc_id;
    loc->loc_id = loc_id;
    loc->angle = angle;
    loc->over_base = over_base;
    loc->ops = *ops;

    memset(&event, 0, sizeof(event));
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.shape = shape;
    event.angle = angle;
    event.replaced_loc_id = replaced;
    ToriRSServer_LocOpsDefault(&event.ops);
    if( loc_id < 0 )
    {
        event.kind = TORIRSSERVER_ZONE_EV_LOC_DEL;
    }
    else
    {
        event.kind = TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE;
        event.id = loc_id;
        /* LOC_DEL has no room for a menu, so only the add carries it. */
        event.ops = *ops;
    }
    queue_event(srv, zone, &event);

    /*
     * Back to what the cache says: retire the record.
     *
     * The event above still goes out — the clients were told about the change
     * and have to be told it is over — but there is nothing left to replay, and
     * keeping the record would make a tree that is felled and regrows every
     * thirty seconds accumulate one entry per cycle for the life of the world.
     */
    /* A customised MENU is a change even when the loc is not: `loc_add_op`
     * over a map square's own loc (the deck facilities — the template parks
     * the mast, the placement arms its "Work") must survive as a record, or
     * the boarding resync replays a bare, unclickable baseline. */
    /*
     * Back to what the map says: nothing left to replay, so the record retires.
     *
     * "Nothing stands here" is one state whatever angle it is spelled with. A
     * door's open leaf is a `loc_add` onto a tile the map leaves empty; its
     * revert removes it and arrives here as loc -1 at the LEAF's angle (3, say)
     * against a base of -1 at angle 0. Comparing the angles kept that record
     * for good -- a LOC_DEL of nothing written into every later catch-up of
     * the zone, and one more record per door ever opened.
     */
    if( ((loc->loc_id < 0 && loc->base_loc_id < 0) ||
         (loc->loc_id == loc->base_loc_id && loc->angle == loc->base_angle)) &&
        ToriRSServer_LocOpsIsDefault(&loc->ops) )
    {
        int i = (int)(loc - zone->locs);

        zone->locs[i] = zone->locs[--zone->loc_count];
    }
}

void
ToriRSServer_ZoneLocAnim(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int angle,
    int seq_id)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_LOC_ANIM;
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.shape = shape;
    event.angle = angle;
    event.id = seq_id;
    queue_event(srv, zone, &event);
}

/*
 * WHERE A DECK'S SHOTS, GRAPHICS AND SOUNDS ARE SENT.
 *
 * A shot or a graphic goes out as it was authored: filed in its own tile's zone,
 * a deck's in the staging square, which the flush sends inside a SET_ACTIVE_WORLD
 * naming the deck's view (deck_zone_flush_one); and each end of a shot is its own
 * absolute tile on its own plane, whichever side of the gunwale it is on. The
 * recordings have no other form: RSProx index 3443, 3449, 3774, 4128 and 4263,
 * 38,063 graphics on decks all in a deck's view on its plane 1, a cannonball from
 * (3858,6452,1) at (2722,3236,0), a crate from the sea at (15300,4933,1). The
 * client places a deck's tile where the hull has carried it, every cycle.
 *
 * A sound still goes through zone_root_point.
 */

/** Is this absolute tile one of a live vessel's deck? */
static bool
zone_tile_on_deck(
    struct ToriRSServer* srv,
    int x,
    int z)
{
    return ToriRSServer_VesselAtTile(srv, x, z) != NULL;
}

/* The plane a shot's destination is stated on. With an end on a deck, its own.
 * Ashore, the source's: `projanim_map` ignores its target's plane, as the
 * reference does. */
static int
zone_shot_dst_level(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int dst_x,
    int dst_z,
    int dst_level)
{
    return zone_tile_on_deck(srv, x, z) || zone_tile_on_deck(srv, dst_x, dst_z) ? dst_level : level;
}

/* A sound's tile on a deck, as the root tile the hull has it over. */
static void
zone_root_point(
    struct ToriRSServer* srv,
    int* x,
    int* z,
    int* level)
{
    ToriRSServer_RootTile(srv, x, z, level);
}

static void
zone_projanim(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int dst_x,
    int dst_z,
    int dst_level,
    int target,
    int source,
    int spotanim,
    int src_height,
    int dst_height,
    int start_delay,
    int end_delay,
    int peak,
    int arc,
    int heights_raw)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    dst_level = zone_shot_dst_level(srv, x, z, level, dst_x, dst_z, dst_level);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;

    /*
     * `start_delay` and `end_delay` are both absolute cycle offsets from the
     * spawn — the client holds the projectile while `cycle < t1` and drops it
     * once `cycle > t2`. A shot with `end <= start` is expired before it is ever
     * allowed to move, so it draws nothing: no error, no packet problem, just an
     * invisible projectile. It is an easy call to get wrong, because the script
     * argument reads as a duration and the common case (`delay 0`) makes the two
     * spellings identical.
     */
    if( end_delay <= start_delay )
    {
        fprintf(stderr,
                "torirsserver: projanim spotanim %d has end %d <= start %d — the last two "
                "arguments are absolute cycles, not a delay and a duration; this shot "
                "would never draw\n",
                spotanim, end_delay, start_delay);
    }

    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_PROJANIM;
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.id = spotanim;
    /*
     * The destination travels as an offset from the source because that is what
     * the classic wire carries — one signed byte each. A shot from further than
     * 127 tiles away cannot be described, and nothing can produce one: the source
     * is the caster and the target is something it can see. Between a deck and
     * the sea it is far more, on revisions that state the tile instead.
     */
    event.dx_offset = dst_x - x;
    event.dz_offset = dst_z - z;
    event.dst_x = dst_x;
    event.dst_z = dst_z;
    event.dst_level = dst_level;
    event.target = target;
    event.source = source;
    event.src_height = src_height;
    event.dst_height = dst_height;
    event.heights_raw = heights_raw;
    event.start_delay = start_delay;
    event.end_delay = end_delay;
    event.peak = peak;
    event.arc = arc;
    queue_event(srv, zone, &event);
    ToriRSServer_TicklogProjectile(srv, ToriRSServer_CoordPack(level, x, z),
                                   ToriRSServer_CoordPack(dst_level, dst_x, dst_z), target,
                                   spotanim, start_delay, end_delay, source);
}

void
ToriRSServer_ZoneProjanim(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int dst_x,
    int dst_z,
    int dst_level,
    int target,
    int source,
    int spotanim,
    int src_height,
    int dst_height,
    int start_delay,
    int end_delay,
    int peak,
    int arc)
{
    zone_projanim(srv, x, z, level, dst_x, dst_z, dst_level, target, source, spotanim, src_height, dst_height,
                  start_delay, end_delay, peak, arc, 0);
}

void
ToriRSServer_ZoneProjanimRaw(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int dst_x,
    int dst_z,
    int dst_level,
    int target,
    int source,
    int spotanim,
    int src_height,
    int dst_height,
    int start_delay,
    int end_delay,
    int peak,
    int arc)
{
    zone_projanim(srv, x, z, level, dst_x, dst_z, dst_level, target, source, spotanim, src_height, dst_height,
                  start_delay, end_delay, peak, arc, 1);
}

void
ToriRSServer_ZoneScriptedProj(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int dst_x,
    int dst_z,
    int dst_level,
    int target,
    int source,
    int spotanim,
    int src_height,
    int dst_height,
    int start_delay,
    int end_delay,
    int curve_h,
    int curve_a,
    int curve_t)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    dst_level = zone_shot_dst_level(srv, x, z, level, dst_x, dst_z, dst_level);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ;
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.id = spotanim;
    event.dst_x = dst_x;
    event.dst_z = dst_z;
    event.dst_level = dst_level;
    event.target = target;
    event.source = source;
    event.src_height = src_height;
    event.dst_height = dst_height;
    event.start_delay = start_delay;
    event.end_delay = end_delay;
    event.curve_h = curve_h;
    event.curve_a = curve_a;
    event.curve_t = curve_t;
    event.slot = srv->scriptedproj_slot;
    srv->scriptedproj_slot = (srv->scriptedproj_slot + 1) & 0xffff;
    queue_event(srv, zone, &event);
    ToriRSServer_TicklogProjectile(srv, ToriRSServer_CoordPack(level, x, z),
                                   ToriRSServer_CoordPack(dst_level, dst_x, dst_z), target,
                                   spotanim, start_delay, end_delay, source);
}

void
ToriRSServer_ZoneSoundArea(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int sound,
    int loops,
    int delay,
    int range,
    int drop_off)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    zone_root_point(srv, &x, &z, &level);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;
    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_SOUNDAREA;
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.id = sound;
    event.shape = loops;
    /* The packet's delay, range and drop-off are single bytes. */
    event.start_delay = delay < 0 ? 0 : (delay > 255 ? 255 : delay);
    event.count = range < 0 ? 0 : (range > 255 ? 255 : range);
    event.old_count = drop_off < 0 ? 0 : (drop_off > 255 ? 255 : drop_off);
    queue_event(srv, zone, &event);
}

/* One MAP_ANIM zone event; `receiver_pid` -1 for everyone, else the one
 * player it is for (spotanim_map_specific). */
static void
zone_mapanim(
    struct ToriRSServer* srv,
    int receiver_pid,
    int x,
    int z,
    int level,
    int spotanim,
    int height,
    int delay)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_MAPANIM;
    event.receiver_pid = receiver_pid;
    event.pos = zone_pos(x, z);
    event.id = spotanim;
    event.src_height = height;
    event.start_delay = delay;
    if( getenv("TORIRS_ANIM_DEBUG") )
        fprintf(
            stderr,
            "srv: spotanim_map tick=%d id=%d x=%d z=%d level=%d delay=%d receiver=%d\n",
            srv->tick,
            spotanim,
            x,
            z,
            level,
            delay,
            receiver_pid);
    queue_event(srv, zone, &event);
    if( receiver_pid < 0 )
        ToriRSServer_TicklogMapSpotanim(srv, ToriRSServer_CoordPack(level, x, z), spotanim, height,
                                        delay);
    else
        ToriRSServer_TicklogMapSpotanimSpecific(srv, ToriRSServer_CoordPack(level, x, z),
                                                spotanim, height, delay, receiver_pid);
}

void
ToriRSServer_ZoneMapanim(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int spotanim,
    int height,
    int delay)
{
    zone_mapanim(srv, -1, x, z, level, spotanim, height, delay);
}

void
ToriRSServer_ZoneMapanimSpecific(
    struct ToriRSServer* srv,
    const struct ToriRSServerPlayer* receiver,
    int x,
    int z,
    int level,
    int spotanim,
    int height,
    int delay)
{
    assert(receiver);
    zone_mapanim(srv, receiver->pid, x, z, level, spotanim, height, delay);
}

void
ToriRSServer_ZoneLocMerge(
    struct ToriRSServer* srv,
    int x,
    int z,
    int level,
    int shape,
    int angle,
    int loc_id,
    int start_cycle,
    int end_cycle,
    int player_pid,
    int east,
    int south,
    int west,
    int north)
{
    struct ToriRSServerZone* zone;
    struct ToriRSServerZoneEvent event;

    assert(srv);
    zone = zone_at(srv, x, z, level);
    if( !zone )
        return;

    memset(&event, 0, sizeof(event));
    event.kind = TORIRSSERVER_ZONE_EV_LOC_MERGE;
    event.receiver_pid = -1;
    event.pos = zone_pos(x, z);
    event.shape = shape;
    event.angle = angle;
    event.id = loc_id;
    event.start_cycle = start_cycle;
    event.end_cycle = end_cycle;
    event.player_pid = player_pid;
    event.east = east;
    event.south = south;
    event.west = west;
    event.north = north;
    queue_event(srv, zone, &event);
}

void
ToriRSServer_ZoneLocsForeach(
    struct ToriRSServer* srv,
    void (*fn)(struct ToriRSServerZoneLoc* loc, void* user),
    void* user)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);

    if( !map )
        return;
    for( int i = 0; i < map->capacity; i++ )
    {
        struct ToriRSServerZone* zone = map->slots[i];

        if( !zone )
            continue;
        for( int j = 0; j < zone->loc_count; j++ )
            fn(&zone->locs[j], user);
    }
}

void
ToriRSServer_ZoneLocsClearRect(
    struct ToriRSServer* srv,
    int x,
    int z,
    int width,
    int height)
{
    struct ToriRSServerZoneMap* map = map_of(srv, 0);
    int min_zone_x;
    int min_zone_z;
    int max_zone_x;
    int max_zone_z;

    if( !map || width <= 0 || height <= 0 )
        return;
    min_zone_x = x >> 3;
    min_zone_z = z >> 3;
    max_zone_x = (x + width - 1) >> 3;
    max_zone_z = (z + height - 1) >> 3;

    for( int i = 0; i < map->capacity; i++ )
    {
        struct ToriRSServerZone* zone = map->slots[i];

        if( !zone || zone->x < min_zone_x || zone->x > max_zone_x ||
            zone->z < min_zone_z || zone->z > max_zone_z )
            continue;
        zone->loc_count = 0;
        /* A release can happen in phase 5, before phase 10 has encoded the
         * events. Do not let a fresh tenant receive its predecessor's final
         * LOC_DEL/LOC_ANIM burst. Other event kinds are left alone because
         * their ground-object/entity storage has a different owner. */
        for( int j = 0; j < zone->event_count; )
        {
            int kind = zone->events[j].kind;

            if( kind == TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE || kind == TORIRSSERVER_ZONE_EV_LOC_DEL ||
                kind == TORIRSSERVER_ZONE_EV_LOC_ANIM || kind == TORIRSSERVER_ZONE_EV_LOC_MERGE )
            {
                memmove(&zone->events[j], &zone->events[j + 1],
                        (size_t)(zone->event_count - j - 1) * sizeof(*zone->events));
                zone->event_count--;
                continue;
            }
            j++;
        }
        zone->shared_len = 0;
        zone->shared_tick = -1;
    }
}

/* ------------------------------------------------------------------ */
/* Membership                                                          */
/* ------------------------------------------------------------------ */

static void
list_add(
    int** list,
    int* count,
    int* capacity,
    int value)
{
    *list = grow(*list, capacity, *count + 1, sizeof(**list));
    if( *count >= *capacity )
        return;
    (*list)[(*count)++] = value;
}

static void
list_del(
    int* list,
    int* count,
    int value)
{
    for( int i = 0; i < *count; i++ )
    {
        if( list[i] != value )
            continue;
        list[i] = list[--(*count)];
        return;
    }
}

/*
 * File `slot` under the zone containing (x, z, level), taking it out of
 * whichever zone `*filed` says it was in.
 *
 * `*filed` is the entity's own memory of where it is, held as **the packed zone
 * index plus one** so that 0 means "nowhere". That is not a style choice: an
 * npc slot and a ground slot are both born from a `memset`, and zone (0, 0, 0)
 * is a perfectly real index — with a plain -1 sentinel every entity in the
 * world would start out believing it stood in the south-west corner of the map,
 * and the first sync would try to unfile it from there.
 *
 * `x`/`z`/`level` are ignored when `present` is 0, which is how a despawn is
 * spelled: leave the old zone and file nowhere.
 */
static void
refile(
    struct ToriRSServer* srv,
    int* filed,
    int slot,
    int present,
    int x,
    int z,
    int level,
    enum ToriRSServerZoneKind kind)
{
    int want = present ? ToriRSServer_ZoneIndex(x, z, level) + 1 : 0;
    struct ToriRSServerZone* zone;

    if( *filed == want )
        return;
    if( *filed > 0 )
    {
        zone = zone_by_index(srv, *filed - 1);
        if( zone )
        {
            if( kind == TORIRSSERVER_ZONE_KIND_NPC )
                list_del(zone->npcs, &zone->npc_count, slot);
            else if( kind == TORIRSSERVER_ZONE_KIND_OBJ )
                list_del(zone->objs, &zone->obj_count, slot);
            else
                list_del(zone->players, &zone->player_count, slot);
        }
    }
    *filed = want;
    if( want == 0 )
        return;
    zone = zone_at(srv, x, z, level);
    if( !zone )
    {
        *filed = 0;
        return;
    }
    if( kind == TORIRSSERVER_ZONE_KIND_NPC )
        list_add(&zone->npcs, &zone->npc_count, &zone->npc_capacity, slot);
    else if( kind == TORIRSSERVER_ZONE_KIND_OBJ )
        list_add(&zone->objs, &zone->obj_count, &zone->obj_capacity, slot);
    else
        list_add(&zone->players, &zone->player_count, &zone->player_capacity, slot);
}

void
ToriRSServer_ZoneNpcRefile(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerNpc* npc = &srv->npcs[slot];

    refile(srv, &npc->zone_filed, slot, npc->active, npc->x, npc->z, npc->level,
           TORIRSSERVER_ZONE_KIND_NPC);
}

void
ToriRSServer_ZoneObjRefile(
    struct ToriRSServer* srv,
    int slot)
{
    struct ToriRSServerGroundObj* obj = &srv->ground[slot];

    refile(srv, &obj->zone_index, slot, obj->active, obj->x, obj->z, obj->level,
           TORIRSSERVER_ZONE_KIND_OBJ);
}

/*
 * A player's own memory of which zone it is filed under.
 *
 * `player->zone_filed`, NOT `player->zone_index`. The two look interchangeable
 * and are opposites: `zone_index` is the *window* latch, deliberately reset to
 * -1 by `ToriRSServer_ZonePlayerReset` on every scene rebuild so the active window
 * is recomputed. Filing off a field that is cleared behind your back would take
 * the player out of the map's membership lists on every rebuild and never put
 * them back, so nobody would be able to see anybody after walking 88 tiles.
 */
void
ToriRSServer_ZonePlayerRefile(
    struct ToriRSServer* srv,
    int pid)
{
    struct ToriRSServerPlayer* other = &srv->players[pid];

    refile(srv, &other->zone_filed, pid, other->active && other->world != NULL, other->x,
           other->z, other->level, TORIRSSERVER_ZONE_KIND_PLAYER);
}

void
ToriRSServer_ZoneSyncPlayers(struct ToriRSServer* srv)
{
    for( int pid = 0; pid < srv->player_count; pid++ )
        ToriRSServer_ZonePlayerRefile(srv, pid);
}

void
ToriRSServer_ZoneSyncNpcs(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < srv->npc_slot_max; slot++ )
        ToriRSServer_ZoneNpcRefile(srv, slot);
}

void
ToriRSServer_ZoneSyncObjs(struct ToriRSServer* srv)
{
    for( int slot = 0; slot < TORIRSSERVER_GROUND_MAX; slot++ )
        ToriRSServer_ZoneObjRefile(srv, slot);
}

/* ------------------------------------------------------------------ */
/* Obj events                                                          */
/* ------------------------------------------------------------------ */

static void
obj_event(
    struct ToriRSServer* srv,
    int slot,
    int kind,
    int old_count,
    int new_count)
{
    struct ToriRSServerGroundObj* obj = &srv->ground[slot];
    struct ToriRSServerZone* zone = zone_at(srv, obj->x, obj->z, obj->level);
    struct ToriRSServerZoneEvent event;

    if( !zone )
        return;
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.receiver_pid = obj->receiver_pid;
    event.pos = zone_pos(obj->x, obj->z);
    event.id = obj->obj_id;
    event.count = new_count;
    event.old_count = old_count;
    /* Only a *drop* expires; a map-square spawn stays until it is taken, which
     * is what `despawn_tick < 0` means. Clamped at zero because a tick that has
     * already passed is not a negative lifetime. */
    if( obj->despawn_tick >= 0 )
        event.despawn_ticks = obj->despawn_tick > srv->tick ? obj->despawn_tick - srv->tick : 0;
    queue_event(srv, zone, &event);
}

void
ToriRSServer_ZoneObjAdded(
    struct ToriRSServer* srv,
    int slot)
{
    obj_event(srv, slot, TORIRSSERVER_ZONE_EV_OBJ_ADD, 0, srv->ground[slot].count);
}

void
ToriRSServer_ZoneObjRemoved(
    struct ToriRSServer* srv,
    int slot)
{
    obj_event(srv, slot, TORIRSSERVER_ZONE_EV_OBJ_DEL, 0, 0);
}

void
ToriRSServer_ZoneObjCounted(
    struct ToriRSServer* srv,
    int slot,
    int old_count,
    int new_count)
{
    obj_event(srv, slot, TORIRSSERVER_ZONE_EV_OBJ_COUNT, old_count, new_count);
}

/* ------------------------------------------------------------------ */
/* The per-player flush                                                */
/* ------------------------------------------------------------------ */

/*
 * The 7x7x4 window of zones this client is kept current on, clipped to the
 * build area — `BuildArea.rebuildZones` in the reference.
 *
 * Recomputed only when the player changes zone, which is what the reference
 * does and what keeps a stationary player's client-out phase down to a set
 * membership test per zone.
 *
 * ALL FOUR PLANES, not just the player's. The window used to be built with
 * `player->level`, which meant a loc change one storey up was not merely
 * mis-addressed — the zone holding it was not in the set at all, so nothing
 * ever considered flushing it. The client's scene holds every plane of the
 * loaded region (that is how an upstairs is drawn), so the server has to be
 * willing to talk about every plane of it.
 *
 * What that cost: content could only mutate a loc on a plane by standing the
 * player on it. The Inferno's prison walls did exactly that — teleport to
 * plane 1, spawn, teleport back — and the player saw themselves jump.
 *
 * The set is four times larger and the per-tick work is not: the flush skips a
 * zone with no events in one test, and empty planes are the common case.
 */
/* ------------------------------------------------------------------ */
/* The player's zone map                                               */
/* ------------------------------------------------------------------ */

/*
 * A client's zone map is a subscription, and it holds no entities.
 *
 * See `struct ToriRSServerPlayerZoneMap` for why there are two maps at all. The
 * division of labour here:
 *
 *   the list  is maintained. It changes only when the player crosses a zone
 *             boundary, and then only at its edges — 7 columns of zones leave,
 *             7 enter, 42 are untouched — so keeping it exact is a set
 *             difference and costs nothing.
 *   the entities are not. What is standing inside those zones changes every
 *             tick, so the packet builders walk the list against the world map
 *             at the moment they need to know.
 *
 * Materialising the entities too, and pushing membership changes from the world
 * map into each subscriber, was built and reverted. It is faster in principle
 * and fails silently in practice: a push that never arrives leaves a client
 * missing an npc standing in front of it, with nothing anywhere to say so. The
 * walk is a few hundred hash probes per tick at TORIRSSERVER_PLAYER_MAX clients and
 * cannot be stale, because it asks the authority every time.
 */

/** This client's entry for `index`, or NULL if it does not hold that zone. */
struct ToriRSServerPlayerZone*
ToriRSServer_PlayerzonemapFind(
    struct ToriRSServerPlayer* player,
    int index)
{
    for( int i = 0; i < player->zonemap.count; i++ )
    {
        if( player->zonemap.zones[i].index == index )
            return &player->zonemap.zones[i];
    }
    return NULL;
}

/** Is `index` in the 7x7 window centred on (centre_x, centre_z), clipped to
 *  this player's own build area? The one place the window's shape is written
 *  down. */
static int
window_holds(
    const struct ToriRSServerPlayer* player,
    int centre_x,
    int centre_z,
    int index)
{
    int zone_x = index & 0x7ff;
    int zone_z = (index >> 11) & 0x7ff;

    if( zone_x < centre_x - TORIRSSERVER_ZONE_VIEW_RADIUS ||
        zone_x > centre_x + TORIRSSERVER_ZONE_VIEW_RADIUS )
        return 0;
    if( zone_z < centre_z - TORIRSSERVER_ZONE_VIEW_RADIUS ||
        zone_z > centre_z + TORIRSSERVER_ZONE_VIEW_RADIUS )
        return 0;
    /* Clipped to the build area — the scene THIS client holds, centred on the
     * player's own window origin — which is what a tile box is not and why
     * NPC_INFO used to name npcs outside the region the client has a scene
     * for. */
    if( zone_x < player->zone_x - TORIRSSERVER_ZONE_BUILD_RADIUS ||
        zone_x > player->zone_x + TORIRSSERVER_ZONE_BUILD_RADIUS )
        return 0;
    if( zone_z < player->zone_z - TORIRSSERVER_ZONE_BUILD_RADIUS ||
        zone_z > player->zone_z + TORIRSSERVER_ZONE_BUILD_RADIUS )
        return 0;
    return 1;
}

void
ToriRSServer_PlayerzonemapClear(struct ToriRSServerPlayer* player)
{
    player->zonemap.count = 0;
    player->zone_index = -1;
}

/*
 * Move the window to wherever the player is now, touching only what changed.
 *
 * Phase 8. Does nothing at all when the player has not changed zone and the
 * build area has not moved under them, which is the common case — a player
 * walking within one zone costs three compares.
 *
 * A zone that leaves takes its `loaded` flag with it because the flag lives on
 * the entry. Re-entering therefore re-states the zone in full, which is what
 * the flush already does for anything it does not hold.
 */
void
ToriRSServer_PlayerzonemapMove(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    int here;
    int centre_x;
    int centre_z;
    int wanted[TORIRSSERVER_ZONE_ACTIVE_MAX];
    int wanted_count = 0;
    struct ToriRSServerPlayerZone kept[TORIRSSERVER_ZONE_ACTIVE_MAX];
    int kept_count = 0;

    if( !srv )
        return;
    /* A rider's zones are the water's, not the pool's: the subscription
     * window is centred where their scene is anchored (under the hull), or
     * the clip against zone_x below would leave them subscribed to nothing.
     * For everyone else the anchor IS their feet. */
    {
        int anchor_x = 0;
        int anchor_z = 0;

        ToriRSServer_PlayerSceneAnchor(srv, player, &anchor_x, &anchor_z);
        here = ToriRSServer_ZoneIndex(anchor_x, anchor_z, player->level);
        centre_x = anchor_x >> 3;
        centre_z = anchor_z >> 3;
    }
    if( player->zone_index == here && player->zonemap.count > 0 &&
        player->zonemap.built_zone_x == player->zone_x &&
        player->zonemap.built_zone_z == player->zone_z )
        return;
    for( int x = centre_x - TORIRSSERVER_ZONE_VIEW_RADIUS; x <= centre_x + TORIRSSERVER_ZONE_VIEW_RADIUS;
         x++ )
    {
        for( int z = centre_z - TORIRSSERVER_ZONE_VIEW_RADIUS;
             z <= centre_z + TORIRSSERVER_ZONE_VIEW_RADIUS; z++ )
        {
            for( int level = 0; level < TORIRSSERVER_ZONE_LEVELS; level++ )
            {
                int index = ToriRSServer_ZoneIndex(x << 3, z << 3, level);

                if( !window_holds(player, centre_x, centre_z, index) )
                    continue;
                if( wanted_count < TORIRSSERVER_ZONE_ACTIVE_MAX )
                    wanted[wanted_count++] = index;
            }
        }
    }

    /*
     * Rebuild the table in the new window's order, carrying `loaded` across for
     * the zones that survive.
     *
     * Written as a rebuild-into-`kept` rather than an in-place compaction
     * because the two have to happen together: a survivor keeps its flag, a
     * departure loses it, and an arrival starts without one. Doing it in place
     * means deleting by swapping the tail down, which reorders the table under
     * the loop that is reading it — the class of bug that produced the parallel
     * `loaded[]` array's disagreements in the first place.
     */
    for( int i = 0; i < wanted_count; i++ )
    {
        struct ToriRSServerPlayerZone* held = ToriRSServer_PlayerzonemapFind(player, wanted[i]);

        kept[kept_count].index = wanted[i];
        kept[kept_count].loaded = held ? held->loaded : 0;
        kept_count++;
    }
    memcpy(player->zonemap.zones, kept, sizeof(kept[0]) * (size_t)kept_count);
    player->zonemap.count = kept_count;
    player->zone_index = here;
    player->zonemap.built_zone_x = player->zone_x;
    player->zonemap.built_zone_z = player->zone_z;
}

/* The gap to a npc's FOOTPRINT, per axis. See torirs_server_zone.h — the header
 * carries why view range must not be measured off the origin corner. */
void
ToriRSServer_NpcViewDeltas(
    const struct ToriRSServerNpc* npc,
    const struct ToriRSServerPlayer* player,
    int* out_dx,
    int* out_dz)
{
    int size = npc->size > 0 ? npc->size : 1;
    int dx = 0;
    int dz = 0;
    /*
     * OBSERVED against OBSERVED, never one frame against the other
     * (docs/archive/2026-08/sailing_coverage.csv SAIL-50).
     *
     * This used to read raw x/z on both sides, and an npc standing on a vessel
     * deck stands in the map-instance pool — hundreds of squares off the real
     * map. A deckhand two tiles from a shore player therefore measured as a
     * hundred-tile gap, so it never entered the shore player's NPC_INFO set and
     * the boat sailed past with a visibly empty deck. Measuring both through
     * `obs_*` puts them in the one frame they share, and it fixes the mirror
     * case in the same line: a player ON the deck measuring a dockside npc.
     *
     * Off a deck `obs_*` IS x/z, so every caller in a vessel-free world gets
     * the identical answer to before — including the classic (pre-v5) encoder,
     * which shares this helper and knows nothing about vessels.
     *
     * The footprint extent is still taken along the ROOT axes. Exact at
     * headings 0 and 180, and off by at most `size - 1` tiles at 90 — a large
     * npc on a beam-on deck enters view up to three tiles early or late. Left
     * alone deliberately: the honest fix is to project both footprint corners,
     * and a range test that is a few tiles generous is not what makes a deck
     * look empty.
     */
    int npc_x = npc->obs_x;
    int npc_z = npc->obs_z;
    int player_x = player->obs_x;
    int player_z = player->obs_z;

    if( npc_x > player_x )
        dx = npc_x - player_x;
    else if( player_x > npc_x + size - 1 )
        dx = player_x - (npc_x + size - 1);
    if( npc_z > player_z )
        dz = npc_z - player_z;
    else if( player_z > npc_z + size - 1 )
        dz = player_z - (npc_z + size - 1);

    *out_dx = dx;
    *out_dz = dz;
}

/*
 * Who is standing in this client's zones, right now.
 *
 * Walked at the moment a packet needs it rather than kept up to date, which is
 * what makes it impossible for the answer to be stale.
 *
 * The plane and the view radius are applied HERE, per entity — not per zone and
 * not by the caller. Per zone is not enough: a zone straddling the edge of the
 * radius contributes everything in it, up to 7 tiles past the range, and `out`
 * is bounded, so a dense fringe can fill it with entities that will be
 * discarded and crowd out ones that are actually beside the player. That is
 * unreachable while a world holds 63 npcs and ordinary at 23,139.
 */
static int
area_entities(
    struct ToriRSServerPlayer* player,
    int radius,
    int want_players,
    int* out,
    int max)
{
    struct ToriRSServer* srv = player->world;
    int count = 0;
    /*
     * The zone box below rejects whole zones on the ORIGIN tile, which is the
     * only coordinate a zone files an npc under — so it has to allow for a
     * footprint reaching back into range from an origin outside it, or the
     * per-entity test never gets asked about the npc that needed it. Players
     * are 1x1 and pay nothing.
     */
    int zone_pad = want_players ? 0 : TORIRSSERVER_NPC_SIZE_MAX - 1;

    if( !srv )
        return 0;
    for( int i = 0; i < player->zonemap.count && count < max; i++ )
    {
        int index = player->zonemap.zones[i].index;
        int zone_x = (index & 0x7ff) << 3;
        int zone_z = ((index >> 11) & 0x7ff) << 3;
        /* A zone describes its own plane rather than borrowing the player's.
         * The subscription spans all four — a loc change one storey up still
         * has to be addressable — and the entity streams span one. */
        int zone_level = (index >> 22) & 3;
        struct ToriRSServerZone* zone;

        /* Subscriptions follow the root-world observation anchor. Deck feet
         * are in the instance pool and would reject every ocean zone here. */
        if( zone_level != player->obs_level )
            continue;
        /* The zone box first, as a cheap reject for the 40-odd zones that
         * cannot contain anything in range. */
        if( zone_x > player->obs_x + radius + zone_pad ||
            zone_x + TORIRSSERVER_ZONE_TILES - 1 < player->obs_x - radius - zone_pad )
            continue;
        if( zone_z > player->obs_z + radius + zone_pad ||
            zone_z + TORIRSSERVER_ZONE_TILES - 1 < player->obs_z - radius - zone_pad )
            continue;
        zone = zone_by_index(srv, index);
        if( !zone )
            continue;
        if( want_players )
        {
            for( int n = 0; n < zone->player_count && count < max; n++ )
            {
                struct ToriRSServerPlayer* other = &srv->players[zone->players[n]];

                if( other->obs_x < player->obs_x - radius || other->obs_x > player->obs_x + radius )
                    continue;
                if( other->obs_z < player->obs_z - radius || other->obs_z > player->obs_z + radius )
                    continue;
                out[count++] = zone->players[n];
            }
        }
        else
        {
            for( int n = 0; n < zone->npc_count && count < max; n++ )
            {
                struct ToriRSServerNpc* npc = &srv->npcs[zone->npcs[n]];
                int dx;
                int dz;

                /* To the footprint, not to the origin corner — see
                 * ToriRSServer_NpcViewDeltas. */
                ToriRSServer_NpcViewDeltas(npc, player, &dx, &dz);
                if( dx > radius || dz > radius )
                    continue;
                out[count++] = zone->npcs[n];
            }
        }
    }
    return count;
}

int
ToriRSServer_PlayerzonemapNpcs(
    struct ToriRSServerPlayer* player,
    int radius,
    int* out,
    int max)
{
    return area_entities(player, radius, 0, out, max);
}

int
ToriRSServer_PlayerzonemapPlayers(
    struct ToriRSServerPlayer* player,
    int radius,
    int* out,
    int max)
{
    return area_entities(player, radius, 1, out, max);
}

/* ------------------------------------------------------------------ */
/* Cross-frame candidates (docs/archive/2026-08/sailing_coverage.csv SAIL-50)          */
/* ------------------------------------------------------------------ */


int
ToriRSServer_VesselDeckNpcs(
    struct ToriRSServer* srv,
    const struct ToriRSServerVessel* vessel,
    int* out,
    int max)
{
    int base_x = 0;
    int base_z = 0;
    int count = 0;

    assert(srv);
    assert(vessel);
    assert(out);
    if( !vessel->in_use || !ToriRSServer_MapInstanceBase(vessel->instance, &base_x, &base_z) )
        return 0;
    for( int level = 0; level < 4 && count < max; level++ )
        for( int zx = base_x >> 3; zx <= (base_x + vessel->size_x_tiles - 1) >> 3 && count < max; zx++ )
            for( int zz = base_z >> 3; zz <= (base_z + vessel->size_z_tiles - 1) >> 3 && count < max; zz++ )
            {
                struct ToriRSServerZone* zone = zone_find(srv, zx << 3, zz << 3, level);

                if( !zone )
                    continue;
                for( int n = 0; n < zone->npc_count && count < max; n++ )
                    if( srv->npcs[zone->npcs[n]].active )
                        out[count++] = zone->npcs[n];
            }
    return count;
}


/**
 * The zone's whole current state, for a client that has just been handed a
 * FULL_FOLLOWS.
 *
 * This is the *whole* state, including anything that changed this tick: the
 * loc records are written at the moment of the mutation and obj membership is
 * reconciled in phase 8, so by the time this runs the state already accounts
 * for every event still sitting in the buffer. Which is exactly why the caller
 * skips that buffer for a zone it has just sent state for — see there.
 */
static void
write_state(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerZone* zone,
    int origin_tile_x,
    int origin_tile_z)
{
    struct ToriRSServer* srv = player->world;

    for( int i = 0; i < zone->obj_count; i++ )
    {
        struct ToriRSServerGroundObj* obj = &srv->ground[zone->objs[i]];
        struct ToriRSServerZoneEvent event;

        if( !obj->active || !ToriRSServer_WorldGroundVisibleTo(srv, zone->objs[i], player->pid) )
            continue;
        memset(&event, 0, sizeof(event));
        event.kind = TORIRSSERVER_ZONE_EV_OBJ_ADD;
        event.receiver_pid = obj->receiver_pid;
        event.pos = zone_pos(obj->x, obj->z);
        event.id = obj->obj_id;
        event.count = obj->count;
        /* Rev-239 ground-object prots have no top-level opcode: they must be
         * carried as an ordinal-prefixed PARTIAL_ENCLOSED record even during
         * the initial zone-state replay.  Sending the classic standalone form
         * resolves OBJ_ADD to -1 and silently loses persistent floor loot. */
        if( ToriRSServer_ZoneSubStandalone(srv->wire, event.kind) )
            ToriRSServer_SendZoneSub(player, &event);
        else
        {
            uint8_t one[256];
            int written = ToriRSServer_EncodeZoneSub(srv->wire, one, (int)sizeof(one), &event);
            if( written > 0 )
            {
                if( origin_tile_x == INT_MIN )
                    ToriRSServer_SendZoneEnclosed(player, obj->x >> 3, obj->z >> 3,
                                                obj->level, one, written);
                else
                    ToriRSServer_SendZoneEnclosedAt(player, obj->x >> 3, obj->z >> 3,
                                                  obj->level, one, written,
                                                  origin_tile_x, origin_tile_z);
            }
        }
    }
    for( int i = 0; i < zone->loc_count; i++ )
    {
        struct ToriRSServerZoneLoc* loc = &zone->locs[i];
        struct ToriRSServerZoneEvent event;

        memset(&event, 0, sizeof(event));
        event.receiver_pid = -1;
        event.pos = zone_pos(loc->x, loc->z);
        event.shape = loc->shape;
        event.angle = loc->angle;
        ToriRSServer_LocOpsDefault(&event.ops);
        if( loc->loc_id < 0 )
        {
            event.kind = TORIRSSERVER_ZONE_EV_LOC_DEL;
        }
        else
        {
            event.kind = TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE;
            event.id = loc->loc_id;
            /* The whole reason the record carries a menu: this is the only path
             * a client that arrived after the change is built from. */
            event.ops = loc->ops;
        }
        ToriRSServer_SendZoneSub(player, &event);
    }
}

/*
 * Does this everyone-event name an npc, and so have to be encoded per client?
 *
 * A projectile that homes on an npc carries that npc's index, and an npc's index
 * is PRIVATE to each observer (ToriRSServerPlayerSlotMap): the world slot the event
 * holds means a different npc — or none — on every stream it reaches. So the
 * event is seen by everyone but cannot be *written* once for everyone, and it
 * has to leave the shared blob even though its receiver is -1.
 *
 * Player targets are the other half of the same field (`-pid - 1`) and stay in
 * the shared blob: player ids are absolute, the same number on every stream.
 */
static int
zone_event_names_npc(const struct ToriRSServerZoneEvent* event)
{
    return (event->kind == TORIRSSERVER_ZONE_EV_PROJANIM ||
            event->kind == TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ) &&
           (event->target > 0 || event->source > 0);
}

/*
 * The projectile's target index as ONE client names it.
 *
 * `target` is the wire's encoding of "whom": `slot + 1` for an npc, `-pid - 1`
 * for a player, 0 for nobody. Only the npc half is per-client. An npc this
 * client is not tracking becomes 0 rather than a guess: with no target the
 * client flies the arc to the destination tile the packet already carries —
 * which is where the target stood at the cast — whereas a stale index homes the
 * shot onto whichever npc happens to answer to that name.
 */
static int
projanim_target_for_client(
    const struct ToriRSServerPlayer* player,
    int target)
{
    int client_slot;

    if( target <= 0 )
        return target;
    client_slot = ToriRSServer_SlotMapClient(player, target - 1);
    if( client_slot < 0 )
        return 0;
    return client_slot + 1;
}

/** Encode the zone's everyone-events once, for however many clients are in it. */
static void
build_shared(
    struct ToriRSServer* srv,
    struct ToriRSServerZone* zone)
{
    if( zone->shared_tick == srv->tick )
        return;
    zone->shared_len = 0;
    zone->shared_tick = srv->tick;
    for( int i = 0; i < zone->event_count; i++ )
    {
        int written;

        if( zone->events[i].receiver_pid >= 0 )
            continue;
        /* Written per client below instead — see zone_event_names_npc. */
        if( zone_event_names_npc(&zone->events[i]) )
            continue;
        /* Revision 239's MAP_PROJANIM_V2 is 24 payload bytes plus its enclosed
         * ordinal. The classic record fitted in 16, which made a fresh zone's
         * first projectile overflow and disappear; a reused buffer could mask
         * the defect after some unrelated events had already grown it. 241's
         * SCRIPTEDPROJ_ADD is 37 + 1. */
        zone->shared = grow(zone->shared, &zone->shared_capacity, zone->shared_len + 48,
                            sizeof(*zone->shared));
        if( zone->shared_len + 48 > zone->shared_capacity )
            return;
        written = ToriRSServer_EncodeZoneSub(srv->wire, zone->shared + zone->shared_len,
                                          zone->shared_capacity - zone->shared_len,
                                          &zone->events[i]);
        zone->shared_len += written;
    }
}

/* One event of a deck's zone, for this player alone, inside the deck's sandwich. */
static void
deck_zone_send_event(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int level,
    int base_x,
    int base_z,
    const struct ToriRSServerZoneEvent* event)
{
    struct ToriRSServer* srv = player->world;
    struct ToriRSServerZoneEvent local;
    uint8_t one[256];
    int written;

    if( zone_event_names_npc(event) )
    {
        local = *event;
        local.target = projanim_target_for_client(player, event->target);
        local.source = projanim_target_for_client(player, event->source);
        event = &local;
    }
    if( ToriRSServer_ZoneSubStandalone(srv->wire, event->kind) )
    {
        ToriRSServer_SendZoneHeaderAt(player, zone_x, zone_z, level, 0, base_x, base_z);
        ToriRSServer_SendZoneSub(player, event);
        return;
    }
    written = ToriRSServer_EncodeZoneSub(srv->wire, one, (int)sizeof(one), event);
    if( written > 0 )
        ToriRSServer_SendZoneEnclosedAt(player, zone_x, zone_z, level, one, written, base_x, base_z);
}

/* What a deck's zone does this tick that its state does not hold: the shots and
 * graphics, for a client that sees the deck for the first time (the root's
 * zone_send_transients). */
static bool
zone_event_is_transient(const struct ToriRSServerZoneEvent* event)
{
    return event->kind == TORIRSSERVER_ZONE_EV_PROJANIM || event->kind == TORIRSSERVER_ZONE_EV_MAPANIM ||
           event->kind == TORIRSSERVER_ZONE_EV_SOUNDAREA ||
           event->kind == TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ;
}

/* Every published vessel view owns a zone subscription, independently of the
 * observer's feet. A shore player must receive its facilities and later loc,
 * loot, animation and projectile changes just as a passenger does. */
static void
deck_zone_flush_one(struct ToriRSServerPlayer* player, struct ToriRSServerVessel* deck)
{
    struct ToriRSServer* srv = player->world;
    int base_x = 0;
    int base_z = 0;
    int zones_x = 0;
    int zones_z = 0;
    int fresh = player->deck_zone_serials[deck->view_id] != deck->serial;
    int sandwich_open = 0;

    player->deck_zone_serials[deck->view_id] = deck->serial;
    if( !ToriRSServer_MapInstanceBase(deck->instance, &base_x, &base_z) )
        return;
    ToriRSServer_VesselDeckZones(deck, &zones_x, &zones_z);
    if( fresh && srv->verbose )
    {
        int loc_total = 0;

        for( int level = 0; level < 4; level++ )
            for( int zx = 0; zx < zones_x; zx++ )
                for( int zz = 0; zz < zones_z; zz++ )
                {
                    struct ToriRSServerZone* z =
                        zone_find(srv, base_x + zx * 8, base_z + zz * 8, level);

                    if( z )
                        loc_total += z->loc_count;
                }
        fprintf(stderr,
                "torirsserver: deck flush fresh=%d view=%d base=%d,%d zones=%dx%d locs=%d\n",
                fresh, deck->view_id, base_x, base_z, zones_x, zones_z, loc_total);
    }

    for( int level = 0; level < 4; level++ )
        for( int zx = 0; zx < zones_x; zx++ )
            for( int zz = 0; zz < zones_z; zz++ )
            {
                int zone_x = base_x / 8 + zx;
                int zone_z = base_z / 8 + zz;
                /* zone_find's contract is TILE coordinates (it shifts
                 * internally, same as zone_at) — the root flush's own lookup
                 * spells it `zx << 3`. Passing the zone number probed the
                 * zone that CONTAINS tile (zone_x, zone_z), i.e. somewhere in
                 * map square 100,1, and the whole boarding resync read empty
                 * zones there while the deck's real records sat unqueried. */
                struct ToriRSServerZone* zone =
                    zone_find(srv, zone_x << 3, zone_z << 3, level);

                if( fresh )
                {
                    /* The rider's own plane always gets its FULL (it may need
                     * to UNDO client-held objs); other planes only when the
                     * zone actually holds something — the root loop's rule. */
                    if( !zone && level != ToriRSServer_VesselDeckPlane(deck) )
                        continue;
                    if( !sandwich_open )
                    {
                        ToriRSServer_SendSetActiveWorldId(player, deck->view_id, ToriRSServer_VesselDeckPlane(deck));
                        sandwich_open = 1;
                    }
                    /* View-relative: inside the sandwich the client resolves
                     * the header against the deck view's world, whose base is
                     * the instance base — the root-relative spelling wraps
                     * its one-byte fields and files the state at garbage. */
                    ToriRSServer_SendZoneHeaderAt(player, zone_x, zone_z, level, 1, base_x,
                                                base_z);
                    if( zone )
                    {
                        write_state(player, zone, base_x, base_z);
                        for( int e = 0; e < zone->event_count; e++ )
                            if( zone_event_is_transient(&zone->events[e]) &&
                                (zone->events[e].receiver_pid < 0 ||
                                    zone->events[e].receiver_pid == player->pid) )
                                deck_zone_send_event(
                                    player, zone_x, zone_z, level, base_x, base_z, &zone->events[e]);
                    }
                    continue;
                }

                if( !zone || zone->event_count == 0 )
                    continue;

                build_shared(srv, zone);
                if( zone->shared_len > 0 )
                {
                    if( !sandwich_open )
                    {
                        ToriRSServer_SendSetActiveWorldId(player, deck->view_id, ToriRSServer_VesselDeckPlane(deck));
                        sandwich_open = 1;
                    }
                    ToriRSServer_SendZoneEnclosedAt(player, zone_x, zone_z, level,
                                                  zone->shared, zone->shared_len, base_x,
                                                  base_z);
                }

                for( int e = 0; e < zone->event_count; e++ )
                {
                    const struct ToriRSServerZoneEvent* event = &zone->events[e];

                    if( event->receiver_pid >= 0 )
                    {
                        if( event->receiver_pid != player->pid )
                            continue;
                    }
                    else if( !zone_event_names_npc(event) )
                        continue; /* Already in the shared blob. */
                    if( !sandwich_open )
                    {
                        ToriRSServer_SendSetActiveWorldId(player, deck->view_id, ToriRSServer_VesselDeckPlane(deck));
                        sandwich_open = 1;
                    }
                    deck_zone_send_event(player, zone_x, zone_z, level, base_x, base_z, event);
                }
            }

    if( sandwich_open )
        ToriRSServer_SendSetActiveWorld(player);
}

static void
deck_zone_flush(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;
    /* One bit per view id, 1..TORIRSSERVER_WEV_VIEW_MAX. */
    uint64_t live_views = 0;
    _Static_assert(TORIRSSERVER_WEV_VIEW_MAX < 64, "live_views holds one bit per view id");
    for( int i = 0; i < player->wev_tracked_count; ++i )
    {
        int view = player->wev_view_ids[i];
        struct ToriRSServerVessel* deck = ToriRSServer_VesselByView(srv, view);
        if( !deck || deck->serial != player->wev_serials[i] ) continue;
        live_views |= 1ull << view;
        deck_zone_flush_one(player, deck);
    }
    for( int view = 1; view <= TORIRSSERVER_WEV_VIEW_MAX; ++view )
        if( !(live_views & (1ull << view)) ) player->deck_zone_serials[view] = 0;
}

/*
 * TORIRSSERVER_ZONE_TRACE=1 -- one line per zone event as it goes to one
 * client, spelled the way THAT client will read it: the zone header relative to
 * the scene it holds (`zone_base`'s arithmetic), the plane, and the tile the
 * event lands on in that scene. A header outside 0..103, or a plane the client
 * is not drawing, is an event the official client files nowhere -- and this
 * server's own client resolves the same packet through the same arithmetic, so
 * only this line can show it. TORIRSSERVER_ZONE_TRACE=mapanim (or projanim, loc,
 * obj) narrows it to one family.
 */
static const char*
zone_event_kind_name(int kind)
{
    switch( kind )
    {
    case TORIRSSERVER_ZONE_EV_LOC_ADD_CHANGE: return "loc_add";
    case TORIRSSERVER_ZONE_EV_LOC_DEL: return "loc_del";
    case TORIRSSERVER_ZONE_EV_OBJ_ADD: return "obj_add";
    case TORIRSSERVER_ZONE_EV_OBJ_DEL: return "obj_del";
    case TORIRSSERVER_ZONE_EV_OBJ_COUNT: return "obj_count";
    case TORIRSSERVER_ZONE_EV_LOC_ANIM: return "loc_anim";
    case TORIRSSERVER_ZONE_EV_LOC_MERGE: return "loc_merge";
    case TORIRSSERVER_ZONE_EV_PROJANIM: return "projanim";
    case TORIRSSERVER_ZONE_EV_SCRIPTEDPROJ: return "scriptedproj";
    case TORIRSSERVER_ZONE_EV_MAPANIM: return "mapanim";
    case TORIRSSERVER_ZONE_EV_SOUNDAREA: return "soundarea";
    default: return "?";
    }
}

static void
zone_trace_event(
    const struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    int zone_level,
    const struct ToriRSServerZoneEvent* event,
    const char* how)
{
    static int trace = -1;
    static char filter[16];
    const char* name = zone_event_kind_name(event->kind);
    int base_x;
    int base_z;
    int tile_x;
    int tile_z;

    if( trace < 0 )
    {
        const char* value = getenv("TORIRSSERVER_ZONE_TRACE");

        trace = (value && *value && *value != '0') ? 1 : 0;
        if( trace && strcmp(value, "1") != 0 )
            snprintf(filter, sizeof(filter), "%s", value);
    }
    if( !trace )
        return;
    if( filter[0] && strncmp(name, filter, strlen(filter)) != 0 )
        return;

    base_x = zone_x * TORIRSSERVER_ZONE_TILES - ToriRSServer_SceneOrigin(player->zone_x);
    base_z = zone_z * TORIRSSERVER_ZONE_TILES - ToriRSServer_SceneOrigin(player->zone_z);
    tile_x = zone_x * TORIRSSERVER_ZONE_TILES + ((event->pos >> 4) & 7);
    tile_z = zone_z * TORIRSSERVER_ZONE_TILES + (event->pos & 7);
    fprintf(stderr,
            "zone_trace: tick=%d pid=%d %s %-9s id=%d abs=%d,%d,%d header=%d,%d scene_tile=%d,%d%s "
            "player_level=%d h=%d delay=%d\n",
            player->world ? player->world->tick : -1, player->pid, how, name, event->id, tile_x,
            tile_z, zone_level, base_x, base_z, base_x + ((event->pos >> 4) & 7),
            base_z + (event->pos & 7),
            (base_x < 0 || base_z < 0 || base_x > 96 || base_z > 96) ? " OUTSIDE-SCENE" : "",
            player->level, event->src_height, event->start_delay);
}

/*
 * This tick's TRANSIENT events in `zone` -- a projectile in flight, a spotanim
 * on a tile -- sent to one client on its own, the way the loaded path below
 * sends a per-client event. For the tick a zone LOADS for a client: the FULL
 * and its state (`write_state`) carry the zone's locs and objs, which is why
 * that tick's loc and obj events are skipped (they would arrive twice), but no
 * state carries a projectile or a map spotanim, so skipping them lost them.
 *
 * Measured (ToB HM Sotetseg, seed q36, TORIRSSERVER_ZONE_TRACE=1): three
 * runners lifted out of the shadow realm on t345 had the arena's zones load on
 * t346; the grey ricochet fired at one of them on t346 was sent to the two
 * raiders who had been in the arena all along and to nobody else, the runner
 * never saw it, prayed Magic, took 49 and a prayer block. The waiter walking
 * back from the far end lost the death of its own ball the same way (t344).
 */
/*
 * A one-player MAP_ANIM as its own top-level packet, where the revision has
 * one: MAP_ANIM_SPECIFIC names a build-area tile with no zone header, which is
 * what Jagex sends for `spotanim_map_specific` (RSProx map_anim_specific, the
 * Path of Apmeken's sight warnings). Returns 1 when sent; 0 leaves the event
 * to the zone path, which already addresses it to this player alone. Root
 * world only: a deck view's sandwich keeps the zone form.
 */
static int
zone_send_specific(
    struct ToriRSServerPlayer* player,
    int zone_x,
    int zone_z,
    const struct ToriRSServerZoneEvent* event)
{
    assert(player);
    assert(event);
    if( event->kind != TORIRSSERVER_ZONE_EV_MAPANIM || event->receiver_pid < 0 )
        return 0;
    if( !ToriRSServer_MapAnimSpecificSupported(player->world->wire) )
        return 0;
    ToriRSServer_SendMapAnimSpecific(player, zone_x, zone_z, event);
    return 1;
}

static void
zone_send_transients(
    struct ToriRSServerPlayer* player,
    struct ToriRSServerZone* zone,
    int zone_x,
    int zone_z,
    int zone_level)
{
    struct ToriRSServer* srv = player->world;

    assert(player);
    assert(zone);
    if( zone->event_count == 0 )
        return;
    for( int e = 0; e < zone->event_count; e++ )
    {
        const struct ToriRSServerZoneEvent* event = &zone->events[e];
        struct ToriRSServerZoneEvent local;

        if( !zone_event_is_transient(event) )
            continue;
        if( event->receiver_pid >= 0 && event->receiver_pid != player->pid )
            continue;
        if( zone_event_names_npc(event) )
        {
            local = *event;
            local.target = projanim_target_for_client(player, event->target);
            local.source = projanim_target_for_client(player, event->source);
            event = &local;
        }
        zone_trace_event(player, zone_x, zone_z, zone_level, event, "load");
        if( zone_send_specific(player, zone_x, zone_z, event) )
            continue;
        if( ToriRSServer_ZoneSubStandalone(srv->wire, event->kind) )
        {
            ToriRSServer_SendZoneHeader(player, zone_x, zone_z, zone_level, 0);
            ToriRSServer_SendZoneSub(player, event);
            continue;
        }
        {
            uint8_t one[256];
            int written = ToriRSServer_EncodeZoneSub(srv->wire, one, (int)sizeof(one), event);

            if( written > 0 )
                ToriRSServer_SendZoneEnclosed(player, zone_x, zone_z, zone_level, one, written);
        }
    }
}

void
ToriRSServer_ZoneUpdatePlayer(struct ToriRSServerPlayer* player)
{
    struct ToriRSServer* srv = player->world;

    /*
     * The window first, in case anything moved the player since phase 8 — a
     * mid-tick teleport, an instance built underneath them. Idempotent when it
     * has not.
     *
     * "Drop what fell out of the window" used to be a block of its own here,
     * reconciling a `loaded[]` array against a `zones[]` array by hand. It is
     * gone: `loaded` is a field on the zone entry now, so a zone leaving the
     * window takes its flag with it and there is nothing left to keep in step.
     * The client keeps drawing those zones — they are still inside its 104x104
     * scene — it simply stops being told about them, and is caught up in full
     * if it comes back.
     */
    ToriRSServer_PlayerzonemapMove(player);

    for( int i = 0; i < player->zonemap.count; i++ )
    {
        struct ToriRSServerPlayerZone* entry = &player->zonemap.zones[i];
        int index = entry->index;
        struct ToriRSServerZone* zone = zone_by_index(srv, index);
        int zone_x = index & 0x7ff;
        int zone_z = (index >> 11) & 0x7ff;
        /* Bits 22-23 of the key (ToriRSServer_ZoneIndex). Recovering it is what
         * lets a zone describe its own plane instead of borrowing the
         * player's. */
        int zone_level = (index >> 22) & 3;
        int loaded = entry->loaded;

        if( !loaded )
        {
            /*
             * FULL_FOLLOWS resets the client's memory of the zone, so the state
             * that follows it is exact rather than added on top of whatever was
             * there. Sent even for a zone with nothing in it: the client may be
             * holding objs there from before a rebuild, and "nothing to say" is
             * not the same as "nothing to undo".
             *
             * Then *skip this tick's events for this client*. The state written
             * above is already current — it includes whatever those events
             * describe — so sending both is how a ground obj arrives twice and
             * the client draws two stacks on one tile. It did, and the first
             * attempt at guarding it compared each entity's change tick against
             * the current one, which is subtly not the same test: events queued
             * before any tick ran (the world's own spawns, placed at tick 0 with
             * no player to flush them to) are still in the buffer on tick 1, and
             * their stamps no longer match.
             *
             * The one thing this gives up is a *receiver-scoped* event landing
             * on the same tick a client loads the zone. Nothing produces one
             * yet; when something does — the reference's per-killer loot — the
             * state written above has to learn about receivers too, and this is
             * the line that changes with it.
             */
            /*
             * The unconditional FULL is for the plane the player is ON, and
             * only that one.
             *
             * FULL_FOLLOWS resets the client's memory of a zone, and sending it
             * for an empty zone is deliberate *there*: the client may be
             * holding objs from before a rebuild, and "nothing to say" is not
             * "nothing to undo". That reasoning is about the plane the player
             * just arrived on. It does not extend to the other three, and
             * extending it was a mistake with teeth — the window is 7x7x4, so
             * a client entering an instance got 196 of these instead of 49,
             * 147 of them resetting planes it had nothing on. The arena
             * rendered blank.
             *
             * A zone that exists on another plane still gets its FULL and its
             * state; one that does not is simply marked loaded, and any later
             * event in it flushes through the normal path below.
             */
            if( zone || zone_level == player->level )
            {
                ToriRSServer_SendZoneHeader(player, zone_x, zone_z, zone_level, 1);
                if( zone )
                {
                    write_state(player, zone, INT_MIN, INT_MIN);
                    /* ...but not this tick's projectiles and map spotanims,
                     * which no state carries (zone_send_transients). */
                    zone_send_transients(player, zone, zone_x, zone_z, zone_level);
                }
            }
            entry->loaded = 1;
            continue;
        }

        if( !zone || zone->event_count == 0 )
            continue;

        build_shared(srv, zone);
        if( zone->shared_len > 0 )
        {
            ToriRSServer_SendZoneEnclosed(player, zone_x, zone_z, zone_level, zone->shared,
                                       zone->shared_len);
            for( int e = 0; e < zone->event_count; e++ )
                if( zone->events[e].receiver_pid < 0 && !zone_event_names_npc(&zone->events[e]) )
                    zone_trace_event(player, zone_x, zone_z, zone_level, &zone->events[e],
                                     "shared");
        }

        /*
         * Whatever is addressed to one client goes out on its own -- as a
         * top-level packet where the revision has one, and otherwise as a
         * PARTIAL_ENCLOSED carrying a single event.
         *
         * Revision 239 has no top-level prot for the obj family or for
         * MAP_PROJANIM_V2 at all; they exist only inside the enclosed blob.
         * Sending them the 230 way resolves to opcode -1 and drops them, and
         * the events this loop carries are precisely the ones scoped to one
         * player -- loot only its killer may see. Nothing logs it and the
         * shared events in the same zone keep arriving, so the symptom is one
         * player's ground items missing rather than anything looking broken.
         *
         * A one-event blob is not a workaround: RSProt's own encoder says
         * player-specific zone prots "cannot be grouped together and must be
         * sent separately, as they also are in OldSchool RuneScape".
         */
        for( int e = 0; e < zone->event_count; e++ )
        {
            const struct ToriRSServerZoneEvent* event = &zone->events[e];
            struct ToriRSServerZoneEvent local;

            if( event->receiver_pid >= 0 )
            {
                if( event->receiver_pid != player->pid )
                    continue;
            }
            else if( zone_event_names_npc(event) )
            {
                /* Everyone sees it; only the npc it names is spelled
                 * differently on each stream. */
                local = *event;
                local.target = projanim_target_for_client(player, event->target);
                local.source = projanim_target_for_client(player, event->source);
                event = &local;
            }
            else
            {
                continue; /* already in the shared blob */
            }

            zone_trace_event(player, zone_x, zone_z, zone_level, event, "single");
            if( zone_send_specific(player, zone_x, zone_z, event) )
                continue;
            if( ToriRSServer_ZoneSubStandalone(srv->wire, event->kind) )
            {
                ToriRSServer_SendZoneHeader(player, zone_x, zone_z, zone_level, 0);
                ToriRSServer_SendZoneSub(player, event);
                continue;
            }
            {
                uint8_t one[256];
                int written = ToriRSServer_EncodeZoneSub(srv->wire, one, (int)sizeof(one), event);

                if( written > 0 )
                    ToriRSServer_SendZoneEnclosed(player, zone_x, zone_z, zone_level, one, written);
            }
        }
    }

    deck_zone_flush(player);
}

void
ToriRSServer_ZonePlayerReset(struct ToriRSServerPlayer* player)
{
    /* Through ToriRSServer_PlayerzonemapClear so the subscription, the loaded set and the
     * `zone_index` latch are dropped together — a reset that cleared the zones
     * and left the latch would rebuild nothing. */
    ToriRSServer_PlayerzonemapClear(player);
    /* The deck flush's boarding latch too: the client's zone memory just
     * reset, so an aboard player needs their deck's FULL resync again. */
    memset(player->deck_zone_serials, 0, sizeof(player->deck_zone_serials));
}
