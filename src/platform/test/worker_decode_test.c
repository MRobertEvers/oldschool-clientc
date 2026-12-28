/*
 * The worker thread's IO subsystem (platform/platform_worker_decode.h) through
 * the real executor (platform_x_io.c) and the real platform thread: the same
 * archive -- bytes, size, revision, member ids -- whichever path made it:
 *
 *   thread    a detached read of a large group: decompressed on the
 *             platform's worker thread, which read the store itself;
 *   inline    the same read with the main queue draining on it (needed_now
 *             says so): decompressed in Process, never sent;
 *   none      an executor given no thread: the path before any of this;
 *   lost      the thread killed with reads out: each answered LOST and
 *             decompressed from the parked raw bytes on the game thread;
 *   rsc       RSCache_Dat2DiskArchiveNewLoad (the cache library alone).
 *
 * Also: the first read an executor makes held by the frame budget, with a
 * thread and without; the rule (Could) for every input it reads, a small group never sent,
 * the IO subsystem's wait, and a session with no thread making no block.
 *
 *   make -C src test-worker-decode      (cache.osrs243 under the repo root)
 */
#include "asyncio.h"
#include "ledger/ledger.h"
#include "mem/torirs_mem.h"
#include "platform/platform_worker_decode.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"

#include <rscache.h>

#include "dat2disk.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int g_fail;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

struct Key
{
    int logical;
    int archive;
    char const* name;
};

/* The login's four config groups (each over 64 KB stored), a small config
 * group, and a model. */
static struct Key const k_keys[] = {
    { RSCACHE_DAT2_TABLE_CONFIGS, 6, "config loc" },
    { RSCACHE_DAT2_TABLE_CONFIGS, 12, "config seq" },
    { RSCACHE_DAT2_TABLE_CONFIGS, 9, "config npc" },
    { RSCACHE_DAT2_TABLE_CONFIGS, 10, "config obj" },
    { RSCACHE_DAT2_TABLE_CONFIGS, 1, "config underlay (small)" },
    { RSCACHE_DAT2_TABLE_MODELS, 1000, "model 1000 (small)" },
};
#define KEY_COUNT ((int)(sizeof(k_keys) / sizeof(k_keys[0])))

static int g_needed_now;

static int
needed_now(
    void* ud,
    struct ToriRS_IOItem const* item)
{
    (void)ud;
    (void)item;
    return g_needed_now;
}

static void
sleep_us(long us)
{
    struct timespec ts = { us / 1000000, (us % 1000000) * 1000 };
    nanosleep(&ts, NULL);
}

static uint64_t
now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ull + (uint64_t)ts.tv_nsec / 1000ull;
}

/* Read every key through `px` in one batch (needed_now answering `needed`),
 * pumping until every item is answered; `kill_after_send`: kill the thread
 * once Process has sent. The archives go into `out` (the caller frees). */
static void
read_all(
    struct PlatformX_IO* px,
    struct ToriPlatform_WorkerThread* thread,
    int needed,
    int kill_after_send,
    struct RSCache_Dat2DiskArchive* out[KEY_COUNT],
    int* sent_out,
    double* ms_out)
{
    struct ToriRS_IOItem items[KEY_COUNT];
    struct ToriRS_IOItem* active[KEY_COUNT];
    struct ToriRS_IOBatch io;
    uint64_t t0;
    int pending;

    memset(items, 0, sizeof(items));
    memset(&io, 0, sizeof(io));
    for( int i = 0; i < KEY_COUNT; i++ )
    {
        items[i].kind = TORIRS_IOK_CACHE;
        items[i].u.cache.table_id = k_keys[i].logical;
        items[i].u.cache.archive_id = k_keys[i].archive;
        items[i].u.cache.flags = TORIRS_IO_CACHE_DAT2;
        active[i] = &items[i];
    }
    io.active = active;
    io.active_count = KEY_COUNT;
    io.active_capacity = KEY_COUNT;
    io.needed_now = needed_now;
    io.needed_now_ud = NULL;
    g_needed_now = needed;
    t0 = now_us();
    PlatformX_IO_Process(px, &io);
    *sent_out = 0;
    for( int i = 0; i < KEY_COUNT; i++ )
        *sent_out += items[i].pending > 0;
    if( kill_after_send && thread )
        ToriPlatform_WorkerThread_Kill(thread);
    for( int spins = 0;; spins++ )
    {
        pending = 0;
        for( int i = 0; i < KEY_COUNT; i++ )
            pending += items[i].pending;
        if( !pending )
            break;
        assert(spins < 200000 && "the worker thread never answered");
        sleep_us(100);
        PlatformX_IO_Pump(px);
    }
    *ms_out = (double)(now_us() - t0) / 1000.0;
    for( int i = 0; i < KEY_COUNT; i++ )
    {
        CHECK(items[i].error_code == 0, "%s: error %d", k_keys[i].name, items[i].error_code);
        out[i] = items[i].data;
    }
}

