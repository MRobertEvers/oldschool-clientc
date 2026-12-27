#ifndef PLATFORM_WEB_IO_H
#define PLATFORM_WEB_IO_H

#include <stdbool.h>
#include <stdint.h>

#include <asyncio.h>

#include "platform_io_budget.h"

/*
 * The browser's platform IO executor.
 *
 * Every function here is DEFINED IN JAVASCRIPT -- platform/platform_web_io.js,
 * linked with --js-library so these symbols resolve to it. There is no C
 * implementation and no C shim forwarding into one; a shim would be a second
 * executor inside the seam, reading the queue twice, in two languages, with two
 * chances to disagree about what an item says.
 *
 * This header exists so C callers have declarations to compile against. It is
 * reached through platform/platform_io.h, which is what app.c and task_runner.h
 * actually include -- they name no platform.
 *
 * Nothing PlatformX is present in this build. platform_x_io.c is the desktop's
 * and is not compiled here, so a call that reached for it is a link error
 * rather than a name that quietly resolves to the wrong executor.
 *
 * ## The handle
 *
 * `struct PlatformWeb_IO` is declared and never defined, and never
 * dereferenced: the executor keeps its state on the JavaScript side, so what
 * crosses is an identifier. An incomplete type is how that is said in C.
 *
 * ## Answers arrive later
 *
 * A browser cannot read anything synchronously without freezing the tab, so
 * Process starts work and returns, having marked every item it could not
 * answer on the spot as pending; the answer clears the mark when it lands.
 * That is the queue's own outstanding-item contract -- the same one a JS5
 * miss uses on the desktop -- so nothing above the queue can tell which
 * executor it is talking to. No ASYNCIFY is involved, and none is
 * permitted on this lane (platform_check.mk): nothing in C is ever suspended,
 * because C hands the work over and asks later whether it is done.
 */

struct PlatformWeb_IO;
struct RSCache_Dat2Disk;
struct RSCache_Dat1Disk;

struct PlatformWeb_IO*
PlatformWeb_IO_New(void);

void
PlatformWeb_IO_Free(struct PlatformWeb_IO* px);

/* A browser opens no cache directory: the executor reads the record database
 * the cache producers fill. Both accept the call and record nothing, so the
 * client's boot reads the same on every platform. */
void
PlatformWeb_IO_InitDat2Disk(struct PlatformWeb_IO* px, struct RSCache_Dat2Disk* disk);

void
PlatformWeb_IO_InitDat1Disk(struct PlatformWeb_IO* px, struct RSCache_Dat1Disk* disk);

void
PlatformWeb_IO_InitConfigPath(struct PlatformWeb_IO* px, const char* config_path);

void
PlatformWeb_IO_InitScriptPath(struct PlatformWeb_IO* px, const char* script_path);

/*
 * Where to ask for a stored file this executor does not have.
 *
 * Accepted and recorded nowhere. The page is served BY the file server, and
 * the host IO reads every stored file relative to that same boot URL
 * (web/torirs_host.js), so a browser already knows the answer this call
 * carries and cannot be pointed somewhere else by a manifest. It exists so the
 * client's boot reads the same on every platform.
 */
void
PlatformWeb_IO_InitIoServer(struct PlatformWeb_IO* px, const char* host, int port);

void
PlatformWeb_IO_InitCacheId(
    struct PlatformWeb_IO* px,
    int epoch,
    int game,
    int revision,
    unsigned int quirks,
    const char* dir);

/*
 * A live reload rewrote archive `archive` of dat2 table `index` (the client's
 * role number) on the server: CACHE_INVALIDATE, by way of
 * CacheProvider_InvalidateArchive's hook (main.c). The web half of
 * PlatformX_IO_InvalidateArchive. platform_web_io.js drops its decoded copy
 * (the decoded-archive LRU), its resident container and its reference-table
 * memo for the index, and asks the page's host to re-prime: a fresh 255/255
 * and 255/<index> from the JS5 server, every IndexedDB-stored group of the
 * index re-validated against the new table and the rewritten ones fetched and
 * overwritten (src/web/torirs_js5.js `invalidateArchive`). Reads of the index
 * wait for that and never answer from the old bytes meanwhile.
 * PlatformWeb_IO_ArchiveInvalidateHook is the same call in the shape
 * CacheProvider_SetArchiveInvalidateHook takes (`user` is the IO handle).
 */
