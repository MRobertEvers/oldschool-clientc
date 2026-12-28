#include "telemetry/telemetry.h"
#include "platform_x_io.h"
#include "rscache_packrevconfig.h"
#include "mem/torirs_mem.h"
#include "perf/long_frame.h"
/*
 * Two remote cache backings, two flags, because two callers want different
 * halves. JS5 is the dat2 one and drags in the SDL2 clock its pump is paced
 * by; on-demand is the dat1 one and needs nothing but a socket. io_server
 * wants the second without the first -- it PROXIES a LostCity cache to the
 * browser, which is the whole reason it links this file -- so a single flag
 * naming "every networked source" cannot express what it is asking for.
 */
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
#include "platform_x_io_js5.h"
#include "platform_x_io_js5_cache.h"
#include "platform_window.h"
#endif
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
#include "platform_x_io_ondemand.h"
#include "platform_x_io_jag.h"
#endif

#include "asyncio.h"
#include "platform/platform_x_http.h"

/* The launch service's items (raid seam37; see answer_launch_item). These
 * three lines belong in platform_x_io.h, which is outside that seam's files:
 * main.c repeats the prototype. */
#define PLATFORM_X_IO_LAUNCH_PREFIX "launch/"
typedef char* (*PlatformX_IO_LaunchAnswerFn)(
    void* context, char const* verb, char const* body, int body_size, int* out_size);
void PlatformX_IO_SetLaunchAnswer(PlatformX_IO_LaunchAnswerFn answer, void* context);

/* The account server's items (game/task_accounts_io.h; see answer_auth_item). */
#define PLATFORM_X_IO_AUTH_PREFIX "auth/"

/* The player's files, as a folder (see answer_files_item). */
#define PLATFORM_X_IO_FILES_PREFIX "files/"


#include <assert.h>
#include <rscache.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <sys/stat.h>
#include "log/torirs_log.h"
#include "platform/platform_map_keys.h"

/* The worker thread's IO channel: the client's executor only (the IO server,
 * the website and the tools link this file without the worker). */
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
#define TORIRS_PLATFORM_X_IO_WORKER_DECODE 1
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_thread.h"
#include "dat2disk.h"
#include "rscache_alloc.h"
#else
#define TORIRS_PLATFORM_X_IO_WORKER_DECODE 0
#endif

#include <errno.h>
#include <time.h>

#if !defined(_WIN32)
#include <dirent.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#ifdef _WIN32
#include <direct.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <process.h>
#endif

/*
 * LRU of decompressed dat2 archives. Group archives (configs, texture defs)
 * are requested once per contained id; without this every request re-runs
 * bzip2 on the whole group (interface 100 spent ~6s decompressing the obj
 * config group 219 times). Hits return a deep copy because callers own and
 * free the archive they receive.
 */
#define DAT2_ARCHIVE_CACHE_SLOTS 32
/*
 * How many of those slots hold an archive unless told otherwise.
 *
 * Four was measured on a BOOT, where a group is requested once per id it
 * contains and the repeat run is a burst rather than a long tail. In play the
 * tail is what matters: a rebuild reads the loc, underlay, overlay, sequence
 * and texture groups, an interface opening reads enums, structs, params and
 * sprites, an inventory update reads the obj group, and with four slots those
 * evict each other inside one frame. The loser is bzip2'd again on its next
 * touch -- 0.6 MB compressed for the loc or obj group -- which is the stutter
 * behind doors, item icons and first-open interfaces. Eight holds a rebuild's
 * set with room for the UI's. Raise it with TORIRS_DAT2_ARCHIVE_SLOTS (up to
 * DAT2_ARCHIVE_CACHE_SLOTS) for a workload that keeps more groups open; the
 * split-group cache above it (DAT2_GROUP_CACHE_BUDGET) has the same story.
 */
#define DAT2_ARCHIVE_CACHE_SLOTS_DEFAULT 8

struct Dat2ArchiveCacheSlot
{
    struct RSCache_Dat2DiskArchive* archive;
    uint64_t last_used;
};

/*
 * A read parked on a remote source.
 *
 * One table for both remote backings, because to the queue they are the same
 * thing: an item whose answer is coming later. `archive`/`group` are the
 * source's own address -- the resolved JS5 archive and group, or the dat1
 * table and the resolved archive id -- so servicing never re-resolves.
 *
 * Grown, not fixed. The fixed 64 it replaced was a ceiling on how much of the
 * client's work could be on the wire at once, and the executor now hands over
 * a whole region's reads in one pass; past the ceiling every further read was
 * FAILED outright ("pending IO table full"), which read as a corrupt cache.
 */
enum RemoteSource
{
    REMOTE_SOURCE_JS5 = 1,
    REMOTE_SOURCE_ON_DEMAND = 2,
    /* One row per group of a PREFETCH item, all naming the same item, whose
     * pending count is the number of rows left. No row loads anything: the
     * group is in the disk the JS5 client filled, which is all a prefetch
     * asked for. */
    REMOTE_SOURCE_JS5_PREFETCH = 3,
    /* A local disk read held back TORIRS_IO_DEFER_MS (io_defer_ms) or
     * TORIRS_IO_DEFER_FRAMES (io_defer_frames): answered by the first Pump at
     * or after both `due_ms` and `due_frame`. */
    REMOTE_SOURCE_DEFERRED = 4,
};

struct RemotePendingItem
{
    int in_use;
    int source;
    /* The item this row answers into. It lives in its task, which the runner
     * will not resume, and so cannot free, while the item is pending. */
    struct ToriRS_IOItem* item;
    int archive;
    int group;
    /* REMOTE_SOURCE_DEFERRED only: when it may be answered (0: no bound). */
    uint64_t due_ms;
    uint64_t due_frame;
};

#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
/* A read whose decompression went to the worker thread: its item, and the
 * raw container kept for the inline fallback. */
struct WorkerDecodeRow
{
    uint32_t token;
    struct ToriRS_IOItem* item;
    struct RSCache_Dat2DiskArchive* raw;
    int table_id;
    int archive_id;
};
#endif

struct PlatformX_IO
{
    struct RSCache_Dat2Disk* dat2_disk;
    struct RSCache_Dat1Disk* dat1_disk;
    char* config_dir;
    char* script_dir;

    struct Dat2ArchiveCacheSlot archive_cache[DAT2_ARCHIVE_CACHE_SLOTS];
    /* Slots actually used, <= DAT2_ARCHIVE_CACHE_SLOTS. The array stays a fixed
     * member (it is 8 bytes a slot); only how many of them are allowed to hold
     * an archive is tunable, because the archives are what cost megabytes. */
    int archive_cache_slots;
    uint64_t archive_cache_clock;

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
    struct PlatformXIOJs5Cache* js5;
#endif
    /* Told after every tick of the JS5 link (PlatformX_IO_SetReprimeTickHook):
     * the provider fires its re-prime trigger when the table it waits for
     * has landed. */
    void (*reprime_tick)(void* user);
    void* reprime_tick_user;
    /* The client's frame count (PlatformX_IO_SetFrameSource): what a
     * TORIRS_IO_DEFER_FRAMES deferral counts in. NULL: no frames, so no
     * frame deferral on this executor. */
    uint64_t const* frames;
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    /* The worker thread's IO channel (platform_worker_decode.h), NULL when
     * none was given (PlatformX_IO_SetWorkerThread); the batch being
     * processed (its needed_now); the reads parked on the thread. */
    struct ToriPlatform_WorkerThread* worker_thread;
    /* The identity InitCacheId named (the disk's own profile may be set
     * later than the boot's first reads). */
    struct RSCache cache_profile;
    struct ToriPlatform_WorkerDecode* worker_decode;
    struct ToriRS_IOBatch* current_io;
    struct WorkerDecodeRow* worker_rows;
    int worker_rows_count;
    int worker_rows_cap;
#endif
    /* Reads parked on either remote source. @see RemotePendingItem. */
    struct RemotePendingItem* pending;
    int pending_count;
    int pending_cap;
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    /* The dat1 counterpart of dat2's js5 client: the cache lives on a LostCity
     * server rather than on this machine. Set instead of dat1_disk, never
     * beside it. */
    struct PlatformXIOOnDemand* dat1_on_demand;
#endif

    /*
     * Where stored_file_read's second leg asks, or "" for a client that has no
     * io_server and should not go looking for one.
     *
     * From TORIRS_IO_SERVER (`host` or `host:port`). An environment variable
     * rather than a manifest key because it is a property of the DEPLOYMENT --
     * the same manifest is run from a full tree on a developer's machine and
     * from a bare binary beside a server -- and those two want different
     * answers from one file.
     */
    char io_server_host[256];
    /* Set when TORIRS_IO_SERVER named it, so a later manifest does not. */
    int io_server_from_env;
    int io_server_port;

    /* Set when that second leg found nobody home. Stays zero for a client with
     * no io_server configured, which then answers "reachable" always -- true,
     * because it has nothing it could fail to reach. */
    int transport_down;

    /* Where derived records live (PlatformX_IO_InitCacheId): `<cache
     * dir>.derived` or `<TORIRS_DERIVED_DIR>/<basename>`, NET. NULL: none. */
    char* derived_dir;
    struct PlatformX_IO_DerivedStats derived_stats;
    /* One log line per session for each kind of derived failure. */
    int derived_read_logged;
    int derived_write_logged;

    /* THE MAP KEY STORE (platform/platform_map_keys.h), made by InitCacheId
     * for a cache whose map locs are encrypted, NULL for every other; and its
     * persisted file (empty: the cache has no derived directory). */
    struct ToriPlatform_MapKeys* map_keys;
    char map_keys_path[TORIRS_IOITEM_MAX_PATH * 4];
    /* THE FRAME BUDGET (platform/platform_io_budget.h): the frame's ledger,
     * the owner's (NULL: none, nothing is held), who is asking (enum
     * Platform_IO_Scope), and the reads held, oldest first, in a ring. */
    struct Ledger* ledger;
    /* When the last BUDGETED call of the window returned (0: none since the
     * window or the scope changed): the walk from there to the next one, for
     * the counts (budget_note_walk). The ledger charges it by itself. */
    uint64_t budget_last_exit_us;
    /* The clock of the counts (PlatformX_IO_SetBudgetClock): the window's, by
     * default; a test's own counter. */
    uint64_t (*budget_clock)(void* ud);
    void* budget_clock_ud;
    /* The owner's word on which reads may be held (PlatformX_IO_SetHoldFilter):
     * asked only in the BUDGETED scope, of a read the budget would hold. */
    int (*hold_filter)(void* ud, struct ToriRS_IOItem const* item);
    void* hold_filter_ud;
    int budget_scope;
    uint32_t budget_window;
    struct PlatformXIOHeld* held;
    int held_head;
    int held_count;
    int held_cap;
    /* Of the held reads, those read and not yet unpacked, the oldest first. */
    struct PlatformXIOUnpacking* unpacking;
    int unpacking_count;
    /* The next step is the oldest's, whatever is smaller. */
    int unpacking_oldest_next;
    struct PlatformIOBudgetStats budget_stats;
};

/* A read the budget holds: the item, and when it was first held. */
struct PlatformXIOHeld
{
    struct ToriRS_IOItem* item;
    /* The batch it was asked in (its needed_now: whether it may go to the
     * worker thread's IO subsystem when the window serves it). */
    struct ToriRS_IOBatch* io;
    uint64_t since_us;
    uint32_t since_window;
};

/* How many archives may be read ahead of their unpacking: a large one does not
 * keep the small ones behind it waiting. */
#define BUDGET_UNPACKING_MAX 4

/* A held read whose bytes are here. */
struct PlatformXIOUnpacking
{
    struct PlatformXIOHeld held;
    int table_id;
    int archive_id;
    /* The stored container, which `unpack` reads. Both NULL: a row before this one
     * unpacks the same archive, and this read is answered with it. */
    struct RSCache_Dat2DiskArchive* raw;
    struct RSCache_Unpack* unpack;
    /* As first told, less what was asked for. */
    uint64_t work_left;
};

static void
budget_unpacking_free(struct PlatformX_IO* px);
static void
budget_service(struct PlatformX_IO* px);
static void
budget_note_walk(struct PlatformX_IO* px);
static void
budget_note_exit(struct PlatformX_IO* px);


/* TORIRS_DAT2_ARCHIVE_SLOTS narrows the LRU without a rebuild. An unusable
 * value falls back to the compiled default rather than asserting: this reads a
 * user's environment, not a caller's argument. */
static int
dat2_archive_cache_slots(void)
{
    char const* env = getenv("TORIRS_DAT2_ARCHIVE_SLOTS");
    long n;

    if( !env || env[0] == '\0' )
        return DAT2_ARCHIVE_CACHE_SLOTS_DEFAULT;
    n = strtol(env, NULL, 10);
    if( n < 1 || n > DAT2_ARCHIVE_CACHE_SLOTS )
        return DAT2_ARCHIVE_CACHE_SLOTS_DEFAULT;
    return (int)n;
}

struct PlatformX_IO*
PlatformX_IO_New(void)
{
    struct PlatformX_IO* px = ToriMem_Calloc(ToriMem_Net(), 1, sizeof(struct PlatformX_IO));
    char const* server = getenv("TORIRS_IO_SERVER");

    px->archive_cache_slots = dat2_archive_cache_slots();

    /* `host` or `host:port`; the port defaults to io_server's own. Parsed here
     * rather than at each use so an unparseable value fails once, visibly, at
     * startup instead of once per read. */
    px->io_server_port = 8088;
    if( server && server[0] )
    {
        char const* colon = strrchr(server, ':');
        if( colon && colon[1] )
        {
            int port = atoi(colon + 1);
            size_t host_len = (size_t)(colon - server);
            if( port > 0 && port <= 65535 && host_len < sizeof(px->io_server_host) )
            {
                memcpy(px->io_server_host, server, host_len);
                px->io_server_host[host_len] = '\0';
                px->io_server_port = port;
            }
        }
        else
            snprintf(px->io_server_host, sizeof(px->io_server_host), "%s", server);

        if( px->io_server_host[0] )
        {
            /* Remembered so a manifest cannot overwrite a deliberate one-off.
             * TORIRS_IO_SERVER is what someone reaches for to point a client
             * at a different server for one run; a manifest read afterwards
             * would silently undo that. */
            px->io_server_from_env = 1;
            TORIRS_REPORT("io: files not found locally will be asked of %s:%d\n",
                px->io_server_host,
                px->io_server_port);
        }
    }
    return px;
}

/*
 * Where to ask for a file this disk does not have.
 *
 * Called after the boot manifest is read, so a world can state its own file
 * server the way it states its game server. TORIRS_IO_SERVER wins: it is the
 * older spelling and the one a one-off debugging run uses, and a manifest
 * quietly overriding it would make that run lie about which server answered.
 *
 * An empty host is "say nothing", not "turn it off" -- the manifest simply had
 * no opinion, and a value from the environment stands.
 */
void
PlatformX_IO_InitIoServer(struct PlatformX_IO* px, const char* host, int port)
{
    assert(px);

    if( px->io_server_from_env )
        return;
    assert(host);
    if( !host[0] )
        return;

    snprintf(px->io_server_host, sizeof(px->io_server_host), "%s", host);
    if( port > 0 && port <= 65535 )
        px->io_server_port = port;

    TORIRS_REPORT("io: files not found locally will be asked of %s:%d\n",
        px->io_server_host,
        px->io_server_port);
}

void
PlatformX_IO_InitDat2Disk(
    struct PlatformX_IO* px,
    struct RSCache_Dat2Disk* disk)
{
    assert(px);
    assert(disk);
    px->dat2_disk = disk;
}

bool
PlatformX_IO_HasDat2Disk(const struct PlatformX_IO* px)
{
    assert(px);
    return px->dat2_disk != NULL;
}

int
PlatformX_IO_ArchiveCrcs(
    struct PlatformX_IO* px,
    uint32_t* crc,
    int capacity)
{
    char err[512];
    size_t size = 0;
    uint32_t master_crc = 0;
    uint8_t* master;
    int count;

    assert(px);
    assert(crc);
    assert(capacity > 0);
    assert(px->dat2_disk);
    master = RSCache_MasterIndexBuild(px->dat2_disk, &size, &master_crc, err, sizeof(err));
    if( !master )
    {
        TORIRS_LOG("login: no reference-table CRCs to state: %s\n", err);
        return 0;
    }
    /* [0] compression, [1..4] length, then (crc, version) per index. */
    count = size > 5 ? (int)((size - 5) / 8) : 0;
    if( count > capacity )
        count = capacity;
    for( int i = 0; i < count; i++ )
    {
        uint8_t const* e = master + 5 + 8 * (size_t)i;

        crc[i] = (uint32_t)e[0] << 24 | (uint32_t)e[1] << 16 | (uint32_t)e[2] << 8 | e[3];
    }
    RSCache_MasterIndexFree(master);
    return count;
}

void
PlatformX_IO_InitDat1Disk(
    struct PlatformX_IO* px,
    struct RSCache_Dat1Disk* disk)
{
    assert(px);
    assert(disk);
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    /* One dat1 source. The remote one refuses an open disk from its side;
     * this is the same rule read the other way round. */
    assert(!px->dat1_on_demand);
#endif
    px->dat1_disk = disk;
}

void
PlatformX_IO_InitConfigPath(
    struct PlatformX_IO* px,
    const char* config_path)
{
    assert(px);
    assert(config_path);
    ToriMem_Free(ToriMem_Net(), px->config_dir);
    px->config_dir = ToriMem_Strdup(ToriMem_Net(), config_path);
}

void
PlatformX_IO_InitScriptPath(
    struct PlatformX_IO* px,
    const char* script_path)
{
    assert(px);
    assert(script_path);
    ToriMem_Free(ToriMem_Net(), px->script_dir);
    px->script_dir = ToriMem_Strdup(ToriMem_Net(), script_path);
}

/*
 * The identity is not recorded: this backend was given the open disk itself.
 * The DIRECTORY is, because derived records are kept beside it (the header),
 * and the identity decides whether this cache needs map keys: for one whose
 * map locs are encrypted the key store is made here, with the LOADED keys of
 * `<dir>/xteas.json` when the lane ships one (platform/platform_map_keys.h).
 */
/*
 * The cache revision the client picked (app_wide_ids_settle): the decode
 * workers decode with the same tables as the game thread. After InitCacheId.
 */
