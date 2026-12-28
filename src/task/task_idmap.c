#include "task/task_idmap.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

/* Open addressing, a step of one; a slot is empty when its value is NULL. */

static int
home_of(
    struct CoopIdMap const* map,
    uint64_t id)
{
    uint64_t hash = id * 0x9E3779B97F4A7C15ull;

    hash ^= hash >> 32;
    return (int)(hash & (uint64_t)(map->capacity - 1));
}

static int
slot_of(
    struct CoopIdMap const* map,
    uint64_t id)
{
    int at = home_of(map, id);

    while( map->slots[at].value && map->slots[at].id != id )
        at = (at + 1) & (map->capacity - 1);
    return at;
}

void*
CoopIdMap_Get(
    struct CoopIdMap const* map,
    uint64_t id)
{
    assert(map);
    if( map->count == 0 )
        return NULL;
    return map->slots[slot_of(map, id)].value;
}

static void
grow(struct CoopIdMap* map)
{
    struct CoopIdMap old = *map;

    map->capacity = old.capacity ? old.capacity * 2 : 16;
    map->slots = ToriMem_Calloc(ToriMem_Assets(), (size_t)map->capacity, sizeof(*map->slots));
    assert(map->slots);
    for( int i = 0; i < old.capacity; i++ )
        if( old.slots[i].value )
            map->slots[slot_of(map, old.slots[i].id)] = old.slots[i];
    ToriMem_Free(ToriMem_Assets(), old.slots);
}

void
CoopIdMap_Put(
    struct CoopIdMap* map,
    uint64_t id,
    void* value)
{
    int at;

    assert(map);
    assert(value);
    /* At most three quarters full. */
    if( (map->count + 1) * 4 > map->capacity * 3 )
        grow(map);
    at = slot_of(map, id);
    assert(!map->slots[at].value);
    map->slots[at].id = id;
    map->slots[at].value = value;
    map->count++;
}

void
CoopIdMap_Remove(
    struct CoopIdMap* map,
    uint64_t id)
{
    int hole;
    int at;

    assert(map);
    assert(map->count > 0);
    hole = slot_of(map, id);
    assert(map->slots[hole].value);
    /* Close the hole: whoever was pushed past it by a collision moves back. */
    for( at = (hole + 1) & (map->capacity - 1); map->slots[at].value; at = (at + 1) & (map->capacity - 1) )
    {
        int const home = home_of(map, map->slots[at].id);

        if( ((at - home) & (map->capacity - 1)) < ((at - hole) & (map->capacity - 1)) )
            continue;
        map->slots[hole] = map->slots[at];
        hole = at;
    }
    memset(&map->slots[hole], 0, sizeof(map->slots[hole]));
    map->count--;
}

void*
CoopIdMap_Each(
    struct CoopIdMap const* map,
    int* at)
{
    assert(map);
    assert(at);
    while( *at < map->capacity )
    {
        void* const value = map->slots[(*at)++].value;

        if( value )
            return value;
    }
    return NULL;
}

void
CoopIdMap_Clear(struct CoopIdMap* map)
{
    assert(map);
    ToriMem_Free(ToriMem_Assets(), map->slots);
    memset(map, 0, sizeof(*map));
}
