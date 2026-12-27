#ifndef COOP_IDMAP_H
#define COOP_IDMAP_H

/*
 * IDMAP: a number to a pointer. What the runtime looks a task, a job or a key
 * up in, so that no lookup walks a list. Zeroed storage is an empty map.
 *
 * Uses: mem.
 */

#include <stdint.h>

struct CoopIdMapSlot
{
    uint64_t id;
    void* value;
};

struct CoopIdMap
{
    struct CoopIdMapSlot* slots;
    int count;
    /* A power of two, or 0. */
    int capacity;
};

/* NULL: not there. */
void*
CoopIdMap_Get(
    struct CoopIdMap const* map,
    uint64_t id);

/* `id` is not there yet. */
void
CoopIdMap_Put(
    struct CoopIdMap* map,
    uint64_t id,
    void* value);

/* `id` is there. */
void
CoopIdMap_Remove(
    struct CoopIdMap* map,
    uint64_t id);

/* Every value once, in no order that means anything: start with `*at` 0, NULL
 * ends it. The map must not change meanwhile. */
void*
CoopIdMap_Each(
    struct CoopIdMap const* map,
    int* at);

/* The table only: what the values point at is the caller's. */
void
CoopIdMap_Clear(struct CoopIdMap* map);

#endif