static int
same_archive(
    struct RSCache_Dat2DiskArchive const* a,
    struct RSCache_Dat2DiskArchive const* b)
{
    assert(a);
    assert(b);
    if( a->data_size != b->data_size || a->file_count != b->file_count || a->revision != b->revision ||
        a->table_id != b->table_id || a->archive_id != b->archive_id )
        return 0;
    if( memcmp(a->data, b->data, (size_t)a->data_size) != 0 )
        return 0;
    if( a->file_count > 0 && memcmp(a->file_ids, b->file_ids, (size_t)a->file_count * sizeof(int)) != 0 )
        return 0;
    return 1;
}

static void
free_all(struct RSCache_Dat2DiskArchive* a[KEY_COUNT])
{
    for( int i = 0; i < KEY_COUNT; i++ )
        RSCache_Dat2DiskArchiveFree(a[i]);
}

static struct PlatformX_IO*
executor_new(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    char const* dir,
    struct ToriPlatform_WorkerThread* thread)
{
    struct PlatformX_IO* px = PlatformX_IO_New();

    PlatformX_IO_InitDat2Disk(px, disk);
    PlatformX_IO_InitCacheId(px, profile->epoch, profile->game, profile->revision, profile->quirks, dir);
    if( thread )
        PlatformX_IO_SetWorkerThread(px, thread);
    return px;
}

static void
test_rule(
    struct RSCache const* profile,
    char const* dir)
{
    struct ToriPlatform_WorkerThread* thread = ToriPlatform_WorkerThread_New();
    struct ToriPlatform_WorkerDecode* decode = ToriPlatform_WorkerDecode_New(thread, profile, dir);
    struct ToriRS_IOBatch io;
    struct ToriRS_IOItem item;

    printf("TEST: the rule: detached, plain dat2, a thread to be had, not frame-locked\n");
    memset(&io, 0, sizeof(io));
    memset(&item, 0, sizeof(item));
    item.kind = TORIRS_IOK_CACHE;
    item.u.cache.table_id = RSCACHE_DAT2_TABLE_CONFIGS;
    item.u.cache.archive_id = 6;
    item.u.cache.flags = TORIRS_IO_CACHE_DAT2;
    CHECK(!ToriPlatform_WorkerDecode_Could(decode, &io, &item), "a batch with no needed_now sends");
    io.needed_now = needed_now;
    g_needed_now = 1;
    CHECK(!ToriPlatform_WorkerDecode_Could(decode, &io, &item), "sent what the main queue drains on");
    g_needed_now = 0;
    CHECK(ToriPlatform_WorkerDecode_Could(decode, &io, &item), "a detached plain read is not sent");
    item.u.cache.keyed = 1;
    CHECK(!ToriPlatform_WorkerDecode_Could(decode, &io, &item), "a keyed read is sent");
    item.u.cache.keyed = 0;
    item.u.cache.flags = TORIRS_IO_CACHE_DAT1;
    CHECK(!ToriPlatform_WorkerDecode_Could(decode, &io, &item), "a dat1 read is sent");
    item.u.cache.flags = TORIRS_IO_CACHE_DAT2;
    ToriPlatform_WorkerThread_SetAllowed(thread, 0);
    CHECK(!ToriPlatform_WorkerDecode_Could(decode, &io, &item), "sent on a frame-locked run");
    ToriPlatform_WorkerThread_SetAllowed(thread, 1);
    CHECK(ToriPlatform_WorkerThread_State(thread) == TORIPLATFORM_WORKER_THREAD_NONE,
        "asking the rule started the thread");
    ToriPlatform_WorkerDecode_Free(decode);
    ToriPlatform_WorkerThread_Free(thread);
}

static uint64_t
ledger_clock(void* ud)
{
    (void)ud;
    return now_us();
}

/* The first read an executor ever makes is one the frame budget holds, as at
 * the map editor's start: nothing has asked for the thread's channel before the
 * held read's turn does. `thread` NULL: an executor that was given none. */
static void
test_first_read_held(
    struct RSCache_Dat2Disk* disk,
    struct RSCache const* profile,
    char const* dir,
    struct ToriPlatform_WorkerThread* thread,
    struct RSCache_Dat2DiskArchive const* expect)
{
    struct PlatformX_IO* px = executor_new(disk, profile, dir, thread);
    struct ToriPlatform_WorkerDecodeStats stats;
    struct PlatformIOBudgetStats budget;
    struct ToriRS_IOItem item;
    struct ToriRS_IOItem* active[1] = { &item };
    struct ToriRS_IOBatch io;
    struct Ledger ledger;

