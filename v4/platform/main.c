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

/* After the Turn in which a server tick ended (compare/digest.h: THE MOMENT). False: it was the
 * last one asked for. */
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

/* The time that is left: Tasks run in it, and the game's own steps when they are due. */
static void
run_until_next_frame(
    struct PlatformX* px,
    struct GameCore* core,
    uint64_t next_frame)
{
    bool step_is_due = true;

    while( step_is_due )
    {
        uint64_t const next_step = GameCore_NextStepUs(core);
        uint64_t const deadline = next_step < next_frame ? next_step : next_frame;

        while( GameCore_RunUntilDeadline(core, deadline) && PlatformX_SleepBriefly(px, deadline) )
            ;
        step_is_due = PlatformX_WaitForStep(
            px,
            GameCore_CommandBus(core),
            GameCore_Network(core),
            GameCore_Cycle(core),
            next_step,
            next_frame);
        if( step_is_due )
            GameCore_StepBetweenPictures(core, next_step);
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

static void
run(
    struct PlatformConfig const* config,
    struct PlatformX* px,
    struct GameCore* core,
    struct CrashReport* report)
{
    uint64_t frame = 0;
    int printed_tick = 0;
    bool keep_running = true;

    PlatformX_SetTouchHitTest(px, is_touch_on_interface, core);
    while( keep_running && PlatformX_IsRunning(px) )
    {
        uint64_t const began = PlatformX_CollectInput(
            px, GameCore_CommandBus(core), GameCore_Network(core), GameCore_Cycle(core));
        uint64_t const next_frame = began + GameCore_FrameDurationUs(core);

        apply_platform_changes(px, core);
        PlatformX_SetFastForward(px, GameCore_ServerTickCount(core) < config->replay_from);
        GameCore_Turn(core, began, next_frame);
        keep_running = !config->digest || print_digest(config, core, &printed_tick);
        if( !keep_running )
            PlatformX_SetFastForward(px, false); /* the last picture is to be seen */
        PlatformX_Present(px, GameCore_Picture(core));
        GameCore_EndFrame(core, next_frame);
        run_until_next_frame(px, core, next_frame);
        update_crash_report(report, core, frame++);
        PlatformX_WaitUntil(px, next_frame);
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

        run(&config, px, core, report);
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
