#ifndef PLATFORM_X_IO_H
#define PLATFORM_X_IO_H

#include <asyncio.h>
#include <stdbool.h>
#include <stdint.h>
#include <rscache.h>

#include "platform_io_budget.h"

struct PlatformX_IO*
PlatformX_IO_New(void);

void
PlatformX_IO_InitDat2Disk(
    struct PlatformX_IO* px,
    struct RSCache_Dat2Disk* disk);

/** Whether this executor reads a dat2 cache (PlatformX_IO_InitDat2Disk). */
bool
PlatformX_IO_HasDat2Disk(const struct PlatformX_IO* px);

/**
 * The CRC of each reference table of the dat2 cache this executor reads
 * (PlatformX_IO_HasDat2Disk must be true):
 * `crc[i]` for index i, 0 for an index it does not have, as the master index
 * its reference tables make (RSCache_MasterIndexBuild -- the 255/255 the
 * world's JS5 serves for the same cache). What the login block states
 * (ToriRS_Network_SetArchiveCrcs). Returns the entry count (highest index + 1,
 * at most `capacity`), or 0 with nothing written when its reference tables
 * do not make one (logged).
 */
int
PlatformX_IO_ArchiveCrcs(
    struct PlatformX_IO* px,
    uint32_t* crc,
    int capacity);

/*
 * The local dat1 cache. Its remote alternative -- a LostCity server answering
 * the same reads over the 2004 on-demand protocol -- is enabled through
 * platform_x_io_ondemand.h rather than from here, for the same reason the JS5
 * attachment lives in platform_x_io_js5.h: App and TaskRunner see one IO
 * interface, and where the bytes come from is the executor's business.
 */
void
PlatformX_IO_InitDat1Disk(
    struct PlatformX_IO* px,
    struct RSCache_Dat1Disk* disk);

void
PlatformX_IO_InitConfigPath(
    struct PlatformX_IO* px,
    const char* config_path);

void
PlatformX_IO_InitScriptPath(
    struct PlatformX_IO* px,
    const char* script_path);

/**
 * @brief Where to ask for a stored file this disk does not have.
 *
 * The second leg of every stored-file read: the plugin manifest, the plugin
 * scripts it names, and each shipped plugin asset as a plugin asks for it.
 * TORIRS_IO_SERVER takes precedence, and an empty host says nothing rather
 * than turning the fallback off.
 */
void
PlatformX_IO_InitIoServer(
    struct PlatformX_IO* px,
    const char* host,
    int port);

/**
 * Name the cache this client reads from: the identity a boot manifest states,
 * plus the directory it lives in.
 *
 * A synchronous backend does not need telling which disk to read — it was
 * handed the open disk. What it records is the DIRECTORY, because that is
 * where the cache's derived records live (TORIRS_IOK_DERIVED_READ / _WRITE,
 * asyncio.h): `<dir>.derived/`, the directory's sibling with trailing
 * separators stripped first, never a path inside it. TORIRS_DERIVED_DIR=<root>,
 * read here (once per call, at boot), moves them to `<root>/<basename of
 * dir>/`. An empty `dir`, ".", or ".." stores no derived records at all:
 * reads answer absent and writes fail. Call it again to move the location.
 */
struct RSCache_Rev;

/** The cache revision the client picked (app_wide_ids_settle: the identity's
 *  table, or osrs243_<set> for a wide-id cache; docs/PACK_REVCONFIG.md, "Wide
 *  ids on the client"), for the decode workers' profile; NULL keeps the
 *  identity's. After InitCacheId. */
void
PlatformX_IO_InitCacheRevision(
    struct PlatformX_IO* px,
    const struct RSCache_Rev* rev);

void
PlatformX_IO_InitCacheId(
    struct PlatformX_IO* px,
    int epoch,
    int game,
    int revision,
    unsigned int quirks,
    const char* dir);

void
PlatformX_IO_Free(struct PlatformX_IO* px);

/**
 * What the executor did with derived records this session: the IO half of
 * the CS2 jit cache's cost (docs/archive/2026-11/CS2_JIT.md section 5). Counted always; the
 * nanoseconds are two clock reads per derived item, and there are a handful
 * of those per session.
 */