void
PlatformX_IO_InitCacheRevision(
    struct PlatformX_IO* px,
    const struct RSCache_Rev* rev)
{
    assert(px);
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    if( rev )
        px->cache_profile = RSCache_ProfileFromRev(rev);
#else
    (void)rev;
#endif
}

void
PlatformX_IO_InitCacheId(
    struct PlatformX_IO* px,
    int epoch,
    int game,
    int revision,
    unsigned int quirks,
    const char* dir)
{
    char trimmed[TORIRS_IOITEM_MAX_PATH * 2];
    char resolved[TORIRS_IOITEM_MAX_PATH * 4];
    char const* root;
    char const* base;
    size_t len;

    assert(px);

    ToriPlatform_MapKeys_Free(px->map_keys);
    px->map_keys = NULL;
    px->map_keys_path[0] = '\0';
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    px->cache_profile = RSCache_ProfileForIdentity(game, epoch, revision, quirks);
#endif
    if( dir )
    {
        struct RSCache probe = RSCache_ProfileForIdentity(game, epoch, revision, quirks);

        if( RSCache_MapLocsEncrypted(&probe) )
        {
            char keys_path[TORIRS_IOITEM_MAX_PATH * 4];
            int loaded;

            px->map_keys = ToriPlatform_MapKeys_New();
            snprintf(keys_path, sizeof(keys_path), "%s/xteas.json", dir);
            loaded = ToriPlatform_MapKeys_LoadFile(px->map_keys, keys_path);
            if( loaded < 0 )
                TORIRS_ERR("io: no map keys at %s (only a server's REBUILD keys will open map locs)\n",
                           keys_path);
            else
                TORIRS_LOG("io: %d map keys loaded from %s\n", loaded, keys_path);
            if( !ToriPlatform_MapKeys_FilePath(dir, px->map_keys_path, sizeof(px->map_keys_path)) )
                px->map_keys_path[0] = '\0';
        }
    }

    ToriMem_Free(ToriMem_Net(), px->derived_dir);
    px->derived_dir = NULL;
    /* "No directory" is a documented state of the manifest (a remote-only
     * lane), not a caller's mistake: it simply means no derived records. */
    /* null-sentinel: no directory: a remote-only lane */
    if( !dir )
        return;
    snprintf(trimmed, sizeof(trimmed), "%s", dir);
    len = strlen(trimmed);
    while( len > 1 && (trimmed[len - 1] == '/' || trimmed[len - 1] == '\\') )
        trimmed[--len] = '\0';
    base = trimmed;
    for( char const* scan = trimmed; *scan; scan++ )
        if( *scan == '/' || *scan == '\\' )
            base = scan + 1;
    if( len == 0 || strcmp(base, ".") == 0 || strcmp(base, "..") == 0 || base[0] == '\0' )
        return;

    /* Read here, once per call at boot, rather than through a TORIRS_ENV_KNOB:
     * a knob caches its first answer for the process, and the derived-IO
     * test moves the location within one process. */
    root = getenv("TORIRS_DERIVED_DIR");
    if( root && root[0] )
        snprintf(resolved, sizeof(resolved), "%s/%s", root, base);
    else
        snprintf(resolved, sizeof(resolved), "%s.derived", trimmed);
    px->derived_dir = ToriMem_Strdup(ToriMem_Net(), resolved);
}

void
PlatformX_IO_DerivedStats(
    struct PlatformX_IO const* px,
    struct PlatformX_IO_DerivedStats* out)
{
    assert(px);
    assert(out);
    *out = px->derived_stats;
}

char const*
PlatformX_IO_DerivedDir(struct PlatformX_IO const* px)
{
    assert(px);
    return px->derived_dir;
}

void
PlatformX_IO_Free(struct PlatformX_IO* px)
{
    if( !px )
        return;

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
    PlatformXIOJs5Cache_Free(px->js5);
#endif
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    PlatformXIOOnDemand_Free(px->dat1_on_demand);
#endif
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    /* At exit a read may still be out: its task is gone with its queue. */
    for( int i = 0; i < px->worker_rows_count; i++ )
        RSCache_Dat2DiskArchiveFree(px->worker_rows[i].raw);
    ToriMem_Free(ToriMem_Net(), px->worker_rows);
    if( px->worker_decode && TORI_TELEM_ON(WORKER) &&
        (ToriPlatform_WorkerDecode_Stats(px->worker_decode).sent > 0 ||
         ToriTelemetry_Level(TORI_TELEM_SRC_WORKER) > 0) )
        ToriPlatform_WorkerDecode_Report(px->worker_decode, "exit");
    ToriPlatform_WorkerDecode_Free(px->worker_decode);
#endif
    ToriMem_Free(ToriMem_Net(), px->pending);
    ToriMem_Free(ToriMem_Net(), px->held);
    budget_unpacking_free(px);
    for( int i = 0; i < DAT2_ARCHIVE_CACHE_SLOTS; i++ )
        RSCache_Dat2DiskArchiveFree(px->archive_cache[i].archive);
    ToriMem_Free(ToriMem_Net(), px->config_dir);
    ToriMem_Free(ToriMem_Net(), px->script_dir);
    ToriPlatform_MapKeys_Free(px->map_keys);
    ToriMem_Free(ToriMem_Net(), px->derived_dir);
    ToriMem_Free(ToriMem_Net(), px);
}

/*
 * The archive cache LENDS its archives: a request that hits gets the cached
 * archive itself with a holder added (RSCache_Dat2DiskArchiveRetain), and
 * the task's RSCache_Dat2DiskArchiveFree is that holder letting go. It used
 * to hand out a full copy per request, which at world entry meant the
 * 2.5 MB loc config group copied once for each of ~1,000 loc lookups
 * waiting on the platform at the same time -- 2.7 GB live, and on a phone
 * the low-memory killer. Consumers read the archive only, so sharing is
 * sound; the cache's own hold is released by eviction like any other.
 */

static struct RSCache_Dat2DiskArchive*
dat2_archive_cache_get(
    struct PlatformX_IO* px,
    int table_id,
    int archive_id)
{
    for( int i = 0; i < px->archive_cache_slots; i++ )
    {
        struct Dat2ArchiveCacheSlot* slot = &px->archive_cache[i];
        if( slot->archive && slot->archive->table_id == table_id &&
            slot->archive->archive_id == archive_id )
        {
            slot->last_used = ++px->archive_cache_clock;
            return slot->archive;
        }
    }
    return NULL;
}

/* Takes ownership of `archive` (evicting the LRU slot's entry if needed). */
static void
dat2_archive_cache_put(
    struct PlatformX_IO* px,
    struct RSCache_Dat2DiskArchive* archive)
{
    struct Dat2ArchiveCacheSlot* lru = &px->archive_cache[0];
    for( int i = 0; i < px->archive_cache_slots; i++ )
    {
        struct Dat2ArchiveCacheSlot* slot = &px->archive_cache[i];
        if( !slot->archive )
        {
            lru = slot;
            break;
        }
        if( slot->last_used < lru->last_used )
            lru = slot;
    }
    RSCache_Dat2DiskArchiveFree(lru->archive);
    lru->archive = archive;
    lru->last_used = ++px->archive_cache_clock;
}

void
PlatformX_IO_InvalidateArchive(
    struct PlatformX_IO* px,
    int index,
    int archive)
{
    int dropped = 0;

    assert(px);
    assert(index >= 0);
    assert(index < 255);
    assert(archive >= 0);
    /* The decompressed copy: released, not freed -- a task still holding it
     * (the cache lends, see above) keeps it until its own Free. */
    for( int i = 0; i < px->archive_cache_slots; i++ )
    {
        struct Dat2ArchiveCacheSlot* slot = &px->archive_cache[i];
        if( !slot->archive || slot->archive->table_id != index ||
            slot->archive->archive_id != archive )
            continue;
        RSCache_Dat2DiskArchiveFree(slot->archive);
        slot->archive = NULL;
        slot->last_used = 0;
        dropped++;
    }
    {
        const char* js5_note = "";
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
        /* The stored copy: the JS5 client re-primes the index's reference
         * table, and a group whose CRC moved stops validating and is fetched
         * again. */
        if( px->js5 )
        {
            PlatformXIOJs5Cache_Invalidate(px->js5, index);
            js5_note = "; js5 re-prime of 255/255 and the index's reference table queued";
        }
#endif
        if( ToriTelemetry_DebugEnv("TORIRS_CACHE_INVALIDATE_DEBUG") )
            TORIRS_REPORT("cache invalidate: io %d/%d: %d decompressed cop%s dropped%s\n", index,
                       archive, dropped, dropped == 1 ? "y" : "ies", js5_note);
    }
}

void
PlatformX_IO_ArchiveInvalidateHook(
    void* user,
    int index,
    int archive)
{
    assert(user);
    PlatformX_IO_InvalidateArchive((struct PlatformX_IO*)user, index, archive);
}

void
PlatformX_IO_SetFrameSource(
    struct PlatformX_IO* px,
    uint64_t const* frames)
{
    assert(px);
    px->frames = frames;
}

void
PlatformX_IO_SetReprimeTickHook(
    struct PlatformX_IO* px,
    void (*hook)(void* user),
    void* user)
{
    assert(px);
    px->reprime_tick = hook;
    px->reprime_tick_user = hook ? user : NULL;
}

int
PlatformX_IO_ArchiveReprimePendingHook(
    void* user,
    int index)
{
    assert(user);
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
    {
        struct PlatformX_IO const* px = user;
        if( px->js5 )
            return PlatformXIOJs5Cache_ReprimePending(px->js5, index);
    }
#else
    (void)index;
#endif
    return 0;
}

static int
read_whole_file(
    const char* path,
    void** out_data,
    int* out_size)
{
    FILE* fp = fopen(path, "rb");
    if( !fp )
        return -1;

    if( fseek(fp, 0, SEEK_END) != 0 )
    {
        fclose(fp);
        return -1;
    }

    long size = ftell(fp);
    if( size < 0 )
    {
        fclose(fp);
        return -1;
    }

    if( fseek(fp, 0, SEEK_SET) != 0 )
    {
        fclose(fp);
        return -1;
    }

    /* NET: the bytes become an IO item's data (ToriRS_IO_ClearItem). */
    void* data = ToriMem_Alloc(ToriMem_Net(), size > 0 ? (size_t)size : 1u);

    if( size > 0 && fread(data, 1, (size_t)size, fp) != (size_t)size )
    {
        ToriMem_Free(ToriMem_Net(), data);
        fclose(fp);
        return -1;
    }

    fclose(fp);
    *out_data = data;
    *out_size = (int)size;
    return 0;
}

/*
 * A file the client owns, read whole from the path as given.
 *
 * Absent is not an error the platform reports differently from unreadable —
 * both are error_code -1 and an empty answer. Whether "no file" means a first
 * launch or a problem is the caller's judgement, not the disk layer's.
 *
 * LOCAL ONLY, deliberately, and this is the one read that does not get
 * stored_file_read's second leg. These are the player's own files — saved
 * options, a plugin's saved assets — and asking a server for one would put a
 * single shared copy in front of every browser that machine answers, then read
 * back settings its user never chose. io_server refuses them by KIND for the
 * same reason (io_server_main.c), so the two ends agree: this is the client's,
 * and it never leaves.
 */
static int
read_client_file_item(struct ToriRS_IOItem* item)
{
    void* data = NULL;
    int data_size = 0;


    if( read_whole_file(item->u.file.path, &data, &data_size) != 0 )
    {
        item->error_code = -1;
        return -1;
    }
    item->data = data;
    item->data_size = data_size;
    item->error_code = 0;
    return 0;
}

/*
 * `mkdir -p` over the directory part of a path, if it has one. A configured
 * path pointing somewhere nested otherwise fails at fopen with a message that
 * reads like a permissions problem.
 */
static void
mkdir_parent(char const* path)
{
    char dir[TORIRS_IOITEM_MAX_PATH];
    size_t used = 0;
    size_t last_sep = 0;

    for( char const* scan = path; *scan; scan++ )
    {
        if( used + 1 >= sizeof(dir) )
            return;
        if( *scan == '/' || *scan == '\\' )
            last_sep = used;
        dir[used++] = *scan;
    }
    if( last_sep == 0 )
        return; /* a bare filename, or an absolute path's root */
    for( size_t i = 1; i <= last_sep; i++ )
    {
        if( i == last_sep || dir[i] == '/' || dir[i] == '\\' )
        {
            char saved = dir[i];

            dir[i] = '\0';
#ifdef _WIN32
            _mkdir(dir);
#else
            mkdir(dir, 0755);
#endif
            dir[i] = saved;
        }
    }
}

/*
 * Write-then-rename, so an interrupted write leaves the previous file rather
 * than a truncated one. For settings that is the difference between losing a
 * change and losing every setting the player ever made.
 */
static int
write_client_file_item(struct ToriRS_IOItem* item)
{
    char temp[TORIRS_IOITEM_MAX_PATH + 8];
    FILE* fp;

    if( !item->u.file.path[0] )
    {
        item->error_code = -1;
        return -1;
    }


    mkdir_parent(item->u.file.path);
    snprintf(temp, sizeof(temp), "%s.tmp", item->u.file.path);
    fp = fopen(temp, "wb");
    if( !fp )
    {
        TORIRS_ERR("io: cannot write %s\n", temp);
        item->error_code = -1;
        return -1;
    }
    if( item->data_size > 0 &&
        fwrite(item->data, 1, (size_t)item->data_size, fp) != (size_t)item->data_size )
    {
        fclose(fp);
        remove(temp);
        item->error_code = -1;
        return -1;
    }
    fclose(fp);
#ifdef _WIN32
    /* ISO C rename() is allowed to reject an existing destination, and the
     * Windows CRT does. MoveFileEx supplies the replace-existing semantics
     * this write-then-rename path requires while keeping the swap atomic. */
    if( !MoveFileExA(
            temp,
            item->u.file.path,
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) )
#else
    if( rename(temp, item->u.file.path) != 0 )
#endif
    {
        TORIRS_ERR("io: cannot replace %s\n", item->u.file.path);
        remove(temp);
        item->error_code = -1;
        return -1;
    }
    item->error_code = 0;
    return 0;
}

/*
 * ---- Derived records (TORIRS_IOK_DERIVED_READ / _WRITE) --------------------
 *
 * Kept in px->derived_dir, the cache directory's SIBLING (InitCacheId): next
 * to the cache, never inside it, so nothing that reads, copies or checks a
 * cache directory ever sees one, and a pristine cache stays pristine. Every
 * failure is an answer (-1), never an abort: the bytes came from storage and
 * the consumer runs without them (docs/archive/2026-11/CS2_JIT.md 4.8).
 */

static uint64_t
derived_now_ns(void)
{
#if defined(_WIN32)
    LARGE_INTEGER freq;
    LARGE_INTEGER now;

    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    return freq.QuadPart > 0 ? (uint64_t)((double)now.QuadPart * 1e9 / (double)freq.QuadPart) : 0;
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#endif
}

static int
derived_pid(void)
{
#if defined(_WIN32)
    return (int)_getpid();
#else
    return (int)getpid();
#endif
}

/* `mkdir -p dir`. Each level may exist already; whether the whole chain now
 * exists is what the fopen after it finds out. */
static void
derived_mkdirs(char const* dir)
{
    char path[TORIRS_IOITEM_MAX_PATH * 4];
    size_t len;

    snprintf(path, sizeof(path), "%s", dir);
    len = strlen(path);
    for( size_t i = 1; i <= len; i++ )
    {
        if( i == len || path[i] == '/' || path[i] == '\\' )
        {
            char const saved = path[i];

            path[i] = '\0';
#ifdef _WIN32
            _mkdir(path);
#else
            mkdir(path, 0755);
#endif
            path[i] = saved;
        }
    }
}

/* The record's file, or 0 when there is no location or the name is not one
 * (the queue asserts the name; the executor is the second check, because the
 * name becomes part of a path here). */
static int
derived_path(
    struct PlatformX_IO const* px,
    char const* name,
    char* out,
    size_t out_size)
{
    int written;

    if( !px->derived_dir || !ToriRS_IO_DerivedNameValid(name) )
        return 0;
    written = snprintf(out, out_size, "%s/%s", px->derived_dir, name);
    return written > 0 && (size_t)written < out_size;
}

static int
read_derived_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    char path[TORIRS_IOITEM_MAX_PATH * 4 + TORIRS_IOITEM_DERIVED_NAME_MAX];
    uint64_t const t0 = derived_now_ns();
    void* data = NULL;
    int size = 0;
    int rc = -1;

    item->data = NULL;
    item->data_size = 0;
    item->error_code = -1;
    if( derived_path(px, item->u.derived.name, path, sizeof(path)) )
    {
        errno = 0;
        if( read_whole_file(path, &data, &size) == 0 )
        {
            item->data = data;
            item->data_size = size;
            item->error_code = 0;
            rc = 0;
        }
        else if( errno != ENOENT && !px->derived_read_logged )
        {
            /* Absent is the first run, and says nothing. Anything else is
             * one line a session: the record is then simply a miss. */
            px->derived_read_logged = 1;
            TORIRS_ERR("io: cannot read derived record %s (%s)\n", path, strerror(errno));
        }
    }
    px->derived_stats.reads++;
    if( rc != 0 )
        px->derived_stats.read_misses++;
    else
        px->derived_stats.read_bytes += size;
    px->derived_stats.read_ns += derived_now_ns() - t0;
    return rc;
}

/*
 * Write-then-rename, as write_client_file_item does, with the pid in the
 * temporary name: two clients on one cache (two sessions from one checkout)
 * may write the same record at once, and each must rename a complete file of
 * its own. The last writer wins; either winner is a whole, valid record.
 */
static int
write_derived_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    char path[TORIRS_IOITEM_MAX_PATH * 4 + TORIRS_IOITEM_DERIVED_NAME_MAX];
    char temp[sizeof(path) + 24];
    uint64_t const t0 = derived_now_ns();
    char const* why = NULL;
    FILE* fp = NULL;

    item->error_code = -1;
    path[0] = '\0';
    if( !px->derived_dir )
        why = "no location";
    else if( !derived_path(px, item->u.derived.name, path, sizeof(path)) )
        why = "not a record name";
    else if( item->data_size < 0 || (item->data_size > 0 && !item->data) )
        why = "no bytes";
    if( !why )
    {
        derived_mkdirs(px->derived_dir);
        snprintf(temp, sizeof(temp), "%s.%d.tmp", path, derived_pid());
        fp = fopen(temp, "wb");
        if( !fp )
            why = "cannot create";
    }
    if( !why && item->data_size > 0 &&
        fwrite(item->data, 1, (size_t)item->data_size, fp) != (size_t)item->data_size )
        why = "short write";
    if( fp && fclose(fp) != 0 && !why )
        why = "close";
    if( fp && !why )
    {
#ifdef _WIN32
        if( !MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) )
