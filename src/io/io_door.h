#ifndef TORIRS_IO_DOOR_H
#define TORIRS_IO_DOOR_H

/*
 * THE DOOR to the platform's executor: what a task asks for that is not a sealed
 * task's or the store's. Files, scripts, records made here, groups brought to this
 * machine, a map square's key; and, behind the store, the one task that reads.
 *
 * An ASK (struct ToriRS_IOAsk) is storage of the task that asks: the request, its
 * answer, and a trigger that fires when it is answered. A task fills it with a
 * ToriRS_IO_Queue* call, waits on it (TASK_AWAIT_READ, asyncio.h) like on anything
 * else, takes the answer out of `item`, clears it, and drops it when it is freed.
 *
 * What was asked for in one pass of a queue goes to the executor together
 * (`active`); what it has not answered then stays listed here until it has. The
 * executor knows neither tasks nor triggers: it writes the item, and the door looks
 * at `pending` after each of its turns (ToriRS_IO_Sent, ToriRS_IO_Settle).
 */

#include "io/io_item.h"
#include "mem/torirs_mem.h"
#include "task/task_trigger.h"

#include <assert.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

/* The opening size of a pass's list; it grows. */
#define TORIRS_IO_MAX_ITEMS 32

struct ToriRS_IODoor;

struct ToriRS_IOAsk
{
    struct ToriRS_IOItem item;
    /* Primed from the ask to the answer. */
    struct ToriRS_Trigger landed;
    /* Among those the executor still has; `door` NULL: it is not one of them. */
    struct ToriRS_IODoor* door;
    struct ToriRS_IOAsk* prev;
    struct ToriRS_IOAsk* next;
};

struct ToriRS_IODoor
{
    /* Asked for since the last hand-over, in order; read by the executor. */
    struct ToriRS_IOItem** active;
    int active_count;
    int active_capacity;
    /* With the executor, oldest first. */
    struct ToriRS_IOAsk* first;
    struct ToriRS_IOAsk* last;
    /* Who answers. */
    struct ToriRS_TriggerOwner owner;
};

static inline struct ToriRS_IODoor*
ToriRS_IODoor_New(void)
{
    struct ToriRS_IODoor* const door = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*door));

    assert(door);
    ToriRS_TriggerOwner_Init(&door->owner, TORIRS_OWNER_EXTERNAL, "the io executor");
    return door;
}

/* After the tasks that asked, and the executor. */
static inline void
ToriRS_IODoor_Free(struct ToriRS_IODoor* door)
{
    if( !door )
        return;
    assert(!door->first);
    ToriMem_Free(ToriMem_Process(), door->active);
    ToriMem_Free(ToriMem_Process(), door);
}

/* The ask that `item` is the request of. */
static inline struct ToriRS_IOAsk*
ToriRS_IO_AskOf(struct ToriRS_IOItem const* item)
{
    assert(item);
    return (struct ToriRS_IOAsk*)((char*)item - offsetof(struct ToriRS_IOAsk, item));
}

static inline struct ToriRS_IOAsk*
ToriRS_IO_AskOfTrigger(struct ToriRS_Trigger* landed)
{
    assert(landed);
    return (struct ToriRS_IOAsk*)((char*)landed - offsetof(struct ToriRS_IOAsk, landed));
}

/* Off the list of those the executor has. */
static inline void
io_ask_unlist(struct ToriRS_IOAsk* ask)
{
    struct ToriRS_IODoor* const door = ask->door;

    if( !door )
        return;
    if( ask->prev )
        ask->prev->next = ask->next;
    else
        door->first = ask->next;
    if( ask->next )
        ask->next->prev = ask->prev;
    else
        door->last = ask->prev;
    ask->door = NULL;
    ask->prev = NULL;
    ask->next = NULL;
}

static inline void
io_ask_list(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask)
{
    assert(!ask->door);
    ask->door = door;
    ask->prev = door->last;
    if( door->last )
        door->last->next = ask;
    else
        door->first = ask;
    door->last = ask;
}

/* The executor has had its turn: whoever waits for what it answered is ready. */
static inline void
ToriRS_IO_Settle(struct ToriRS_IODoor* door)
{
    struct ToriRS_IOAsk* ask;
    struct ToriRS_IOAsk* next;

    assert(door);
    for( ask = door->first; ask; ask = next )
    {
        next = ask->next;
        if( ask->item.pending )
            continue;
        io_ask_unlist(ask);
        ToriRS_Trigger_Fire(&ask->landed);
    }
}

/* The executor has taken this pass's list. */
static inline void
ToriRS_IO_Sent(struct ToriRS_IODoor* door)
{
    assert(door);
    for( int i = 0; i < door->active_count; i++ )
        io_ask_list(door, ToriRS_IO_AskOf(door->active[i]));
    door->active_count = 0;
    ToriRS_IO_Settle(door);
}

