/*
 * The native store: the dat2 cache directory, read-only. See
 * taskworker_store.h.
 *
 * Its own handles, never the game thread's disk: a worker thread shares no
 * open file (a FILE's position and buffer are state) and no decoded table
 * with it. Unbuffered, so every read asks the file system: the game thread's
 * JS5 client appends groups to the same files, and a buffered reader could
 * answer from bytes read before the append.
 */
#include "taskworker/taskworker_store.h"

#include <rscache.h>

#include "dat2disk.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define STORE_TABLES 256

struct TaskWorker_StoreBacking
{
    char dir[512];
    /* Opened on the first read that needs each; a file that is not there
     * yet (a sparse cache the JS5 client has not filled) is asked again. */
    FILE* dat2;
    FILE* idx[STORE_TABLES];
};

static FILE*
store_open(
    char const* dir,
    char const* name)
{
    char path[640];
    FILE* file;

    snprintf(path, sizeof(path), "%s/%s", dir, name);
    file = fopen(path, "rb");
    if( file )
        setvbuf(file, NULL, _IONBF, 0);
    return file;
}

/* The stored container, or NULL: not stored (no idx record, an empty one, or
 * a read the sector checks refused). */
static void*
store_read(
    struct TaskWorker_StoreBacking* store,
    int table,
    int archive)
{
    struct RSCache_Dat2DiskIndexRecord record;
    struct RSCache_Dat2DiskArchive raw;
    void* block;

    assert(table >= 0);
    assert(table < STORE_TABLES);
    assert(archive >= 0);
    if( !store->dat2 )
        store->dat2 = store_open(store->dir, "main_file_cache.dat2");
    if( !store->idx[table] )
    {
        char name[64];

        snprintf(name, sizeof(name), "main_file_cache.idx%d", table);
        store->idx[table] = store_open(store->dir, name);
    }
    if( !store->dat2 || !store->idx[table] )
        return NULL;
    memset(&record, 0, sizeof(record));
    if( RSCache_Dat2DiskIndexFileReadRecord(store->idx[table], archive, &record) != 0 )
        return NULL;
    if( record.length <= 0 || record.sector <= 0 )
        return NULL;
    memset(&raw, 0, sizeof(raw));
    if( RSCache_Dat2DiskDat2FileReadArchive(store->dat2, table, archive, record.sector, record.length, &raw) != 0 )
        return NULL;
    block = TaskWorker_BlockCopy(raw.data, raw.data_size);
    RSCACHE_FREE(raw.data);
    return block;
}

void
TaskWorkerStore_Begin(
    struct TaskWorker_Program* program,
    struct TaskWorker_StoreBacking** backing,
    struct TaskWorker_StoreConfig const* config,
    uint32_t id,
    int table,
    int archive,
    int flags)
{
    assert(program);
    assert(backing);
    assert(config);
    if( !*backing )
    {
        *backing = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(**backing));
        assert(*backing);
        snprintf((*backing)->dir, sizeof((*backing)->dir), "%s", config->dir);
    }
    /* dat2 only: the dat1 store has no per-record address (its pairs send
     * the record). */
    TaskWorker_ProgramStoreLanded(
        program, id, flags == 0 && config->epoch == RSCACHE_EPOCH_DAT2 ? store_read(*backing, table, archive) : NULL);
}

void
TaskWorkerStore_Free(struct TaskWorker_StoreBacking* backing)
{
    if( !backing )
        return;
    if( backing->dat2 )
        fclose(backing->dat2);
    for( int i = 0; i < STORE_TABLES; i++ )
        if( backing->idx[i] )
            fclose(backing->idx[i]);
    ToriMem_Free(ToriMem_Assets(), backing);
}
