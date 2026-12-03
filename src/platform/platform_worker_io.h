#ifndef PLATFORM_WORKER_IO_H
#define PLATFORM_WORKER_IO_H

/*
 * THE WORKER THREAD'S IO HARNESS: the interface. Everything a worker program
 * (taskworker/taskworker.h: the worker halves it hosts, TASKWORKER_STORE_READ)
 * does to reach persisted data goes through here, and the platform's file
 * below is the only code that does it. It reads the PERSISTED cache only --
 * what the game thread already wrote to disk or to the browser's database --
 * never the network, and never writes. The game thread's own IO harness is
 * platform_x_io.c / platform_web_io.js (platform_io.h); this is its
 * worker-thread counterpart. It runs on whichever thread runs the program: a
 * worker thread (native thread, Web Worker), or the game thread for the
 * serialized test placement (and an audio deadline's read-now).
 *
 *   platform_x_worker_io.c      native (and Windows, Android): the dat2 cache
 *                               directory: its own read-only,
 *                               unbuffered handles on main_file_cache.dat2
 *                               and .idxN, so a group the game thread's JS5
 *                               client appended is seen as soon as its idx
 *                               record is; a torn or stale read fails its
 *                               sector checks and answers "not stored".
 *   platform_web_worker_io.c    the browser's C half (the read is JavaScript).
 *   platform_worker_io_exec.c   every platform: the LOAD EXECUTOR below (the
 *                               load tasks' reads, answered from the bytes
 *                               the platform file reads; NOT_RESIDENT where
 *                               the game thread's would fetch).
 *   platform_web_worker_io.js   the browser's IndexedDB side, linked into both
 *                               modules: in a Web Worker a read-only
 *                               connection of the worker's own on the page's
 *                               "groups" store; on the page (the inline
 *                               placement) the page's own reader of it
 *                               (torirs_hostio.js readStored).
 *
 * A read answers through TaskWorker_ProgramStoreLanded: before Begin returns
 * on a disk, after an await in the browser.
 */

#include "taskworker/taskworker.h"

#include <stdint.h>

struct ToriPlatform_WorkerIO;

/* Read (table, archive, flags) for request `id`. `*backing` is the program's,
 * made on first use from `config`. */
void
ToriPlatform_WorkerIO_Read(
    struct TaskWorker_Program* program,
    struct ToriPlatform_WorkerIO** backing,
    struct TaskWorker_StoreConfig const* config,
    uint32_t id,
    int table,
    int archive,
    int flags);

/* How many batches it has made (NULL accepted: none made yet). In the
 * browser an IndexedDB transaction, however many reads it carried;
 * natively a read. */
int
ToriPlatform_WorkerIO_Batches(struct ToriPlatform_WorkerIO const* backing);

/* Close it (NULL accepted). */
void
ToriPlatform_WorkerIO_Free(struct ToriPlatform_WorkerIO* backing);

/*
 * THE GAME THREAD'S SIDE: have the writes it issued into the persisted store
 * landed where a worker reads them? A client that loaded what a worker half
 * found missing (the game thread's own reads fetch and store it) takes a MARK
 * once those loads are done, may flush, and asks the worker again only when
 * every write up to the mark has LANDED -- instead of asking at once and
 * being told "missing" again (platform_store_writes.c).
 *   ToriPlatform_StoreWriteMark()        every write issued so far (a serial)
 *   ToriPlatform_StoreWritesLanded(mark) 1 when every one up to `mark` is in
 *                                        the store a worker reads
 *   ToriPlatform_StoreFlushWrites()      commit what is queued now
 * Native: a write lands before it returns (always 1). Browser: the page's
 * IndexedDB queue (PlatformWeb_StoreWriteSerial, torirs_idb.js writeSerials).
 */
uint32_t
ToriPlatform_StoreWriteMark(void);

int
ToriPlatform_StoreWritesLanded(uint32_t mark);

void
ToriPlatform_StoreFlushWrites(void);

