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
 * inline placement.
 *
 *   platform_x_worker_io.c      native (and Windows, Android): the dat2 cache
 *                               directory: its own read-only,
 *                               unbuffered handles on main_file_cache.dat2
 *                               and .idxN, so a group the game thread's JS5
 *                               client appended is seen as soon as its idx
 *                               record is; a torn or stale read fails its
 *                               sector checks and answers "not stored".
 *   platform_web_worker_io.c    the browser's C half (the read is JavaScript).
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

#endif
