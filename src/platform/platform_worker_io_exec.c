/*
 * THE WORKER'S LOAD EXECUTOR (platform/platform_worker_io.h): the
 * reads the load tasks issue -- dat2 archives and reference tables -- served
 * from the PERSISTED store through the platform's harness file
 * (platform_x_worker_io.c, platform_web_worker_io.c/.js), answering
 * TORIRS_IO_ERR_NOT_RESIDENT where the game thread's executor
 * (platform_x_io.c / platform_web_io.js) would fetch.
 *
 * What it does with the bytes is the game thread's executor's, from the same
 * library calls (load_cache_item_dat2, load_reference_table_item): decompress,
 * take the archive's revision and member ids from its table's reference table
 * (RSCache_Dat2DiskArchiveInitMetadataFromTable), decode a reference table.
 * What it does not do: fetch, write, or keep a decompressed-archive LRU.
 *
 * Shared by every platform; only the raw read (ToriPlatform_WorkerIO_ReadRaw)
 * is the platform's. One per runner; it shares nothing.
 */
#include "platform/platform_worker_io.h"
#include "platform/platform_map_keys.h"

#include "asyncio.h"
#include "mem/torirs_mem.h"

#include <rscache.h>

#include "archive.h"
#include "dat2disk.h"
#include "reference_table.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define EXEC_TABLES 256
/* The shared archives kept (see ToriPlatform_WorkerIOExec::recent). */
#define EXEC_RECENT 4

/* A token names what a raw read was for: a wait (its index), or the
 * executor's own read of a table's reference table (this bit + the table). */
#define EXEC_TOKEN_META 0x80000000u

enum ExecTableState
{
    /* Not read (or its last read found it not stored: asked again). */
    EXEC_TABLE_NONE = 0,
    EXEC_TABLE_READING,
    EXEC_TABLE_LOADED,
};

enum ExecStage
{
    EXEC_WAIT_FREE = 0,
    /* A CACHE item waiting for its table's reference table (the metadata). */
    EXEC_WAIT_META,
    /* A CACHE item whose archive read is out. */
    EXEC_WAIT_ARCHIVE,
    /* A CACHE item for an archive another wait's read is fetching: answered
     * with that read, sharing its archive. */
    EXEC_WAIT_FOLLOW,
    /* A REFERENCE_TABLE item whose read is out. */
    EXEC_WAIT_REFTABLE,
    /* A MAP_KEY item whose read of the persisted key store is out. */
    EXEC_WAIT_MAPKEY,
};

struct ExecWait
{
    int stage;
    struct ToriRS_IOItem* item;
    /* The table's id in this game's cache (RSCache_Dat2DiskTableForGame). */
    int table;
    int archive;
};

struct ToriPlatform_WorkerIOExec
{
    char dir[512];
    struct RSCache profile;
    /* The platform's transport state (the harness's store handles). */
    struct ToriPlatform_WorkerIO* backing;

    /* The reference tables an archive's metadata is read from. */
    struct RSCache_ReferenceTable* tables[EXEC_TABLES];
    uint8_t table_state[EXEC_TABLES];

    struct ExecWait* waits;
    int wait_cap;
    int in_flight;

    /* The archives answered last, shared (RSCache_Dat2DiskArchiveRetain): a
     * world gather's loc loads each ask for the one loc group before any has
     * split it, and as copies those were ~1,000 decompressions of 2.5 MB
     * held at once (the game thread's executor shares the same way,
     * platform_x_io.c dat2_archive_cache_*). Consumers only read an archive.
     * A keyed read (a square's scenery) is never shared: its bytes are its
     * key's. */
    struct RSCache_Dat2DiskArchive* recent[EXEC_RECENT];
    uint32_t recent_used[EXEC_RECENT];
    uint32_t recent_clock;

    /* The squares the game thread has no key of (ToriPlatform_WorkerIOExec_NoKey). */
    int* no_key;
    int no_key_count;
    int no_key_cap;

    struct ToriPlatform_WorkerIOExecStats stats;
};

struct ToriPlatform_WorkerIOExec*
ToriPlatform_WorkerIOExec_New(
    char const* dir,
    struct RSCache const* profile)
{
    struct ToriPlatform_WorkerIOExec* exec;

    assert(dir);
    assert(profile);
    assert(RSCache_ProfileIsIdentified(profile));
    exec = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*exec));
    assert(exec);
    snprintf(exec->dir, sizeof(exec->dir), "%s", dir);
    exec->profile = *profile;
    return exec;
}

