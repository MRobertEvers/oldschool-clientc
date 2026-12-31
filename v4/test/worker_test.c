/*
 * The background thread and its mailboxes: `make -C v4 test-worker`; `v4/tools/test_asan.sh all
 * worker` under ASan and UBSan, and with SAN=thread before it under TSan.
 *
 *     Blocks:  some thousand sealed tasks through the scheduler, of 1 byte to 200 KB, whose answer
 *              is known; some are let go on the way. First as fast as it goes, then with this end
 *              slow, then with the other, which meanwhile draws. All answers come, once, and are
 *              right.
 *     Read:    groups of a cache of its own, which "wait for the disk": every read goes to the
 *              thread first, and gets what a read at once gets.
 *     Killed:  the thread dies with work in its hands. All of it is done here.
 *     None:    without a thread.
 *     Signal:  the renderer asks for help in the middle of a picture. The thread comes between two
 *              turns at its parcels, and nobody waits for one that has not come.
 *
 * Whoever started a block and heard nothing, and whoever leaves memory behind, fails.
 */
#include "bootmanifest/bootmanifest.h"
#include "game/game_host.h"
#include "io/io_door.h"
#include "library/cache_library_words.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_worker_thread.h"
#include "platform/platform_x_io.h"
#include "scheduler/game_core_scheduler.h"
#include "task/kinds/task_archive_bytes.h"
#include "task/workers/task_workers.h"
#include "test/run_frame.h"
#include "worker/kinds.h"
#include <sys/stat.h>

#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CACHE "cache.osrs243"
#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static struct PlatformX_IO* g_px;
static struct RSCache g_profile;
static int g_asked_disk;
static int g_said_waits;
static uint32_t g_dice = 12345;

static uint32_t
dice(uint32_t sides)
{
    g_dice = g_dice * 1664525u + 1013904223u;
    return (g_dice >> 8) % sides;
}

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    g_asked_disk += door->active_count;
    PlatformX_IO_Process(g_px, door);
}

/* A machine that has nothing in its memory: whatever is to be fast would wait for the disk. */
static void
pump(struct IoQueue* io)
{
    for( struct ToriRS_IOItem* item = NULL; (item = IoQueue_NextRequest(io, item)); )
        if( item->pending == IO_REQUESTED_IF_FAST )
        {
            g_said_waits++;
            item->pending = IO_WOULD_BLOCK;
        }
        else
        {
            item->pending = IO_DONE;
            serve(NULL, &(struct ToriRS_IODoor){ .active = &item, .active_count = 1 });
        }
}

static IoPump g_pumps = pump;
static struct GameHost g_host = { .now_us = now_us, .cache_dir = CACHE };
static struct GameCoreScheduler* g_s;
static struct Background* g_b;

static void
start_thread(void)
{
    g_host.worker = ToriPlatform_WorkerThread_New();
    CHECK(ToriPlatform_WorkerThread_Start(g_host.worker));
}

static void
open_all(bool thread)
{
    g_host.worker = NULL;
    if( thread )
        start_thread();
    g_s = GameCoreScheduler_New(GameHost_ForScheduler(&g_host), false);
    g_b = Background_New(g_s, g_host.worker, false);
}

static void
close_all(void)
{
    GameCoreScheduler_FreeTasks(g_s);
    Background_Free(g_b);
    GameCoreScheduler_Free(g_s);
    free_queue();
    ToriPlatform_WorkerThread_Free(g_host.worker);
    g_host.worker = NULL;
}

static void
frame(void)
{
    run_frame_alone(g_s, g_b, now_us(NULL) + 2000);
}

/* ---- blocks ---- */

struct Block
{
    struct ToriRS_Task task;
    struct pt pt;
    uint32_t seed;
    int size;
    struct SealedAnswer answer;
};
static int g_right;
static int g_alive;
static int g_size; /* of every block. 0: all sorts */

static uint8_t
byte_of(
    uint32_t seed,
    int at)
{
    return (uint8_t)((seed + (uint32_t)at) * 2654435761u >> 24);
}