struct PlatformX_IO_DerivedStats
{
    int reads;        /* DERIVED_READ items answered */
    int read_misses;  /* of those, answered absent (no record, no location) */
    int64_t read_bytes;
    uint64_t read_ns; /* inside LoadItem */
    int writes;       /* DERIVED_WRITE items answered */
    int write_failures;
    int64_t write_bytes;
    uint64_t write_ns;
};

void
PlatformX_IO_DerivedStats(
    struct PlatformX_IO const* px,
    struct PlatformX_IO_DerivedStats* out);

/**
 * The directory derived records go to, as InitCacheId resolved it, or NULL
 * when there is none (no InitCacheId yet, or an empty / "." directory).
 * Borrowed; valid until the next InitCacheId or Free.
 */
char const*
PlatformX_IO_DerivedDir(struct PlatformX_IO const* px);

/*
 * THE MAP KEY STORE's two game-thread calls (platform/platform_map_keys.h;
 * the reads go through the queue, TORIRS_IOK_MAP_KEY).
 *
 * MapKeyPut: square (map_x, map_z)'s loc key as a server's REBUILD sent it
 * (SENT: a key loaded for this cache beats it). Persisted when it changes the
 * square's effective key. Returns 1 when it did; 0 when it changed nothing,
 * or the cache does not encrypt its map locs (no store: nothing to open).
 *
 * MapKeyPersist: make sure the square's effective key is in the persisted
 * store (what a worker reads), for a worker that answered NOT_RESIDENT for
 * it. 1: it is there now; 0: the platform knows no key for the square (or
 * cannot write one), and asking the worker again will not help.
 */
int
PlatformX_IO_MapKeyPut(
    struct PlatformX_IO* px,
    int map_x,
    int map_z,
    int32_t const key[4]);

int
PlatformX_IO_MapKeyPersist(
    struct PlatformX_IO* px,
    int map_x,
    int map_z);

/*
 * A live reload rewrote (index, archive) on the server (CACHE_INVALIDATE, by
 * way of CacheProvider_InvalidateArchive's hook): drop the decompressed copy
 * from the archive LRU and re-prime the JS5 client's reference table for the
 * index, so the next read fetches the rebuilt archive instead of re-serving
 * the stored one. PlatformX_IO_ArchiveInvalidateHook is the same call in the
 * shape CacheProvider_SetArchiveInvalidateHook takes (`user` is the IO).
 */
void
PlatformX_IO_InvalidateArchive(
    struct PlatformX_IO* px,
    int index,
    int archive);

void
PlatformX_IO_ArchiveInvalidateHook(
    void* user,
    int index,
    int archive);

/** Whether an invalidated index's new reference table is still on its way
 *  (CacheProvider_SetArchiveReprimeHook's shape; `user` is the IO). */
int
PlatformX_IO_ArchiveReprimePendingHook(
    void* user,
    int index);

/** Call `hook(user)` after every tick of the JS5 link: the provider's
 *  CacheProvider_ArchiveReprimeTick, which fires the re-prime trigger a
 *  world gather waits on once the table has landed. NULL: nothing. */
void
PlatformX_IO_SetReprimeTickHook(
    struct PlatformX_IO* px,
    void (*hook)(void* user),
    void* user);

/** Where the client's frame count lives (App's FrameClockSerial run_once):
 *  what TORIRS_IO_DEFER_FRAMES counts in (platform_x_io.c). An executor
 *  never told has no frames and defers no read by frames. */
/* The worker thread (platform/platform_worker_thread.h) whose IO channel
 * this executor may send large detached decompressions to
 * (platform/platform_worker_decode.h). After InitDat2Disk; a JS5-backed or
 * dat1 executor ignores it. */
struct ToriPlatform_WorkerThread;
void
PlatformX_IO_SetWorkerThread(
    struct PlatformX_IO* px,
    struct ToriPlatform_WorkerThread* thread);