/* The end of `ask`, whose task is being freed; `completed`: it ran to its end, and
 * must have taken its answer. One still out is of a queue freed whole. An executor's
 * typed object (an archive, a reference table) has no deallocator this header can
 * name, and is let go. */
static inline void
ToriRS_IO_Drop(
    struct ToriRS_IOAsk* ask,
    int completed)
{
    assert(ask);
    if( completed )
        assert(ask->item.kind == TORIRS_IOK_NONE);
    io_ask_unlist(ask);
    ToriRS_Trigger_Retire(&ask->landed);
    if( ask->item.kind == TORIRS_IOK_CACHE || ask->item.kind == TORIRS_IOK_REFERENCE_TABLE )
        ask->item.data = NULL;
    ToriRS_IO_ClearItem(&ask->item);
}

/* ---- what may be asked for ------------------------------------------------- */

/* An ask to fill must be free: over an answer not cleared the payload would leak,
 * and over a read still out two answers would land in one place. */
static inline struct ToriRS_IOItem*
io_ask_to_fill(struct ToriRS_IOAsk* ask)
{
    assert(ask);
    assert(ask->item.kind == TORIRS_IOK_NONE);
    assert(!ask->door);
    memset(&ask->item, 0, sizeof(ask->item));
    return &ask->item;
}

/* The list grows rather than refusing: a refusal would be a bound on how much may
 * be in flight, and no number is right for every scene. */
static inline void
io_door_put(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask)
{
    if( door->active_count == door->active_capacity )
    {
        door->active_capacity = door->active_capacity ? door->active_capacity * 2 : TORIRS_IO_MAX_ITEMS;
        door->active = ToriMem_Realloc(
            ToriMem_Process(), door->active, (size_t)door->active_capacity * sizeof(*door->active));
        assert(door->active);
    }
    door->active[door->active_count++] = &ask->item;
    ToriRS_Trigger_Init(&ask->landed, "the answer to a read");
    ToriRS_Trigger_Prime(&ask->landed, &door->owner);
}

static inline void
ToriRS_IO_QueueCache(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int epoch,
    int table_id,
    int archive_id,
    int flags)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(table_id >= 0);
    assert(archive_id >= 0);
    assert(flags >= 0);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_CACHE;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = archive_id;
    item->u.cache.flags = flags;
    io_door_put(door, ask);
}

/* The platform's key for map square (map_x, map_z) (TORIRS_IOK_MAP_KEY). */
static inline void
ToriRS_IO_QueueMapKey(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int map_x,
    int map_z)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(map_x >= 0);
    assert(map_x < 256);
    assert(map_z >= 0);
    assert(map_z < 256);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_MAP_KEY;
    item->u.map_key.map_x = map_x;
    item->u.map_key.map_z = map_z;
    memset(item->u.map_key.key, 0, sizeof(item->u.map_key.key));
    io_door_put(door, ask);
}

/* `key` does not open the square's loc archive (TORIRS_IOK_MAP_KEY_REFUSE). */
static inline void
ToriRS_IO_QueueMapKeyRefuse(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int map_x,
    int map_z,
    int32_t const key[4])
{
    struct ToriRS_IOItem* item;

    assert(key);
    ToriRS_IO_QueueMapKey(door, ask, map_x, map_z);
    item = &ask->item;
    item->kind = TORIRS_IOK_MAP_KEY_REFUSE;
    memcpy(item->u.map_key.key, key, sizeof(item->u.map_key.key));
}

/* The square's key to where a worker reads it (TORIRS_IOK_MAP_KEY_PERSIST). */
static inline void
ToriRS_IO_QueueMapKeyPersist(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int map_x,
    int map_z)
{
    ToriRS_IO_QueueMapKey(door, ask, map_x, map_z);
    ask->item.kind = TORIRS_IOK_MAP_KEY_PERSIST;
}

static inline void
ToriRS_IO_QueueConfigFile(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(path != NULL);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_CONFIG_FILE;
    strcpy(item->u.config_file.path, path);
    io_door_put(door, ask);
}

static inline void
ToriRS_IO_QueueScript(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(path != NULL);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_SCRIPT;
    strcpy(item->u.script.path, path);
    io_door_put(door, ask);
}

/** Read a client-owned file whole. `path` is used as given. */
static inline void
ToriRS_IO_QueueFileRead(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(path != NULL);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_FILE_READ;
    snprintf(item->u.file.path, sizeof(item->u.file.path), "%s", path);
    io_door_put(door, ask);
}

/** A file of the game server's web port (TORIRS_IOK_WORLD_FILE). */
static inline void
ToriRS_IO_QueueWorldFile(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    const char* path)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(path != NULL);
    assert(path[0] == '/');
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_WORLD_FILE;
    snprintf(item->u.file.path, sizeof(item->u.file.path), "%s", path);
    io_door_put(door, ask);
}