void
ToriPlatform_WorkerIOExec_Free(struct ToriPlatform_WorkerIOExec* exec)
{
    if( !exec )
        return;
    /* A landing after this would write into an item through a freed wait. */
    assert(exec->in_flight == 0);
    for( int i = 0; i < EXEC_RECENT; i++ )
        RSCache_Dat2DiskArchiveFree(exec->recent[i]);
    for( int i = 0; i < EXEC_TABLES; i++ )
        if( exec->tables[i] )
            RSCache_ReferenceTableFree(exec->tables[i]);
    ToriMem_Free(ToriMem_Assets(), exec->no_key);
    ToriMem_Free(ToriMem_Assets(), exec->waits);
    ToriPlatform_WorkerIO_Free(exec->backing);
    ToriMem_Free(ToriMem_Assets(), exec);
}

void
ToriPlatform_WorkerIOExec_Forget(struct ToriPlatform_WorkerIOExec* exec)
{
    assert(exec);
    for( int i = 0; i < EXEC_RECENT; i++ )
    {
        RSCache_Dat2DiskArchiveFree(exec->recent[i]);
        exec->recent[i] = NULL;
        exec->recent_used[i] = 0;
    }
}

int
ToriPlatform_WorkerIOExec_InFlight(struct ToriPlatform_WorkerIOExec const* exec)
{
    assert(exec);
    return exec->in_flight;
}

struct ToriPlatform_WorkerIOExecStats
ToriPlatform_WorkerIOExec_Stats(struct ToriPlatform_WorkerIOExec const* exec)
{
    assert(exec);
    return exec->stats;
}

/* ---- answering an item --------------------------------------------------- */

static void
answer(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOItem* item,
    void* data,
    int data_size,
    int error_code)
{
    item->data = data;
    item->data_size = data_size;
    item->error_code = error_code;
    item->pending = 0;
    if( error_code == 0 )
        exec->stats.landed++;
    else if( error_code == TORIRS_IO_ERR_NOT_RESIDENT )
        exec->stats.not_resident++;
    else
        exec->stats.failed++;
}

static int
wait_new(
    struct ToriPlatform_WorkerIOExec* exec,
    int stage,
    struct ToriRS_IOItem* item,
    int table,
    int archive)
{
    int i;

    for( i = 0; i < exec->wait_cap; i++ )
        if( exec->waits[i].stage == EXEC_WAIT_FREE )
            break;
    if( i == exec->wait_cap )
    {
        int const cap = exec->wait_cap ? exec->wait_cap * 2 : 64;

        exec->waits = ToriMem_Realloc(ToriMem_Assets(), exec->waits, (size_t)cap * sizeof(*exec->waits));
        assert(exec->waits);
        memset(exec->waits + exec->wait_cap, 0, (size_t)(cap - exec->wait_cap) * sizeof(*exec->waits));
        exec->wait_cap = cap;
    }
    exec->waits[i].stage = stage;
    exec->waits[i].item = item;
    exec->waits[i].table = table;
    exec->waits[i].archive = archive;
    exec->in_flight++;
    item->pending = 1;
    return i;
}

static void
wait_end(
    struct ToriPlatform_WorkerIOExec* exec,
    int i)
{
    assert(exec->waits[i].stage != EXEC_WAIT_FREE);
    memset(&exec->waits[i], 0, sizeof(exec->waits[i]));
    exec->in_flight--;
    assert(exec->in_flight >= 0);
}

static void
read_raw(
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    int table,
    int archive)
{
    exec->stats.reads++;
    ToriPlatform_WorkerIO_ReadRaw(&exec->backing, exec->dir, exec, token, table, archive);
}

/* Raw container bytes as an archive the consumer frees, decrypted with `key`
 * (NULL: a plain read) and decompressed. NULL: they will not decompress. */
static struct RSCache_Dat2DiskArchive*
archive_from_raw(
    char* bytes,
    int size,
    int table,
    int archive_id,
    int32_t const* key)
{
    struct RSCache_Dat2DiskArchive* archive = RSCACHE_MALLOC(sizeof(*archive));

    assert(archive);
    memset(archive, 0, sizeof(*archive));
    archive->data = bytes;
    archive->data_size = size;
    archive->table_id = table;
    archive->archive_id = archive_id;
    archive->file_count = -1;
    if( !RSCache_ArchiveDecryptDecompress(archive, (uint32_t*)key) )
    {
        RSCache_Dat2DiskArchiveFree(archive);
        return NULL;
    }
    archive->table_id = table;
    archive->archive_id = archive_id;
    archive->file_count = 0;
    return archive;
}