void
PlatformWeb_IO_InvalidateArchive(
    struct PlatformWeb_IO* px,
    int index,
    int archive);

void
PlatformWeb_IO_ArchiveInvalidateHook(
    void* user,
    int index,
    int archive);

/**
 * Answer one item immediately, or refuse.
 *
 * Always refuses here, and that is the honest reply rather than a stub: every
 * answer on this platform arrives after an await, so there is never one to hand
 * back inside the call. Process is the only way in.
 */
int
PlatformWeb_IO_LoadItem(struct PlatformWeb_IO* px, struct ToriRS_IOItem* item);

int
PlatformWeb_IO_Process(struct PlatformWeb_IO* px, struct ToriRS_IOBatch* io);

/**
 * Nothing to do: every answer on this platform lands on its own, between
 * turns of the event loop, and clears its item's `pending` as it does. Here
 * because the runner's pass has one shape on every platform.
 */
void
PlatformWeb_IO_Pump(struct PlatformWeb_IO* px);

/* ---- the frame budget (platform/platform_io_budget.h) ----
 *
 * The same calls as the desktop's, and the browser's executor keeps the
 * scope, but it HOLDS NOTHING, so it asks the ledger for nothing: its reads are answered after an
 * await, and the game-thread work it does for them -- the decompressions in
 * the promise continuations and in Process's synchronous answers -- was
 * measured at <= 1.6 ms a window across a rebuild (logs/taskq/frame1_io/
 * NOTES.md). It counts that work into the window (BudgetStats), so the
 * long_frame event and the rebuild timing say it. Expedite answers 0. */
void
PlatformWeb_IO_BudgetWindow(
    struct PlatformWeb_IO* px,
    struct Ledger* ledger);

int
PlatformWeb_IO_BudgetScope(
    struct PlatformWeb_IO* px,
    int scope);

int
PlatformWeb_IO_Expedite(
    struct PlatformWeb_IO* px,
    struct ToriRS_IOItem* item);

int
PlatformWeb_IO_BudgetHeld(struct PlatformWeb_IO const* px);

/**
 * The CRC of each reference table this client holds, for the login block
 * (the desktop's PlatformX_IO_ArchiveCrcs): `crc[i]` for disk index i, 0 for
 * an index the served master index (255/255) does not list or this client
 * holds no table for. Gathered by platform_web_io.js once the cache's
 * identity is set (InitCacheId: the master from the JS5 producer, then each
 * listed table's container as the executor reads it, from IndexedDB or the
 * wire) and kept current across live reloads. Returns the entry count (at
 * most `capacity`), or 0 with nothing written while the gather has not
 * finished or on a lane with no JS5 master to list the tables.
 */
int
PlatformWeb_IO_ArchiveCrcs(
    struct PlatformWeb_IO* px,
    uint32_t* crc,
    int capacity);

/** One field of struct PlatformIOBudgetStats, by its place in the
 *  struct (0 windows ... 11 held_now, 12 plain_items, 13 plain_us, 14 walk_us): the state is the JavaScript's. */
double
PlatformWeb_IO_BudgetStatsField(
    struct PlatformWeb_IO const* px,
    int field);

static inline void
PlatformWeb_IO_BudgetStats(
    struct PlatformWeb_IO const* px,
    struct PlatformIOBudgetStats* out)
{
    out->windows = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 0);
    out->held_total = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 1);
    out->expedited = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 2);
    out->flushed = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 3);
    out->wait_us_max = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 4);
    out->wait_windows_max = (uint32_t)PlatformWeb_IO_BudgetStatsField(px, 5);
    out->calls = (int)PlatformWeb_IO_BudgetStatsField(px, 6);
    out->items = (int)PlatformWeb_IO_BudgetStatsField(px, 7);
    out->us = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 8);
    out->call_us_max = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 9);
    out->call_items_max = (int)PlatformWeb_IO_BudgetStatsField(px, 10);
    out->held_now = (int)PlatformWeb_IO_BudgetStatsField(px, 11);
    out->plain_items = (int)PlatformWeb_IO_BudgetStatsField(px, 12);
    out->plain_us = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 13);
    out->walk_us = (uint64_t)PlatformWeb_IO_BudgetStatsField(px, 14);
}

