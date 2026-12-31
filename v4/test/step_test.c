/* A frame of the game (game/step.c): a clock of this file's own, the real cache, and nobody logs
 * in. */
#include "cmd/cmdbus.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/title_fire.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/platform_x_io.h"
#include "scheduler/game_core_scheduler.h"
#include "test/run_frame.h"

#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(is, ...)                                                                             \
    do                                                                                             \
    {                                                                                              \
        bool const holds = (is);                                                                   \
        printf(holds ? "ok   " : "FAIL ");                                                         \
        printf(__VA_ARGS__);                                                                       \
        printf("\n");                                                                              \
        if( !holds )                                                                               \
            exit(1);                                                                               \
    } while( 0 )

/* ---- the host ---- */

static struct PlatformX_IO* g_px;
static uint64_t g_now;
static int g_read_us; /* what looking at the clock takes: so that work takes any time at all */
static int g_clock_reads;

static uint64_t
now_us(void* user)
{
    g_clock_reads++;
    return g_now += (uint64_t)g_read_us;
}

static void
service_io(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = service_io;

static struct GameHost g_host = { .now_us = now_us };

static struct Revision* g_revision; /* of all the games here */

static struct GameCore*
fresh(bool frame_locked)
{
    struct GameConfig const config = {
        .revision = g_revision,
        .canvas_width = 765,
        .canvas_height = 503,
        .frame_locked = frame_locked,
    };

    g_now = 1000000;
    return GameCore_New(&config, &g_host);
}

/* One frame that begins at `at_us`. */
static void
frame(
    struct GameCore* core,
    uint64_t at_us)
{
    uint64_t const next = at_us + GameCore_FrameDurationUs(core);

    g_now = at_us;
    run_frame(core, at_us, next);
}

/* Past the startup and its last picture. Returns when the next frame is to begin. */
static uint64_t
settle(struct GameCore* core)
{
    uint64_t at = g_now;

    while( GameCoreScheduler_CountTasks(core->scheduler) > 0 || GameCore_GetPicture(core) )
    {
        frame(core, at);
        at += 20000;
    }
    return at;
}

/* ---- Tasks that say when they run ---- */

static char g_log[256];

struct Says
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    char what;
    char then;   /* one more, on the main strand. 0: none */
    int percent; /* the loading bar set to it. 0: not */
    int lasts_us;
};

static struct ToriRS_Task*
says(
    struct GameCore* core,
    char what,
    char then,
    int percent,
    int lasts_us);

static enum ToriRS_TaskStep
says_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Says* const self = (struct Says*)task;

    PT_BEGIN(&self->pt);
    if( self->lasts_us )
        TASK_YIELD_BEFORE(self, LEDGER_BUILD, 1);
    g_now += (uint64_t)self->lasts_us;
    strncat(g_log, &self->what, 1);
    if( self->then )
        Strand_PostTask(self->core->main_strand, says(self->core, self->then, 0, 0, 0));
    if( self->percent )
        GameCore_SetLoadingPercent(self->core, self->percent);
    PT_END(&self->pt);
}

static void
says_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_says = { .step = says_step, .free = says_free };

static struct ToriRS_Task*
says(
    struct GameCore* core,
    char what,
    char then,
    int percent,
    int lasts_us)
{
    struct Says* const self = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*self));

    self->task.vtable = &k_says;
    snprintf(self->task.name, sizeof(self->task.name), "Says %c", what);
    self->core = core;
    self->what = what;
    self->then = then;
    self->percent = percent;
    self->lasts_us = lasts_us;
    PT_INIT(&self->pt);
    return &self->task;
}

/* ---- the checks ---- */

static int
steps_of(
    struct GameCore* core,
    uint64_t at_us)
{
    uint64_t const before = core->step_count;

    frame(core, at_us);
    return (int)(core->step_count - before);
}

static void
test_steps(void)
{
    struct GameCore* const core = fresh(false);
    uint64_t at = 1000000;
    int steps = 0;
    int n;

    frame(core, at);
    CHECK(core->step_count == 0, "the first frame has no time behind it");
    CHECK(steps_of(core, at += 20000) == 1, "20 ms: one step");
    CHECK(steps_of(core, at += 7000) == 0, "7 ms: none");
    CHECK(steps_of(core, at += 13000) == 1, "13 more: one");
    CHECK(steps_of(core, at += 83000) == 4, "83 ms, a frame of 12 a second: four");
    CHECK(steps_of(core, at += 17000) == 1, "and 17 that complete the fifth");
    for( int i = 0; i < 1000; i++ )
        steps += steps_of(core, at += 16667);
    CHECK(steps == 833, "1000 frames of a 60 Hz screen: %d steps, 16.7 s have 833", steps);
    n = steps_of(core, at += 600u * 1000000u);
    CHECK(n == 5, "after a pause of ten minutes: %d, and no more", n);
    CHECK(steps_of(core, at += 20000) == 1, "and then it goes on as before");
    free_game(core);
}