/* A shared archive answered lately for (table, archive), or NULL. */
static struct RSCache_Dat2DiskArchive*
recent_get(
    struct ToriPlatform_WorkerIOExec* exec,
    int table,
    int archive_id)
{
    for( int i = 0; i < EXEC_RECENT; i++ )
    {
        struct RSCache_Dat2DiskArchive* archive = exec->recent[i];

        if( archive && archive->table_id == table && archive->archive_id == archive_id )
        {
            exec->recent_used[i] = ++exec->recent_clock;
            return archive;
        }
    }
    return NULL;
}

/* Keep `archive` (one holder: the executor's), the least recently answered
 * one let go. */
static void
recent_put(
    struct ToriPlatform_WorkerIOExec* exec,
    struct RSCache_Dat2DiskArchive* archive)
{
    int lru = 0;

    for( int i = 0; i < EXEC_RECENT; i++ )
    {
        if( !exec->recent[i] )
        {
            lru = i;
            break;
        }
        if( exec->recent_used[i] < exec->recent_used[lru] )
            lru = i;
    }
    RSCache_Dat2DiskArchiveFree(exec->recent[lru]);
    exec->recent[lru] = archive;
    exec->recent_used[lru] = ++exec->recent_clock;
}

/* A CACHE item whose table's reference table is loaded: absent if the table
 * does not list it (as the game thread's), else the shared archive, a read
 * already out for it, or a read of its own. */
static void
cache_with_meta(
    struct ToriPlatform_WorkerIOExec* exec,
    int w)
{
    struct ExecWait* wait = &exec->waits[w];
    struct RSCache_ReferenceTable const* table = exec->tables[wait->table];
    struct RSCache_Dat2DiskArchive* shared;

    assert(table);
    if( wait->archive < 0 || wait->archive >= table->archive_count ||
        !RSCache_ReferenceTableHasArchive(table, wait->archive) )
    {
        answer(exec, wait->item, NULL, 0, -1);
        wait_end(exec, w);
        return;
    }
    /* A keyed read (a square's scenery) is its own: its bytes are its key's. */
    if( wait->item->u.cache.keyed )
    {
        wait->stage = EXEC_WAIT_ARCHIVE;
        read_raw(exec, (uint32_t)w, wait->table, wait->archive);
        return;
    }
    shared = recent_get(exec, wait->table, wait->archive);
    if( shared )
    {
        RSCache_Dat2DiskArchiveRetain(shared);
        answer(exec, wait->item, shared, (int)sizeof(*shared), 0);
        wait_end(exec, w);
        return;
    }
    for( int i = 0; i < exec->wait_cap; i++ )
    {
        if( i != w && exec->waits[i].stage == EXEC_WAIT_ARCHIVE && exec->waits[i].table == wait->table &&
            exec->waits[i].archive == wait->archive && !exec->waits[i].item->u.cache.keyed )
        {
            wait->stage = EXEC_WAIT_FOLLOW;
            return;
        }
    }
    wait->stage = EXEC_WAIT_ARCHIVE;
    read_raw(exec, (uint32_t)w, wait->table, wait->archive);
}

static void
serve_cache(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOItem* item)
{
    int const logical = item->u.cache.table_id;
    int table;
    int w;

    /* The load tasks read dat2 archives only (a dat1 cache's records come
     * whole with their pair's message). */
    assert(item->u.cache.flags == TORIRS_IO_CACHE_DAT2);
    table = logical >= 0 && logical < RSCACHE_DAT2_TABLE_COUNT
                ? RSCache_Dat2DiskTableForGame(exec->profile.game, (enum RSCache_Dat2Table)logical)
                : RSCACHE_DAT2_DISK_TABLE_ABSENT;
    if( table == RSCACHE_DAT2_DISK_TABLE_ABSENT || table >= EXEC_TABLES )
    {
        answer(exec, item, NULL, 0, -1);
        return;
    }
    /* A keyed read (a square's loc archive of a cache that encrypts) carries
     * its key in the item; it is decrypted with it when its bytes land. */
    w = wait_new(exec, EXEC_WAIT_META, item, table, item->u.cache.archive_id);
    if( exec->table_state[table] == EXEC_TABLE_LOADED )
    {
        cache_with_meta(exec, w);
        return;
    }
    if( exec->table_state[table] == EXEC_TABLE_READING )
        return;
    exec->table_state[table] = EXEC_TABLE_READING;
    read_raw(exec, EXEC_TOKEN_META | (uint32_t)table, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, table);
}

