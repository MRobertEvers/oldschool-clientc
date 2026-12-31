#include "core/trspk_vbo.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/crash_report.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>

static void
log_storage_growth(
    char const* label,
    enum TRSPK_VertexFormat format,
    uint32_t pages,
    size_t bytes)
{
    TORI_TELEM_LINE(
        MEM,
        "trspk: %s holds %u pages, %.1f MB\n",
        label,
        pages,
        (double)bytes / (1024.0 * 1024.0));
}

/* Before anything allocates: what tracks a block fixes the block's layout. */
static void
init_process(void)
{
    signal(SIGPIPE, SIG_IGN); /* a peer that is gone fails the write instead */
    CrashReport_CaptureStderr();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);
    ToriMem_Init();
    ToriMem_SetStatsDump(ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0);
    ToriMem_InstallAll();
    TRSPK_SetStorageHook(log_storage_growth);
}

/* After GameCore_Step in which a server tick ended (compare/digest.h: THE MOMENT). False: it was
 * the last one asked for. */
static bool
print_digest(
    struct PlatformConfig const* config,
    struct GameCore const* core,
    int* printed_tick)
{
    int const tick = GameCore_ServerTickCount(core);
    FILE* dump = NULL;

    if( tick == *printed_tick )
        return true;
    assert(tick == *printed_tick + 1); /* NetReplay holds the packets of a second one */
    *printed_tick = tick;
    if( config->dump_path && tick == config->dump_tick )
    {
        dump = fopen(config->dump_path, "w");
        assert(dump);
    }
    GameCore_PrintDigest(core, dump);
    if( dump )
        fclose(dump);
    return tick != config->last_tick;
}

static int
is_touch_on_interface(
    void* core,
    int x,
    int y)
{
    return GameCore_IsPointOnInterface(core, x, y);
}

/* What only a phone does. */
static void
handle_phone_events(
    struct PlatformX* px,
    struct GameCore* core)
{
    uint64_t const slept_ms = PlatformX_TakeSleptMs(px);
    bool shown;

    if( slept_ms > 0 )
        GameCore_HandleSleep(core, slept_ms);
    if( PlatformX_TakeResumed(px) )
        GameCore_ResendToRenderer(core);
    if( GameCore_TakeKeyboardRequest(core, &shown) )
        PlatformX_ShowKeyboard(px, shown);
}

/* After the picture. Tasks that wait for the disk, a download or the background thread go on as
 * soon as the answer is here, and not only in the next frame. */
static void
run_tasks_until(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t deadline)
{
    do
        while( GameCore_RunUntilDeadline(core, io, deadline) )
            PlatformX_PumpIO(px, io);
    while( GameCore_WhyTasksStopped(core) == TASKS_WAIT_OUTSIDE &&
           PlatformX_SleepBriefly(px, io, deadline) );
}

/* A frame that is longer than 20 ms (30 or 12 pictures a second, or a cap): the game still steps
 * every 20 ms, with the packets that have come by then, and nothing is drawn. In a frame of 20 ms
 * no step is due before the next picture. */
static void
run_steps_long_frame(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t next_frame)
{
    for( ;; )
    {
        uint64_t const next_step = GameCore_NextStepUs(core);

        if( next_step >= next_frame )
            return;
        run_tasks_until(px, core, io, next_step);
        if( !PlatformX_WaitForStep(
                px,
                GameCore_CommandBus(core),
                GameCore_Network(core),
                GameCore_Cycle(core),
                next_step,
                next_frame) )
            return;
        GameCore_StepLongFrame(core, next_step);
    }
}

/* Once in fifty frames. */
static void
update_crash_report(
    struct CrashReport* report,
    struct GameCore const* core,
    uint64_t frame)
{
    char state[512];

    CrashReport_SendPending(report);
    if( !report || frame % 50 != 0 )
        return;
    GameCore_WriteStatus(core, state, sizeof(state));
    CrashReport_SetStatus(report, state);
}

/* What has changed since the last frame: facts of the platform, and the player's choice of
 * renderer. */
static void
apply_platform_changes(
    struct PlatformX* px,
    struct GameCore* core)
{
    bool const renderer_is_new = PlatformX_SwitchRenderer(px, GameCore_ChosenRenderer(core));
    struct PlatformFeatures const* const changed = PlatformX_TakeChangedFeatures(px);

    if( changed )
        GameCore_SetFeatures(core, changed);
    if( renderer_is_new )
        GameCore_ResendToRenderer(core);
    handle_phone_events(px, core);
}