/* As the cache stores what it does not compress: a 0, the size, the bytes. */
static struct TaskParcel*
stored(struct Block const* block)
{
    struct RSCache_Dat2DiskArchive archive = { .data_size = block->size + 5 };
    uint8_t* const bytes = ToriMem_Alloc(ToriMem_Process(), (size_t)archive.data_size);
    struct TaskParcel* parcel;

    bytes[0] = 0;
    for( int i = 0; i < 4; i++ )
        bytes[1 + i] = (uint8_t)(block->size >> (24 - i * 8));
    for( int i = 0; i < block->size; i++ )
        bytes[5 + i] = byte_of(block->seed, i);
    archive.data = (char*)bytes;
    parcel = TaskArchiveBytes_New(&archive);
    TASK_PARCEL_ROOT(parcel, struct TaskArchiveBytes)->is_stored = 1;
    ToriMem_Free(ToriMem_Process(), bytes);
    return parcel;
}

static enum ToriRS_TaskStep
block_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Block* const self = (struct Block*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(
        self,
        CreateTask_Sealed(
            Background_Workers(g_b), TASK_KIND_ARCHIVE_UNPACK, 0, stored(self), &self->answer));
    CHECK(self->answer.part);
    CHECK(TASK_PARCEL_READ_ROOT(self->answer.part, struct TaskArchiveBytes)->size == self->size);
    for( int i = 0; i < self->size; i++ )
        if( (uint8_t)TaskArchiveBytes_Data(self->answer.part)[i] != byte_of(self->seed, i) )
            CHECK(!"the bytes are those that were sent");
    g_right++;
    PT_END(&self->pt);
}

static void
block_free(struct ToriRS_Task* task)
{
    TaskParcel_Free(((struct Block*)task)->answer.part);
    ToriMem_Free(ToriMem_Process(), task);
    g_alive--;
}

static struct ToriRS_TaskVTable const k_block = { .step = block_step, .free = block_free };

static struct ToriRS_Task*
send_block(void)
{
    struct Block* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    self->task.vtable = &k_block;
    strcpy(self->task.name, "Block");
    self->seed = dice(1u << 20);
    self->size = g_size ? g_size : 1 + (int)(dice(8) == 0 ? dice(200000) : dice(3000));
    PT_INIT(&self->pt);
    GameCoreScheduler_StartTask(g_s, &self->task);
    g_alive++;
    return &self->task;
}

/* The other end is held up: it draws. */
static atomic_int g_drew;

static void
draw_there(void* argument)
{
    usleep(*(int*)argument);
    atomic_fetch_add(&g_drew, 1);
}

enum Slow
{
    NOBODY,
    THIS_END,
    THE_OTHER
};

static void
test_blocks(
    char const* name,
    int count,
    enum Slow slow,
    bool thread,
    int kill_at)
{
    uint64_t const began = now_us(NULL);
    int sent = 0;
    int let_go = 0;
    int frames = 0;
    struct TaskWorkersStats stats;

    open_all(thread);
    g_right = 0;
    atomic_store(&g_drew, 0);
    while( sent < count || g_alive > 0 )
    {
        for( int i = 0; i < 40 && sent < count && g_alive < 80; i++, sent++ )
        {
            struct ToriRS_Task* const task = send_block();

            /* Before it has begun, or a frame later: on its way. */
            if( dice(20) != 0 )
                continue;
            if( dice(2) )
                frame();
            if( g_alive == 0 || !TaskWorkers_Busy(Background_Workers(g_b)) )
                continue;
            for( struct ToriRS_Task* at = GameCoreScheduler_GetTaskQueue(g_s)->tail; at;
                 at = at->prev )
                if( at == task )
                {
                    GameCoreScheduler_CancelTask(g_s, task);
                    let_go++;
                    break;
                }
        }
        if( kill_at > 0 && g_right >= kill_at &&
            ToriPlatform_WorkerThread_State(g_host.worker) != PLATFORM_WORKER_DEAD )
        {
            CHECK(TaskWorkers_Busy(Background_Workers(g_b)));
            ToriPlatform_WorkerThread_Kill(g_host.worker);
        }
        frame();
        if( slow == THIS_END )
            usleep(4000);
        if( slow == THE_OTHER )
        {
            ToriPlatform_WorkerThread_Signal(g_host.worker, draw_there, &(int){ 5000 });
            usleep(300);
            ToriPlatform_WorkerThread_Join(g_host.worker);
        }
        CHECK(++frames < 100000);
    }
    CHECK(g_right == count - let_go);
    CHECK(count == 0 || g_right > 0);
    stats = TaskWorkers_Stats(Background_Workers(g_b));
    /* It has 40 at the most in its hands; more are done here, for others wait for them. */
    CHECK(thread ? stats.worker > (kill_at > 0 ? 0 : count / 10) : stats.worker == 0);
    CHECK(kill_at == 0 || stats.run_again > 0);
    CHECK(slow != THE_OTHER || kill_at > 0 || atomic_load(&g_drew) > 10);
    printf(
        "ok   %-16s %d right, %d let go; the thread was given %d, %d done again here; %d frames, "
        "%.1f s\n",
        name,
        g_right,
        let_go,
        stats.worker,
        stats.run_again,
        frames,
        (double)(now_us(NULL) - began) / 1e6);
    close_all();
}