/* A cap of 20 pictures a second: the steps are done when they are due, and what the server sends is
 * taken with them. */
static void
test_between(void)
{
    struct GameCore* const core = fresh(false);
    uint64_t at = 1000000;
    uint64_t longest = 0;
    int pictures = 0;

    core->config.max_fps = 20;
    frame(core, at);
    for( pictures = 0; pictures < 100; pictures++ )
    {
        uint64_t const next = at + 50000;
        uint64_t before = at;

        g_now = at;
        run_frame(core, at, next);
        while( GameCore_NextStepUs(core) + 3000 < next )
        {
            uint64_t const step = GameCore_NextStepUs(core);
            uint64_t const steps = core->step_count;

            longest = step - before > longest ? step - before : longest;
            before = step;
            g_now = step;
            GameCore_RunStepsBetweenFrames(core, step);
            CHECK(core->step_count == steps + 1, "one step at a time");
        }
        longest = next - before > longest ? next - before : longest;
        at = next;
    }
    CHECK(
        core->step_count >= 248 && core->step_count <= 250, "5 s: %d steps", (int)core->step_count);
    CHECK(longest <= 20000, "never %d us without a look at the server", (int)longest);
    CHECK(
        core->timing.steps_between_frames > 100,
        "%u of them between two pictures",
        core->timing.steps_between_frames);
    core->config.max_fps = 50;
    frame(core, at);
    CHECK(GameCore_NextStepUs(core) == UINT64_MAX, "50 pictures a second: each step has its own");
    free_game(core);
}

static void
test_order(void)
{
    struct GameCore* const core = fresh(false);
    uint64_t at = settle(core);

    g_log[0] = '\0';
    Strand_PostTask(core->main_strand, says(core, 'a', 'b', 0, 0));
    GameCoreScheduler_StartTask(core->scheduler, says(core, 'c', 'd', 40, 0));
    g_now = at;
    run_step(core, at, at + 20000);
    CHECK(
        strcmp(g_log, "abcd") == 0,
        "the main strand and what it adds, a Task in the small slice, what that adds to the "
        "strand: %s",
        g_log);
    CHECK(
        GameCore_GetPicture(core) && GameCore_GetPicture(core)->loading_percent == 40,
        "and what it changed is in this picture");
    end_frame(core, at + 20000);

    /* What no frame has room for; the scheduler believes it when it has measured two. */
    at += 20000;
    g_log[0] = '\0';
    for( int i = 0; i < 2; i++, at += 40000 )
    {
        GameCoreScheduler_StartTask(core->scheduler, says(core, 'x', 0, 0, 30000));
        frame(core, at);
    }
    CHECK(strcmp(g_log, "xx") == 0, "pieces of 30 ms have their turns: %s", g_log);
    CHECK(
        core->timing.late_frames == 2 && core->timing.longest_frame_us == 30000,
        "and those frames are counted: %u late, %llu us",
        core->timing.late_frames,
        (unsigned long long)core->timing.longest_frame_us);
    g_log[0] = '\0';
    GameCoreScheduler_StartTask(core->scheduler, says(core, 'y', 0, 0, 30000));
    frame(core, at); /* in which it says what its piece is */
    g_now = at += 20000;
    run_step(core, at, at + 20000);
    CHECK(g_log[0] == '\0', "the next of its kind does not run before the picture");
    end_frame(core, at + 20000);
    CHECK(strcmp(g_log, "y") == 0, "but after it");
    free_game(core);
}

