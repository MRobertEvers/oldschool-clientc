#include "platform/io.h"

#include "bootmanifest/bootmanifest.h"
#include "engine/cache_mounts.h"
#include "game/game_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/account_server.h"
#include "platform/cache_download.h"
#include "platform/cache_download_dat1.h"
#include "platform/page_cache.h"
#include "platform/platform_io.h"
#include "platform/platform_window.h"
#include <sys/stat.h>

#include <assert.h>
#include <errno.h>
#include <rscache.h>

struct PlatformIo
{
    Platform_IO* px;
    struct CacheMounts mounts;
    struct PageCache* page_cache;   /* NULL: nobody can say */
    struct CacheDownload* download; /* NULL: what the disk has not is nowhere */
    struct CacheDownloadDat1*
        download_dat1;      /* a server of 2004, and what is kept of it. NULL: it is none */
    bool waits_for_network; /* for it */
    bool retry_in_progress; /* what is IO_IN_PROGRESS: something may have come since */
    struct AccountServer* accounts;
};

/* An empty one, if there is none: all of it is to come. */
static bool
create_cache(char const* dir)
{
    struct RSCache_Dat2Disk* disk;

    if( mkdir(dir, 0755) != 0 && errno != EEXIST )
        return false;
    disk = RSCache_Dat2DiskNewSparseFromDirectory(dir);
    RSCache_Dat2DiskFree(disk);
    return disk != NULL;
}

/* As v3 has it (executor_config.c): what [js5:boot] does not say is the game server's. */
static struct CacheDownload*
open_download(
    struct RSCache_Dat2Disk* disk,
    struct BootManifest const* manifest)
{
    enum
    {
        USUAL_PORT = 43594,
        USUAL_FALLBACK = 443
    };
    struct CacheDownloadSource from = {
        .host = manifest->js5_host[0] ? manifest->js5_host : manifest->host,
        .port = manifest->js5_port > 0 ? manifest->js5_port
                : manifest->port > 0   ? manifest->port
                                       : USUAL_PORT,
        .revision = manifest->js5_revision_set ? manifest->js5_revision : manifest->cache_revision,
    };

    from.fallback_port = manifest->js5_fallback_port_set ? manifest->js5_fallback_port
                         : from.port == USUAL_PORT       ? USUAL_FALLBACK
                                                         : 0;
    if( !from.host[0] )
    {
        TORIRS_ERR("torirs4: [js5:boot] is enabled, and neither it nor [net:boot] names a host\n");
        return NULL;
    }
    return CacheDownload_New(disk, &from);
}

/* Waiting for the network, in a run that does. */
static void
sleep_and_download(struct PlatformIo* io)
{
    enum
    {
        ALL_US = 8000
    };

    if( io->download )
        CacheDownload_PumpNetwork(io->download, ALL_US);
    else
        CacheDownloadDat1_PumpNetwork(io->download_dat1);
    PlatformWindow_SleepUntil(PlatformWindow_Ticks64() + 1);
}

/* Of Old School. False: it is not there; it has said so. */
static bool
open_dat2(
    struct PlatformIo* io,
    struct BootManifest const* manifest)
{
    bool const fetches = manifest->js5_enabled > 0;
    struct RSCache profile;

    if( (fetches && !create_cache(manifest->cache_dir)) ||
        !CacheMounts_OpenDat2Disk(&io->mounts, manifest->cache_dir) )
    {
        TORIRS_ERR("torirs4: no dat2 cache at %s\n", manifest->cache_dir);
        return false;
    }
    /* Which table is which, and whether maps are encrypted, is the revision's to say. */
    profile = RSCache_ProfileForIdentity(
        manifest->cache_game,
        manifest->cache_epoch,
        manifest->cache_revision,
        manifest->cache_quirks);
    RSCache_Dat2DiskSetProfile(CacheMounts_Dat2Disk(&io->mounts), &profile);
    Platform_IO_InitDat2Disk(io->px, CacheMounts_Dat2Disk(&io->mounts));
    io->page_cache = PageCache_New(manifest->cache_dir);
    if( fetches )
        io->download = open_download(CacheMounts_Dat2Disk(&io->mounts), manifest);
    return !fetches || io->download;
}

