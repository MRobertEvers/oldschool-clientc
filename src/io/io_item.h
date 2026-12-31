#ifndef TORIRS_IO_ITEM_H
#define TORIRS_IO_ITEM_H

/*
 * ONE REQUEST to the platform's executor (platform/platform_io.h), and its answer:
 * what the two agree on. Who asks, and how it waits, is io/io_door.h's.
 */

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdint.h>
#include <string.h>

#define TORIRS_IOITEM_MAX_PATH 256

#define TORIRS_IO_CACHE_DAT2 0
#define TORIRS_IO_CACHE_DAT1 1
/*
 * Dat1 map chunks. A dat1 cache addresses map archives through the versionlist
 * "map_index" (region -> terrain/loc archive id), which only the disk layer
 * holds, so these two flags carry a map square id in archive_id and let the
 * platform resolve the real archive. Dat2 needs no equivalent: its map archive
 * ids come from the maps reference table, which tasks can read themselves.
 */
#define TORIRS_IO_CACHE_DAT1_MAP_TERRAIN 2
#define TORIRS_IO_CACHE_DAT1_MAP_SCENERY 3

enum ToriRS_IOKind
{
    TORIRS_IOK_NONE = 0,
    TORIRS_IOK_CACHE,
    TORIRS_IOK_CONFIG_FILE,
    TORIRS_IOK_SCRIPT,
    TORIRS_IOK_REFERENCE_TABLE,
    /*
     * A file the *client* owns, at a path the client names: its saved
     * settings. Unlike CONFIG_FILE and SCRIPT the path is used verbatim rather
     * than under a base directory, because it is the player's (TORIRS_PREFS may
     * name anywhere) and not part of the cache install.
     *
     * FILE_WRITE is the first item that carries data *into* the platform:
     * `data`/`data_size` are the bytes to write, borrowed for the duration of
     * the request, and the platform must neither free nor replace them. Every
     * other kind fills those two fields in on the way back.
     */
    TORIRS_IOK_FILE_READ,
    TORIRS_IOK_FILE_WRITE,
    /*
     * Make a set of cache groups RESIDENT without decoding any of them.
     *
     * The loading screen's `groups=all` fill wants exactly this: every group
     * of a table pulled through the producer and into the local store, so
     * that the reads which come after login are local. Asking for each group
     * as an ordinary CACHE read did that too, and paid for it three times
     * over -- one task, one item and one executor round trip per group, plus
     * a decode whose result was freed on the spot. On the browser lane that
     * was 24,000 tasks and 24,000 bzip2 passes for bytes nobody looked at.
     *
     * Addressed like a CACHE item (the same union member: epoch, table,
     * flags) with `archive_id` holding the COUNT and `data` LENDING an array
     * of that many group ids, exactly as FILE_WRITE lends its bytes: the
     * executor reads the ids before it does anything asynchronous and never
     * frees them. It answers with error_code 0 once every group has either
     * landed or been refused, and `data_size` says how many landed. A group
     * the cache does not hold is not a failure -- the reference table listed
     * it, the producer has nothing to say -- so only a dead transport
     * answers -1.
     */
    TORIRS_IOK_CACHE_PREFETCH,
    /*
     * A record DERIVED from the cache this executor serves -- something the
     * client computed from cache content and keeps so a later run can skip
     * the work (today: the CS2 jit pack, docs/archive/2026-11/CS2_JIT.md section 4). The
     * executor scopes every name to the cache it was given in InitCacheId:
     * two caches never share a record, and a record never lands inside the
     * cache directory or the repository's tracked tree. `u.derived.name` is a
     * bare file name, [A-Za-z0-9._-], 1..63 bytes, no leading dot
     * (ToriRS_IO_DerivedNameValid); an executor refuses any other.
     *
     * DERIVED_READ answers `data`/`data_size` (a NET buffer, freed by
     * ClearItem like FILE_READ's), or error_code -1 when there is no such
     * record -- the ordinary first-run state, not a failure.
     *
     * DERIVED_WRITE LENDS `data`/`data_size` for the duration of the request,
     * exactly as FILE_WRITE does, and replaces the record atomically: a reader
     * sees the old bytes or the new ones, never a mix. error_code 0 is
     * written; -1 is not (the old record, if any, stands).
     *
     * A derived record is an optimisation. Either executor may answer any
     * read "absent" and any write "failed", and the consumer must run
     * correctly either way.
     */
    TORIRS_IOK_DERIVED_READ,  /* 8 */
    TORIRS_IOK_DERIVED_WRITE, /* 9 */
    /*
     * The RAW containers of a range of groups, handed to the client to keep.
     *
     * What a table the client holds resident from boot is filled with
     * (engine/dat2/dat2_resident.h: the clientscripts and the interfaces, the
     * two archives a client script may reach into synchronously). Unlike
     * PREFETCH, which makes groups resident in the EXECUTOR's store, this
     * hands the bytes over: a decode from them is then a plain function call
     * on the main thread, which no read through the executor can be.
     *
     * Addressed like a CACHE item: `archive_id` is the FIRST group id and
     * `count` how many consecutive ids follow. The executor answers a NET
     * buffer (freed by ClearItem like FILE_READ's, or taken by the consumer):
     * a uint32 count, `count` uint32 container sizes (0 for an id the table's
     * reference table does not list, or the producer had no bytes for), then
     * the containers back to back, exactly as an idx record addresses them --
     * compressed, never decoded. error_code -1 only for a dead transport.
     */
    TORIRS_IOK_CACHE_GATHER, /* 10 */
    /*
     * A map square's loc key (the XTEA key its lX_Z archive is encrypted with,
     * OldSchool below 237), from the PLATFORM'S KEY STORE
     * (platform/platform_map_keys.h): `u.map_key.map_x/map_z` in, the four
     * words in `u.map_key.key` out (nothing in `data`). error_code 0: the key;
     * -1: the platform knows no key for the square (no key file holds one and
     * no server sent one); TORIRS_IO_ERR_NOT_RESIDENT: a worker's executor,
     * whose store holds no PERSISTED key for it (the client persists the key
     * it has and asks again). Asked only for a cache whose profile encrypts
     * its map locs (RSCache_MapLocsEncrypted).
     */
    TORIRS_IOK_MAP_KEY, /* 11 */
    /*
     * The key in `u.map_key` does not open its square's loc archive: the key
     * store refuses it, whichever source it came from, and answers the square's
     * next one from here on (platform/platform_map_keys.h). Always 0. A worker's
     * executor, which never writes, takes no notice: the client finds out by its
     * own read.
     */
    TORIRS_IOK_MAP_KEY_REFUSE, /* 12 */
    /*
     * A file of the game server's WEB PORT, by HTTP: `u.file.path` is its path
     * there ("/client/SCC1_Florestan.sf2"), and which server and port the
     * executor knows: those the cache comes from. What a server of 2004 has
     * besides its cache: the instruments its songs are played on, and in 225
     * the songs. Answered like FILE_READ (a NET buffer, freed by ClearItem);
     * error_code -1: the server has it not, did not answer in time, or this
     * executor has no such server. It never blocks, and keeps nothing: who asks
     * keeps it, as a derived record.
     */
    TORIRS_IOK_WORLD_FILE, /* 13 */
    /*
     * The key of the square in `u.map_key` into the PERSISTED key store, where a
     * worker reads it (a worker never asks for this). error_code 0: it is stored,
     * or its write was issued before the answer, so that a
     * ToriPlatform_StoreWriteMark taken after the answer covers it; -1: the
     * platform knows no key for the square, or cannot store one.
     */
    TORIRS_IOK_MAP_KEY_PERSIST, /* 14 */
};