/* ---- the renderer's signal ---- */

struct Help
{
    uint64_t asked_us;
    int own_us;               /* what this end has to do */
    _Atomic uint64_t came_us; /* 0: not */
    atomic_int inside;
};

static void
help(void* argument)
{
    struct Help* const h = argument;

    atomic_store(&h->inside, 1);
    atomic_store(&h->came_us, now_us(NULL));
    usleep(200);
    atomic_store(&h->inside, 0);
}

static int
by_size(
    void const* a,
    void const* b)
{
    return *(int const*)a - *(int const*)b;
}

/* `blocks`: so many parcels are in its hands all the time. How long until it comes, in a picture of
 * which this end has 5 ms to draw; and what is lost when it does not. */
static void
test_signal(
    char const* name,
    int blocks,
    int size)
{
    enum
    {
        PICTURES = 300
    };
    static int waited[PICTURES];
    int came = 0;
    int longest_alone = 0;

    open_all(true);
    g_size = size;
    for( int i = 0; i < PICTURES; i++ )
    {
        struct Help h = { .own_us = 5000 };
        int took;
        int joined;

        while( g_alive < blocks )
            (void)send_block();
        frame();
        h.asked_us = now_us(NULL);
        ToriPlatform_WorkerThread_Signal(g_host.worker, help, &h);
        while( now_us(NULL) - h.asked_us < (uint64_t)h.own_us )
            ;
        joined = ToriPlatform_WorkerThread_Join(g_host.worker);
        took = (int)(now_us(NULL) - h.asked_us);
        /* Whoever came is done; whoever did not comes no more. */
        CHECK(!atomic_load(&h.inside));
        CHECK(joined == (atomic_load(&h.came_us) != 0));
        if( atomic_load(&h.came_us) )
            waited[came++] = (int)(atomic_load(&h.came_us) - h.asked_us);
        else if( took - h.own_us > longest_alone )
            longest_alone = took - h.own_us;
    }
    g_size = 0;
    while( g_alive > 0 )
        frame();
    close_all();
    qsort(waited, (size_t)came, sizeof(waited[0]), by_size);
    CHECK(came > PICTURES / 10);
    printf(
        "ok   %-16s it came to %d of %d pictures, after %d us (half of them), %d (9 of 10), %d at "
        "most; when it did not, the picture was held up %d us at most\n",
        name,
        came,
        PICTURES,
        waited[came / 2],
        waited[came * 9 / 10],
        waited[came - 1],
        longest_alone);
    /* Not a machine's bad moment, but half a picture's own work. */
    CHECK(longest_alone < 2500);
    CHECK(waited[came / 2] < 2500);
}

/* ---- reads ---- */

struct Reader
{
    struct ToriRS_Task task;
    struct pt pt;
    struct ToriRS_IOAsk ask;
    int group;
    uint32_t* sum;
};