    printf("TEST: the first read ever is a held one, %s\n", thread ? "the thread takes it" : "with no thread");
    memset(&item, 0, sizeof(item));
    memset(&io, 0, sizeof(io));
    item.kind = TORIRS_IOK_CACHE;
    item.u.cache.table_id = k_keys[0].logical;
    item.u.cache.archive_id = k_keys[0].archive;
    item.u.cache.flags = TORIRS_IO_CACHE_DAT2;
    io.active = active;
    io.active_count = 1;
    io.active_capacity = 1;
    io.needed_now = needed_now;
    g_needed_now = 0;
    /* A frame that was over a second ago: it has room for no read. */
    Ledger_Init(&ledger, ledger_clock, NULL);
    Ledger_Open(&ledger, now_us() - 1000000u, 16667);
    Ledger_Drawn(&ledger, 0);
    PlatformX_IO_BudgetWindow(px, &ledger);
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_BUDGETED);
    PlatformX_IO_Process(px, &io);
    /* Held at once; whether its turn came in the same call is the ledger's
     * floor's to say. */
    PlatformX_IO_BudgetStats(px, &budget);
    CHECK(budget.held_total == 1, "the read was not held");
    (void)PlatformX_IO_BudgetScope(px, PLATFORM_IO_SCOPE_FLUSH);
    for( int spins = 0; item.pending; spins++ )
    {
        assert(spins < 200000 && "the held read was never answered");
        PlatformX_IO_Pump(px);
        sleep_us(100);
    }
    CHECK(item.error_code == 0, "error %d", item.error_code);
    CHECK(item.data && same_archive(item.data, expect), "%s differs", k_keys[0].name);
    if( thread )
        CHECK(PlatformX_IO_WorkerDecodeStats(px, &stats) && stats.sent == 1, "the thread was not sent the read");
    else
        CHECK(!PlatformX_IO_WorkerDecodeStats(px, &stats), "a channel with no thread");
    RSCache_Dat2DiskArchiveFree(item.data);
    PlatformX_IO_BudgetWindow(px, NULL);
    PlatformX_IO_Free(px);
}