/* The worker thread's IO channel's counters, into `out`: false while there is
 * no channel (no thread given, a dat1 or JS5 executor, or no read has gone
 * yet). A read of counters it keeps anyway: the client monitor's. */
struct ToriPlatform_WorkerDecodeStats;
bool
PlatformX_IO_WorkerDecodeStats(
    struct PlatformX_IO const* px,
    struct ToriPlatform_WorkerDecodeStats* out);

void
PlatformX_IO_SetFrameSource(
    struct PlatformX_IO* px,
    uint64_t const* frames);

/* ---- the frame budget (platform/platform_io_budget.h) ---- */

/** Open a window of `budget_us` of executor time for BUDGETED answers (0: no
 *  budget, nothing is held). The last window's counts are dropped. */
void
PlatformX_IO_BudgetWindow(
    struct PlatformX_IO* px,
    uint64_t budget_us);

/** Who is asking from here on (enum Platform_IO_Scope); returns the scope it
 *  replaces, for the caller to put back. */
int
PlatformX_IO_BudgetScope(
    struct PlatformX_IO* px,
    int scope);

/** Answer `item` now if it is held; 1 when it was. */
int
PlatformX_IO_Expedite(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item);

/** The clock the budget reads, in microseconds (a test's; the window's by
 *  default). */
void
PlatformX_IO_SetBudgetClock(
    struct PlatformX_IO* px,
    uint64_t (*now_us)(void* ud),
    void* ud);

/** Which reads the budget may hold: `may_hold` is asked of each read the
 *  BUDGETED scope would hold, and a read it answers 0 for is answered as
 *  asked. The owner's (the App's: app_io_may_hold); none: every cache read. */
void
PlatformX_IO_SetHoldFilter(
    struct PlatformX_IO* px,
    int (*may_hold)(
        void* ud,
        struct ToriRS_IOItem const* item),
    void* ud);

/** How many reads are held. */
int
PlatformX_IO_BudgetHeld(struct PlatformX_IO const* px);

void
PlatformX_IO_BudgetStats(
    struct PlatformX_IO const* px,
    struct PlatformIOBudgetStats* out);

int
PlatformX_IO_LoadItem(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item);

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IOBatch* io);

/**
 * Give the remote sources a turn, and land every parked read that has come
 * back: its item is filled and its `pending` count reaches 0. Nothing to do
 * on a cache with no remote backing -- a disk read was answered inside
 * Process and never parked.
 */
void
PlatformX_IO_Pump(struct PlatformX_IO* px);

/**
 * Can this backend still reach whatever answers its reads?
 *
 * Every browser lane can answer no — the wire one because every read crosses to
 * the IO server, the IndexedDB one because a read the local database misses
 * goes on to ask the same server for it. The desktop answers yes always, and
 * that is not a stub standing in for an unimplemented check: nothing sits
 * between it and its disk, so it has no server to be down, and a caller that
 * read "no server" as "server down" would switch off half the client on every
 * desktop build.
 *
 * This reports the TRANSPORT, not the file. A read that fails because the
 * server has no such path leaves this at yes — it proves the server is there —
 * which is exactly the distinction the plugin lane needs: a missing plugin
 * manifest is the ordinary case for a client with no scripts installed (see
 * task_plugin_io.c) and must never read as an outage.
 */
int
PlatformX_IO_ServerReachable(struct PlatformX_IO* px);

/**
 * The folder chooser a `files/pick_folder` item opens (platform_x_io.c
 * answer_files_item). Fills `out` and returns 1 when a folder was chosen, 0
 * when the player cancelled, -1 when there is no chooser to show.
 *
 * Set by a window layer that owns one -- macOS's NSOpenPanel lives in
 * Objective-C (platform_macos_dialogs.m), which this file is not. With none
 * set the executor uses its own: SHBrowseForFolder on Windows, zenity or
 * kdialog elsewhere.
 */
typedef int (*PlatformX_IO_FolderPickerFn)(
    char const* start,
    char* out,
    int out_size);
void
PlatformX_IO_SetFolderPicker(PlatformX_IO_FolderPickerFn picker);

#endif