static enum ToriRS_TaskStep
reader_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Reader* const self = (struct Reader*)task;
    struct RSCache_Dat2DiskArchive* archive;

    PT_BEGIN(&self->pt);
    ToriRS_IO_QueueCache(
        pass->door, &self->ask, 0, RSCACHE_DAT2_TABLE_MODELS, self->group, TORIRS_IO_CACHE_DAT2);
    TASK_AWAIT_READ(self, &self->ask);
    archive = self->ask.item.data;
    *self->sum = 1;
    for( int i = 0; archive && i < archive->data_size; i++ )
        *self->sum = *self->sum * 31 + (uint8_t)archive->data[i];
    if( archive )
        RSCache_Dat2DiskArchiveFree(archive);
    self->ask.item.data = NULL;
    ToriRS_IO_ClearItem(&self->ask.item);
    PT_END(&self->pt);
}

static void
reader_free(struct ToriRS_Task* task)
{
    ToriRS_IO_Drop(&((struct Reader*)task)->ask, task->completed);
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_reader = { .step = reader_step, .free = reader_free };

static void
shelve_cache(void)
{
    struct CacheLibraryCache cache = { .profile = TaskCacheProfile_Of(&g_profile) };
    struct TaskLayout layout = { 0 };
    TaskOffset const at = TaskLayout_Add(&layout, sizeof(cache));
    struct TaskParcel* const parcel = TaskParcel_New(&layout);

    snprintf(cache.dir, sizeof(cache.dir), "%s", CACHE);
    TaskParcel_Write(parcel, at, &cache, sizeof(cache));
    TaskWorkers_Shelve(Background_Workers(g_b), SHELF_CACHE, parcel);
    Background_EnableCachePrefetch(g_b);
}

#define READS 400

static void
read_all(
    uint32_t* sums,
    bool thread)
{
    open_all(thread);
    shelve_cache();
    for( int i = 0; i < READS; i++ )
    {
        struct Reader* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

        self->task.vtable = &k_reader;
        strcpy(self->task.name, "Reader");
        self->group = 7 + i * 61;
        self->sum = &sums[i];
        PT_INIT(&self->pt);
        GameCoreScheduler_StartTask(g_s, &self->task);
    }
    for( int i = 0; GameCoreScheduler_CountTasks(g_s) > 0; i++ )
    {
        CHECK(i < 100000);
        frame();
    }
    close_all();
}

static void
test_reads(void)
{
    static uint32_t at_once[READS];
    static uint32_t away[READS];
    int different = 0;

    g_said_waits = 0;
    read_all(at_once, false);
    CHECK(g_said_waits == 0);
    g_asked_disk = 0;
    read_all(away, true);
    CHECK(g_said_waits == READS);
    CHECK(g_asked_disk == READS);
    CHECK(memcmp(at_once, away, sizeof(away)) == 0);
    for( int i = 1; i < READS; i++ )
        different += away[i] != away[0];
    CHECK(different > READS / 2);
    printf("ok   %d groups read, by the thread first: as at once\n", READS);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct stat facts;
    intptr_t held;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    if( stat(CACHE, &facts) != 0 )
    {
        printf("worker: FAIL, there is no " CACHE ": nothing was tested\n");
        return 1;
    }
    disk = RSCache_Dat2DiskNewFromDirectory(CACHE);
    CHECK(disk);
    CHECK(RSCache_ProfileByName("osrs243", &g_profile));
    RSCache_Dat2DiskSetProfile(disk, &g_profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    (void)ToriMem_Assets(); /* made before there are two threads, as platform/worker.c does */
    /* What is made once and stays. */
    test_blocks("warm", 50, NOBODY, true, 0);
    test_reads();
    test_signal("signal, idle", 0, 0);
    test_signal("signal, busy", 40, 20000);
    test_signal("signal, 4 MB", 4, 4 << 20);
    held = ToriMem_LiveTotal();
    test_blocks("no thread", 1000, NOBODY, false, 0);
    test_blocks("fast", 20000, NOBODY, true, 0);
    test_blocks("this end slow", 3000, THIS_END, true, 0);
    test_blocks("the other slow", 3000, THE_OTHER, true, 0);
    for( int i = 1; i <= 5; i++ )
        test_blocks("killed", 1000, i % 2 ? NOBODY : THE_OTHER, true, i * 100);
    test_reads();
    if( ToriMem_LiveTotal() != held )
    {
        printf("FAIL: %ld bytes held, %ld at the start\n", (long)ToriMem_LiveTotal(), (long)held);
        return 1;
    }
    printf("worker: ok\n");
    return 0;
}