/* Twice a second: Android has it in a file. */
static void
tell_memory_used(
    struct GameCore* core,
    uint64_t frame)
{
    if( frame % 25 == 0 )
        GameCore_SetMemoryUsed(core, PlatformX_MemoryUsed());
}

struct Frame
{
    uint64_t began;
    uint64_t next; /* when the one after it begins */
};

static struct Frame
begin_frame(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    uint64_t number)
{
    struct Frame frame;

    frame.began = PlatformX_CollectInput(
        px, GameCore_CommandBus(core), GameCore_Network(core), GameCore_Cycle(core));
    PlatformX_PumpIO(px, io); /* what has come since the last frame */
    frame.next = frame.began + GameCore_FrameDurationUs(core);
    apply_platform_changes(px, core);
    tell_memory_used(core, number);
    return frame;
}

/* The game never calls the platform for IO, and never waits: it returns, and is called again. */
static void
run_step(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    struct Frame frame)
{
    while( GameCore_Step(core, io, frame.began, frame.next) )
        PlatformX_PumpIO(px, io);
}

/* The picture, and then what the time until the next frame is good for. */
static void
finish_frame(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    struct CrashReport* report,
    struct Frame frame,
    uint64_t number)
{
    char const* page;

    PlatformX_Present(px, GameCore_Picture(core));
    GameCore_EndFrame(core, frame.next);
    if( (page = GameCore_TakePageToOpen(core)) )
        PlatformX_OpenPage(px, page);
    run_steps_long_frame(px, core, io, frame.next);
    run_tasks_until(px, core, io, frame.next);
    update_crash_report(report, core, number);
    PlatformX_WaitUntil(px, frame.next);
}

/* With a server that is there. */
static void
run_game(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    struct CrashReport* report)
{
    PlatformX_SetFastForward(px, false); /* --seconds counts from here */
    for( uint64_t number = 0; PlatformX_IsRunning(px); number++ )
    {
        struct Frame const frame = begin_frame(px, core, io, number);

        run_step(px, core, io, frame);
        finish_frame(px, core, io, report, frame, number);
    }
}

/* A recording is the server (--replay). Up to --replay-from it goes as fast as it can, with few
 * pictures. With --digest a line is printed after each server tick, and it may end after one. */
static void
run_replay(
    struct PlatformConfig const* config,
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io,
    struct CrashReport* report)
{
    int printed_tick = 0;
    bool goes_on = true;

    for( uint64_t number = 0; goes_on && PlatformX_IsRunning(px); number++ )
    {
        struct Frame const frame = begin_frame(px, core, io, number);

        PlatformX_SetFastForward(px, GameCore_ServerTickCount(core) < config->replay_from);
        run_step(px, core, io, frame);
        if( config->digest )
            goes_on = print_digest(config, core, &printed_tick);
        if( !goes_on )
            PlatformX_SetFastForward(px, false); /* the last picture is to be seen */
        finish_frame(px, core, io, report, frame, number);
    }
}

/* What the player has set last is written before the client is gone. Not for ever: a disk that does
 * not answer keeps no window open. */
static void
save_last_changes(
    struct PlatformX* px,
    struct GameCore* core,
    struct IoQueue* io)
{
    enum
    {
        MOST_US = 2000000,
        ROUND_US = 5000
    };
    uint64_t const end = PlatformX_NowUs(px) + MOST_US;

    GameCore_SaveLastChanges(core);
    do
        run_tasks_until(px, core, io, PlatformX_NowUs(px) + ROUND_US);
    while( !GameCore_HasSaved(core) && PlatformX_SleepBriefly(px, io, end) );
}

int
main(
    int argc,
    char** argv)
{
    struct PlatformConfig config;
    struct PlatformX* px = NULL;
    struct CrashReport* report = NULL;

    init_process();
    if( PlatformConfig_Read(&config, argc, argv) )
    {
        report = CrashReport_Begin(config.runs_dir, config.report_to);
        px = PlatformX_Open(&config);
    }
    if( px )
    {
        struct IoQueue* const io = IoQueue_New();
        struct GameCore* const core = GameCore_New(&config.game, PlatformX_GetHost(px));

        PlatformX_SetTouchHitTest(px, is_touch_on_interface, core);
        if( config.recording )
            run_replay(&config, px, core, io, report);
        else
            run_game(px, core, io, report);
        save_last_changes(px, core, io);
        GameCore_Free(core);
        IoQueue_Free(io);
    }
    PlatformX_Close(px);
    CrashReport_End(report);
    PlatformConfig_Free(&config);
    ToriMem_PagePoolRelease(); /* pages kept for reuse; none is in use */
    ToriMem_Shutdown();
    fflush(stderr);
    return px ? 0 : 1;
}