static int
has_no_key(
    struct ToriPlatform_WorkerIOExec const* exec,
    int square)
{
    for( int i = 0; i < exec->no_key_count; i++ )
        if( exec->no_key[i] == square )
            return 1;
    return 0;
}

void
ToriPlatform_WorkerIOExec_NoKey(
    struct ToriPlatform_WorkerIOExec* exec,
    int map_x,
    int map_z)
{
    int const square = ToriPlatform_MapKeys_Square(map_x, map_z);

    assert(exec);
    if( has_no_key(exec, square) )
        return;
    if( exec->no_key_count == exec->no_key_cap )
    {
        exec->no_key_cap = exec->no_key_cap ? exec->no_key_cap * 2 : 16;
        exec->no_key = ToriMem_Realloc(
            ToriMem_Assets(), exec->no_key, (size_t)exec->no_key_cap * sizeof(*exec->no_key));
        assert(exec->no_key);
    }
    exec->no_key[exec->no_key_count++] = square;
}

/* TORIRS_IOK_MAP_KEY: the square's key from the PERSISTED key store
 * (platform/platform_map_keys.h: the game thread writes it there), read like a
 * group at (TORIPLATFORM_MAP_KEYS_TABLE, mapsquare); not stored is
 * NOT_RESIDENT, for the client to persist the key it has and ask again, or to say
 * that it has none. */
static void
serve_map_key(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOItem* item)
{
    int const square = ToriPlatform_MapKeys_Square(item->u.map_key.map_x, item->u.map_key.map_z);
    int w;

    /* Asked only for a cache that encrypts its map locs (asyncio.h). */
    assert(RSCache_MapLocsEncrypted(&exec->profile));
    w = wait_new(exec, EXEC_WAIT_MAPKEY, item, TORIPLATFORM_MAP_KEYS_TABLE, square);
    read_raw(exec, (uint32_t)w, TORIPLATFORM_MAP_KEYS_TABLE, square);
}

static void
serve_reference_table(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOItem* item)
{
    int const logical = item->u.reference_table.table_id;
    int table;
    int w;

    table = logical >= 0 && logical < RSCACHE_DAT2_TABLE_COUNT
                ? RSCache_Dat2DiskTableForGame(exec->profile.game, (enum RSCache_Dat2Table)logical)
                : RSCACHE_DAT2_DISK_TABLE_ABSENT;
    if( table == RSCACHE_DAT2_DISK_TABLE_ABSENT || table >= EXEC_TABLES )
    {
        answer(exec, item, NULL, 0, -1);
        return;
    }
    w = wait_new(exec, EXEC_WAIT_REFTABLE, item, table, table);
    read_raw(exec, (uint32_t)w, RSCACHE_DAT2_DISK_REFERENCE_TABLE_ID, table);
}

void
ToriPlatform_WorkerIOExec_Process(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOBatch* io)
{
    assert(exec);
    assert(io);
    for( int i = 0; i < io->active_count; i++ )
    {
        struct ToriRS_IOItem* item = io->active[i];

        assert(item);
        item->data = NULL;
        item->data_size = 0;
        item->error_code = 0;
        if( item->kind == TORIRS_IOK_CACHE )
            serve_cache(exec, item);
        else if( item->kind == TORIRS_IOK_MAP_KEY )
            serve_map_key(exec, item);
        else
        {
            /* The three kinds the load tasks issue; anything else is not a
             * read a worker's loading path makes. */
            assert(item->kind == TORIRS_IOK_REFERENCE_TABLE);
            serve_reference_table(exec, item);
        }
    }
}

/* ---- a raw read landed ---------------------------------------------------- */

/* The executor's own read of `table`'s reference table landed: every CACHE
 * item waiting on it goes on, or answers NOT_RESIDENT / -1 with it. */
