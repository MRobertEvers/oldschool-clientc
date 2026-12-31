/*
 * v3's sealed tasks among the scheduler's Tasks, without a thread: reads and unpacking of
 * cache.osrs243, when that is there. `make -C v4 test-background`. With the thread: worker_test.c.
 */
#include "game/game_host.h"
#include "game/worker_and_library.h"
#include "platform/platform_x_io.h"
#include "scheduler/game_core_scheduler.h"
#include "task/kinds/task_archive_bytes.h"
#include "task/kinds/task_archive_read.h"
#include "task/workers/task_workers.h"
#include "test/run_frame.h"

#include <rscache.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static int g_failures;
#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct PlatformX_IO* g_px;

static uint64_t
real_now(void* user)
{
    struct timespec time;

    clock_gettime(CLOCK_MONOTONIC, &time);
    return (uint64_t)time.tv_sec * 1000000u + (uint64_t)time.tv_nsec / 1000u;
}

static void
real_service(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static struct GameHost const k_real = { .now_us = real_now };
static struct GameCoreScheduler* g_s;
static struct Background* g_b;

struct Unpacked
{
    struct ToriRS_Task task;
    struct pt pt;
    uint64_t key;
    struct SealedAnswer answer;
    int* size;
};

static enum ToriRS_TaskStep
unpacked_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Unpacked* const self = (struct Unpacked*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(
        self,
        CreateTask_Sealed(
            Background_Workers(g_b),
            TASK_KIND_ARCHIVE_READ,
            0,
            TaskArchiveRead_In(&self->key, 1),
            &self->answer));
    *self->size = TASK_PARCEL_READ_ROOT(self->answer.part, struct TaskArchiveBytes)->size;
    TaskParcel_Free(self->answer.part);
    PT_END(&self->pt);
}

static void
unpacked_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_unpacked = { .step = unpacked_step, .free = unpacked_free };

static void
start_unpacked(
    int table,
    int archive,
    int* size)
{
    struct Unpacked* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    assert(self);
    self->task.vtable = &k_unpacked;
    strcpy(self->task.name, "Unpacked");
    self->key = TaskArchiveBytes_Key(table, archive);
    self->size = size;
    PT_INIT(&self->pt);
    GameCoreScheduler_StartTask(g_s, &self->task);
}

static void
test_v3_reads(void)
{
    struct RSCache_Dat2Disk* const disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    struct RSCache profile;
    int sizes[3][2] = { 0 };

    if( !disk )
    {
        printf("background: no cache.osrs243, so nothing was tried\n");
        return;
    }
    if( !RSCache_ProfileByName("osrs243", &profile) )
        abort();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    g_serves = real_service;
    /* 0: in slices; 1: frame-locked; 2: freed in the middle. */
    for( int how = 0; how < 3; how++ )
    {
        uint64_t longest = 0;
        int frames = 0;
        int turns = 0;

        g_s = GameCoreScheduler_New(GameHost_ForScheduler(&k_real), how == 1);
        g_b = Background_New(g_s, NULL, how == 1);
        start_unpacked(RSCACHE_DAT2_TABLE_CONFIGS, RSCACHE_DAT2_CONFIG_KIND_LOCS, &sizes[how][0]);
        start_unpacked(RSCACHE_DAT2_TABLE_SPRITES, 0, &sizes[how][1]);
        while( GameCoreScheduler_CountTasks(g_s) > 0 && frames < (how == 2 ? 3 : 10000) )
        {
            uint64_t const until = real_now(NULL) + 1000;
            uint64_t now;

            turns += run_frame_alone(g_s, g_b, until);
            now = real_now(NULL);
            if( now > until && now - until > longest )
                longest = now - until;
            frames++;
        }
        if( how == 0 )
        {
            printf(
                "background: 2 archives, %d bytes, in %d frames of 1 ms and %d turns; a slice was "
                "at most %d us too long\n",
                sizes[0][0] + sizes[0][1],
                frames,
                turns,
                (int)longest);
            CHECK(frames > 5);
        }
        if( how == 1 )
            CHECK(frames == 1);
        if( how == 2 )
            CHECK(GameCoreScheduler_CountTasks(g_s) > 0);
        GameCoreScheduler_FreeTasks(g_s);
        Background_Free(g_b);
        GameCoreScheduler_Free(g_s);
        free_queue();
    }
    CHECK(sizes[0][0] > 2000000);
    CHECK(sizes[0][0] == sizes[1][0] && sizes[0][1] == sizes[1][1]);
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
}

int
main(void)
{
    test_v3_reads();
    ToriMem_PagePoolRelease();
    CHECK(ToriMem_LiveTotal() == 0);
    printf("background: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