static void
test_picture(void)
{
    struct GameCore* const core = fresh(false);
    struct ToriRS_CmdWindowResize const size = { .width = 800, .height = 600 };
    uint64_t at = 1000000;
    int frames = 0;
    int values = 0;
    int last = 0;
    static char const* const k_words[] = { "Loading config - ",
                                           "Loading interfaces - ",
                                           "Loading fonts - " };
    bool said[3] = { false };
    char const* words;

    g_read_us = 300; /* so that each part of it takes more than a frame */
    for( ; last >= 0 && frames < 100000; frames++, at += 20000 )
    {
        int percent;

        frame(core, at);
        if( !core->starting && !GameCore_GetPicture(core) )
        {
            last = -1; /* the full bar stands until the title is there */
            break;
        }
        if( !GameCore_GetPicture(core) )
            CHECK(false, "startup: a picture in every frame");
        percent = GameCore_GetPicture(core)->loading_percent;
        if( percent >= 0 && percent < last )
            CHECK(false, "startup: the bar goes back from %d to %d", last, percent);
        values += percent > last;
        last = percent;
        words = GameCore_GetPicture(core)->loading_text;
        for( int i = 0; i < 3 && percent >= 0 && words; i++ )
            said[i] |= strncmp(words, k_words[i], strlen(k_words[i])) == 0;
    }
    g_read_us = 0;
    CHECK(last < 0, "startup: it ends, and does not wait for what never comes");
    CHECK(
        said[0] && said[1] && said[2],
        "with the revision's words: %s..., %s..., %s...",
        k_words[0],
        k_words[1],
        k_words[2]);
    CHECK(
        values >= 5,
        "startup: %d frames, a picture in each; the bar goes on %d times, never back, and is gone",
        frames,
        values);
    CHECK(!core->starting && core->step_count > 0, "and the game goes on");
    CHECK(has_rules_of_revision(core), "by the rules of its revision, the camera's too");
    /* The title screen is there after some more. */
    for( int i = 0; i < 100 && (!Title_IsShown(&core->title) || GameCore_GetPicture(core));
         i++, at += 20000 )
        frame(core, at);
    CHECK(Title_IsShown(&core->title), "the title is there");
    CHECK(core->title_fire, "its fires burn: a picture every 35 ms");
    GameCore_FreeTitleFire(core);
    frame(core, at += 20000);
    frame(core, at += 20000);
    CHECK(!GameCore_GetPicture(core), "with nothing new to draw");
    at += 20000;
    CmdBus_Push(GameCore_CommandBus(core), TORIRS_CMD_WINDOW_RESIZE, &size, sizeof(size));
    frame(core, at);
    CHECK(
        GameCore_GetPicture(core) && GameCore_GetPicture(core)->width == 800,
        "the window has another size: a picture");
    frame(core, at + 20000);
    CHECK(!GameCore_GetPicture(core), "nothing has changed: none");
    free_game(core);
}

/* What a frame-locked run did, frame by frame; the clock runs as `frame_us` says. */
static void
locked_run(
    char* out,
    size_t size,
    uint64_t frame_us)
{
    struct GameCore* const core = fresh(true);
    uint64_t at = 5;

    out[0] = '\0';
    g_log[0] = '\0';
    g_clock_reads = 0;
    for( int i = 0; i < 9; i++ )
        GameCoreScheduler_StartTask(core->scheduler, says(core, (char)('1' + i), 'm', 0, 7000));
    for( int i = 0; i < 30; i++, at += frame_us )
    {
        size_t const used = strlen(out);

        frame(core, at);
        snprintf(
            out + used,
            size - used,
            "%s/%llu/%d ",
            g_log,
            (unsigned long long)core->step_count,
            GameCore_GetPicture(core) ? GameCore_GetPicture(core)->loading_percent : -2);
        g_log[0] = '\0';
    }
    free_game(core);
}

static void
test_locked(void)
{
    static char quick[4096];
    static char slow[4096];

    locked_run(quick, sizeof(quick), 100);
    CHECK(g_clock_reads == 0, "a frame-locked run reads no clock");
    locked_run(slow, sizeof(slow), 3000000);
    CHECK(strcmp(quick, slow) == 0, "and is the same on a slow machine: %.60s...", quick);
}

int
main(void)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    long long before;
    long long left;

    setvbuf(stdout, NULL, _IONBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("turn: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    if( !RSCache_ProfileByName("osrs243", &profile) )
        return 1;
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    g_host.v3_io = g_px;
    PlatformX_IO_InitDat2Disk(g_px, disk);
    before = (long long)ToriMem_LiveTotal();
    g_revision = load_revision("manifests/manifest_osrs243_replay.ini");
    test_steps();
    test_between();
    test_order();
    test_picture();
    test_locked();
    Revision_Free(g_revision);
    ToriMem_PagePoolRelease();
    left = (long long)ToriMem_LiveTotal() - before;
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    ToriMem_Shutdown();
    CHECK(left == 0, "every byte is given back (%lld left)", left);
    printf("step: PASS\n");
    return 0;
}
