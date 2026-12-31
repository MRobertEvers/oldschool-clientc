#include "platform/io.h"

#include "bootmanifest/bootmanifest.h"
#include "engine/cache_mounts.h"
#include "game/game_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "platform/account_server.h"
#include "platform/fetch.h"
#include "platform/fetch_dat1.h"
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
    struct PageCache* page_cache; /* NULL: nobody can say */
    struct Fetch* fetch;          /* NULL: what the disk has not is nowhere */
    struct FetchDat1* fetch_dat1; /* a server of 2004, and what is kept of it. NULL: it is none */
    bool waits;                   /* for it */
    bool tries_again;             /* what is IO_NOT_YET: something may have come since */
    struct AccountServer* accounts;
};

/* An empty one, if there is none: all of it is to come. */
static bool
make_cache(char const* dir)
{
    struct RSCache_Dat2Disk* disk;

    if( mkdir(dir, 0755) != 0 && errno != EEXIST )
        return false;
    disk = RSCache_Dat2DiskNewSparseFromDirectory(dir);
    RSCache_Dat2DiskFree(disk);
    return disk != NULL;
}

/* As v3 has it (executor_config.c): what [js5:boot] does not say is the game server's. */
static struct Fetch*
open_fetch(
    struct RSCache_Dat2Disk* disk,
    struct BootManifest const* manifest)
{
    enum
    {
        USUAL_PORT = 43594,
        USUAL_FALLBACK = 443
    };
    struct FetchFrom from = {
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
    return Fetch_New(disk, &from);
}

/* Waiting for the network, in a run that does. */
static void
sleep_briefly(struct PlatformIo* io)
{
    enum
    {
        ALL_US = 8000
    };

    if( io->fetch )
        Fetch_PumpDownload(io->fetch, ALL_US);
    else
        FetchDat1_PumpDownload(io->fetch_dat1);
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

    if( (fetches && !make_cache(manifest->cache_dir)) ||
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
        io->fetch = open_fetch(CacheMounts_Dat2Disk(&io->mounts), manifest);
    return !fetches || io->fetch;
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
        io->fetch_dat1 = FetchDat1_New(&(struct FetchDat1From){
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
    io->waits = waits && (io->fetch || io->fetch_dat1);
    while( io->waits && PlatformIo_CheckedPercent(io) < 100 )
        sleep_briefly(io);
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
    Fetch_Free(io->fetch);
    FetchDat1_Free(io->fetch_dat1);
    PageCache_Free(io->page_cache);
    Platform_IO_Free(io->px);
    CacheMounts_CloseDisks(&io->mounts);
    ToriMem_Free(ToriMem_Process(), io);
}

/* False: what it reads has to come over the network first, and is on its way. */
static bool
is_ready(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    bool ready = true;

    if( io->fetch )
        ready = Fetch_Has(io->fetch, item);
    else if( io->fetch_dat1 && item->kind == TORIRS_IOK_CACHE )
        ready = FetchDat1_AnswerItem(io->fetch_dat1, item);
    item->pending = ready ? IO_DONE : IO_NOT_YET;
    return ready;
}

static void
serve_ready_reads(
    struct PlatformIo* io,
    struct ToriRS_IODoor* requests)
{
    for( int i = 0; i < requests->active_count; i++ )
        (void)is_ready(io, requests->active[i]);
    for( int i = 0; i < requests->active_count; i++ )
    {
        struct ToriRS_IOItem* const item = requests->active[i];

        while( io->waits && item->pending == IO_NOT_YET )
        {
            sleep_briefly(io);
            (void)is_ready(io, item);
        }
        /* A server of 2004 has answered it already. */
        if( item->pending == IO_DONE && !(io->fetch_dat1 && item->kind == TORIRS_IOK_CACHE) )
            Platform_IO_Process(
                io->px,
                &(struct ToriRS_IODoor){ .active = &requests->active[i], .active_count = 1 });
    }
}

static void
serve(
    struct PlatformIo* io,
    struct ToriRS_IOItem** items,
    int count)
{
    struct ToriRS_IODoor rest = { .active = items };

    /* To the front with what is not for the account server. */
    for( int i = 0; i < count; i++ )
    {
        struct ToriRS_IOItem* const item = items[i];

        if( AccountServer_HandleItem(io->accounts, item) )
            continue;
        items[i] = items[rest.active_count];
        items[rest.active_count++] = item;
    }
    if( io->fetch || io->fetch_dat1 )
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
    if( !io->page_cache || PlatformIo_CheckedPercent(io) < 100 ||
        (item->kind != TORIRS_IOK_CACHE && !range) || item->u.cache.table_id < 0 ||
        item->u.cache.table_id >= RSCACHE_DAT2_TABLE_COUNT )
        return false;
    table = RSCache_Dat2DiskTableId(
        CacheMounts_Dat2Disk(&io->mounts), (enum RSCache_Dat2Table)item->u.cache.table_id);
    return table != RSCACHE_DAT2_DISK_TABLE_ABSENT &&
           !PageCache_Contains(
               io->page_cache, table, item->u.cache.archive_id, range ? item->u.cache.count : 1);
}

/* v4's own kinds. One that is not known here is somebody else's to do. */
static void
do_own(
    struct PlatformIo* io,
    struct ToriRS_IOItem* item)
{
    if( (int)item->kind == IO_CHECK_CACHE )
    {
        struct IoCacheCheck* const check = item->data;

        if( item->pending != IO_NOT_YET && check->changed_table >= 0 && io->fetch )
            Fetch_TableChanged(io->fetch, check->changed_table);
        check->percent = PlatformIo_CheckedPercent(io);
        item->pending = check->percent < 100 ? IO_NOT_YET : IO_DONE;
    }
    else if( (int)item->kind == IO_KEEP_MAP_KEYS )
    {
        struct IoMapKeys* const keys = item->data;

        for( int i = 0; i < keys->count; i++ )
            (void)Platform_IO_MapKeyPut(
                io->px, keys->squares[i].map_x, keys->squares[i].map_z, keys->squares[i].key);
        item->pending = IO_DONE;
    }
    else if( (int)item->kind == IO_GIVE_MAP )
    {
        struct IoGivenMap const* const map = item->data;

        if( io->fetch_dat1 ) /* a cache on the disk has its maps */
            FetchDat1_GiveMap(io->fetch_dat1, map->square, map->locs, map->bytes, map->size);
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
    while( (item = IoQueue_Next(queue, item)) )
    {
        if( item->pending == IO_NOT_YET && !io->tries_again )
            continue;
        if( IoQueue_IsOwn(item) )
        {
            do_own(io, item);
            continue;
        }
        if( item->pending == IO_DO_IF_FAST && would_block(io, item) )
        {
            item->pending = IO_WOULD_BLOCK;
            continue;
        }
        if( item->pending != IO_NOT_YET )
            item->pending = IO_DONE; /* unless it is said otherwise */
        now[count++] = item;
        if( count == TOGETHER )
        {
            serve(io, now, count);
            count = 0;
        }
    }
    serve(io, now, count);
    io->tries_again = false;
}

void
PlatformIo_PumpCacheDownload(
    struct PlatformIo* io,
    uint32_t us)
{
    assert(io);
    if( io->fetch )
        Fetch_PumpDownload(io->fetch, us);
    if( io->fetch_dat1 )
        FetchDat1_PumpDownload(io->fetch_dat1);
    Platform_IO_Pump(io->px);
    io->tries_again = true;
}

int
PlatformIo_CheckedPercent(struct PlatformIo const* io)
{
    assert(io);
    return io->fetch ? Fetch_CheckedPercent(io->fetch) : 100;
}

Platform_IO*
PlatformIo_Store(struct PlatformIo* io)
{
    assert(io);
    return io->px;
}

int
PlatformIo_ArchiveSums(
    struct PlatformIo* io,
    uint32_t* out,
    int capacity)
{
    assert(io);
    assert(out);
    return CacheMounts_Dat2Disk(&io->mounts) ? PlatformX_IO_ArchiveCrcs(io->px, out, capacity) : 0;
}
