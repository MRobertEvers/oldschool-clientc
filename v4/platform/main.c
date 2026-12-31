#include "core/trspk_vbo.h"
#include "game/game_core.h"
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

/* The spare time of a frame. Tasks that wait for the disk, a download or the background thread go
 * on as soon as the answer is here, and not only in the next frame. */
static void
run_tasks_until(
    struct PlatformX* px,
    struct GameCore* core,
    uint64_t deadline)
{
    while( GameCore_RunUntilDeadline(core, deadline) && PlatformX_SleepBriefly(px, deadline) )
        ;
}

/* A frame that is longer than 20 ms (30 or 12 pictures a second, or a cap): the game still steps
 * every 20 ms, with the packets that have come by then, and nothing is drawn. In a frame of 20 ms
 * no step is due before the next picture. */
static void
run_steps_long_frame(
    struct PlatformX* px,
    struct GameCore* core,
    uint64_t next_frame)
{
    for( ;; )
    {
        uint64_t const next_step = GameCore_NextStepUs(core);

        if( next_step >= next_frame )
            return;
        run_tasks_until(px, core, next_step);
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

struct Frame
{
    uint64_t began;
    uint64_t next; /* when the one after it begins */
};

static struct Frame
begin_frame(
    struct PlatformX* px,
    struct GameCore* core)
{
    struct Frame frame;

    frame.began = PlatformX_CollectInput(
        px, GameCore_CommandBus(core), GameCore_Network(core), GameCore_Cycle(core));
    frame.next = frame.began + GameCore_FrameDurationUs(core);
    apply_platform_changes(px, core);
    return frame;
}

/* The picture, and then what the time until the next frame is good for. */
static void
finish_frame(
    struct PlatformX* px,
    struct GameCore* core,
    struct CrashReport* report,
    struct Frame frame,
    uint64_t number)
{
    PlatformX_Present(px, GameCore_Picture(core));
    GameCore_EndFrame(core, frame.next);
    run_steps_long_frame(px, core, frame.next);
    run_tasks_until(px, core, frame.next);
    update_crash_report(report, core, number);
    PlatformX_WaitUntil(px, frame.next);
}

/* With a server that is there. */
static void
run_game(
    struct PlatformX* px,
    struct GameCore* core,
    struct CrashReport* report)
{
    PlatformX_SetFastForward(px, false); /* --seconds counts from here */
    for( uint64_t number = 0; PlatformX_IsRunning(px); number++ )
    {
        struct Frame const frame = begin_frame(px, core);

        GameCore_Step(core, frame.began, frame.next);
        finish_frame(px, core, report, frame, number);
    }
}

/* A recording is the server (--replay). Up to --replay-from it goes as fast as it can, with few
 * pictures. With --digest a line is printed after each server tick, and it may end after one. */
static void
run_replay(
    struct PlatformConfig const* config,
    struct PlatformX* px,
    struct GameCore* core,
    struct CrashReport* report)
{
    int printed_tick = 0;
    bool goes_on = true;

    for( uint64_t number = 0; goes_on && PlatformX_IsRunning(px); number++ )
    {
        struct Frame const frame = begin_frame(px, core);

        PlatformX_SetFastForward(px, GameCore_ServerTickCount(core) < config->replay_from);
        GameCore_Step(core, frame.began, frame.next);
        if( config->digest )
            goes_on = print_digest(config, core, &printed_tick);
        if( !goes_on )
            PlatformX_SetFastForward(px, false); /* the last picture is to be seen */
        finish_frame(px, core, report, frame, number);
    }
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
        struct GameCore* const core = GameCore_New(&config.game, PlatformX_GetHost(px));

        PlatformX_SetTouchHitTest(px, is_touch_on_interface, core);
        if( config.recording )
            run_replay(&config, px, core, report);
        else
            run_game(px, core, report);
        GameCore_Free(core);
    }
    PlatformX_Close(px);
    CrashReport_End(report);
    PlatformConfig_Free(&config);
    ToriMem_PagePoolRelease(); /* pages kept for reuse; none is in use */
    ToriMem_Shutdown();
    fflush(stderr);
    return px ? 0 : 1;
}
