#include "mem/torirs_mem.h"
#include "torirs_server_debug_halt.h"

#include "torirs_server_zone.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum
{
    HALT_EMPTY = 0,
    HALT_TOMBSTONE = -1,
};

static void
refresh_any(struct ToriRSServerDebugHalt* halt)
{
    halt->any = halt->live > 0 || halt->world_holds > 0 || halt->instance_count > 0;
}

void
ToriRSServer_DebugHaltInit(
    struct ToriRSServerDebugHalt* halt,
    ToriRSServerDebugInstanceOf instance_of)
{
    assert(halt);
    memset(halt, 0, sizeof(*halt));
    halt->instance_of = instance_of;
}

void
ToriRSServer_DebugHaltFree(struct ToriRSServerDebugHalt* halt)
{
    if( !halt )
        return;
    ToriMem_Free(ToriMem_ServerNet(), halt->zones);
    memset(halt, 0, sizeof(*halt));
}

static uint32_t
hash_key(int32_t key)
{
    uint32_t h = (uint32_t)key * 2654435761u;

    return h ^ (h >> 16);
}

/** The slot holding `key`, or -1. */
static int
find_slot(
    const struct ToriRSServerDebugHalt* halt,
    int32_t key)
{
    uint32_t mask;
    uint32_t i;
    int probes;

    if( !halt->capacity )
        return -1;
    mask = (uint32_t)halt->capacity - 1;
    i = hash_key(key) & mask;
    for( probes = 0; probes < halt->capacity; probes++ )
    {
        int32_t at = halt->zones[i].key;

        if( at == key )
            return (int)i;
        if( at == HALT_EMPTY )
            return -1;
        i = (i + 1) & mask;
    }
    return -1;
}

static void rehash(struct ToriRSServerDebugHalt* halt, int32_t capacity);

/** The slot for `key`, inserting it with zero holds when absent. */
static int
claim_slot(
    struct ToriRSServerDebugHalt* halt,
    int32_t key)
{
    uint32_t mask;
    uint32_t i;
    int existing = find_slot(halt, key);
    int tombstone = -1;

    if( existing >= 0 )
        return existing;
    if( (halt->used + 1) * 2 > halt->capacity )
        rehash(halt, halt->capacity ? halt->capacity * 2 : 64);

    mask = (uint32_t)halt->capacity - 1;
    i = hash_key(key) & mask;
    for( ;; )
    {
        int32_t at = halt->zones[i].key;

        if( at == HALT_TOMBSTONE && tombstone < 0 )
            tombstone = (int)i;
        if( at == HALT_EMPTY )
            break;
        i = (i + 1) & mask;
    }
    if( tombstone >= 0 )
        i = (uint32_t)tombstone;
    else
        halt->used++;
    halt->zones[i].key = key;
    halt->zones[i].holds = 0;
    halt->zones[i].since_tick = 0;
    return (int)i;
}

static void
rehash(
    struct ToriRSServerDebugHalt* halt,
    int32_t capacity)
{
    struct ToriRSServerDebugHaltZone* old = halt->zones;
    int32_t old_capacity = halt->capacity;
    int32_t i;

    halt->zones = (struct ToriRSServerDebugHaltZone*)ToriMem_Calloc(
        ToriMem_ServerNet(), (size_t)capacity, sizeof(*halt->zones));
    assert(halt->zones);
    halt->capacity = capacity;
    halt->used = 0;
    for( i = 0; i < old_capacity; i++ )
    {
        int slot;

        if( old[i].key <= 0 || old[i].holds <= 0 )
            continue;
        slot = claim_slot(halt, old[i].key);
        halt->zones[slot] = old[i];
    }
    ToriMem_Free(ToriMem_ServerNet(), old);
}

int
ToriRSServer_DebugHaltHoldZone(
    struct ToriRSServerDebugHalt* halt,
    int zone_index,
    int32_t tick)
{
    int slot;

    assert(halt);
    assert(zone_index >= 0);
    slot = claim_slot(halt, zone_index + 1);
    if( halt->zones[slot].holds++ == 0 )
    {
        halt->zones[slot].since_tick = tick;
        halt->live++;
    }
    refresh_any(halt);
    return halt->zones[slot].holds;
}