/* Of 2004: a copy on this machine, or the server's own. */
static bool
open_dat1(
    struct PlatformIo* io,
    struct BootManifest const* manifest)
{
    /* What it has besides its cache: the instruments of its songs, and in 225 the songs. */
    if( manifest->host[0] && manifest->ws_port > 0 )
        Platform_IO_InitWorldServer(io->px, manifest->host, manifest->ws_port);
    if( manifest->cache_on_demand )
    {
        io->download_dat1 = CacheDownloadDat1_New(&(struct CacheDownloadDat1Source){
            .host = manifest->host,
            .game_port = manifest->port,
            .web_port = manifest->ws_port,
            .models_in_archive = manifest->cache_jag != 0,
            .keep_in = manifest->cache_dir,
        });
        return true;
    }
    if( !CacheMounts_OpenDat1Disk(&io->mounts, manifest->cache_dir) )
    {
        TORIRS_ERR("torirs4: no dat1 cache at %s\n", manifest->cache_dir);
        return false;
    }
    Platform_IO_InitDat1Disk(io->px, CacheMounts_Dat1Disk(&io->mounts));
    return true;
}

struct PlatformIo*
PlatformIo_New(
    struct BootManifest const* manifest,
    bool waits)
{
    struct PlatformIo* const io = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*io));

    assert(io);
    assert(manifest);
    io->px = Platform_IO_New();
    Platform_IO_InitConfigPath(io->px, "config");
    Platform_IO_InitScriptPath(io->px, "script");
    if( manifest->cache_epoch == RSCACHE_EPOCH_DAT2 ? !open_dat2(io, manifest)
                                                    : !open_dat1(io, manifest) )
    {
        PlatformIo_Free(io);
        return NULL;
    }
    Platform_IO_InitCacheId(
        io->px,
        manifest->cache_epoch,
        manifest->cache_game,
        manifest->cache_revision,
        manifest->cache_quirks,
        manifest->cache_dir);
    io->accounts = AccountServer_New(NULL, NULL);
    io->waits_for_network = waits && (io->download || io->download_dat1);
    while( io->waits_for_network && PlatformIo_GetCheckedPercent(io) < 100 )
        sleep_and_download(io);
    return io;
}

void
PlatformIo_SetAccountServer(
    struct PlatformIo* io,
    char const* url,
    char const* ticket)
{
    assert(io);
    AccountServer_Free(io->accounts);
    io->accounts = AccountServer_New(url, ticket);
}

void
PlatformIo_Free(struct PlatformIo* io)
{
    if( !io )
        return;
    AccountServer_Free(io->accounts);
    CacheDownload_Free(io->download);
    CacheDownloadDat1_Free(io->download_dat1);
    PageCache_Free(io->page_cache);
    Platform_IO_Free(io->px);
    CacheMounts_CloseDisks(&io->mounts);
    ToriMem_Free(ToriMem_Process(), io);
}

/* False: what it reads has to come over the network first, and is on its way. */
static bool
try_answer_read(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    bool ready = true;

    if( io->download )
        ready = CacheDownload_IsReady(io->download, item);
    else if( io->download_dat1 && item->kind == TORIRS_IOK_CACHE )
        ready = CacheDownloadDat1_AnswerRead(io->download_dat1, item);
    item->pending = ready ? IO_DONE : IO_IN_PROGRESS;
    return ready;
}

static void
serve_ready_reads(
    struct PlatformIo* io,
    struct ToriRS_IODoor* requests)
{
    for( int i = 0; i < requests->active_count; i++ )
        (void)try_answer_read(io, requests->active[i]);
    for( int i = 0; i < requests->active_count; i++ )
    {
        struct ToriRS_IOItem* const item = requests->active[i];

        while( io->waits_for_network && item->pending == IO_IN_PROGRESS )
        {
            sleep_and_download(io);
            (void)try_answer_read(io, item);
        }
        /* A server of 2004 has answered it already. */
        if( item->pending == IO_DONE && !(io->download_dat1 && item->kind == TORIRS_IOK_CACHE) )
            Platform_IO_Process(
                io->px,
                &(struct ToriRS_IODoor){ .active = &requests->active[i], .active_count = 1 });
    }
}

static void
serve_reads(
    struct PlatformIo* io,
    struct ToriRS_IOItem** items,
    int count)
{
    struct ToriRS_IODoor rest = { .active = items };

    /* To the front with what is not for the account server. */
    for( int i = 0; i < count; i++ )
    {
        struct ToriRS_IOItem* const item = items[i];

        if( AccountServer_HandleRequest(io->accounts, item) )
            continue;
        items[i] = items[rest.active_count];
        items[rest.active_count++] = item;
    }
    if( io->download || io->download_dat1 )
        serve_ready_reads(io, &rest);
    else if( rest.active_count > 0 )
        Platform_IO_Process(io->px, &rest);
}