#else
        if( rename(temp, path) != 0 )
#endif
            why = "cannot replace";
    }
    if( fp && why )
        remove(temp);

    px->derived_stats.writes++;
    if( why )
    {
        px->derived_stats.write_failures++;
        if( !px->derived_write_logged )
        {
            px->derived_write_logged = 1;
            TORIRS_ERR("io: derived record %s not written (%s)\n", path[0] ? path : "-", why);
        }
    }
    else
    {
        px->derived_stats.write_bytes += item->data_size;
        item->error_code = 0;
    }
    px->derived_stats.write_ns += derived_now_ns() - t0;
    return why ? -1 : 0;
}

/*
 * One file under one root, LOCAL STORE FIRST AND SERVER SECOND.
 *
 * Both legs are here, in one function, because the order between them is the
 * policy and splitting it per lane is how the two drifted apart before: the
 * browser lane had a store and no second leg, the desktop lane had a file and
 * no second leg, and neither could say why a file it did not have was missing.
 *
 * LEG 1 -- the local store. On the desktop that is the filesystem; on the
 * browser it is the record database, which is the same thing for this
 * purpose: a durable local copy the read can be answered from without leaving
 * the process. Keyed by the WHOLE joined path, never by (dir, name) -- a key
 * that dropped the root would collide the moment two roots held a file of the
 * same name, and the page has to be able to spell the key too.
 *
 * LEG 2 -- the server, for a path leg 1 did not have. The page stages what it
 * can name in advance (torirs_host.js: `boot.load`, `plugins.load`) and that
 * covers the manifest, the INIs it points at and the scripts it lists. It
 * cannot cover a plugin's ASSETS: those are named by the plugin, at runtime,
 * in code the page never reads. Without this leg they were unreachable in the
 * browser by construction, however healthy the server -- the plugin was
 * loaded, its data simply had no route.
 *
 * NOTHING IS WRITTEN BACK. Leg 2's bytes are handed to the caller and
 * forgotten, so every miss is a fresh request in the next session. That is
 * deliberate, and it is the more expensive of the two choices on purpose: a
 * local copy is exactly how a device ends up running plugins nobody has
 * looked at in weeks. The Android lane spent 2026-09-19 loading a
 * performance overlay from a copy pushed on 2026-09-03, whose Lua predated
 * the V2 plugin definition the client had since started requiring -- it
 * failed to load, silently, and the only symptom was an overlay that was not
 * there. A read that always asks the server cannot go stale. The cost is one
 * round trip per path per session, on a LAN, for files measured in kilobytes.
 *
 * Every native lane has leg 2, not only the browser. The desktop can be run
 * from somewhere other than the tree it was built in, and a deployment can
 * ship the binary without the script/ and config/ trees beside it; Android
 * cannot put a tree beside the binary at all, because the .so lives inside
 * an APK and its data root is whatever was last pushed. Off unless a route
 * is named -- TORIRS_IO_SERVER, or `[io] host=/port=` in the boot manifest --
 * so a client with a local tree never starts dialling and a client without
 * one never starts guessing.
 */
static int
stored_file_read(
    struct PlatformX_IO* px,
    const char* base_dir,
    const char* path,
    void** out_data,
    int* out_size)
{
    char resolved[TORIRS_IOITEM_MAX_PATH * 2];

    assert(px);
    assert(path);
    assert(out_data);
    assert(out_size);

    if( base_dir && base_dir[0] )
        snprintf(resolved, sizeof(resolved), "%s/%s", base_dir, path);
    else
        snprintf(resolved, sizeof(resolved), "%s", path);

    if( read_whole_file(resolved, out_data, out_size) == 0 )
        return 0;

    /*
     * LEG 2: ask io_server for what this disk did not have.
     *
     * The desktop has a filesystem, which is why leg 1 is a real answer here
     * and not a formality -- but "has a filesystem" is not the same as "has the
     * file". A client run from somewhere other than the tree it was built in,
     * or a deployment that ships the binary without the script/ and config/
     * trees beside it, misses every one of these and has no way to recover:
     * a missing plugin manifest is deliberately silent (task_plugin_io.c), so
     * the roster comes up holding only the statically linked C plugins with
     * nothing anywhere saying why.
     *
     * So the desktop gets the same second leg the browser has, for the same
     * reason and against the same route. Off unless TORIRS_IO_SERVER names one:
     * a client with a local tree must not start dialling, and a client without
     * one should not start guessing.
     */
    if( px->io_server_host[0] )
    {
        char route[TORIRS_IOITEM_MAX_PATH * 2 + 8];
        char* body;
        int size = 0;
        int status = 0;

        snprintf(route, sizeof(route), "/boot/%s", resolved);
        body = PlatformX_HttpGetStatus(
            px->io_server_host, px->io_server_port, route, &size, &status);

        /* Reachability is decided here and nowhere else, because this is the
         * only place that learns it: a server answering 404 proves it is THERE
         * and clears the flag exactly as bytes would. Only silence raises it. */
        px->transport_down = status == 0;
        if( body )
        {
            /* The body is NET's, and so is an IO item's data: it becomes the
             * item's payload as it is (ToriRS_IO_ClearItem). */
            *out_data = body;
            *out_size = size;
            return 0;
        }
    }

    return -1;
}

static int
load_file_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    const char* base_dir,
    const char* path)
{
    void* data = NULL;
    int data_size = 0;

    if( stored_file_read(px, base_dir, path, &data, &data_size) != 0 )
    {
        item->error_code = -1;
        return -1;
    }

    item->data = data;
    item->data_size = data_size;
    item->error_code = 0;
    return 0;
}

/*
 * THE LAUNCH SERVICE'S ITEMS (raid seam37; src/platform/launch_sessions.h,
 * docs/minigames/raid_loop/SEAM_TRIAGE_2026-10-06j.md DESIGN (1)).
 *
 * A request to the embedded IO server's launch service travels the plugin
 * channel as a SCRIPT item whose path is `launch/<verb>` and whose `data` /
 * `data_size` LEND the request body (key=value lines) the way FILE_WRITE lends
 * its bytes: the task that queued it keeps and frees the body, and the answer
 * replaces it in the item (a malloc'd text the item owns, freed by
 * ToriRS_IO_ClearItem like any SCRIPT payload). A SCRIPT item rather than a
 * new kind: every executor already carries SCRIPT items (asyncio.h's item
 * layout and its browser ABI are unchanged), and one that does not know the
 * prefix answers a script that is not there, which the caller reads as "no
 * launch service".
 *
 * Answered IN THIS PROCESS by the host's service (main.c sets it: the leader
 * client is the spawner, the owner's "both servers embedded"). A process with
 * none -- the standalone io_server, a test binary -- answers `unsupported:`
 * without touching a disk or a socket, so the HTTP leg never sees the item.
 */
static PlatformX_IO_LaunchAnswerFn g_launch_answer;
static void* g_launch_answer_context;

void
PlatformX_IO_SetLaunchAnswer(
    PlatformX_IO_LaunchAnswerFn answer,
    void* context)
{
    g_launch_answer = answer;
    g_launch_answer_context = context;
}

static int
item_is_launch(struct ToriRS_IOItem const* item)
{
    return item->kind == TORIRS_IOK_SCRIPT &&
           strncmp(item->u.script.path, PLATFORM_X_IO_LAUNCH_PREFIX,
                   sizeof(PLATFORM_X_IO_LAUNCH_PREFIX) - 1) == 0;
}

static int
answer_launch_item(struct ToriRS_IOItem* item)
{
    char const* verb = item->u.script.path + sizeof(PLATFORM_X_IO_LAUNCH_PREFIX) - 1;
    char const* body = (char const*)item->data;
    int const body_size = item->data_size;
    char* answer;
    int answer_size = 0;

    assert(body_size >= 0);
    if( body_size > 0 )
        assert(body);
    if( g_launch_answer )
        answer = g_launch_answer(g_launch_answer_context, verb, body, body_size, &answer_size);
    else
    {
        static char const none[] = "unsupported: no launch service in this process (only a "
                                   "desktop client's embedded IO server launches clients)\n";
        /* NET: an IO item's data (ToriRS_IO_ClearItem). */
        answer = (char*)ToriMem_Alloc(ToriMem_Net(), sizeof(none));
        memcpy(answer, none, sizeof(none));
        answer_size = (int)sizeof(none) - 1;
    }
    assert(answer);
    item->data = answer;
    item->data_size = answer_size;
    item->error_code = 0;
    return 0;
}

/*
 * THE PLAYER'S FILES, AS A FOLDER (plugin/task_plugin_io.h
 * CreateTask_PluginFiles: the screenshot plugin's gallery and its settings).
 *
 * A SCRIPT item whose path is `files/<verb>`, lending a key=value body the
 * way a launch item does and answered in place of it. The answer's first
 * line is the verdict -- `ok`, `cancelled`, `unsupported: <why>` or
 * `error: <why>` -- and what follows it is the verb's own:
 *
 *   files/list         dir=   every .png at or below it, one a line:
 *                             <path below dir>\t<mtime, s>\t<bytes>. A dir
 *                             that does not exist yet is an empty list: no
 *                             picture has been taken, which is an answer.
 *   files/reveal       dir=   made when absent, then shown in the file
 *                             manager; with path=, that one picture opened
 *                             in the platform's viewer instead.
 *   files/pick_folder  start= the platform's own folder chooser; the line
 *                             after `ok` is the folder chosen.
 *   files/download     the browser's verb. A desktop has the folder.
 *
 * `dir` is a client-file path spelled as a FILE_WRITE's is -- relative to the
 * working directory, or absolute -- because the files it names were written
 * that way. The browser executor answers the same verbs over its record
 * database (platform_web_io.js), which is what lets one plugin say "your
 * pictures" on both lanes without knowing which it is on.
 *
 * The chooser and the file manager are modal from the frame's point of view:
 * this executor answers inside Process, so the frame waits while the player
 * chooses. That is what every native folder dialog does to its application,
 * and it is asked for only by a click.
 */
static PlatformX_IO_FolderPickerFn g_folder_picker;

void
PlatformX_IO_SetFolderPicker(PlatformX_IO_FolderPickerFn picker)
{
    g_folder_picker = picker;
}

static int
item_is_files(struct ToriRS_IOItem const* item)
{
    return item->kind == TORIRS_IOK_SCRIPT &&
           strncmp(item->u.script.path, PLATFORM_X_IO_FILES_PREFIX,
                   sizeof(PLATFORM_X_IO_FILES_PREFIX) - 1) == 0;
}

/* The answer text, grown as it is written. NET: an IO item's data. */
struct FilesAnswer
{
    char* text;
    int size;
    int capacity;
};

static void
files_answer_add(
    struct FilesAnswer* answer,
    char const* fmt,
    ...)
{
    va_list args;
    int need;

    assert(answer);
    assert(fmt);
    va_start(args, fmt);
    need = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    assert(need >= 0);
    if( answer->size + need + 1 > answer->capacity )
    {
        int capacity = answer->capacity ? answer->capacity : 256;

        while( answer->size + need + 1 > capacity )
            capacity *= 2;
        answer->text = (char*)ToriMem_Realloc(ToriMem_Net(), answer->text, (size_t)capacity);
        assert(answer->text);
        answer->capacity = capacity;
    }
    va_start(args, fmt);
    vsnprintf(answer->text + answer->size, (size_t)(answer->capacity - answer->size), fmt, args);
    va_end(args);
    answer->size += need;
}

/* `key=` from the lent body, or "" when the body does not say. */
static void
files_body_value(
    char const* body,
    int body_size,
    char const* key,
    char* out,
    size_t out_size)
{
    size_t const key_len = strlen(key);
    char const* end = body + body_size;
    char const* line = body;

    assert(out);
    assert(out_size > 0);
    out[0] = '\0';
    while( body && line < end )
    {
        char const* eol = memchr(line, '\n', (size_t)(end - line));

        if( !eol )
            eol = end;
        if( (size_t)(eol - line) > key_len && strncmp(line, key, key_len) == 0 &&
            line[key_len] == '=' )
        {
            size_t len = (size_t)(eol - line) - key_len - 1;

            if( len > 0 && line[key_len + 1 + len - 1] == '\r' )
                len--;
            if( len >= out_size )
                len = out_size - 1;
            memcpy(out, line + key_len + 1, len);
            out[len] = '\0';
            return;
        }
        line = eol + 1;
    }
}

static int
files_name_is_png(char const* name)
{
    size_t const len = strlen(name);

    return len > 4 && (strcmp(name + len - 4, ".png") == 0 || strcmp(name + len - 4, ".PNG") == 0);
}

/* Depth 6 is player/category and four more: deeper than any destination the
 * screenshot plugin composes, shallow enough that a folder pointed at a home
 * directory is not a walk of the whole disk. */
#define FILES_LIST_DEPTH_MAX 6

#if defined(_WIN32)
static void
files_list_walk(
    struct FilesAnswer* answer,
    char const* root,
    char const* below,
    int depth)
{
    char pattern[TORIRS_IOITEM_MAX_PATH * 2];
    WIN32_FIND_DATAA found;
    HANDLE find;

    snprintf(pattern, sizeof(pattern), "%s/%s%s*", root, below, below[0] ? "/" : "");
    find = FindFirstFileA(pattern, &found);
    if( find == INVALID_HANDLE_VALUE )
        return;
    do
    {
        char rel[TORIRS_IOITEM_MAX_PATH * 2];

        if( found.cFileName[0] == '.' )
            continue;
        snprintf(rel, sizeof(rel), "%s%s%s", below, below[0] ? "/" : "", found.cFileName);
        if( found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY )
        {
            if( depth < FILES_LIST_DEPTH_MAX )
                files_list_walk(answer, root, rel, depth + 1);
        }
        else if( files_name_is_png(found.cFileName) )
        {
            /* FILETIME is 100 ns ticks since 1601; the answer is Unix seconds. */
            unsigned long long const ticks =
                ((unsigned long long)found.ftLastWriteTime.dwHighDateTime << 32) |
                found.ftLastWriteTime.dwLowDateTime;
            long long const mtime = (long long)(ticks / 10000000ULL) - 11644473600LL;

            files_answer_add(answer, "%s\t%lld\t%lu\n", rel, mtime,
                             (unsigned long)found.nFileSizeLow);
        }
    } while( FindNextFileA(find, &found) );
    FindClose(find);
}
#else
static void
files_list_walk(
    struct FilesAnswer* answer,
    char const* root,
    char const* below,
    int depth)
{
    char path[TORIRS_IOITEM_MAX_PATH * 2];
    DIR* dir;
    struct dirent* entry;

    snprintf(path, sizeof(path), "%s%s%s", root, below[0] ? "/" : "", below);
    dir = opendir(path);
    if( !dir )
        return;
    while( (entry = readdir(dir)) != NULL )
    {
        char rel[TORIRS_IOITEM_MAX_PATH * 2];
        char full[TORIRS_IOITEM_MAX_PATH * 3];
        struct stat st;

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(rel, sizeof(rel), "%s%s%s", below, below[0] ? "/" : "", entry->d_name);
        snprintf(full, sizeof(full), "%s/%s", root, rel);
        if( stat(full, &st) != 0 )
            continue;
        if( S_ISDIR(st.st_mode) )
        {
            if( depth < FILES_LIST_DEPTH_MAX )
                files_list_walk(answer, root, rel, depth + 1);
        }
        else if( S_ISREG(st.st_mode) && files_name_is_png(entry->d_name) )
            files_answer_add(answer, "%s\t%lld\t%lld\n", rel, (long long)st.st_mtime,
                             (long long)st.st_size);
    }
    closedir(dir);
}
#endif

/* Every directory in `dir`, made. The reveal's folder may not exist before
 * the first picture, and a file manager asked to show nothing shows an error. */
static void
files_mkdirs(char const* dir)
{
    char path[TORIRS_IOITEM_MAX_PATH];

    snprintf(path, sizeof(path), "%s/", dir);
    mkdir_parent(path);
}

/* A path handed to a shell between single quotes: every quote in it closed,
 * escaped and reopened. */
#if !defined(_WIN32) && !defined(__ANDROID__) && !defined(TORIRS_PLATFORM_ANDROID) && \
    !defined(TORIRS_PLATFORM_IOS)
static void
files_shell_quote(
    char const* in,
    char* out,
    size_t out_size)
{
    size_t used = 0;

    assert(out_size > 2);
    out[used++] = '\'';
    for( ; *in && used + 5 < out_size; in++ )
    {
        if( *in == '\'' )
        {
            memcpy(out + used, "'\\''", 4);
            used += 4;
        }
        else
            out[used++] = *in;
    }
    out[used++] = '\'';
    out[used] = '\0';
}
#endif

/* `target` shown by the platform: a folder in its file manager, a picture in
 * its viewer. `dir` is made first only when the target IS the folder. */
static void
files_reveal(
    struct FilesAnswer* answer,
    char const* dir,
    char const* file)
{
    char const* const target = file[0] ? file : dir;

    if( !file[0] )
        files_mkdirs(dir);
    dir = target;
#if defined(_WIN32)
    {
        char full[MAX_PATH];
        INT_PTR shown;

        if( !GetFullPathNameA(dir, sizeof(full), full, NULL) )
            snprintf(full, sizeof(full), "%s", dir);
        for( char* c = full; *c; c++ )
            if( *c == '/' )
                *c = '\\';
        shown = (INT_PTR)ShellExecuteA(NULL, "open", full, NULL, NULL, SW_SHOWNORMAL);
        if( shown <= 32 )
            files_answer_add(answer, "error: Explorer would not open %s (%d)\n", full, (int)shown);
        else
            files_answer_add(answer, "ok\n");
    }
#elif defined(__ANDROID__) || defined(TORIRS_PLATFORM_ANDROID) || defined(TORIRS_PLATFORM_IOS)
    (void)dir;
    files_answer_add(answer, "unsupported: this device has no file manager to hand a folder to\n");
#else
    {
        char quoted[TORIRS_IOITEM_MAX_PATH * 4 + 8];
        char command[TORIRS_IOITEM_MAX_PATH * 4 + 64];
#if defined(__APPLE__)
        char const* opener = "open";
#else
        char const* opener = "xdg-open";
#endif
        files_shell_quote(dir, quoted, sizeof(quoted));
        /* Backgrounded and silenced: xdg-open may stay in the foreground for
         * as long as the file manager it started does. */
        snprintf(command, sizeof(command), "%s %s >/dev/null 2>&1 &", opener, quoted);
        if( system(command) != 0 )
            files_answer_add(answer, "error: %s could not be run\n", opener);
        else
            files_answer_add(answer, "ok\n");
    }
#endif
}