/*
 * THE LOAD EXECUTOR (platform_worker_io_exec.c; logs/taskq/worker_loading_path).
 *
 * What a worker program's task queue hands its reads to, as the game thread's
 * runner hands them to Platform_IO_Process: the same load tasks, the same
 * provider code and the same Assets table, over this instead of the game
 * thread's executor. The load tasks issue three kinds of read, and it serves
 * exactly those (any other kind is a contract violation and asserts):
 *
 *   TORIRS_IOK_CACHE (dat2)        the archive, decompressed, its revision and
 *                                  member ids from its table's reference
 *                                  table -- what platform_x_io.c answers, as
 *                                  an archive the consumer frees
 *                                  (RSCache_Dat2DiskArchiveFree; no LRU here:
 *                                  the provider's group cache holds a split
 *                                  group once). A KEYED read (a square's loc
 *                                  archive, IOItem_Cache::keyed) is decrypted
 *                                  with the key it carries; bytes that will not
 *                                  decrypt with it answer TORIRS_IO_ERR_BAD_KEY
 *                                  (the worker never writes, so the refusal in
 *                                  the store is the game thread's);
 *   TORIRS_IOK_REFERENCE_TABLE     the table, decoded, the consumer's;
 *   TORIRS_IOK_MAP_KEY             a square's loc key from the PERSISTED key
 *                                  store (platform/platform_map_keys.h), read
 *                                  through the same raw read as a group, at
 *                                  (TORIPLATFORM_MAP_KEYS_TABLE, mapsquare):
 *                                  natively the cache's map_keys.bin, in the
 *                                  browser the store's record. Not persisted:
 *                                  NOT_RESIDENT (Platform_IO_MapKeyPersist on
 *                                  the game thread, then ask again).
 *
 * Where the game thread's executor would FETCH -- a group its reference table
 * lists that the persisted store does not hold, or a reference table not
 * stored -- this answers TORIRS_IO_ERR_NOT_RESIDENT and fetches nothing. An
 * archive the table does not list, a table the game has no id for, or bytes
 * that will not decode answer -1, as the game thread's does. A reference table
 * it needs for an archive's metadata is read once and kept; a "not resident"
 * is never kept (the next read asks the store again).
 *
 * The bytes come through the harness's pooled reads: natively the program's
 * own unbuffered handles (answered inside Process), in the browser the
 * IndexedDB pool (answered after an await; the item is pending until then).
 * One executor per worker program (a runner); none of it is shared.
 */
struct ToriRS_IOBatch;
struct RSCache;
struct ToriPlatform_WorkerIOExec;

struct ToriPlatform_WorkerIOExecStats
{
    /* Raw reads made of the store (archives and reference tables). */
    uint32_t reads;
    /* Items answered: with the record, NOT_RESIDENT, -1. */
    uint32_t landed;
    uint32_t not_resident;
    uint32_t failed;
};

/* An executor over the persisted dat2 store at `dir` (natively; the browser's
 * store is the module's, and `dir` is a label) for a cache of `profile`. */
struct ToriPlatform_WorkerIOExec*
ToriPlatform_WorkerIOExec_New(
    char const* dir,
    struct RSCache const* profile);

/* Take this pass's batch (io->active): answer what can be answered now, mark
 * the rest pending until its read lands. */
void
ToriPlatform_WorkerIOExec_Process(
    struct ToriPlatform_WorkerIOExec* exec,
    struct ToriRS_IOBatch* io);

/* Let go of the archives it shares between the reads of a burst (a world
 * gather's loc loads all asking for the one loc group): its owner's queue
 * has drained, and nothing will ask for them again soon. */
void
ToriPlatform_WorkerIOExec_Forget(struct ToriPlatform_WorkerIOExec* exec);

/* Items still waiting on a read (0 natively once Process returns). */
int
ToriPlatform_WorkerIOExec_InFlight(struct ToriPlatform_WorkerIOExec const* exec);

struct ToriPlatform_WorkerIOExecStats
ToriPlatform_WorkerIOExec_Stats(struct ToriPlatform_WorkerIOExec const* exec);

/* Close it (NULL accepted). Nothing may be in flight. */
void
ToriPlatform_WorkerIOExec_Free(struct ToriPlatform_WorkerIOExec* exec);

/* ---- between the executor and its platform's transport -------------------- */

/* Read the raw stored container (table, archive) of the store at `dir`
 * (`*backing` made on first use) and answer `token` with
 * ToriPlatform_WorkerIOExec_Landed: inside this call natively, after an await
 * in the browser. Platform files only. Table TORIPLATFORM_MAP_KEYS_TABLE is
 * the persisted key store's record of square `archive`
 * (platform/platform_map_keys.h): natively read from the cache's
 * map_keys.bin, in the browser the store's (65536, square, 0) row. */
void
ToriPlatform_WorkerIO_ReadRaw(
    struct ToriPlatform_WorkerIO** backing,
    char const* dir,
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    int table,
    int archive);

/* The raw container for `token`: `bytes` (RSCACHE_MALLOC'd, taken) of `size`,
 * or NULL: not stored. */
void
ToriPlatform_WorkerIOExec_Landed(
    struct ToriPlatform_WorkerIOExec* exec,
    uint32_t token,
    char* bytes,
    int size);

#endif
