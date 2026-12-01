#ifndef TASKWORKER_STORE_H
#define TASKWORKER_STORE_H

/*
 * The persisted store a worker program reads (taskworker.h,
 * TASKWORKER_STORE_READ): one implementation per platform, each reading only
 * what the game thread already wrote, never the network, and never writing.
 *
 *   taskworker_store_native.c   the dat2 cache directory: its own read-only,
 *                               unbuffered handles on main_file_cache.dat2
 *                               and .idxN, so a group the game thread's JS5
 *                               client appended is seen as soon as its idx
 *                               record is; a torn or stale read fails its
 *                               sector checks and answers "not stored".
 *   platform_worker_web.js      the page's IndexedDB "groups" store, through
 *                               the page's own reader (the inline placement).
 *   taskworker_worker_web.js    the same store from a Web Worker: a read-only
 *                               connection of the worker's own.
 *
 * A read answers through TaskWorker_ProgramStoreLanded: before Begin returns
 * on a disk, after an await in the browser.
 */

#include "taskworker/taskworker.h"

#include <stdint.h>

struct TaskWorker_StoreBacking;

/* Read (table, archive, flags) for request `id`. `*backing` is the program's,
 * made on first use from `config`. */
void
TaskWorkerStore_Begin(
    struct TaskWorker_Program* program,
    struct TaskWorker_StoreBacking** backing,
    struct TaskWorker_StoreConfig const* config,
    uint32_t id,
    int table,
    int archive,
    int flags);

/* Close it (NULL accepted). */
void
TaskWorkerStore_Free(struct TaskWorker_StoreBacking* backing);

#endif