#if defined(_WIN32)
static int CALLBACK
files_pick_folder_start(
    HWND window,
    UINT message,
    LPARAM param,
    LPARAM data)
{
    (void)param;
    if( message == BFFM_INITIALIZED && data )
        SendMessageA(window, BFFM_SETSELECTIONA, TRUE, data);
    return 0;
}

/* SHBrowseForFolder rather than IFileOpenDialog: the win32 lane's floor is
 * XP, and the one dialog both lanes have is this one. */
static int
files_pick_folder_windows(
    char const* start,
    char* out,
    int out_size)
{
    BROWSEINFOA info;
    LPITEMIDLIST chosen;
    char path[MAX_PATH];
    int picked = 0;
    HRESULT const com = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    memset(&info, 0, sizeof(info));
    info.hwndOwner = GetForegroundWindow();
    info.lpszTitle = "Choose the folder screenshots are saved in";
    info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    info.lpfn = files_pick_folder_start;
    info.lParam = (LPARAM)(start && start[0] ? start : NULL);
    chosen = SHBrowseForFolderA(&info);
    if( chosen )
    {
        if( SHGetPathFromIDListA(chosen, path) )
        {
            snprintf(out, (size_t)out_size, "%s", path);
            picked = 1;
        }
        CoTaskMemFree(chosen);
    }
    if( SUCCEEDED(com) )
        CoUninitialize();
    return picked;
}
#elif !defined(__APPLE__) && !defined(__ANDROID__) && !defined(TORIRS_PLATFORM_ANDROID) && \
    !defined(TORIRS_PLATFORM_IOS)
/* zenity, then kdialog: whichever desktop this is has one of them, and a
 * client has no toolkit of its own to draw a chooser with. -1 when neither
 * could be run. */
static int
files_pick_folder_unix(
    char const* start,
    char* out,
    int out_size)
{
    static char const* const pickers[] = {
        "zenity --file-selection --directory --title='Choose the folder screenshots are saved in' "
        "--filename=%s/ 2>/dev/null",
        "kdialog --getexistingdirectory %s 2>/dev/null",
    };
    char quoted[TORIRS_IOITEM_MAX_PATH * 4 + 8];

    files_shell_quote(start && start[0] ? start : ".", quoted, sizeof(quoted));
    for( size_t i = 0; i < sizeof(pickers) / sizeof(pickers[0]); i++ )
    {
        char command[TORIRS_IOITEM_MAX_PATH * 4 + 160];
        char line[TORIRS_IOITEM_MAX_PATH] = { 0 };
        FILE* pipe;
        int status;

        snprintf(command, sizeof(command), pickers[i], quoted);
        pipe = popen(command, "r");
        if( !pipe )
            continue;
        if( !fgets(line, sizeof(line), pipe) )
            line[0] = '\0';
        status = pclose(pipe);
        /* 127: the shell found no such program, so ask the next one. Any other
         * status is the player's answer, and an empty line is a cancel. */
        if( WIFEXITED(status) && WEXITSTATUS(status) == 127 )
            continue;
        line[strcspn(line, "\r\n")] = '\0';
        if( !line[0] )
            return 0;
        snprintf(out, (size_t)out_size, "%s", line);
        return 1;
    }
    return -1;
}
#endif

static void
files_pick_folder(
    struct FilesAnswer* answer,
    char const* start)
{
    char chosen[TORIRS_IOITEM_MAX_PATH] = { 0 };
    int picked;

    if( g_folder_picker )
        picked = g_folder_picker(start, chosen, (int)sizeof(chosen));
    else
    {
#if defined(_WIN32)
        picked = files_pick_folder_windows(start, chosen, (int)sizeof(chosen));
#elif !defined(__APPLE__) && !defined(__ANDROID__) && !defined(TORIRS_PLATFORM_ANDROID) && \
    !defined(TORIRS_PLATFORM_IOS)
        picked = files_pick_folder_unix(start, chosen, (int)sizeof(chosen));
#else
        (void)start;
        picked = -1;
#endif
    }
    if( picked < 0 )
        files_answer_add(answer, "unsupported: this client has no folder chooser here%s\n",
#if defined(__APPLE__) || defined(_WIN32) || defined(__ANDROID__) || defined(TORIRS_PLATFORM_ANDROID)
                         ""
#else
                         " (install zenity or kdialog)"
#endif
        );
    else if( picked == 0 || !chosen[0] )
        files_answer_add(answer, "cancelled\n");
    else
    {
        /* One spelling of a path on every lane: the destination is checked
         * against [A-Za-z0-9._- /:], and a backslash is not in it. */
        for( char* c = chosen; *c; c++ )
            if( *c == '\\' )
                *c = '/';
        files_answer_add(answer, "ok\n%s\n", chosen);
    }
}

static int
answer_files_item(struct ToriRS_IOItem* item)
{
    char const* verb = item->u.script.path + sizeof(PLATFORM_X_IO_FILES_PREFIX) - 1;
    char const* body = (char const*)item->data;
    int const body_size = item->data_size;
    char value[TORIRS_IOITEM_MAX_PATH];
    struct FilesAnswer answer = { 0 };

    assert(body_size >= 0);
    if( body_size > 0 )
        assert(body);
    if( strcmp(verb, "list") == 0 )
    {
        files_body_value(body, body_size, "dir", value, sizeof(value));
        files_answer_add(&answer, "ok\n");
        if( value[0] )
            files_list_walk(&answer, value, "", 0);
    }
    else if( strcmp(verb, "reveal") == 0 )
    {
        char file[TORIRS_IOITEM_MAX_PATH];

        files_body_value(body, body_size, "dir", value, sizeof(value));
        files_body_value(body, body_size, "path", file, sizeof(file));
        if( value[0] )
            files_reveal(&answer, value, file);
        else
            files_answer_add(&answer, "error: files/reveal names no dir=\n");
    }
    else if( strcmp(verb, "pick_folder") == 0 )
    {
        files_body_value(body, body_size, "start", value, sizeof(value));
        files_pick_folder(&answer, value);
    }
    else if( strcmp(verb, "download") == 0 )
        files_answer_add(&answer, "unsupported: a desktop keeps them in a folder; reveal it\n");
    else
        files_answer_add(&answer, "error: no files/%s\n", verb);

    item->data = answer.text;
    item->data_size = answer.size;
    item->error_code = 0;
    return 0;
}

/*
 * THE ACCOUNT SERVER'S ITEMS (game/task_accounts_io.h).
 *
 * A SCRIPT item whose path is `auth/<endpoint>`, lending a form body exactly
 * as a launch item does, answered with the response's JSON in place of the
 * body. The browser posts these to its own origin and the gate's cookie rides
 * along by itself; a desktop client has no origin and no cookie jar, so both
 * are named in the environment:
 *
 *   TORIRS_AUTH_URL      http://host:port of io_server with --gate
 *   TORIRS_GATE_COOKIE   the gate's ticket (torirs_gate=... or just the value)
 *
 * Without TORIRS_AUTH_URL the item is refused, which the sign-in reports as
 * "unable to reach the login server" -- this client has no account server to
 * ask. Plain http only: the desktop transport has no TLS, so this is for a
 * gate on the LAN, never the public one.
 */
static int
item_is_auth(struct ToriRS_IOItem const* item)
{
    return item->kind == TORIRS_IOK_SCRIPT &&
           strncmp(item->u.script.path, PLATFORM_X_IO_AUTH_PREFIX,
                   sizeof(PLATFORM_X_IO_AUTH_PREFIX) - 1) == 0;
}

static int
answer_auth_item(struct ToriRS_IOItem* item)
{
    char const* endpoint = item->u.script.path + sizeof(PLATFORM_X_IO_AUTH_PREFIX) - 1;
    char const* base = getenv("TORIRS_AUTH_URL");
    char const* cookie_env = getenv("TORIRS_GATE_COOKIE");
    char const* route = NULL;
    char host[256];
    char cookie[512];
    int port = 80;
    int status = 0;
    int size = 0;
    char* answer;

    assert(item->data_size >= 0);
    if( strcmp(endpoint, "token") == 0 )
        route = "/oauth/token";
    else if( strcmp(endpoint, "play") == 0 )
        route = "/game/play";
    else if( strcmp(endpoint, "revoke") == 0 )
        route = "/oauth/revoke";
    /* The gate session's own player accounts (website_gate.h /account). */
    else if( strcmp(endpoint, "user") == 0 )
        route = "/account/players";
    else if( strcmp(endpoint, "link") == 0 )
        route = "/account/link";
    else if( strcmp(endpoint, "userplay") == 0 )
        route = "/account/play";
    if( !route || !base || strncmp(base, "http://", 7) != 0 )
    {
        TORIRS_LOG("io: no account server for '%s' (set TORIRS_AUTH_URL=http://host:port)\n",
                   item->u.script.path);
        item->data = NULL;
        item->data_size = 0;
        item->error_code = -1;
        return -1;
    }
    snprintf(host, sizeof(host), "%s", base + 7);
    {
        char* colon = strchr(host, ':');
        char* slash = strchr(host, '/');

        if( slash )
            *slash = '\0';
        if( colon )
        {
            *colon = '\0';
            port = atoi(colon + 1);
        }
    }
    cookie[0] = '\0';
    if( cookie_env && cookie_env[0] )
        snprintf(cookie, sizeof(cookie), "%s%s", strchr(cookie_env, '=') ? "" : "torirs_gate=",
                 cookie_env);
    answer = PlatformX_HttpPostForm(host, port, route, cookie[0] ? cookie : NULL,
                                    (char const*)item->data, item->data_size, &size, &status);
    /* The body was lent; the answer replaces it or nothing does. */
    item->data = answer;
    item->data_size = answer ? size : 0;
    item->error_code = answer ? 0 : -1;
    return answer ? 0 : -1;
}

/*
 * A plugin script, the manifest that names them, or a shipped plugin asset.
 *
 * Nothing to decide here: stored_file_read is local-first and io_server-second
 * for every file kind, which is the whole of what this used to spell out twice.
 */
static int
read_script_item(struct PlatformX_IO* px, struct ToriRS_IOItem* item)
{
    return load_file_item(px, item, px->script_dir, item->u.script.path);
}


/*
 * Turn the logical table a caller queued into the on-disk id THIS cache uses.
 *
 * Queued dat2 items name a table by role (RSCACHE_DAT2_TABLE_*), not by number, and the
 * number is settled here — the one place that holds the open cache and therefore knows its
 * epoch. Ids are not portable between branches: 19 is OldSchool's worldmap and RS2's objs,
 * 26 is RS2's materials and nothing in OldSchool. Resolving anywhere else means a caller has
 * to know which cache is open in order to ask for a table.
 *
 * Returns RSCACHE_DAT2_DISK_TABLE_ABSENT when this cache's branch has no such table. That is
 * a refusal to read, and deliberately so: the id a wrong-branch read would land on usually
 * *exists* and decodes into something else entirely, which surfaces far from here.
 *
 * (This replaced an allow-list of named table ids, a shape that caused the same bug three
 * times — D18, then the RS2 tables 16..22, then materials 26. An id missing from the list was
 * refused before any read, so the caller reported "decode failed" or "no materials table"
 * with nothing anywhere saying the read had been rejected. Resolution can still refuse, but
 * only for a table the open cache genuinely does not have.)
 */
static int
dat2_resolve_table(
    struct PlatformX_IO* px,
    int logical_table)
{
    if( logical_table < 0 || logical_table >= RSCACHE_DAT2_TABLE_COUNT )
        return RSCACHE_DAT2_DISK_TABLE_ABSENT;
    return RSCache_Dat2DiskTableId(px->dat2_disk, (enum RSCache_Dat2Table)logical_table);
}

/*
 * Where a cache item's bytes come from.
 *
 * There are two remote backings and they are PEERS: each is a cache living on
 * a server instead of on this machine, one per container format. They did not
 * read as peers, because they were added at different depths -- JS5 intercepted
 * up in Process, before LoadItem was even called, while the dat1 on-demand
 * handle was tested four calls further down, inside the dat1 loader's archive
 * read. "Is this read local?" therefore had two answers in two places, and
 * neither function was in a position to state the rule.
 *
 * Naming the source makes the rule one line, and leaves exactly one real
 * difference between the two backings: whether the answer can be given
 * synchronously. That is what cache_source_parks reports, and it is a property
 * OF THE SOURCE rather than a special case in the caller.
 */
enum CacheSource
{
    /** The open disk on this machine answers -- dat2 or dat1. */
    CACHE_SOURCE_DISK,
    /** dat2 groups from a JS5 server, into the disk that client fills. */
    CACHE_SOURCE_JS5,
    /** dat1 archives from a LostCity server, 2004 on-demand protocol. */
    CACHE_SOURCE_ON_DEMAND,
};

/* Which container this item is phrased in. The dat2 case is every flag that is
 * not one of the three dat1 ones (asyncio.h defines exactly four). */
static int
cache_item_is_dat1(struct ToriRS_IOItem const* item)
{
    return item->u.cache.flags == TORIRS_IO_CACHE_DAT1 ||
           item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN ||
           item->u.cache.flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY;
}

/*
 * One rule, both containers: a remote backing answers when one is configured.
 *
 * Configuring one excludes the matching local disk, which is what makes this a
 * choice rather than a preference -- PlatformXIO_Dat1OnDemandEnable refuses if
 * a dat1 disk is already open, and the JS5 client is handed the dat2 disk it
 * fills, so there is never a second opinion to reconcile.
 *
 * A build with no JS5 has neither handle to test and every read is local, so
 * this collapses to a constant rather than carrying a dead branch.
 */
static enum CacheSource
cache_source_for(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem const* item)
{
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    if( cache_item_is_dat1(item) )
        return px->dat1_on_demand ? CACHE_SOURCE_ON_DEMAND : CACHE_SOURCE_DISK;
#endif
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
    if( !cache_item_is_dat1(item) )
        return px->js5 ? CACHE_SOURCE_JS5 : CACHE_SOURCE_DISK;
#endif
    (void)px;
    (void)item;
    return CACHE_SOURCE_DISK;
}

/*
 * Must the caller park on this source rather than be answered inside LoadItem?
 *
 * Both remote backings, now: JS5 pulls a group over several frames, and the
 * on-demand wire is a pipeline the executor puts a whole pass of reads on and
 * polls (it used to block per file, which made a region rebuild a line of
 * round trips on the frame thread). Asking this instead of testing for a
 * backing by hand is what lets Process talk about sources.
 */
/* Only compiled where a source can park. A build with neither remote backing
 * has no such source, so Process never asks and the question would be dead
 * code. */
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5) || !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
static int
cache_source_parks(enum CacheSource source)
{
    /* TORIRS_OD_BLOCKING=1 puts the on-demand wire back to one blocking read
     * per file inside LoadItem. The A/B the parked wire was measured with,
     * and the first thing to try if a dat1 world ever misbehaves only when
     * streamed. */
    static int od_blocking = -1;
    if( od_blocking < 0 )
        od_blocking = getenv("TORIRS_OD_BLOCKING") != NULL;
    if( source == CACHE_SOURCE_ON_DEMAND )
        return !od_blocking;
    return source == CACHE_SOURCE_JS5;
}
#endif

#if !defined(NDEBUG)
/*
 * TORIRS_IO_FAIL=t:a[,t:a...]: a fault injection, in asserts-live builds only
 * (NDEBUG compiles it out). Every disk read of archive `a` in logical dat2
 * table `t` (RSCACHE_DAT2_TABLE_*; `a` may be `*` for the whole table) fails
 * as a missing archive does, so what a task does when the asset it waits for
 * can never be served can be run on purpose: a visual load ends its task and
 * is remembered, a required one follows its policy, and nothing waits forever.
 * Beside TORIRS_IO_DEFER_MS below, which makes reads slow instead. Unset: off.
 */
static int
io_fail_wanted(
    int table,
    int archive)
{
    static char const* spec;
    static int read;
    char const* at;

    if( !read )
    {
        spec = getenv("TORIRS_IO_FAIL");
        read = 1;
    }
    if( !spec || !spec[0] )
        return 0;
    for( at = spec; *at; )
    {
        char* end = NULL;
        long const t = strtol(at, &end, 10);

        if( end == at || *end != ':' )
            return 0;
        at = end + 1;
        if( *at == '*' )
        {
            if( t == table )
                return 1;
            at++;
        }
        else
        {
            long const a = strtol(at, &end, 10);

            if( end == at )
                return 0;
            if( t == table && a == archive )
                return 1;
            at = end;
        }
        if( *at == ',' )
            at++;
    }
    return 0;
}
#endif

/* ---- the map key store (platform/platform_map_keys.h) ------------------- */

/* The square's key changed in the store: the persisted copy follows it (the
 * key, or none). */
static void
map_key_persist(
    struct PlatformX_IO* px,
    int map_x,
    int map_z)
{
    int32_t key[4];
    int const have = ToriPlatform_MapKeys_Get(px->map_keys, map_x, map_z, key, NULL);

    if( px->map_keys_path[0] == '\0' )
        return;
    ToriPlatform_MapKeys_FileWrite(px->map_keys_path, ToriPlatform_MapKeys_Square(map_x, map_z),
                                   have ? key : NULL);
}

/* The square a maps-table group is the loc archive of: its name hash is
 * "l<x>_<z>"'s. 0 when it is no square's (a reference table without names
 * answers through the caller, which named the square itself). */
static int
map_key_square_of(
    struct PlatformX_IO* px,
    int table_id,
    int archive_id,
    int* map_x,
    int* map_z)
{
    struct RSCache_ReferenceTable* table = RSCache_Dat2DiskReferenceTable(px->dat2_disk, table_id);
    int identifier;

    if( !table || !RSCache_ReferenceTableHasArchive(table, archive_id) )
        return 0;
    identifier = RSCache_ReferenceTableIdentifier(table, archive_id);
    for( int x = 0; x < 256; x++ )
        for( int z = 0; z < 256; z++ )
        {
            char name[16];

            snprintf(name, sizeof(name), "l%d_%d", x, z);
            if( RSCache_ArchiveNameHashDat2(name) == identifier )
            {
                *map_x = x;
                *map_z = z;
                return 1;
            }
        }
    return 0;
}