static bool
would_block(
    struct PlatformIo const* io,
    struct ToriRS_IOItem const* item)
{
    bool const range = item->kind == TORIRS_IOK_CACHE_GATHER;
    int table;

    assert(io);
    /* What is not on the disk comes over the network, and is in memory then. */
    if( !io->page_cache || PlatformIo_GetCheckedPercent(io) < 100 ||
        (item->kind != TORIRS_IOK_CACHE && !range) || item->u.cache.table_id < 0 ||
        item->u.cache.table_id >= RSCACHE_DAT2_TABLE_COUNT )
        return false;
    table = RSCache_Dat2DiskTableId(
        CacheMounts_Dat2Disk(&io->mounts), (enum RSCache_Dat2Table)item->u.cache.table_id);
    return table != RSCACHE_DAT2_DISK_TABLE_ABSENT &&
           !PageCache_HasGroups(
               io->page_cache, table, item->u.cache.archive_id, range ? item->u.cache.count : 1);
}

/* v4's own kinds. One that is not known here is somebody else's to do. */
static void
do_v4_request(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    if( (int)item->kind == IO_CHECK_CACHE )
    {
        struct IoCacheCheck* const check = item->data;

        if( item->pending != IO_IN_PROGRESS && check->changed_table >= 0 && io->download )
            CacheDownload_HandleTableChanged(io->download, check->changed_table);
        check->percent = PlatformIo_GetCheckedPercent(io);
        item->pending = check->percent < 100 ? IO_IN_PROGRESS : IO_DONE;
    }
    else if( (int)item->kind == IO_STORE_MAP_KEYS )
    {
        struct IoMapKeys* const keys = item->data;

        for( int i = 0; i < keys->count; i++ )
            (void)Platform_IO_MapKeyPut(
                io->px, keys->squares[i].map_x, keys->squares[i].map_z, keys->squares[i].key);
        item->pending = IO_DONE;
    }
    else if( (int)item->kind == IO_STORE_SERVER_MAP )
    {
        struct IoServerMap const* const map = item->data;

        if( io->download_dat1 ) /* a cache on the disk has its maps */
            CacheDownloadDat1_StoreServerMap(
                io->download_dat1, map->square, map->locs, map->bytes, map->size);
        item->pending = IO_DONE;
    }
}

void
PlatformIo_PumpIO(
    struct PlatformIo* io,
    struct IoQueue* queue)
{
    enum
    {
        TOGETHER = 32
    };
    struct ToriRS_IOItem* now[TOGETHER];
    struct ToriRS_IOItem* item = NULL;
    int count = 0;

    assert(io);
    assert(queue);
    while( (item = IoQueue_NextRequest(queue, item)) )
    {
        if( item->pending == IO_IN_PROGRESS && !io->retry_in_progress )
            continue;
        if( IoQueue_IsV4Kind(item) )
        {
            do_v4_request(io, item);
            continue;
        }
        if( item->pending == IO_REQUESTED_IF_FAST && would_block(io, item) )
        {
            item->pending = IO_WOULD_BLOCK;
            continue;
        }
        if( item->pending != IO_IN_PROGRESS )
            item->pending = IO_DONE; /* unless it is said otherwise */
        now[count++] = item;
        if( count == TOGETHER )
        {
            serve_reads(io, now, count);
            count = 0;
        }
    }
    serve_reads(io, now, count);
    io->retry_in_progress = false;
}

void
PlatformIo_PumpCacheDownload(
    struct PlatformIo* io,
    uint32_t us)
{
    assert(io);
    if( io->download )
        CacheDownload_PumpNetwork(io->download, us);
    if( io->download_dat1 )
        CacheDownloadDat1_PumpNetwork(io->download_dat1);
    Platform_IO_Pump(io->px);
    io->retry_in_progress = true;
}

int
PlatformIo_GetCheckedPercent(struct PlatformIo const* io)
{
    assert(io);
    return io->download ? CacheDownload_GetCheckedPercent(io->download) : 100;
}

Platform_IO*
PlatformIo_GetV3Io(struct PlatformIo* io)
{
    assert(io);
    return io->px;
}

int
PlatformIo_ListChecksums(
    struct PlatformIo* io,
    uint32_t* out,
    int capacity)
{
    assert(io);
    assert(out);
    return CacheMounts_Dat2Disk(&io->mounts) ? PlatformX_IO_ArchiveCrcs(io->px, out, capacity) : 0;
}