int
main(
    int argc,
    char** argv)
{
    char const* root = argc > 1 ? argv[1] : "..";
    char dir[1024];
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct RSCache_Dat2DiskArchive* rsc[KEY_COUNT];
    struct RSCache_Dat2DiskArchive* got[KEY_COUNT];
    struct ToriPlatform_WorkerThread* thread;
    struct PlatformX_IO* px;
    struct Platform_WorkerBudget const* budget;
    int sent;
    double ms;

    unsetenv("TORIRS_WORKERS");
    unsetenv("TORIRS_WORKER_DECODE");
    snprintf(dir, sizeof(dir), "%s/cache.osrs243", root);
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( !disk )
    {
        printf("FAIL %s: not present\n", dir);
        return 1;
    }
    if( !RSCache_ProfileByName("osrs243", &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &profile);

    test_rule(&profile, dir);

    printf("TEST: the cache library alone (the reference)\n");
    for( int i = 0; i < KEY_COUNT; i++ )
    {
        int table = RSCache_Dat2DiskTableForGame(profile.game, (enum RSCache_Dat2Table)k_keys[i].logical);

        rsc[i] = RSCache_Dat2DiskArchiveNewLoad(disk, table, k_keys[i].archive);
        assert(rsc[i]);
        CHECK(RSCache_Dat2DiskArchiveInitMetadataFromTable(RSCache_Dat2DiskReferenceTable(disk, table), rsc[i]),
            "%s: no metadata", k_keys[i].name);
        printf("   %-26s %8d bytes decoded, %4d members\n", k_keys[i].name, rsc[i]->data_size, rsc[i]->file_count);
    }

    printf("TEST: no thread given: none sent, the same archives\n");
    px = executor_new(disk, &profile, dir, NULL);
    read_all(px, NULL, 0, 0, got, &sent, &ms);
    CHECK(sent == 0, "%d sent with no thread", sent);
    for( int i = 0; i < KEY_COUNT; i++ )
        CHECK(same_archive(got[i], rsc[i]), "none: %s differs", k_keys[i].name);
    free_all(got);
    PlatformX_IO_Free(px);
    printf("   %.1f ms\n", ms);
    test_first_read_held(disk, &profile, dir, NULL, rsc[0]);

    thread = ToriPlatform_WorkerThread_New();
    budget = ToriPlatform_WorkerThread_Budget(thread);
    if( budget->workers <= 0 )
    {
        printf("   this device gives no worker thread: the threaded cases are not run\n");
        ToriPlatform_WorkerThread_Free(thread);
    }
    else
    {
        printf("TEST: the main queue draining on the reads: decompressed inline, never sent\n");
        px = executor_new(disk, &profile, dir, thread);
        read_all(px, thread, 1, 0, got, &sent, &ms);
        CHECK(sent == 0, "%d sent while the main queue drained on them", sent);
        for( int i = 0; i < KEY_COUNT; i++ )
            CHECK(same_archive(got[i], rsc[i]), "inline: %s differs", k_keys[i].name);
        free_all(got);
        PlatformX_IO_Free(px);
        printf("   %.1f ms on the game thread\n", ms);

        test_first_read_held(disk, &profile, dir, thread, rsc[0]);

        for( int rep = 0; rep < 3; rep++ )
        {
            printf("TEST: detached: the large groups decompressed on the worker thread (round %d)\n", rep + 1);
            px = executor_new(disk, &profile, dir, thread);
            read_all(px, thread, 0, 0, got, &sent, &ms);
            CHECK(sent == 4, "%d sent, not the 4 large groups", sent);
            for( int i = 0; i < KEY_COUNT; i++ )
                CHECK(same_archive(got[i], rsc[i]), "thread: %s differs", k_keys[i].name);
            free_all(got);
            PlatformX_IO_Free(px);
            printf("   %d sent; all answered in %.1f ms\n", sent, ms);
        }

        printf("TEST: three reads of one group out at once: one decompression on the thread, shared\n");
        {
            struct ToriRS_IOItem items[3];
            struct ToriRS_IOItem* active[3];
            struct ToriRS_IOBatch io;
            struct ToriPlatform_WorkerDecodeStats stats;
            int pending;

            px = executor_new(disk, &profile, dir, thread);
            /* The channel's CONFIG goes with the first send: one read first. */
            read_all(px, thread, 0, 0, got, &sent, &ms);
            free_all(got);
            memset(items, 0, sizeof(items));
            memset(&io, 0, sizeof(io));
            for( int i = 0; i < 3; i++ )
            {
                items[i].kind = TORIRS_IOK_CACHE;
                items[i].u.cache.table_id = RSCACHE_DAT2_TABLE_CONFIGS;
                items[i].u.cache.archive_id = 10;
                items[i].u.cache.flags = TORIRS_IO_CACHE_DAT2;
                active[i] = &items[i];
            }
            /* Not in the LRU: an executor of its own, made after the round above. */
            PlatformX_IO_Free(px);
            px = executor_new(disk, &profile, dir, thread);
            io.active = active;
            io.active_count = 3;
            io.active_capacity = 3;
            io.needed_now = needed_now;
            g_needed_now = 0;
            PlatformX_IO_Process(px, &io);
            CHECK(items[0].pending && items[1].pending && items[2].pending, "the three reads are not all parked");
            for( int spins = 0;; spins++ )
            {
                pending = items[0].pending + items[1].pending + items[2].pending;
                if( !pending )
                    break;
                assert(spins < 200000 && "the worker thread never answered");
                sleep_us(100);
                PlatformX_IO_Pump(px);
            }
            CHECK(PlatformX_IO_WorkerDecodeStats(px, &stats), "the executor has a sender");
            CHECK(stats.sent == 1, "%u commands for one group read three times", stats.sent);
            for( int i = 0; i < 3; i++ )
            {
                CHECK(same_archive(items[i].data, rsc[3]), "follower %d: config obj differs", i);
                RSCache_Dat2DiskArchiveFree(items[i].data);
            }
            CHECK(items[0].data == items[1].data && items[1].data == items[2].data, "the three do not share one archive");
            PlatformX_IO_Free(px);
        }

        printf("TEST: the thread killed with reads out: LOST, decompressed here, the same archives\n");
        px = executor_new(disk, &profile, dir, thread);
        read_all(px, thread, 0, 1, got, &sent, &ms);
        for( int i = 0; i < KEY_COUNT; i++ )
            CHECK(same_archive(got[i], rsc[i]), "lost: %s differs", k_keys[i].name);
        free_all(got);
        CHECK(ToriPlatform_WorkerThread_Lost(thread), "the killed thread is not lost");
        PlatformX_IO_Free(px);
        printf("TEST: after the loss nothing is sent\n");
        px = executor_new(disk, &profile, dir, thread);
        read_all(px, thread, 0, 0, got, &sent, &ms);
        CHECK(sent == 0, "%d sent to a lost thread", sent);
        for( int i = 0; i < KEY_COUNT; i++ )
            CHECK(same_archive(got[i], rsc[i]), "after loss: %s differs", k_keys[i].name);
        free_all(got);
        PlatformX_IO_Free(px);
        ToriPlatform_WorkerThread_Free(thread);
    }

    free_all(rsc);
    RSCache_Dat2DiskFree(disk);
    if( g_fail )
    {
        printf("worker_decode_test: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("worker_decode_test: OK\n");
    return 0;
}