/* The size of IOItem_Derived::name, terminator included. */
#define TORIRS_IOITEM_DERIVED_NAME_MAX 64

struct IOItem_Cache
{
    int epoch;
    int table_id;
    int archive_id;
    int flags;
    /* TORIRS_IOK_CACHE_GATHER: how many group ids from archive_id. */
    int count;
    /* TORIRS_IOK_CACHE_GATHER: 1 when the executor keeps its own copy of
     * what it hands over (a store of raw containers it serves later reads
     * from: the browser's), because the client will still read the same
     * groups through it; 0 when the client keeps the only copy from here on. */
    int keep;
};

/* TORIRS_IOK_MAP_KEY: the square in, its loc key out. _PERSIST: the square in. */
struct IOItem_MapKey
{
    int map_x;
    int map_z;
    int32_t key[4];
};

struct IOItem_ConfigFile
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

struct IOItem_Script
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

struct IOItem_ReferenceTable
{
    int table_id;
};

struct IOItem_File
{
    char path[TORIRS_IOITEM_MAX_PATH];
};

/* TORIRS_IOK_DERIVED_READ / _WRITE: a bare record name, never a path. */
struct IOItem_Derived
{
    char name[TORIRS_IOITEM_DERIVED_NAME_MAX];
};

/*
 * Is `name` a legal derived-record name: 1..63 bytes of [A-Za-z0-9._-], not
 * starting with '.'? The queue asserts it; each executor checks it again,
 * because the name becomes part of a file path on the desktop and of a
 * database key in the browser.
 */
static inline int
ToriRS_IO_DerivedNameValid(char const* name)
{
    size_t n = 0;

    assert(name);
    if( name[0] == '\0' || name[0] == '.' )
        return 0;
    for( ; name[n]; n++ )
    {
        char const c = name[n];
        int const ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                       c == '.' || c == '_' || c == '-';
        if( !ok || n + 1 >= TORIRS_IOITEM_DERIVED_NAME_MAX )
            return 0;
    }
    return 1;
}