static void
meta_landed(
    struct ToriPlatform_WorkerIOExec* exec,
    int table,
    char* bytes,
    int size)
{
    int error_code = 0;

    assert(table >= 0);
    assert(table < EXEC_TABLES);
    assert(exec->table_state[table] == EXEC_TABLE_READING);
    if( !bytes )
        error_code = TORIRS_IO_ERR_NOT_RESIDENT;
    else
    {
        struct RSCache_Dat2DiskArchive* raw = archive_from_raw(bytes, size, table, table, NULL);

        if( raw )
        {
            exec->tables[table] = RSCache_ReferenceTableNewDecode(raw->data, raw->data_size);
            RSCache_Dat2DiskArchiveFree(raw);
        }
        if( !exec->tables[table] )
            error_code = -1;
    }
    /* Not stored, or not decodable: not kept, asked again by the next read. */
    exec->table_state[table] = error_code == 0 ? EXEC_TABLE_LOADED : EXEC_TABLE_NONE;
    for( int w = 0; w < exec->wait_cap; w++ )
    {
        if( exec->waits[w].stage != EXEC_WAIT_META || exec->waits[w].table != table )
            continue;
        if( error_code != 0 )
        {
            answer(exec, exec->waits[w].item, NULL, 0, error_code);
            wait_end(exec, w);
        }
        else
            cache_with_meta(exec, w);
    }
}

void
ToriPlatform_WorkerIOExec_Landed(
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    char* bytes,
    int size)
{
    struct ExecWait* wait;
    int w;

    assert(exec);
    if( token & EXEC_TOKEN_META )
    {
        meta_landed(exec, (int)(token & ~EXEC_TOKEN_META), bytes, size);
        return;
    }
    w = (int)token;
    assert(w >= 0);
    assert(w < exec->wait_cap);
    wait = &exec->waits[w];
    if( wait->stage == EXEC_WAIT_MAPKEY )
    {
        struct ToriRS_IOItem* item = wait->item;

        if( bytes && ToriPlatform_MapKeys_Decode((uint8_t const*)bytes, size, item->u.map_key.key) )
            answer(exec, item, NULL, 0, 0);
        else
            answer(exec, item, NULL, 0, has_no_key(exec, wait->archive) ? -1 : TORIRS_IO_ERR_NOT_RESIDENT);
        if( bytes )
            RSCACHE_FREE(bytes);
        wait_end(exec, w);
        return;
    }
    if( wait->stage == EXEC_WAIT_ARCHIVE )
    {
        struct ToriRS_IOItem* item = wait->item;
        int32_t const* key = item->u.cache.keyed ? item->u.cache.key : NULL;
        struct RSCache_Dat2DiskArchive* archive = NULL;
        int const table = wait->table;
        int const archive_id = wait->archive;
        int error_code = 0;

        if( !bytes )
            error_code = TORIRS_IO_ERR_NOT_RESIDENT;
        else if( (archive = archive_from_raw(bytes, size, table, archive_id, key)) == NULL )
        {
            /* A keyed read that will not decrypt: the key is not this
             * archive's (BAD_KEY, asyncio.h). A worker cannot refuse it in the
             * store -- it never writes -- so the load says so and the game
             * thread's own read of the square refuses it. */
            error_code = key ? TORIRS_IO_ERR_BAD_KEY : -1;
        }
        else if( !RSCache_Dat2DiskArchiveInitMetadataFromTable(exec->tables[table], archive) )
        {
            RSCache_Dat2DiskArchiveFree(archive);
            archive = NULL;
            error_code = -1;
        }
        if( archive && !key )
            recent_put(exec, archive);
        /* This wait and every one that followed its read (never a keyed
         * one: cache_with_meta). */
        for( int i = 0; i < exec->wait_cap; i++ )
        {
            if( i != w && (key || exec->waits[i].stage != EXEC_WAIT_FOLLOW || exec->waits[i].table != table ||
                              exec->waits[i].archive != archive_id) )
                continue;
            if( archive )
            {
                if( !key )
                    RSCache_Dat2DiskArchiveRetain(archive);
                answer(exec, exec->waits[i].item, archive, (int)sizeof(*archive), 0);
            }
            else
                answer(exec, exec->waits[i].item, NULL, 0, error_code);
            wait_end(exec, i);
        }
        return;
    }
    assert(wait->stage == EXEC_WAIT_REFTABLE);
    if( !bytes )
        answer(exec, wait->item, NULL, 0, TORIRS_IO_ERR_NOT_RESIDENT);
    else
    {
        struct RSCache_Dat2DiskArchive* raw = archive_from_raw(bytes, size, wait->table, wait->table, NULL);
        struct RSCache_ReferenceTable* table = NULL;

        if( raw )
        {
            table = RSCache_ReferenceTableNewDecode(raw->data, raw->data_size);
            RSCache_Dat2DiskArchiveFree(raw);
        }
        if( table )
            answer(exec, wait->item, table, (int)sizeof(*table), 0);
        else
            answer(exec, wait->item, NULL, 0, -1);
    }
    wait_end(exec, w);
}
