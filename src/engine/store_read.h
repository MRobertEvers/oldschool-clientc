#ifndef ENGINE_STORE_READ_H
#define ENGINE_STORE_READ_H

/*
 * STORE READ: how a load that does its decode on this thread gets its bytes.
 * One archive, asked of the store by a task the loader awaits:
 *
 *     TASK_AWAIT_STORE(self, provider, &self->read,
 *         TaskArchiveBytes_Key(RSCACHE_DAT2_TABLE_CONFIGS, group));
 *     archive = StoreRead_Dat2(&self->read);
 *     if( archive ) ...decode, which only reads it...
 *     StoreRead_End(&self->read);
 *
 * `read` is the loader's own storage. A read of a cache that may not be fetched
 * from here (a worker's) is counted on the loader as any such read is.
 */

#include "task/asyncio.h"
#include "task/kinds/task_archive_bytes.h"

struct CacheProvider;

struct StoreRead
{
    uint64_t key;
    struct TaskParcel* answer;
    /* `answer` as the library's archive, which borrows it. */
    struct RSCache_Dat2DiskArchive dat2;
};

/* A suspension point. `read` holds the answer, or that there is none, when the
 * task goes on. */
#define TASK_AWAIT_STORE(self, provider, read, key)                                                \
    TASK_AWAIT_TASK(self, CreateTask_StoreRead(provider, key, read))

/* The same for what `table` lists (StoreRead_TakeListing). */
#define TASK_AWAIT_STORE_LISTING(self, provider, read, table)                                      \
    TASK_AWAIT_STORE(self, provider, read, TaskArchiveBytes_ListingKey(table))

struct ToriRS_Task*
CreateTask_StoreRead(
    struct CacheProvider* provider,
    uint64_t key,
    struct StoreRead* read);

/* What reading it came to: TASK_ABSENT when the cache has no such archive (or it is
 * encrypted and nobody has its key), TASK_FAILED when the key it was read with does
 * not open it. */
enum TaskStatus
StoreRead_Status(struct StoreRead const* read);

/* What came, until StoreRead_End; NULL: the cache has no such archive. */
struct RSCache_Dat2DiskArchive*
StoreRead_Dat2(struct StoreRead* read);

/* The same as an archive of the caller's (RSCache_Dat2DiskArchiveFree), which it
 * may keep and share (RSCache_Dat2DiskArchiveRetain) but not write: `read` ends.
 * What the executor read is not copied. */
struct RSCache_Dat2DiskArchive*
StoreRead_KeepDat2(struct StoreRead* read);

/* A dat1 file's bytes, until StoreRead_End, or NULL as above. */
char*
StoreRead_Dat1(
    struct StoreRead const* read,
    int* size);

/* The archive as the named files in it (a "jagfile"), the caller's; NULL as
 * above, or it is none. */
struct RSCache_FileListDat*
StoreRead_Jagfile(struct StoreRead const* read);

/* The archive as a set of dat1 animation frames, the caller's; NULL as above. */
struct RSCache_Dat1AnimBaseFrames*
StoreRead_AnimBaseFrames(struct StoreRead const* read);

/* What a table lists, the caller's (RSCache_ReferenceTableFree); NULL: the cache
 * has no such table. `read` ends. */
struct RSCache_ReferenceTable*
StoreRead_TakeListing(struct StoreRead* read);

/* Accepts one that holds nothing. */
void
StoreRead_End(struct StoreRead* read);

#endif