int
ToriRSServer_DebugHaltReleaseZone(
    struct ToriRSServerDebugHalt* halt,
    int zone_index)
{
    int slot;
    int holds;

    assert(halt);
    assert(zone_index >= 0);
    slot = find_slot(halt, zone_index + 1);
    assert(slot >= 0);
    assert(halt->zones[slot].holds > 0);
    holds = --halt->zones[slot].holds;
    if( holds == 0 )
    {
        halt->zones[slot].key = HALT_TOMBSTONE;
        halt->live--;
    }
    refresh_any(halt);
    return holds;
}

int
ToriRSServer_DebugHaltZoneHolds(
    const struct ToriRSServerDebugHalt* halt,
    int zone_index)
{
    int slot;

    assert(halt);
    slot = find_slot(halt, zone_index + 1);
    return slot >= 0 ? halt->zones[slot].holds : 0;
}

int32_t
ToriRSServer_DebugHaltZoneSince(
    const struct ToriRSServerDebugHalt* halt,
    int zone_index)
{
    int slot;

    assert(halt);
    slot = find_slot(halt, zone_index + 1);
    return slot >= 0 ? halt->zones[slot].since_tick : -1;
}

void
ToriRSServer_DebugHaltHoldWorld(struct ToriRSServerDebugHalt* halt)
{
    assert(halt);
    halt->world_holds++;
    refresh_any(halt);
}

void
ToriRSServer_DebugHaltReleaseWorld(struct ToriRSServerDebugHalt* halt)
{
    assert(halt);
    assert(halt->world_holds > 0);
    halt->world_holds--;
    refresh_any(halt);
}

int
ToriRSServer_DebugHaltHoldInstance(
    struct ToriRSServerDebugHalt* halt,
    int handle)
{
    int i;

    assert(halt);
    assert(handle > 0);
    assert(halt->instance_of);
    for( i = 0; i < halt->instance_count; i++ )
    {
        if( halt->instances[i].handle == handle )
        {
            halt->instances[i].holds++;
            return 1;
        }
    }
    if( halt->instance_count >= TORIRSSERVER_DEBUG_HALT_INSTANCES_MAX )
        return 0;
    halt->instances[halt->instance_count].handle = handle;
    halt->instances[halt->instance_count].holds = 1;
    halt->instance_count++;
    refresh_any(halt);
    return 1;
}

void
ToriRSServer_DebugHaltReleaseInstance(
    struct ToriRSServerDebugHalt* halt,
    int handle)
{
    int i;

    assert(halt);
    for( i = 0; i < halt->instance_count; i++ )
    {
        if( halt->instances[i].handle != handle )
            continue;
        if( --halt->instances[i].holds == 0 )
            halt->instances[i] = halt->instances[--halt->instance_count];
        refresh_any(halt);
        return;
    }
    assert(!"released an instance nobody holds");
}

int
ToriRSServer_DebugHaltIs(
    const struct ToriRSServerDebugHalt* halt,
    int x,
    int z,
    int level)
{
    int i;

    assert(halt);
    if( !halt->any )
        return 0;
    if( halt->world_holds > 0 )
        return 1;
    if( halt->live > 0 && find_slot(halt, ToriRSServer_ZoneIndex(x, z, level) + 1) >= 0 )
        return 1;
    if( halt->instance_count > 0 )
    {
        int handle = halt->instance_of(x, z);

        if( handle > 0 )
        {
            for( i = 0; i < halt->instance_count; i++ )
            {
                if( halt->instances[i].handle == handle )
                    return 1;
            }
        }
    }
    return 0;
}

static struct ToriRSServerDebugHalt* g_active_halt;

struct ToriRSServerDebugHalt*
ToriRSServer_DebugHaltActive(void)
{
    return g_active_halt;
}

void
ToriRSServer_DebugHaltSetActive(struct ToriRSServerDebugHalt* halt)
{
    g_active_halt = halt;
}

int
ToriRSServer_DebugHaltRefusesStep(
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int level)
{
    const struct ToriRSServerDebugHalt* halt = g_active_halt;

    if( !halt || !halt->any || halt->driving )
        return 0;
    return ToriRSServer_DebugHaltIs(halt, to_x, to_z, level) &&
           !ToriRSServer_DebugHaltIs(halt, from_x, from_z, level);
}