/* A keyed read whose bytes would not decrypt with its key: the key is not
 * this archive's. Refused in the store (and the persisted copy follows), so
 * the square's other key, or the next one a server sends, is used; the read
 * answers TORIRS_IO_ERR_BAD_KEY, never "no locs". */
static int
map_key_refused(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    int table_id,
    int archive_id)
{
    int map_x = -1;
    int map_z = -1;

    TORIRS_ERR("io: map archive %d does not decrypt with the key it was given (%08x %08x %08x %08x)\n",
               archive_id, (unsigned)item->u.cache.key[0], (unsigned)item->u.cache.key[1],
               (unsigned)item->u.cache.key[2], (unsigned)item->u.cache.key[3]);
    if( px->map_keys && map_key_square_of(px, table_id, archive_id, &map_x, &map_z) &&
        ToriPlatform_MapKeys_Refuse(px->map_keys, map_x, map_z, item->u.cache.key) )
        map_key_persist(px, map_x, map_z);
    item->error_code = TORIRS_IO_ERR_BAD_KEY;
    return -1;
}

/* TORIRS_IOK_MAP_KEY: the store's key; else the persisted one (an earlier
 * session's), taken into the store as SENT; else -1. */
static int
answer_map_key(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int const x = item->u.map_key.map_x;
    int const z = item->u.map_key.map_z;
    int32_t key[4];

    /* Asked only for a cache that encrypts (asyncio.h), whose store
     * InitCacheId made. */
    assert(px->map_keys);
    if( !ToriPlatform_MapKeys_Get(px->map_keys, x, z, key, NULL) )
    {
        if( px->map_keys_path[0] == '\0' ||
            !ToriPlatform_MapKeys_FileRead(px->map_keys_path, ToriPlatform_MapKeys_Square(x, z), key) )
        {
            item->error_code = -1;
            return -1;
        }
        ToriPlatform_MapKeys_Put(px->map_keys, x, z, key, TORIPLATFORM_MAP_KEY_SENT);
    }
    memcpy(item->u.map_key.key, key, sizeof(item->u.map_key.key));
    item->error_code = 0;
    return 0;
}

int
PlatformX_IO_MapKeyPut(
    struct PlatformX_IO* px,
    int map_x,
    int map_z,
    int32_t const key[4])
{
    assert(px);
    assert(key);
    /* A cache that does not encrypt has no store: a server's keys for it
     * (zeros, or keys for another cache) open nothing here. */
    if( !px->map_keys )
        return 0;
    if( !ToriPlatform_MapKeys_Put(px->map_keys, map_x, map_z, key, TORIPLATFORM_MAP_KEY_SENT) )
        return 0;
    map_key_persist(px, map_x, map_z);
    return 1;
}

int
PlatformX_IO_MapKeyPersist(
    struct PlatformX_IO* px,
    int map_x,
    int map_z)
{
    int32_t key[4];
    int32_t stored[4];

    assert(px);
    if( !px->map_keys || !ToriPlatform_MapKeys_Get(px->map_keys, map_x, map_z, key, NULL) )
        return 0;
    if( px->map_keys_path[0] == '\0' )
        return 0;
    if( !ToriPlatform_MapKeys_FileRead(px->map_keys_path, ToriPlatform_MapKeys_Square(map_x, map_z), stored) ||
        memcmp(stored, key, sizeof(key)) != 0 )
        return ToriPlatform_MapKeys_FileWrite(px->map_keys_path, ToriPlatform_MapKeys_Square(map_x, map_z), key);
    return 1;
}

/* A decompressed archive of (table_id, archive_id) as `item`'s answer: its
 * metadata from the table's reference table, into the LRU (one holder), the
 * task another. */
static int
dat2_answer_archive(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    struct RSCache_Dat2DiskArchive* archive,
    int table_id,
    int archive_id)
{
    /* An idx record with no reference-table entry (hand-patched cache) is a
     * missing archive, not a fatal error. */
    if( !RSCache_Dat2DiskArchiveInitMetadataFromTable(
            RSCache_Dat2DiskReferenceTable(px->dat2_disk, table_id), archive) )
    {
        TORIRS_LOG("dat2 archive %d in table %d absent from reference table\n",
            archive_id,
            table_id);
        RSCache_Dat2DiskArchiveFree(archive);
        item->error_code = -1;
        return -1;
    }

    /* The cache takes the archive as one holder and the task is another. */
    dat2_archive_cache_put(px, archive);
    RSCache_Dat2DiskArchiveRetain(archive);

    item->data = archive;
    item->data_size = sizeof(struct RSCache_Dat2DiskArchive);
    item->error_code = 0;
    return 0;
}

#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
static struct WorkerDecodeRow*
worker_row_new(struct PlatformX_IO* px)
{
    struct WorkerDecodeRow* row;

    if( px->worker_rows_count == px->worker_rows_cap )
    {
        px->worker_rows_cap = px->worker_rows_cap ? px->worker_rows_cap * 2 : 8;
        px->worker_rows =
            ToriMem_Realloc(ToriMem_Net(), px->worker_rows, (size_t)px->worker_rows_cap * sizeof(*px->worker_rows));
        assert(px->worker_rows);
    }
    row = &px->worker_rows[px->worker_rows_count++];
    memset(row, 0, sizeof(*row));
    return row;
}

/* Raw container bytes decompressed here, as RSCache_Dat2DiskArchiveNewLoad
 * would have (a plain read: never keyed). Takes `raw`. NULL: they will not
 * decompress. */
static struct RSCache_Dat2DiskArchive*
worker_decode_inline(
    struct RSCache_Dat2DiskArchive* raw,
    int table_id,
    int archive_id)
{
    uint64_t const lf_t0 = LongFrame_Now();

    if( !RSCache_ArchiveDecryptDecompress(raw, NULL) )
    {
        TORIRS_LOG("Failed to decompress dat2 archive for table %d\n", table_id);
        RSCache_Dat2DiskArchiveFree(raw);
        return NULL;
    }
    raw->archive_id = archive_id;
    raw->table_id = table_id;
    raw->file_count = 0;
    LongFrame_Archive((uint64_t)raw->data_size, lf_t0);
    return raw;
}

/* The worker thread's IO channel, or NULL: no thread was given, or the cache is
 * not identified. Made by whoever first has a read that could go, one coming
 * straight here or one the frame budget held: by then the cache's identity is
 * known (the disk's profile is set after the executor is given the thread). */
static struct ToriPlatform_WorkerDecode*
worker_decode_channel(struct PlatformX_IO* px)
{
    if( !px->worker_thread )
        return NULL;
    if( !px->worker_decode )
    {
        struct RSCache const* profile = RSCache_ProfileIsIdentified(&px->dat2_disk->profile) ? &px->dat2_disk->profile
                                                                                           : &px->cache_profile;

        if( !RSCache_ProfileIsIdentified(profile) )
            return NULL;
        px->worker_decode = ToriPlatform_WorkerDecode_New(px->worker_thread, profile, px->dat2_disk->directory);
    }
    return px->worker_decode;
}

/*
 * The executor's side of the worker thread's IO channel. A plain dat2 read
 * that missed the LRU, of a batch whose main queue is not draining on it
 * (ToriPlatform_WorkerDecode_Could), reads its raw container; one of at least
 * TORIPLATFORM_WORKER_DECODE_MIN_BYTES is sent to the thread (which reads the
 * store itself) and parked here with its raw bytes for the inline fallback;
 * a smaller one is decompressed from those bytes now, as the plain read
 * would have. 1: answered or parked; 0: take the ordinary path.
 */
static int
worker_decode_try(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    int table_id,
    int archive_id)
{
    struct RSCache_Dat2DiskArchive* raw;
    struct RSCache_Dat2DiskArchive* archive;
    struct WorkerDecodeRow* row;
    uint32_t token;

    if( !px->current_io || !worker_decode_channel(px) )
        return 0;
    if( !ToriPlatform_WorkerDecode_Could(px->worker_decode, px->current_io, item) )
        return 0;
    /* The group is out on the thread already (a burst of record loads all
     * asking for one config group before any has it): this read follows that
     * one, answered from the LRU when it lands -- one decompression, as the
     * game thread's path shares one. */
    for( int i = 0; i < px->worker_rows_count; i++ )
        if( px->worker_rows[i].table_id == table_id && px->worker_rows[i].archive_id == archive_id )
        {
            row = worker_row_new(px);
            *row = px->worker_rows[i];
            row->item = item;
            row->raw = NULL;
            item->pending++;
            return 1;
        }
    raw = RSCache_Dat2DiskArchiveNewLoadRaw(px->dat2_disk, table_id, archive_id);
    if( !raw )
        return 0;
    token = raw->data_size >= TORIPLATFORM_WORKER_DECODE_MIN_BYTES
                ? ToriPlatform_WorkerDecode_Send(px->worker_decode, item->u.cache.table_id, archive_id)
                : 0;
    if( !token )
    {
        archive = worker_decode_inline(raw, table_id, archive_id);
        if( !archive )
        {
            item->error_code = -1;
            return 1;
        }
        (void)dat2_answer_archive(px, item, archive, table_id, archive_id);
        return 1;
    }
    row = worker_row_new(px);
    row->token = token;
    row->item = item;
    row->raw = raw;
    row->table_id = table_id;
    row->archive_id = archive_id;
    item->pending++;
    return 1;
}

/* Pump: the thread's answers, each into its parked item: the decoded bytes
 * as the archive, or -- not resident, failed, the thread lost -- the parked
 * raw bytes decompressed here. */
static void
worker_decode_service(struct PlatformX_IO* px)
{
    struct ToriPlatform_WorkerDecodeResult result;

    if( !px->worker_decode )
        return;
    while( ToriPlatform_WorkerDecode_Take(px->worker_decode, &result) )
    {
        struct WorkerDecodeRow row;
        struct RSCache_Dat2DiskArchive* archive;
        int at;

        /* The read that sent it (it holds the raw bytes) ... */
        for( at = 0; at < px->worker_rows_count; at++ )
            if( px->worker_rows[at].token == result.token && px->worker_rows[at].raw )
                break;
        assert(at < px->worker_rows_count && "an answer for a read that was not parked");
        row = px->worker_rows[at];
        px->worker_rows[at] = px->worker_rows[--px->worker_rows_count];
        if( result.status == TORIPLATFORM_WORKER_DECODE_OK )
        {
            RSCache_Dat2DiskArchiveFree(row.raw);
            archive = RSCACHE_MALLOC(sizeof(*archive));
            assert(archive);
            memset(archive, 0, sizeof(*archive));
            archive->data = result.bytes;
            archive->data_size = result.size;
            archive->table_id = row.table_id;
            archive->archive_id = row.archive_id;
        }
        else
            archive = worker_decode_inline(row.raw, row.table_id, row.archive_id);
        if( archive )
            (void)dat2_answer_archive(px, row.item, archive, row.table_id, row.archive_id);
        else
            row.item->error_code = -1;
        assert(row.item->pending > 0);
        row.item->pending--;
        /* ... and every read that followed it: the LRU's archive, shared. */
        for( at = 0; at < px->worker_rows_count; )
        {
            struct WorkerDecodeRow follower = px->worker_rows[at];
            struct RSCache_Dat2DiskArchive* shared;

            if( follower.token != result.token )
            {
                at++;
                continue;
            }
            px->worker_rows[at] = px->worker_rows[--px->worker_rows_count];
            shared = archive ? dat2_archive_cache_get(px, follower.table_id, follower.archive_id) : NULL;
            if( shared )
            {
                RSCache_Dat2DiskArchiveRetain(shared);
                follower.item->data = shared;
                follower.item->data_size = sizeof(struct RSCache_Dat2DiskArchive);
                follower.item->error_code = 0;
            }
            else
                follower.item->error_code = -1;
            assert(follower.item->pending > 0);
            follower.item->pending--;
        }
    }
}

void
PlatformX_IO_SetWorkerThread(
    struct PlatformX_IO* px,
    struct ToriPlatform_WorkerThread* thread)
{
    assert(px);
    assert(thread);
    assert(!px->worker_thread);
    /* A dat2 cache on disk only: the thread reads the directory this
     * executor reads (with its own handles; a group the JS5 client appended
     * is there once its idx record is). A dat1 executor sends nothing. The
     * channel itself is made at the first read that could go
     * (worker_decode_try), once the cache's identity is known. */
    if( !px->dat2_disk || !px->dat2_disk->directory )
        return;
    px->worker_thread = thread;
}

bool
PlatformX_IO_WorkerDecodeStats(
    struct PlatformX_IO const* px,
    struct ToriPlatform_WorkerDecodeStats* out)
{
    assert(px);
    assert(out);
    if( !px->worker_decode )
        return false;
    *out = ToriPlatform_WorkerDecode_Stats(px->worker_decode);
    return true;
}
#endif

/* Every read of a dat2 group comes through here: its trace line, and 1 for one that
 * a test wants to fail (TORIRS_IO_FAIL). */
static int
dat2_read_refused(
    int logical_table,
    int table_id,
    int archive_id)
{
    static int trace_enabled = -1;

#if !defined(NDEBUG)
    if( io_fail_wanted(logical_table, archive_id) )
    {
        TORIRS_LOG("io_fail: table=%d archive=%d failed on purpose (TORIRS_IO_FAIL)\n", logical_table, archive_id);
        return 1;
    }
#else
    (void)logical_table;
#endif
    if( trace_enabled < 0 )
        trace_enabled = ToriTelemetry_DebugEnv("TORIRS_IO_TRACE") != NULL;
    if( trace_enabled )
        TORIRS_LOG("io_trace: dat2 table=%d archive=%d\n", table_id, archive_id);
    return 0;
}

static int
load_cache_item_dat2(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int logical_table = item->u.cache.table_id;
    int table_id = dat2_resolve_table(px, logical_table);
    int archive_id = item->u.cache.archive_id;
    struct RSCache_Dat2DiskArchive* archive = NULL;

    assert(px->dat2_disk);

    if( table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        TORIRS_LOG("dat2: logical table %d has no table in this cache's branch (game %s)\n",
            logical_table,
            RSCache_GameName(px->dat2_disk->profile.game));
        item->error_code = -1;
        return -1;
    }

    if( dat2_read_refused(logical_table, table_id, archive_id) )
    {
        item->error_code = -1;
        return -1;
    }

    {
        struct RSCache_Dat2DiskArchive* cached =
            dat2_archive_cache_get(px, table_id, archive_id);
        if( cached )
        {
            RSCache_Dat2DiskArchiveRetain(cached);
            archive = cached;
            item->data = archive;
            item->data_size = sizeof(struct RSCache_Dat2DiskArchive);
            item->error_code = 0;
            return 0;
        }
    }

#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    /* A large group a detached task asked for, with a worker thread up:
     * decompressed there (platform_worker_decode.h), the item pending until
     * Pump takes the answer. Otherwise the read below, as always. */
    if( worker_decode_try(px, item, table_id, archive_id) )
        return 0;
#endif

    /* A keyed read (a square's loc archive, IOItem_Cache::keyed) decrypts
     * with the key its MAP_KEY read answered; every other read is plain. The
     * load decides, from the cache's identity: a key applied to plain data
     * corrupts it. */
    {
        uint64_t const lf_t0 = LongFrame_Now();

        archive = RSCache_Dat2DiskArchiveNewLoadDecrypted(
            px->dat2_disk, table_id, archive_id,
            item->u.cache.keyed ? (uint32_t*)item->u.cache.key : NULL);
        if( archive )
            LongFrame_Archive((uint64_t)archive->data_size, lf_t0);
    }
    if( !archive )
    {
        if( item->u.cache.keyed )
            return map_key_refused(px, item, table_id, archive_id);
        item->error_code = -1;
        return -1;
    }
    return dat2_answer_archive(px, item, archive, table_id, archive_id);
}

/*
 * TORIRS_IOK_CACHE_GATHER on the desktop: the raw containers of a range of
 * groups, read from the disk this executor owns and handed over undecoded
 * (asyncio.h states the answer's layout). Always local: on a lane with a JS5
 * backing the preload prefetches the same range first, which is what brings
 * the groups onto that disk.
 */
static int
load_cache_gather_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int const logical_table = item->u.cache.table_id;
    int const first = item->u.cache.archive_id;
    int const count = item->u.cache.count;
    int table_id;
    struct RSCache_ReferenceTable* listing;
    struct RSCache_Dat2DiskArchive** raw;
    uint8_t* out;
    uint32_t* header;
    size_t total;
    size_t at;

    assert(count > 0);
    assert(first >= 0);
    if( cache_item_is_dat1(item) || !px->dat2_disk )
    {
        item->error_code = -1;
        return -1;
    }
    table_id = dat2_resolve_table(px, logical_table);
    if( table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        item->error_code = -1;
        return -1;
    }
    listing = RSCache_Dat2DiskReferenceTable(px->dat2_disk, table_id);
    raw = ToriMem_Calloc(ToriMem_Net(), (size_t)count, sizeof(*raw));
    assert(raw);
    total = 4u + 4u * (size_t)count;
    for( int i = 0; i < count; i++ )
    {
        int const id = first + i;
        if( !listing || !RSCache_ReferenceTableHasArchive(listing, id) )
            continue;
        raw[i] = RSCache_Dat2DiskArchiveNewLoadRaw(px->dat2_disk, table_id, id);
        if( raw[i] )
            total += (size_t)raw[i]->data_size;
    }
    out = ToriMem_Alloc(ToriMem_Net(), total);
    assert(out);
    header = (uint32_t*)out;
    header[0] = (uint32_t)count;
    at = 4u + 4u * (size_t)count;
    for( int i = 0; i < count; i++ )
    {
        uint32_t const size = raw[i] ? (uint32_t)raw[i]->data_size : 0u;
        header[1 + i] = size;
        if( !raw[i] )
            continue;
        memcpy(out + at, raw[i]->data, size);
        at += size;
        RSCache_Dat2DiskArchiveFree(raw[i]);
    }
    ToriMem_Free(ToriMem_Net(), raw);
    item->data = out;
    item->data_size = (int)total;
    item->error_code = 0;
    return 0;
}