/**
 * Can the executor still reach whatever answers its reads?
 *
 * False only when a request went unanswered. A server that says "no such file"
 * is a server that is THERE, and clears this exactly as bytes would -- the
 * distinction the plugin lane needs, since a missing manifest is the ordinary
 * case for a client with no scripts installed.
 */
int
PlatformWeb_IO_ServerReachable(struct PlatformWeb_IO* px);

/* The map key store's game-thread writes (platform_io.h, MAP KEYS;
 * platform/platform_map_keys.h), in C: the store is platform_web_api.c's,
 * persisted through the page's store by platform_web_io.js. */
int
PlatformWeb_IO_MapKeyPut(
    struct PlatformWeb_IO* px,
    int map_x,
    int map_z,
    int32_t const key[4]);

/* The executor's two archive caches, from the revision's RevConfig
 * `[memory]` (App_Init, right after PlatformWeb_IO_New): `decoded_bytes` for
 * the decoded-archive LRU (archive_lru_mb=), `resident_bytes` for the raw
 * containers kept for in-pass answers (archive_resident_mb=). Before the
 * first read; the executor refuses a cache read until it is set.
 * platform_web_io.js. */
void
PlatformWeb_IO_SetArchiveBudget(
    struct PlatformWeb_IO* px,
    uint32_t decoded_bytes,
    uint32_t resident_bytes);

/* The worker thread whose IO channel the page's executor may send large
 * detached decompressions to (platform/platform_worker_decode.h); after
 * InitCacheId. platform_web_api.c. */
struct ToriPlatform_WorkerThread;
void
PlatformWeb_IO_SetWorkerThread(
    struct PlatformWeb_IO* px,
    struct ToriPlatform_WorkerThread* thread);

/* The worker thread's IO channel's counters (PlatformX_IO_WorkerDecodeStats). */
struct ToriPlatform_WorkerDecodeStats;
bool
PlatformWeb_IO_WorkerDecodeStats(
    struct PlatformWeb_IO const* px,
    struct ToriPlatform_WorkerDecodeStats* out);

int
PlatformWeb_IO_MapKeyPersist(
    struct PlatformWeb_IO* px,
    int map_x,
    int map_z);

/* --- the frame loop's host-facing calls ---------------------------------- */
/*
 * Not part of the queue seam -- none of them takes a queue or an item -- so
 * they keep their own names and are not mapped in platform_io.h. main()'s loop
 * calls them directly, under TORIRS_PLATFORM_WEB.
 */

/** Give the asynchronous side a turn: drive the cache producer. */
void
PlatformWeb_Pump(void);

/**
 * How many reads are outstanding across every queue.
 *
 * PACING, not correctness: while reads are in flight the loop runs from the
 * event loop instead of requestAnimationFrame, because a WebSocket delivers
 * between turns of the event loop and a display-rate loop would cap delivery at
 * one round trip per frame.
 */
int
PlatformWeb_PendingTotal(void);

/**
 * The page's group writes into the persisted store as another connection to
 * it sees them (the world rebuild's worker reads through its own): returns
 * the serial of the last row queued, and *out_committed the serial through
 * which every row has committed. A reader that needs what has landed so far
 * waits until *out_committed reaches the queued serial it read. 0 and 0
 * without the store.
 */
uint32_t
PlatformWeb_StoreWriteSerial(uint32_t* out_committed);

/** Commit the queued group writes now, not after the batch window. */
void
PlatformWeb_StoreFlush(void);

/**
 * May a read block the frame that issued it?
 *
 * Kept because the loop asks; the answer here is always no, and this platform
 * has no synchronous read to suppress.
 */
void
PlatformWeb_SetBlockingReads(int allowed);

#endif