/*
 * One platform request and its answer.
 *
 * Filled by a ToriRS_IO_Queue* call (io/io_door.h), handed to the executor at the
 * end of a pass, answered in place (`error_code`, `data`, `data_size`), read by
 * the task that asked, and released with ToriRS_IO_ClearItem. Its layout is published to the browser
 * executor by asyncio_abi.c, so a field added here is a field added there.
 */
/*
 * The executor CANNOT FULFIL this read: what it names is not in the
 * persistent cache, and no fetch was attempted (a worker's executor,
 * platform/platform_worker_io.h, which never goes to the network). Distinct
 * from -1 (the read was tried and failed): the answer is "not here yet", for
 * the owner to warm the cache and ask again, never a failure to remember or
 * back off from. No executor on the game thread answers it.
 */
#define TORIRS_IO_ERR_NOT_RESIDENT (-404)

struct ToriRS_IOItem
{
    enum ToriRS_IOKind kind;
    union
    {
        struct IOItem_Cache cache;
        struct IOItem_ConfigFile config_file;
        struct IOItem_Script script;
        struct IOItem_ReferenceTable reference_table;
        struct IOItem_File file;
        struct IOItem_Derived derived;
        struct IOItem_MapKey map_key;
    } u;

    int error_code;
    void* data;
    int data_size;

    /*
     * THE PLATFORM SEAM. How many requests the executor still has on a wire
     * for this item: one for an ordinary read it could not answer inside
     * Process, one per group for a PREFETCH, zero once every answer is in.
     * Written only by the executor; read by the door, which wakes who waits
     * when it is 0 (io/io_door.h). A synchronous answer never sets it.
     */
    int pending;
};

#define IOITEM_DATA(item) (item->data)
#define IOITEM_DATA_SIZE(item) (item->data_size)
#define IOITEM_ERROR_CODE(item) (item->error_code)

#define IOITEM_FREE_DATA(item)                                                                     \
    do                                                                                             \
    {                                                                                              \
        ToriMem_Free(ToriMem_Net(), IOITEM_DATA(item));                                           \
        IOITEM_DATA(item) = NULL;                                                                  \
        IOITEM_DATA_SIZE(item) = 0;                                                                \
    } while( 0 )

/*
 * Release a served item.
 *
 * `data` is freed for every kind that FILLED it -- a read's payload belongs to
 * the item and this is where it dies. FILE_WRITE is the one kind that carries
 * data the other way: the bytes are the caller's, borrowed for the duration of
 * the request, and QueueFileWrite says in as many words that freeing them is
 * still the caller's job. PREFETCH lends its id array the same way.
 */
static inline void
ToriRS_IO_ClearItem(struct ToriRS_IOItem* item)
{
    assert(item != NULL);
    switch( item->kind )
    {
    case TORIRS_IOK_CONFIG_FILE:
    case TORIRS_IOK_SCRIPT:
    case TORIRS_IOK_FILE_READ:
    case TORIRS_IOK_DERIVED_READ:
    case TORIRS_IOK_CACHE_GATHER:
    case TORIRS_IOK_WORLD_FILE:
        /* A plain buffer the executor allocated for this item, in NET: an IO
         * payload is the net group's until a consumer takes it (and frees it
         * from NET, or moves it into its own group). */
        ToriMem_Free(ToriMem_Net(), item->data);
        break;
    case TORIRS_IOK_CACHE:
    case TORIRS_IOK_REFERENCE_TABLE:
        /*
         * An executor-typed object -- a holder-counted archive the executor's
         * LRU may still share, a decoded reference table -- with its own
         * deallocator in the cache library. The consumer takes it out of the
         * item (data = NULL) before clearing, so a payload still here is a
         * consumer that ended without consuming: plain free() on a shared
         * archive leaves the LRU holding freed memory (ASan double-free,
         * 2026-09-18), which is why this asserts instead.
         */
        assert(item->data == NULL);
        break;
    case TORIRS_IOK_NONE:
    case TORIRS_IOK_FILE_WRITE:
    case TORIRS_IOK_CACHE_PREFETCH:
    case TORIRS_IOK_DERIVED_WRITE:
    case TORIRS_IOK_MAP_KEY:
    case TORIRS_IOK_MAP_KEY_REFUSE:
    case TORIRS_IOK_MAP_KEY_PERSIST:
        /* Nothing owned: FILE_WRITE, PREFETCH and DERIVED_WRITE lend the
         * caller's bytes; a MAP_KEY answers inside the item. */
        break;
    }
    item->kind = TORIRS_IOK_NONE;
    item->error_code = 0;
    item->data = NULL;
    item->data_size = 0;
}

#endif