/* A free row in the parked-read table, growing it when there is none. */
static struct RemotePendingItem*
remote_pending_alloc(struct PlatformX_IO* px)
{
    for( int i = 0; i < px->pending_count; i++ )
        if( !px->pending[i].in_use )
            return &px->pending[i];
    if( px->pending_count == px->pending_cap )
    {
        px->pending_cap = px->pending_cap ? px->pending_cap * 2 : 64;
        px->pending = ToriMem_Realloc(
            ToriMem_Net(), px->pending, (size_t)px->pending_cap * sizeof(*px->pending));
    }
    memset(&px->pending[px->pending_count], 0, sizeof(*px->pending));
    return &px->pending[px->pending_count++];
}

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
/*
 * TORIRS_IO_DEFER_MS=n: a desktop disk that answers like a remote cache. Every
 * cache read the disk would answer inside Process is parked instead and
 * answered by the first Pump at least n ms later -- the shape of a JS5 or
 * browser read, on a lane whose reads are otherwise never pending. A
 * diagnostic for the frame contract's waits (app.h, beside the runners): what
 * the queues and the frame loop do while every task waits on a read
 * (ToriRS_Pacer_LoopWait's NAP) can be run on any native lane with a local
 * cache. 0 or unset: off. The content test refuses it (content_test.c): its
 * clock is virtual, so use TORIRS_IO_DEFER_FRAMES there.
 */
static uint64_t
io_defer_ms(void)
{
    static long defer = -1;
    if( defer < 0 )
    {
        char const* env = getenv("TORIRS_IO_DEFER_MS");
        defer = env && env[0] ? strtol(env, NULL, 0) : 0;
        if( defer < 0 )
            defer = 0;
    }
    return (uint64_t)defer;
}

/*
 * TORIRS_IO_DEFER_FRAMES=n: the same deferral counted in client FRAMES (each
 * App_RunOnce, PlatformX_IO_SetFrameSource) instead of wall milliseconds. The
 * content test's client runs on a virtual clock whose frames cost microseconds
 * of wall time, so a deferral in ms is spent long before the frame budget is
 * (pm BUGTEST_ROUND1, bt-quests); in frames it is the same slowness on every
 * machine and in every run. Paired with TORIRS_CONTENT_TEST_RACE=1
 * (content_test.c) it is how a test drives a packet arriving while an earlier
 * packet's parallel task still waits for its read. An executor with no frame
 * source (an io server, the headless client) does not defer. 0 or unset: off.
 *
 *   TORIRS_IO_DEFER_JITTER=j  each deferred read waits n + 0..j frames, a
 *                             different number per read, so the ORDER reads
 *                             answer in varies from the order they were made;
 *   TORIRS_IO_DEFER_SEED=s    the seed of that draw (default 1): one seed is
 *                             one order, run after run;
 *   TORIRS_IO_DEFER_TABLES=t[,t...]  defer only cache reads of these logical
 *                             dat2 tables (RSCACHE_DAT2_TABLE_*: 7 models, 0
 *                             anims, 2 configs, ...): one asset kind at a time.
 *                             The LOGICAL id, not the cache's index: past 15
 *                             they differ. The world map (index 19) is 17;
 *                             19 is the dbtable index (index 21), which holds
 *                             up a login, not the map. On a desktop the map's
 *                             groups are read from disk when the map loads
 *                             ([preload:] groups=all fills nothing without
 *                             TORIRS_PRELOAD_FILL), so 17 delays that load.
 *
 * TORIRS_IO_DEFER_AFTER_MS below applies to it too.
 */
struct IoDeferFrames
{
    long frames;
    long jitter;
    uint32_t seed;
    /* Bit t set: table t is deferred. All set when TABLES is unset. */
    uint64_t tables;
    /* Reads deferred so far: the jitter draw's counter. */
    uint32_t serial;
};

static struct IoDeferFrames*
io_defer_frames_config(void)
{
    static struct IoDeferFrames cfg;
    static int read;

    if( !read )
    {
        char const* env = getenv("TORIRS_IO_DEFER_FRAMES");
        read = 1;
        cfg.frames = env && env[0] ? strtol(env, NULL, 0) : 0;
        if( cfg.frames < 0 )
            cfg.frames = 0;
        env = getenv("TORIRS_IO_DEFER_JITTER");
        cfg.jitter = env && env[0] ? strtol(env, NULL, 0) : 0;
        if( cfg.jitter < 0 )
            cfg.jitter = 0;
        env = getenv("TORIRS_IO_DEFER_SEED");
        cfg.seed = env && env[0] ? (uint32_t)strtoul(env, NULL, 0) : 1u;
        env = getenv("TORIRS_IO_DEFER_TABLES");
        if( env && env[0] )
        {
            char const* at = env;
            cfg.tables = 0;
            while( *at )
            {
                char* end = NULL;
                long const t = strtol(at, &end, 10);
                if( end == at )
                    break;
                if( t >= 0 && t < 64 )
                    cfg.tables |= (uint64_t)1 << t;
                at = *end == ',' ? end + 1 : end;
                if( end == at )
                    break;
            }
        }
        else
            cfg.tables = ~(uint64_t)0;
        if( cfg.frames > 0 )
            TORIRS_LOG(
                "io_defer: every cache read waits %ld+0..%ld frames (seed %u, tables %#llx)\n",
                cfg.frames,
                cfg.jitter,
                (unsigned)cfg.seed,
                (unsigned long long)cfg.tables);
    }
    return &cfg;
}

/* The frames one more deferred read waits: n plus a draw in 0..j that is a
 * pure function of the seed and the read's place in the order (splitmix32). */
static uint64_t
io_defer_frames_draw(struct IoDeferFrames* cfg)
{
    uint32_t h;

    assert(cfg);
    if( cfg->jitter <= 0 )
        return (uint64_t)cfg->frames;
    h = cfg->seed + 0x9e3779b9u * ++cfg->serial;
    h = (h ^ (h >> 16)) * 0x85ebca6bu;
    h = (h ^ (h >> 13)) * 0xc2b2ae35u;
    h ^= h >> 16;
    return (uint64_t)cfg->frames + (uint64_t)(h % (uint32_t)(cfg->jitter + 1));
}

/* Is `item` deferred in frames on this executor? */
static int
io_defer_frames_wanted(
    struct PlatformX_IO const* px,
    struct ToriRS_IOItem const* item)
{
    struct IoDeferFrames const* cfg = io_defer_frames_config();
    int const table = item->u.cache.table_id;

    if( cfg->frames <= 0 || !px->frames )
        return 0;
    if( table < 0 || table >= 64 )
        return cfg->tables == ~(uint64_t)0;
    return (cfg->tables >> table) & 1u;
}

/*
 * TORIRS_IO_DEFER_AFTER_MS=t: defer only the reads issued t ms or more after
 * the first read, so a run can boot and log in at disk speed and then play
 * against a slow cache (tools/rebuild_park_probe.sh: a REBUILD's gather that
 * outlasts a ground item's model read, without a bake so slow the session is
 * lost). Unset: every read, as before.
 */
static int
io_defer_active(
    struct PlatformX_IO const* px,
    struct ToriRS_IOItem const* item)
{
    static long after = -1;
    static uint64_t epoch_ms;

    if( io_defer_ms() == 0 && !io_defer_frames_wanted(px, item) )
        return 0;
    if( after < 0 )
    {
        char const* env = getenv("TORIRS_IO_DEFER_AFTER_MS");
        after = env && env[0] ? strtol(env, NULL, 0) : 0;
        if( after < 0 )
            after = 0;
        epoch_ms = PlatformWindow_Ticks64();
    }
    return PlatformWindow_Ticks64() >= epoch_ms + (uint64_t)after;
}

static void
io_defer_park(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    struct RemotePendingItem* pending = remote_pending_alloc(px);

    pending->in_use = 1;
    pending->source = REMOTE_SOURCE_DEFERRED;
    pending->item = item;
    pending->due_ms = io_defer_ms() ? PlatformWindow_Ticks64() + io_defer_ms() : 0;
    pending->due_frame =
        io_defer_frames_wanted(px, item) ? *px->frames + io_defer_frames_draw(io_defer_frames_config()) : 0;
    item->pending++;
}

/* Answer every deferred read whose time has come, from the disk. */
static void
io_defer_service(struct PlatformX_IO* px)
{
    uint64_t now_ms;
    uint64_t now_frame;

    if( io_defer_ms() == 0 && (io_defer_frames_config()->frames <= 0 || !px->frames) )
        return;
    now_ms = PlatformWindow_Ticks64();
    now_frame = px->frames ? *px->frames : 0;
    for( int i = 0; i < px->pending_count; i++ )
    {
        struct RemotePendingItem* pending = &px->pending[i];
        struct ToriRS_IOItem* item;

        if( !pending->in_use || pending->source != REMOTE_SOURCE_DEFERRED || pending->due_ms > now_ms ||
            pending->due_frame > now_frame )
            continue;
        item = pending->item;
        (void)PlatformX_IO_LoadItem(px, item);
        assert(item->pending > 0);
        item->pending--;
        memset(pending, 0, sizeof(*pending));
    }
}
#endif

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
static int
js5_queue_cache_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int archive = dat2_resolve_table(px, item->u.cache.table_id);
    int group = item->u.cache.archive_id;
    enum Js5RequestResult request;
    struct RemotePendingItem* pending;

    if( archive == RSCACHE_DAT2_DISK_TABLE_ABSENT )
        return load_cache_item_dat2(px, item);

    request = PlatformXIOJs5Cache_RequestGroup(px->js5, archive, group);
    if( request == JS5_REQUEST_ALREADY_READY )
        return load_cache_item_dat2(px, item);
    if( request == JS5_REQUEST_ERROR )
    {
        item->error_code = -1;
        return -1;
    }

    pending = remote_pending_alloc(px);
    pending->in_use = 1;
    pending->source = REMOTE_SOURCE_JS5;
    pending->item = item;
    pending->archive = archive;
    pending->group = group;
    item->pending++;
    return 0;
}

/*
 * A PREFETCH item on the JS5 wire: every group requested, one parked row per
 * group still to come. Answered NOW when nothing had to be asked for.
 *
 * `data_size` is left as the count the caller stated; on this lane a group
 * the server refuses is one the disk simply never gains, and the caller's
 * contract (asyncio.h) is that only a dead transport answers -1.
 */
static int
js5_queue_prefetch_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int archive = dat2_resolve_table(px, item->u.cache.table_id);
    int const* ids = item->data;
    int count = item->u.cache.archive_id;

    assert(ids);
    assert(count > 0);
    item->error_code = 0;
    item->data_size = count;
    if( archive == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        item->data_size = 0;
        return 0;
    }
    for( int i = 0; i < count; i++ )
    {
        enum Js5RequestResult request =
            PlatformXIOJs5Cache_RequestGroup(px->js5, archive, ids[i]);
        struct RemotePendingItem* pending;

        if( request != JS5_REQUEST_QUEUED )
            continue;
        pending = remote_pending_alloc(px);
        pending->in_use = 1;
        pending->source = REMOTE_SOURCE_JS5_PREFETCH;
        pending->item = item;
        pending->archive = archive;
        pending->group = ids[i];
        item->pending++;
    }
    return 0;
}

static void
js5_service_pending(
    struct PlatformX_IO* px,
    int terminal_failure)
{
    for( int i = 0; i < px->pending_count; i++ )
    {
        struct RemotePendingItem* pending = &px->pending[i];
        struct ToriRS_IOItem* item;
        int group_failed;

        if( !pending->in_use ||
            (pending->source != REMOTE_SOURCE_JS5 &&
             pending->source != REMOTE_SOURCE_JS5_PREFETCH) )
            continue;
        group_failed = PlatformXIOJs5Cache_GroupFailed(
            px->js5, pending->archive, pending->group);
        if( !terminal_failure && !group_failed && !PlatformXIOJs5Cache_GroupReady(
                                                        px->js5,
                                                        pending->archive,
                                                        pending->group) )
            continue;

        item = pending->item;
        if( pending->source == REMOTE_SOURCE_JS5_PREFETCH )
        {
            /* Nothing to load: the group is in the disk now, or refused,
             * and either way the row is what held the item. */
            if( terminal_failure )
                item->error_code = -1;
        }
        else if( terminal_failure || group_failed )
            item->error_code = -1;
        else
            load_cache_item_dat2(px, item);
        assert(item->pending > 0);
        item->pending--;
        memset(pending, 0, sizeof(*pending));
    }
}
#endif

/* Region -> map archive id, from the versionlist map_index the disk decoded at
 * open (LostCity OnDemand). Returns -1 for a square the cache does not ship —
 * legitimate at the edges of the built world, so callers report rather than
 * assert. */
static int
dat1_map_archive_id(
    struct PlatformX_IO* px,
    int map_square_id,
    int want_scenery,
    enum CacheSource source)
{
    struct RSCache_MapSquares* squares = NULL;

#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    /* Same table, other source: the server's versionlist, decoded when the
     * on-demand handle opened. Selected by source rather than by falling back
     * off a NULL disk, so this reads the same way the archive load below does. */
    if( source == CACHE_SOURCE_ON_DEMAND )
        squares = PlatformXIOOnDemand_MapSquares(px->dat1_on_demand);
    else
#else
    (void)source;
#endif
        squares = px->dat1_disk ? px->dat1_disk->map_squares : NULL;

    if( !squares )
        return -1;
    for( int i = 0; i < squares->squares_count; i++ )
    {
        if( squares->squares[i].map_id != map_square_id )
            continue;
        return want_scenery ? squares->squares[i].loc_archive_id
                            : squares->squares[i].terrain_archive_id;
    }
    return -1;
}

static int
load_cache_item_dat1(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    enum CacheSource source)
{
    int table_id = item->u.cache.table_id;
    int archive_id = item->u.cache.archive_id;
    int flags = item->u.cache.flags;
    struct RSCache_Dat1DiskArchive* archive = NULL;

    /* Exactly one dat1 source is configured, so a source that is not the
     * on-demand handle must be a disk. Reading through a NULL disk is what
     * this catches, and it now says so without a per-build spelling: the
     * on-demand arm is only reachable when that handle exists, because that is
     * the only way cache_source_for names it. */
    assert(source == CACHE_SOURCE_ON_DEMAND || px->dat1_disk);

    if( flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN || flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
    {
        archive_id = dat1_map_archive_id(
            px, archive_id, flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY, source);
        if( archive_id < 0 )
        {
            item->error_code = -1;
            return -1;
        }
    }
    else if(
        table_id != RSCACHE_DAT1_DISK_TABLE_MODELS &&
        table_id != RSCACHE_DAT1_DISK_TABLE_CONFIGS &&
        table_id != RSCACHE_DAT1_DISK_TABLE_ANIMATIONS )
    {
        item->error_code = -1;
        return -1;
    }

#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    if( source == CACHE_SOURCE_ON_DEMAND )
        archive = PlatformXIOOnDemand_ArchiveLoad(px->dat1_on_demand, table_id, archive_id);
    else
#endif
        archive = RSCache_Dat1DiskArchiveNewLoad(px->dat1_disk, table_id, archive_id);
    if( !archive )
    {
        item->error_code = -1;
        return -1;
    }

    item->data = archive;
    item->data_size = sizeof(struct RSCache_Dat1DiskArchive);
    item->error_code = 0;
    return 0;
}

#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
/*
 * Put a dat1 read on the on-demand wire, or answer it now.
 *
 * The address is resolved here, once, exactly as the blocking load resolves
 * it (a map read names a SQUARE, and only the versionlist knows the archive).
 * A hydration-cache hit and a jag archive are answered inside Begin; the
 * rest is a row in the parked table until the pump says it has landed.
 */
static int
od_queue_cache_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int table_id = item->u.cache.table_id;
    int archive_id = item->u.cache.archive_id;
    int flags = item->u.cache.flags;
    struct RSCache_Dat1DiskArchive* archive = NULL;
    struct RemotePendingItem* pending;

    if( flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN || flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
    {
        archive_id = dat1_map_archive_id(
            px, archive_id, flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY, CACHE_SOURCE_ON_DEMAND);
        if( archive_id < 0 )
        {
            item->error_code = -1;
            return -1;
        }
    }
    else if(
        table_id != RSCACHE_DAT1_DISK_TABLE_MODELS &&
        table_id != RSCACHE_DAT1_DISK_TABLE_CONFIGS &&
        table_id != RSCACHE_DAT1_DISK_TABLE_ANIMATIONS )
    {
        item->error_code = -1;
        return -1;
    }

    if( PlatformXIOOnDemand_ArchiveLoadBegin(px->dat1_on_demand, table_id, archive_id, &archive) )
    {
        if( !archive )
        {
            item->error_code = -1;
            return -1;
        }
        item->data = archive;
        item->data_size = sizeof(struct RSCache_Dat1DiskArchive);
        item->error_code = 0;
        return 0;
    }

    pending = remote_pending_alloc(px);
    pending->in_use = 1;
    pending->source = REMOTE_SOURCE_ON_DEMAND;
    pending->item = item;
    pending->archive = table_id;
    pending->group = archive_id;
    item->pending++;
    return 0;
}

/* Move the wire, then answer every parked dat1 read that has landed. */
static void
od_service_pending(struct PlatformX_IO* px)
{
    if( !px->dat1_on_demand )
        return;
    PlatformXIOOnDemand_Pump(px->dat1_on_demand);
    for( int i = 0; i < px->pending_count; i++ )
    {
        struct RemotePendingItem* pending = &px->pending[i];
        struct ToriRS_IOItem* item;
        struct RSCache_Dat1DiskArchive* archive = NULL;

        if( !pending->in_use || pending->source != REMOTE_SOURCE_ON_DEMAND )
            continue;
        if( !PlatformXIOOnDemand_ArchiveLoadPoll(
                px->dat1_on_demand, pending->archive, pending->group, &archive) )
            continue;
        item = pending->item;
        if( archive )
        {
            item->data = archive;
            item->data_size = sizeof(struct RSCache_Dat1DiskArchive);
            item->error_code = 0;
        }
        else
            item->error_code = -1;
        assert(item->pending > 0);
        item->pending--;
        memset(pending, 0, sizeof(*pending));
    }
}
#endif

/*
 * One cache read, dispatched on its source.
 *
 * Both remote backings appear here, at the same level, which is the whole
 * point of the enum: the container split that used to be the only thing this
 * function said is now one arm of it rather than the shape of it.
 */
static int
load_cache_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    enum CacheSource const source = cache_source_for(px, item);

    switch( source )
    {
    case CACHE_SOURCE_JS5:
        /*
         * Only ever reached for a group that is already resident: Process
         * parks everything else on the JS5 client and resumes it here once the
         * bytes have landed in the disk. So this is a disk read, and it is the
         * same one CACHE_SOURCE_DISK does -- what differs is who filled it.
         */
        return load_cache_item_dat2(px, item);
    case CACHE_SOURCE_ON_DEMAND:
        return load_cache_item_dat1(px, item, source);
    case CACHE_SOURCE_DISK:
        return cache_item_is_dat1(item) ? load_cache_item_dat1(px, item, source)
                                        : load_cache_item_dat2(px, item);
    }

    /* No default above, so a source added without an arm is a compiler
     * warning rather than a silent fall-through to the wrong container. */
    item->error_code = -1;
    return -1;
}

