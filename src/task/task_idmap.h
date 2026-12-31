#ifndef TASK_IDMAP_H
#define TASK_IDMAP_H

/*
 * IDMAP: a number to a pointer. What the runtime looks a task, a job or a key
 * up in, so that no lookup walks a list. Zeroed storage is an empty map.
 *
 * Uses: mem.
 */

#include <stdint.h>

struct TaskIdMapSlot
{
    uint64_t id;
    void* value;
};

struct TaskIdMap
{
    struct TaskIdMapSlot* slots;
    int count;
    /* A power of two, or 0. */
    int capacity;
};

/* NULL: not there. */
void*
TaskIdMap_Get(
    struct TaskIdMap const* map,
    uint64_t id);

/* `id` is not there yet. */
void
TaskIdMap_Put(
    struct TaskIdMap* map,
    uint64_t id,
    void* value);

/* `id` is there. */
void
TaskIdMap_Remove(
    struct TaskIdMap* map,
    uint64_t id);

/* Every value once, in no order that means anything: start with `*at` 0, NULL
 * ends it. The map must not change meanwhile. */
void*
TaskIdMap_Each(
    struct TaskIdMap const* map,
    int* at);

/* The table only: what the values point at is the caller's. */
void
TaskIdMap_Clear(struct TaskIdMap* map);

#endif