/**
 * Write `data` to `path`.
 *
 * The buffer is borrowed, not handed over: it must outlive the wait
 * for this ask, and freeing it is still the caller's job. The platform reads
 * it and reports only `error_code`.
 */
static inline void
ToriRS_IO_QueueFileWrite(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    const char* path,
    void* data,
    int data_size)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(path != NULL);
    assert(data != NULL || data_size == 0);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_FILE_WRITE;
    snprintf(item->u.file.path, sizeof(item->u.file.path), "%s", path);
    item->data = data;
    item->data_size = data_size;
    io_door_put(door, ask);
}

/**
 * Make `count` groups of `table_id` resident, without decoding them.
 *
 * `ids` is borrowed for the duration of the request, as FILE_WRITE's bytes
 * are: it must outlive the wait for this ask, and freeing it is
 * still the caller's job. See TORIRS_IOK_CACHE_PREFETCH.
 */
static inline void
ToriRS_IO_QueueCachePrefetch(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int epoch,
    int table_id,
    int flags,
    int* ids,
    int count)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(table_id >= 0);
    assert(flags >= 0);
    assert(count > 0);
    assert(ids != NULL);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_CACHE_PREFETCH;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = count;
    item->u.cache.flags = flags;
    item->data = ids;
    item->data_size = count * (int)sizeof(int);
    io_door_put(door, ask);
}

/**
 * Read the derived record `name` of the cache this executor serves (see
 * TORIRS_IOK_DERIVED_READ). Absent is error_code -1, an ordinary answer.
 */
static inline void
ToriRS_IO_QueueDerivedRead(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    char const* name)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(name != NULL);
    assert(ToriRS_IO_DerivedNameValid(name));
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_DERIVED_READ;
    snprintf(item->u.derived.name, sizeof(item->u.derived.name), "%s", name);
    io_door_put(door, ask);
}

/**
 * Replace the derived record `name` with `data_size` bytes of `data`.
 *
 * Borrowed, as FILE_WRITE's bytes are: they must outlive the wait
 * for this ask, and freeing them is still the caller's job.
 */
static inline void
ToriRS_IO_QueueDerivedWrite(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    char const* name,
    void* data,
    int data_size)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(name != NULL);
    assert(ToriRS_IO_DerivedNameValid(name));
    assert(data != NULL || data_size == 0);
    assert(data_size >= 0);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_DERIVED_WRITE;
    snprintf(item->u.derived.name, sizeof(item->u.derived.name), "%s", name);
    item->data = data;
    item->data_size = data_size;
    io_door_put(door, ask);
}

static inline void
io_queue_cache_gather(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count,
    int keep)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(table_id >= 0);
    assert(flags >= 0);
    assert(first_id >= 0);
    assert(count > 0);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_CACHE_GATHER;
    item->u.cache.epoch = epoch;
    item->u.cache.table_id = table_id;
    item->u.cache.archive_id = first_id;
    item->u.cache.flags = flags;
    item->u.cache.count = count;
    item->u.cache.keep = keep;
    io_door_put(door, ask);
}

/**
 * The raw containers of groups [first_id, first_id + count) of `table_id`
 * (see TORIRS_IOK_CACHE_GATHER). The answer is a NET buffer in `data`. The
 * client keeps the only copy from here on (IOItem_Cache::keep 0).
 */
static inline void
ToriRS_IO_QueueCacheGather(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count)
{
    io_queue_cache_gather(door, ask, epoch, table_id, flags, first_id, count, 0);
}

/**
 * As ToriRS_IO_QueueCacheGather, but the executor keeps its own copy of the
 * groups (IOItem_Cache::keep 1): for groups the client builds a resident
 * store from AND still reads through the executor afterwards (the config
 * groups the CS2 config store is built from, which the decoded config tables
 * read too).
 */
static inline void
ToriRS_IO_QueueCacheGatherKeep(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int epoch,
    int table_id,
    int flags,
    int first_id,
    int count)
{
    io_queue_cache_gather(door, ask, epoch, table_id, flags, first_id, count, 1);
}

/** How many of a prefetch's groups landed, once it has been answered. */
static inline int
ToriRS_IO_PrefetchLanded(struct ToriRS_IOAsk const* ask)
{
    assert(ask);
    assert(ask->item.kind == TORIRS_IOK_CACHE_PREFETCH);
    return ask->item.error_code == 0 ? ask->item.data_size : 0;
}

static inline void
ToriRS_IO_QueueReferenceTable(
    struct ToriRS_IODoor* door,
    struct ToriRS_IOAsk* ask,
    int table_id)
{
    struct ToriRS_IOItem* item;

    assert(door);
    assert(table_id >= 0);
    item = io_ask_to_fill(ask);
    item->kind = TORIRS_IOK_REFERENCE_TABLE;
    item->u.reference_table.table_id = table_id;
    io_door_put(door, ask);
}

#endif