static int
load_reference_table_item(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    int table_id = dat2_resolve_table(px, item->u.reference_table.table_id);
    struct RSCache_ReferenceTable* table = NULL;

    assert(px->dat2_disk);

    if( table_id == RSCACHE_DAT2_DISK_TABLE_ABSENT )
    {
        item->error_code = -1;
        return -1;
    }

    /* The disk's own table, which it decodes once to read the archives the
     * load tasks ask for next: the task's holder shares it rather than
     * decoding a second copy (~3.4 MB of OSRS 243's tables). A table the
     * disk replaces later (a JS5 install) stays alive for this holder. */
    uint64_t const lf_t0 = LongFrame_Now();
    table = RSCache_Dat2DiskReferenceTable(px->dat2_disk, table_id);
    LongFrame_RefTable(lf_t0);
    if( !table )
    {
        item->error_code = -1;
        return -1;
    }

    item->data = RSCache_ReferenceTableShare(table);
    item->data_size = sizeof(struct RSCache_ReferenceTable);
    item->error_code = 0;
    return 0;
}

int
PlatformX_IO_LoadItem(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    assert(px);
    assert(item);

    /* Before the clear below: a write is the one item that arrives carrying
     * data, and zeroing those two fields here would hand the platform an empty
     * file to write. */
    if( item->kind == TORIRS_IOK_FILE_WRITE )
    {
        item->error_code = 0;
        return write_client_file_item(item);
    }
    /* A derived write lends its bytes the same way. */
    if( item->kind == TORIRS_IOK_DERIVED_WRITE )
        return write_derived_item(px, item);
    /* Before the clear too: a launch item lends its request body the same way
     * (the launch service's banner above). */
    if( item_is_launch(item) )
        return answer_launch_item(item);
    if( item_is_auth(item) )
        return answer_auth_item(item);
    if( item_is_files(item) )
        return answer_files_item(item);
    /* A prefetch on a source that answers inside LoadItem is already
     * resident by definition -- the disk is the store -- so every group
     * "landed" without a read. The lent id array stays the caller's. */
    if( item->kind == TORIRS_IOK_CACHE_PREFETCH )
    {
        item->error_code = 0;
        item->data_size = item->u.cache.archive_id;
        return 0;
    }

    item->data = NULL;
    item->data_size = 0;
    item->error_code = 0;

    switch( item->kind )
    {
    case TORIRS_IOK_CACHE:
        return load_cache_item(px, item);
    case TORIRS_IOK_CACHE_GATHER:
        return load_cache_gather_item(px, item);
    case TORIRS_IOK_CONFIG_FILE:
        return load_file_item(px, item, px->config_dir, item->u.config_file.path);
    case TORIRS_IOK_SCRIPT:
        return read_script_item(px, item);
    case TORIRS_IOK_REFERENCE_TABLE:
        return load_reference_table_item(px, item);
    case TORIRS_IOK_FILE_READ:
        return read_client_file_item(item);
    case TORIRS_IOK_DERIVED_READ:
        return read_derived_item(px, item);
    case TORIRS_IOK_MAP_KEY:
        return answer_map_key(px, item);
    default:
        item->error_code = -1;
        return -1;
    }
}

/*
 * Local hits never park: a disk read is answered inside Process. Only a
 * remote miss leaves an item pending, and this is where such an item is
 * answered -- the JS5 client and the on-demand proxy get a turn, and every
 * row whose group has come back fills its item and lets its count down.
 */
void
PlatformX_IO_Pump(struct PlatformX_IO* px)
{
    assert(px);
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
    if( px->js5 )
        PlatformXIO_Js5Pump(px, PlatformWindow_Ticks64());
    io_defer_service(px);
#endif
    budget_note_walk(px);
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    /* The worker thread's answers: between the walk's note and the exit's, so
     * the decompressions it did are not counted as this thread's time. */
    worker_decode_service(px);
#endif
    budget_service(px);
    budget_note_exit(px);
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    od_service_pending(px);
#endif
}

/*
 * Whatever stored_file_read's second leg last found.
 *
 * On the desktop there is no second leg, so this is yes for the life of the
 * process -- see the header for why that is an answer and not a stub. On the
 * browser lane it is the page's server, and the flag moves only on evidence: a
 * request that went unanswered raises it, and any answer at all -- bytes, or
 * an honest "no such file" -- clears it.
 *
 * Yes until proven otherwise, which is the right default for the frames before
 * anything has been asked for. A client that started with its plugin UI
 * switched off waiting for proof of life would never get it: the proof is a
 * request, and the requests are made by the things that UI leads to.
 */
int
PlatformX_IO_ServerReachable(struct PlatformX_IO* px)
{
    assert(px);
    return !px->transport_down;
}

/* ---- the frame budget (platform/platform_io_budget.h) -------------------- */

/* A read the budget may hold: a cache read the disk answers inside Process,
 * the reads that cost a decompression. Everything else -- a file, a script,
 * a write, a reference table, a read parked on a remote source -- is
 * answered as asked. */
static int
budget_item_holdable(struct ToriRS_IOItem const* item)
{
    return item->kind == TORIRS_IOK_CACHE || item->kind == TORIRS_IOK_CACHE_GATHER;
}

static uint64_t
budget_now(struct PlatformX_IO const* px)
{
    /* The derived records' monotonic clock: this file is linked without a
     * window too (the io_server, the tests). */
    return px->budget_clock ? px->budget_clock(px->budget_clock_ud) : derived_now_ns() / 1000u;
}

void
PlatformX_IO_SetBudgetClock(
    struct PlatformX_IO* px,
    uint64_t (*now_us)(void* ud),
    void* ud)
{
    assert(px);
    assert(now_us);
    px->budget_clock = now_us;
    px->budget_clock_ud = ud;
}

/* TORIRS_IO_BUDGET_TRACE=<ms>: every cache read that took that long or
 * longer to answer says what it was (table, archive) and in which scope. */
static uint64_t
budget_trace_us(void)
{
    static long trace = -1;
    if( trace < 0 )
    {
        /* TORIRS_IO_BUDGET_TRACE=<ms>: telemetry's io_budget source's value. */
        char const* env = ToriTelemetry_Value(TORI_TELEM_SRC_IO_BUDGET);
        trace = env && env[0] ? strtol(env, NULL, 0) * 1000 : 0;
        if( trace < 0 )
            trace = 0;
    }
    return (uint64_t)trace;
}

/* `item` was answered, in one go from `t0` on (0: not traced): its trace line, when
 * that was slow. */
static void
budget_trace(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem const* item,
    char const* how,
    uint64_t t0)
{
    if( t0 && budget_now(px) - t0 >= budget_trace_us() )
        TORI_TELEM_LINE(IO_BUDGET,
            "io_budget: slow read %s table=%d archive=%d kind=%d %.2fms\n",
            how,
            (int)item->u.cache.table_id,
            (int)item->u.cache.archive_id,
            (int)item->kind,
            (double)(budget_now(px) - t0) / 1000.0);
}

/* LoadItem, traced. */
static int
budget_load(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item,
    char const* how)
{
    uint64_t const t0 = budget_trace_us() ? budget_now(px) : 0;
    int const rc = PlatformX_IO_LoadItem(px, item);

    budget_trace(px, item, how, t0);
    return rc;
}

/* Would the budget hold this read: a cache read, and one its owner lets wait
 * (PlatformX_IO_SetHoldFilter). */
static int
budget_may_hold(
    struct PlatformX_IO const* px,
    struct ToriRS_IOItem const* item)
{
    if( !budget_item_holdable(item) )
        return 0;
    return !px->hold_filter || px->hold_filter(px->hold_filter_ud, item);
}

void
PlatformX_IO_SetHoldFilter(
    struct PlatformX_IO* px,
    int (*may_hold)(
        void* ud,
        struct ToriRS_IOItem const* item),
    void* ud)
{
    assert(px);
    assert(may_hold);
    px->hold_filter = may_hold;
    px->hold_filter_ud = ud;
}

/* One call's answers: counted into the window when it answered any. */
static void
budget_note_call(
    struct PlatformX_IO* px,
    int items,
    uint64_t us)
{
    struct PlatformIOBudgetStats* s = &px->budget_stats;

    if( items <= 0 )
        return;
    if( px->budget_scope == PLATFORM_IO_SCOPE_PLAIN )
    {
        s->plain_items += items;
        s->plain_us += us;
    }
    s->calls++;
    s->items += items;
    s->us += us;
    if( us > s->call_us_max )
        s->call_us_max = us;
    if( items > s->call_items_max )
        s->call_items_max = items;
}

static void
budget_hold(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    struct PlatformXIOHeld* slot;

    if( px->held_count == px->held_cap )
    {
        int const cap = px->held_cap ? px->held_cap * 2 : 256;
        struct PlatformXIOHeld* ring = ToriMem_Alloc(ToriMem_Net(), (size_t)cap * sizeof(*ring));

        /* Unwrapped into the new ring, oldest first. */
        for( int i = 0; i < px->held_count; i++ )
            ring[i] = px->held[(px->held_head + i) % px->held_cap];
        ToriMem_Free(ToriMem_Net(), px->held);
        px->held = ring;
        px->held_cap = cap;
        px->held_head = 0;
    }
    slot = &px->held[(px->held_head + px->held_count) % px->held_cap];
    slot->item = item;
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    slot->io = px->current_io;
#else
    slot->io = NULL;
#endif
    slot->since_us = budget_now(px);
    slot->since_window = px->budget_window;
    px->held_count++;
    px->budget_stats.held_total++;
    px->budget_stats.held_now = PlatformX_IO_BudgetHeld(px);
    item->pending++;
}

/* `held` is answered: it waits no more. */
static void
budget_release(
    struct PlatformX_IO* px,
    struct PlatformXIOHeld const* held)
{
    uint64_t const waited = budget_now(px) - held->since_us;
    uint32_t const windows = px->budget_window - held->since_window;

    assert(held->item->pending > 0);
    held->item->pending--;
    if( waited > px->budget_stats.wait_us_max )
        px->budget_stats.wait_us_max = waited;
    if( windows > px->budget_stats.wait_windows_max )
        px->budget_stats.wait_windows_max = windows;
}

/*
 * Answer one held read (already out of the ring) from the disk.
 *
 * THE FRAME BUDGET AND THE WORKER THREAD'S IO SUBSYSTEM: a read the budget
 * holds is not out on the worker -- held, it was never sent. When the window
 * SERVES it (`io` = the batch it was asked in), it may go to the worker as any
 * read (worker_decode_try: large, plain, the main queue not draining on it
 * now): the window is then charged only the raw read this thread did, not the
 * decompression it did not. EXPEDITED (`io` NULL: the main queue is draining
 * on it) it is decompressed here, now.
 */
static void
budget_answer(
    struct PlatformX_IO* px,
    struct PlatformXIOHeld const* held,
    struct ToriRS_IOBatch* io)
{
    struct ToriRS_IOItem* item = held->item;
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    struct ToriRS_IOBatch* const was = px->current_io;

    px->current_io = io;
#else
    (void)io;
#endif
    (void)budget_load(px, item, "held");
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    px->current_io = was;
#endif
    budget_release(px, held);
}

/* ---- held reads, unpacked in steps ------------------------------------------ */

static void
budget_unpacking_free(struct PlatformX_IO* px)
{
    for( int i = 0; i < px->unpacking_count; i++ )
    {
        RSCache_UnpackFree(px->unpacking[i].unpack);
        RSCache_Dat2DiskArchiveFree(px->unpacking[i].raw);
    }
    ToriMem_Free(ToriMem_Net(), px->unpacking);
}

/* Does this thread unpack what `held` reads? Not when it is here already, when
 * the worker thread takes it, or when it is no group of a dat2 table. */
static int
budget_unpacks_here(
    struct PlatformX_IO* px,
    struct PlatformXIOHeld const* held)
{
    struct ToriRS_IOItem const* const item = held->item;
    int table_id;

    if( item->kind != TORIRS_IOK_CACHE || cache_item_is_dat1(item) || !px->dat2_disk )
        return 0;
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    if( held->io && worker_decode_channel(px) && ToriPlatform_WorkerDecode_Could(px->worker_decode, held->io, item) )
        return 0;
#endif
    table_id = dat2_resolve_table(px, item->u.cache.table_id);
    return table_id != RSCACHE_DAT2_DISK_TABLE_ABSENT && !dat2_archive_cache_get(px, table_id, item->u.cache.archive_id);
}

/* The row that unpacks what the `at`-th waits for: itself, or the one it follows. */
static int
budget_unpacking_first(
    struct PlatformX_IO const* px,
    int at)
{
    for( int i = 0; i < at; i++ )
        if( px->unpacking[i].table_id == px->unpacking[at].table_id &&
            px->unpacking[i].archive_id == px->unpacking[at].archive_id )
            return i;
    return at;
}

/* `held`, out of the ring: answered, or read and put with those to unpack. 1: it
 * is answered. */
static int
budget_open(
    struct PlatformX_IO* px,
    struct PlatformXIOHeld const* held)
{
    struct ToriRS_IOItem const* const item = held->item;
    struct PlatformXIOUnpacking* row;

    if( !budget_unpacks_here(px, held) )
    {
        budget_answer(px, held, held->io);
        return 1;
    }
    if( !px->unpacking )
        px->unpacking = ToriMem_Calloc(ToriMem_Net(), BUDGET_UNPACKING_MAX, sizeof(*px->unpacking));
    assert(px->unpacking);
    assert(px->unpacking_count < BUDGET_UNPACKING_MAX);
    row = &px->unpacking[px->unpacking_count];
    *row = (struct PlatformXIOUnpacking){ .held = *held,
        .table_id = dat2_resolve_table(px, item->u.cache.table_id),
        .archive_id = item->u.cache.archive_id };
    if( budget_unpacking_first(px, px->unpacking_count) != px->unpacking_count )
    {
        px->unpacking_count++;
        return 0;
    }
    if( !dat2_read_refused(item->u.cache.table_id, row->table_id, row->archive_id) )
        row->raw = RSCache_Dat2DiskArchiveNewLoadRaw(px->dat2_disk, row->table_id, row->archive_id);
    if( !row->raw )
    {
        if( item->u.cache.keyed )
            (void)map_key_refused(px, held->item, row->table_id, row->archive_id);
        else
            held->item->error_code = -1;
        budget_release(px, held);
        return 1;
    }
    {
        uint32_t const* const key = item->u.cache.keyed ? (uint32_t const*)item->u.cache.key : NULL;
        uint8_t const* const container = (uint8_t const*)row->raw->data;
        row->work_left = RSCache_UnpackWork(container, (size_t)row->raw->data_size, key);
        row->unpack = RSCache_UnpackBegin(container, (size_t)row->raw->data_size, key);
    }
    px->unpacking_count++;
    return 0;
}

/* `row` is unpacked, or cannot be: its item's answer. */
static void
budget_unpacked(
    struct PlatformX_IO* px,
    struct PlatformXIOUnpacking* row,
    int is_sound)
{
    struct ToriRS_IOItem* const item = row->held.item;
    struct RSCache_Dat2DiskArchive* const archive = row->raw;

    if( is_sound )
    {
        RSCACHE_FREE(archive->data);
        archive->data = (char*)RSCache_UnpackTake(row->unpack, &archive->data_size);
        archive->table_id = row->table_id;
        archive->archive_id = row->archive_id;
        archive->file_count = 0;
    }
    RSCache_UnpackFree(row->unpack);
    if( is_sound )
        (void)dat2_answer_archive(px, item, archive, row->table_id, row->archive_id);
    else
    {
        RSCache_Dat2DiskArchiveFree(archive);
        if( item->u.cache.keyed )
            (void)map_key_refused(px, item, row->table_id, row->archive_id);
        else
            item->error_code = -1;
    }
    budget_release(px, &row->held);
}

/* Row `at` out of the list, the order of the rest kept. */
static struct PlatformXIOUnpacking
budget_unpacking_take(
    struct PlatformX_IO* px,
    int at)
{
    struct PlatformXIOUnpacking const row = px->unpacking[at];

    px->unpacking_count--;
    memmove(&px->unpacking[at], &px->unpacking[at + 1], (size_t)(px->unpacking_count - at) * sizeof(row));
    return row;
}

/* A step of row `at`, which unpacks for itself, or all of it. Returns how many reads
 * are answered: 0, or it and those that follow it. */
static int
budget_unpack_step(
    struct PlatformX_IO* px,
    int at,
    uint64_t work)
{
    uint64_t const lf_t0 = LongFrame_Now();
    struct PlatformXIOUnpacking row = px->unpacking[at];
    enum RSCache_UnpackStatus status;
    int answered = 1;

    assert(row.unpack);
    status = RSCache_UnpackStep(row.unpack, work);
    LongFrame_Archive(0, lf_t0);
    if( status == RSCACHE_UNPACK_MORE )
    {
        px->unpacking[at].work_left -= work < row.work_left ? work : row.work_left;
        return 0;
    }
    (void)budget_unpacking_take(px, at);
    budget_unpacked(px, &row, status == RSCACHE_UNPACK_DONE);
    /* From the LRU, or refused as this one was. */
    for( int i = at; i < px->unpacking_count; )
        if( px->unpacking[i].table_id == row.table_id && px->unpacking[i].archive_id == row.archive_id )
        {
            struct PlatformXIOUnpacking const follower = budget_unpacking_take(px, i);
            budget_answer(px, &follower.held, NULL);
            answered++;
        }
        else
            i++;
    return answered;
}

/* Whose step is next: the one with the least left, so that a small group does not
 * wait for a large one; and every other time the oldest, so that small ones, however
 * many come, do not keep a large one from its end. */
static int
budget_unpacking_next(struct PlatformX_IO const* px)
{
    int next = 0;

    if( px->unpacking_oldest_next )
        return 0;
    for( int i = 1; i < px->unpacking_count; i++ )
        /* (One that follows another has nothing to do itself.) */
        if( budget_unpacking_first(px, i) == i && px->unpacking[i].work_left < px->unpacking[next].work_left )
            next = i;
    return next;
}

/* The least of a step of unpacking that is worth asking for: thousands of units. */
#define BUDGET_UNPACK_LEAST 20u

/* The next of those being unpacked, a step or all of it (`unbounded`). -1: the
 * ledger has no room for a step. Else how many are answered. */
static int
budget_unpack_some(
    struct PlatformX_IO* px,
    int unbounded)
{
    int const at = budget_unpacking_next(px);
    uint64_t const left = px->unpacking[at].work_left;
    uint64_t work = RSCACHE_UNPACK_ALL;

    if( !unbounded )
    {
        uint64_t const all = left < RSCACHE_UNPACK_SLICE ? RSCACHE_UNPACK_STEP_MIN + left : RSCACHE_UNPACK_SLICE;
        uint32_t const most = (uint32_t)(all / 1000u) + 1u;

        work = (uint64_t)1000u *
               Ledger_AskUpTo(px->ledger, LEDGER_UNPACK, most < BUDGET_UNPACK_LEAST ? most : BUDGET_UNPACK_LEAST, most, 0);
        if( work == 0u )
            return -1;
    }
    px->unpacking_oldest_next = !px->unpacking_oldest_next;
    return budget_unpack_step(px, at, work);
}

/*
 * Answer the held reads from the oldest: all of them (`unbounded`), or while
 * the frame's ledger lets the next one start. A read is asked for as a read
 * and its unpacking by its size, a step at a time; small groups are unpacked past a
 * large one. Returns how many it answered.
 */
static int
budget_serve_held(
    struct PlatformX_IO* px,
    int unbounded)
{
    uint64_t const t0 = budget_now(px);
    uint64_t now;
    int served = 0;

    for( ;; )
    {
        int unpacked = -1;

        if( px->unpacking_count > 0 )
            unpacked = budget_unpack_some(px, unbounded);
        if( unpacked > 0 )
            served += unpacked;
        if( px->held_count > 0 && px->unpacking_count < BUDGET_UNPACKING_MAX &&
            (unbounded || Ledger_Ask(px->ledger, LEDGER_READ, 1, 0)) )
        {
            struct PlatformXIOHeld const held = px->held[px->held_head];

            px->held_head = (px->held_head + 1) % px->held_cap;
            px->held_count--;
            served += budget_open(px, &held);
        }
        else if( unpacked < 0 )
            break;
    }
    now = budget_now(px);
    if( unbounded )
        px->budget_stats.flushed += (uint64_t)served;
    px->budget_stats.held_now = PlatformX_IO_BudgetHeld(px);
    budget_note_call(px, served, now - t0);
    return served;
}

/* Entering a call: in the BUDGETED scope, the walk since the last BUDGETED
 * call of this window returned, counted. */
static void
budget_note_walk(struct PlatformX_IO* px)
{
    uint64_t walk;

    if( px->budget_scope != PLATFORM_IO_SCOPE_BUDGETED || !px->ledger || px->budget_last_exit_us == 0 )
        return;
    walk = budget_now(px) - px->budget_last_exit_us;
    px->budget_stats.walk_us += walk;
    px->budget_last_exit_us = 0;
}

/* Leaving a call: where the next one's charge starts from. */
static void
budget_note_exit(struct PlatformX_IO* px)
{
    px->budget_last_exit_us =
        px->budget_scope == PLATFORM_IO_SCOPE_BUDGETED && px->ledger ? budget_now(px) : 0;
}

/* What the held list gets from a Pump or the end of a Process in the
 * current scope. */
static void
budget_service(struct PlatformX_IO* px)
{
    if( PlatformX_IO_BudgetHeld(px) == 0 )
        return;
    /* No budget: nothing is held any more, so what was is answered. */
    if( px->budget_scope == PLATFORM_IO_SCOPE_FLUSH || !px->ledger )
        (void)budget_serve_held(px, 1);
    else if( px->budget_scope == PLATFORM_IO_SCOPE_BUDGETED )
        (void)budget_serve_held(px, 0);
}

void
PlatformX_IO_BudgetWindow(
    struct PlatformX_IO* px,
    struct Ledger* ledger)
{
    struct PlatformIOBudgetStats* s;

    assert(px);
    s = &px->budget_stats;
    px->ledger = ledger;
    px->budget_last_exit_us = 0;
    px->budget_window++;
    s->windows++;
    s->calls = 0;
    s->items = 0;
    s->us = 0;
    s->call_us_max = 0;
    s->call_items_max = 0;
    s->plain_items = 0;
    s->plain_us = 0;
    s->walk_us = 0;
}

int
PlatformX_IO_BudgetScope(
    struct PlatformX_IO* px,
    int scope)
{
    int was;

    assert(px);
    was = px->budget_scope;
    assert(scope == PLATFORM_IO_SCOPE_PLAIN || scope == PLATFORM_IO_SCOPE_BUDGETED || scope == PLATFORM_IO_SCOPE_FLUSH);
    px->budget_scope = scope;
    /* What runs between this and the next call is not a walk of one pump. */
    px->budget_last_exit_us = 0;
    return was;
}

int
PlatformX_IO_Expedite(
    struct PlatformX_IO* px,
    struct ToriRS_IOItem* item)
{
    assert(px);
    assert(item);
    for( int i = 0; i < px->unpacking_count; i++ )
    {
        uint64_t t0;

        if( px->unpacking[i].held.item != item )
            continue;
        t0 = budget_now(px);
        (void)budget_unpack_step(px, budget_unpacking_first(px, i), RSCACHE_UNPACK_ALL);
        budget_trace(px, item, "waited for", budget_trace_us() ? t0 : 0);
        px->budget_stats.expedited++;
        px->budget_stats.held_now = PlatformX_IO_BudgetHeld(px);
        budget_note_call(px, 1, budget_now(px) - t0);
        return 1;
    }
    for( int i = 0; i < px->held_count; i++ )
    {
        int const at = (px->held_head + i) % px->held_cap;
        struct PlatformXIOHeld held;
        uint64_t t0;

        if( px->held[at].item != item )
            continue;
        held = px->held[at];
        /* Out of the ring, keeping the order of the rest: those behind it
         * move up one. */
        for( int j = i; j + 1 < px->held_count; j++ )
            px->held[(px->held_head + j) % px->held_cap] = px->held[(px->held_head + j + 1) % px->held_cap];
        px->held_count--;
        t0 = budget_now(px);
        budget_answer(px, &held, NULL);
        px->budget_stats.expedited++;
        px->budget_stats.held_now = PlatformX_IO_BudgetHeld(px);
        budget_note_call(px, 1, budget_now(px) - t0);
        return 1;
    }
    return 0;
}

int
PlatformX_IO_BudgetHeld(struct PlatformX_IO const* px)
{
    assert(px);
    return px->held_count + px->unpacking_count;
}

void
PlatformX_IO_BudgetStats(
    struct PlatformX_IO const* px,
    struct PlatformIOBudgetStats* out)
{
    assert(px);
    assert(out);
    *out = px->budget_stats;
}

int
PlatformX_IO_Process(
    struct PlatformX_IO* px,
    struct ToriRS_IOBatch* io)
{
    assert(px);
    assert(io);

    int processed = 0;
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    px->current_io = io;
#endif
    /* BUDGETED with a budget: every disk cache read joins the held list's
     * tail, and the list is answered from its head below while the ledger
     * allows, so the order reads are answered in is the order they were
     * asked in. */
    int const hold = px->budget_scope == PLATFORM_IO_SCOPE_BUDGETED && px->ledger != NULL;
    uint64_t t0;
    int answered = 0;

    budget_note_walk(px);
    t0 = budget_now(px);
    for( int i = 0; i < io->active_count; i++ )
    {
        struct ToriRS_IOItem* item = io->active[i];

        /* A write carries its payload in these two fields — see LoadItem —
         * a prefetch lends its id array the same way, and a launch, an
         * account-server or a files item its request body. */
        if( item->kind != TORIRS_IOK_FILE_WRITE && item->kind != TORIRS_IOK_CACHE_PREFETCH &&
            item->kind != TORIRS_IOK_DERIVED_WRITE && !item_is_launch(item) && !item_is_auth(item) && !item_is_files(item) )
        {
            item->data = NULL;
            item->data_size = 0;
        }
        item->error_code = 0;

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5) || !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
        /* A source that parks is the only reason this loop does anything other
         * than call LoadItem. Asked as a question about the SOURCE, and both
         * remote backings answer yes: each is put on its wire here, its item
         * marked pending, and answered by Pump once it has landed. */
        if( (item->kind == TORIRS_IOK_CACHE || item->kind == TORIRS_IOK_CACHE_PREFETCH) &&
            cache_source_parks(cache_source_for(px, item)) )
        {
            int queued = -1;
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
            if( cache_source_for(px, item) == CACHE_SOURCE_JS5 )
                queued = item->kind == TORIRS_IOK_CACHE_PREFETCH
                             ? js5_queue_prefetch_item(px, item)
                             : js5_queue_cache_item(px, item);
#endif
#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
            if( cache_source_for(px, item) == CACHE_SOURCE_ON_DEMAND )
            {
                /* No dat1 prefetch: that era's preload has its own wire.
                 * Answered as "all landed" rather than refused, so a profile
                 * that ever asks is merely uncached, not broken. */
                if( item->kind == TORIRS_IOK_CACHE_PREFETCH )
                {
                    item->data_size = item->u.cache.archive_id;
                    queued = 0;
                }
                else
                    queued = od_queue_cache_item(px, item);
            }
#endif
            if( queued == 0 )
                processed++;
        }
        else
#endif
#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
            if( (item->kind == TORIRS_IOK_CACHE || item->kind == TORIRS_IOK_CACHE_GATHER) &&
                io_defer_active(px, item) )
        {
            io_defer_park(px, item);
            processed++;
        }
        else
#endif
            if( hold && budget_may_hold(px, item) )
        {
            budget_hold(px, item);
            processed++;
        }
        else
        {
            int const holdable = budget_item_holdable(item);

            if( holdable )
                answered++;
            if( (holdable ? budget_load(px, item, "asked") : PlatformX_IO_LoadItem(px, item)) == 0 )
                processed++;
        }
    }

    ToriRS_IOBatch_Reset(io);
    budget_note_call(px, answered, budget_now(px) - t0);
    /* What was just held, and what was held before, while the ledger allows
     * (BUDGETED); everything (FLUSH, or no budget any more). */
    budget_service(px);
    budget_note_exit(px);
#if TORIRS_PLATFORM_X_IO_WORKER_DECODE
    px->current_io = NULL;
#endif

#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
    /* The pass's requests go out now rather than on the next Pump, so a
     * local server's answers are already back when the runner next asks. */
    od_service_pending(px);
#endif

    return processed;
}

#if !defined(TORIRS_PLATFORM_X_IO_NO_JS5)
int
PlatformXIO_Js5Enable(
    struct PlatformX_IO* px,
    const struct Js5Config* config)
{
    assert(px);
    if( !px->dat2_disk || px->js5 )
        return -1;
    assert(config);
    px->js5 = PlatformXIOJs5Cache_New(px->dat2_disk, config);
    return px->js5 ? 0 : -1;
}

int
PlatformXIO_Js5Pump(
    struct PlatformX_IO* px,
    uint64_t now_ms)
{
    int result;

    assert(px);
    if( !px->js5 )
        return -1;
    result = PlatformXIOJs5Cache_Tick(px->js5, now_ms);
    js5_service_pending(px, result < 0);
    if( px->reprime_tick )
        px->reprime_tick(px->reprime_tick_user);
    if( result < 0 )
        return -1;
    return PlatformXIOJs5Cache_MetadataReady(px->js5) ? 1 : 0;
}

bool
PlatformXIO_Js5MetadataReady(const struct PlatformX_IO* px)
{
    return px && PlatformXIOJs5Cache_MetadataReady(px->js5);
}

enum Js5Error
PlatformXIO_Js5LastError(const struct PlatformX_IO* px)
{
    return px ? PlatformXIOJs5Cache_LastError(px->js5) : JS5_ERROR_ARGUMENT;
}

void
PlatformXIO_Js5GetProgress(
    const struct PlatformX_IO* px,
    struct Js5Progress* progress)
{
    PlatformXIOJs5Cache_GetProgress(px ? px->js5 : NULL, progress);
}
#endif

#if !defined(TORIRS_PLATFORM_X_IO_NO_ONDEMAND)
int
PlatformXIO_Dat1OnDemandEnable(
    struct PlatformX_IO* px,
    const char* host,
    int game_port,
    int web_port,
    const char* cache_dir)
{
    assert(px);
    assert(host);
    if( px->dat1_disk || px->dat1_on_demand )
        return -1;
    px->dat1_on_demand =
        PlatformXIOOnDemand_New(host, game_port, web_port, cache_dir);
    return px->dat1_on_demand ? 0 : -1;
}

int
PlatformXIO_Dat1JagEnable(
    struct PlatformX_IO* px,
    const char* host,
    int web_port)
{
    assert(px);
    assert(host);
    if( px->dat1_disk || px->dat1_on_demand )
        return -1;
    px->dat1_on_demand = PlatformXIOOnDemand_NewJag(host, web_port);
    return px->dat1_on_demand ? 0 : -1;
}

int
PlatformXIO_Dat1JagActive(struct PlatformX_IO* px)
{
    assert(px);
    return px->dat1_on_demand && PlatformXIOOnDemand_Jag(px->dat1_on_demand) != NULL;
}

/* The jag source, which the map calls below may only be made against. */
static struct PlatformXIOJag*
px_jag(struct PlatformX_IO* px)
{
    struct PlatformXIOJag* jag;

    assert(px);
    assert(px->dat1_on_demand);
    jag = PlatformXIOOnDemand_Jag(px->dat1_on_demand);
    assert(jag);
    return jag;
}

int
PlatformXIO_Dat1JagMapExpect(
    struct PlatformX_IO* px,
    int count,
    int32_t const* squares,
    int32_t const* crcs,
    int32_t* out_kind,
    int32_t* out_x,
    int32_t* out_z,
    int cap)
{
    return PlatformXIOJag_MapExpect(
        px_jag(px), count, squares, crcs, out_kind, out_x, out_z, cap);
}

void
PlatformXIO_Dat1JagMapChunk(
    struct PlatformX_IO* px,
    int kind,
    int map_x,
    int map_z,
    int offset,
    int total,
    uint8_t const* data,
    int data_length)
{
    PlatformXIOJag_MapChunk(px_jag(px), kind, map_x, map_z, offset, total, data, data_length);
}

void
PlatformXIO_Dat1JagMapDone(
    struct PlatformX_IO* px,
    int kind,
    int map_x,
    int map_z)
{
    PlatformXIOJag_MapDone(px_jag(px), kind, map_x, map_z);
}

int
PlatformXIO_Dat1OnDemandJagChecksums(
    struct PlatformX_IO* px,
    int32_t out[9])
{
    assert(px);
    assert(out);
    if( !px->dat1_on_demand )
        return -1;
    return PlatformXIOOnDemand_JagChecksums(px->dat1_on_demand, out);
}

int
PlatformXIO_Dat1OnDemandJagChecksumsRefresh(
    struct PlatformX_IO* px,
    int32_t out[9])
{
    assert(px);
    assert(out);
    if( !px->dat1_on_demand )
        return -1;
    return PlatformXIOOnDemand_JagChecksumsRefresh(px->dat1_on_demand, out);
}

uint8_t*
PlatformXIO_Dat1OnDemandContainerFetch(
    struct PlatformX_IO* px,
    int table_id,
    int archive_id,
    int flags,
    int* out_format,
    int* out_size)
{
    assert(px);
    assert(out_format);
    assert(out_size);
    if( !px->dat1_on_demand )
        return NULL;

    /*
     * The same resolution load_cache_item_dat1 does, and deliberately the same
     * code: a map read names a SQUARE and the archive holding it is a fact
     * only the server's versionlist knows. A proxy that skipped this would
     * pass the square id through as an archive id and serve the wrong file --
     * silently, because any archive decodes into something.
     */
    if( flags == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN || flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
    {
        archive_id = dat1_map_archive_id(
            px, archive_id, flags == TORIRS_IO_CACHE_DAT1_MAP_SCENERY, CACHE_SOURCE_ON_DEMAND);
        if( archive_id < 0 )
            return NULL;
    }

    return PlatformXIOOnDemand_ContainerFetch(
        px->dat1_on_demand, table_id, archive_id, out_format, out_size);
}

int
PlatformXIO_Dat1OnDemandContainerFetchMany(
    struct PlatformX_IO* px,
    int count,
    const int* table_ids,
    const int* archive_ids,
    const int* flags,
    uint8_t** out_data,
    int* out_sizes,
    int* out_formats)
{
    int* resolved;
    int served;

    assert(px);
    assert(count >= 0);
    assert(table_ids);
    assert(archive_ids);
    assert(flags);
    assert(out_data);
    assert(out_sizes);
    assert(out_formats);

    for( int i = 0; i < count; i++ )
    {
        out_data[i] = NULL;
        out_sizes[i] = 0;
        out_formats[i] = 0;
    }
    if( !px->dat1_on_demand )
        return 0;

    /* The same square -> archive resolution as the single fetch, done for
     * every entry before any goes on the wire; a square the world does not
     * ship becomes an id no server has, which the wire answers as absent. */
    resolved = ToriMem_Alloc(ToriMem_Net(), (size_t)(count > 0 ? count : 1) * sizeof(int));
    for( int i = 0; i < count; i++ )
    {
        resolved[i] = archive_ids[i];
        if( flags[i] == TORIRS_IO_CACHE_DAT1_MAP_TERRAIN ||
            flags[i] == TORIRS_IO_CACHE_DAT1_MAP_SCENERY )
            resolved[i] = dat1_map_archive_id(
                px, archive_ids[i], flags[i] == TORIRS_IO_CACHE_DAT1_MAP_SCENERY,
                CACHE_SOURCE_ON_DEMAND);
    }
    served = PlatformXIOOnDemand_ContainerFetchMany(
        px->dat1_on_demand, count, table_ids, resolved, out_data, out_sizes, out_formats);
    ToriMem_Free(ToriMem_Net(), resolved);
    return served;
}
#endif
