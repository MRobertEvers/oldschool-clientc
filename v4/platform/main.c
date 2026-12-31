#include "core/trspk_vbo.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/agent_port.h"
#include "platform/config.h"
#include "platform/crash_report.h"
#include "platform/frame_loop.h"
#include "platform/memory_report.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "platform/socket_start.h"
#include "telemetry/telemetry.h"

#include <assert.h>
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
    CrashReport_BufferStderr();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);
    ToriMem_Init();
    ToriMem_SetStatsDump(ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0);
    ToriMem_InstallAll();
    TRSPK_SetStorageHook(log_storage_growth);
    Sockets_StartLibrary();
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

/* After the picture. Tasks that wait for the disk, a download or the background thread go on as
 * soon as the answer is here, and not only in the next frame. */
static void
run_tasks_until(
    struct FrameLoop* loop,
    uint64_t deadline)
{
    do
        FrameLoop_RunTasks(loop, deadline);
    while( GameCore_GetTasksStopReason(loop->core) == TASKS_WAIT_FOR_IO &&
           PlatformX_SleepAndPump(loop->px, loop->io, deadline) );
}

/* A frame that is longer than 20 ms (30 or 12 pictures a second, or a cap): the game still steps
 * every 20 ms, with the packets that have come by then, and nothing is drawn. In a frame of 20 ms
 * no step is due before the next picture. */
static void
run_steps_between_frames(struct FrameLoop* loop)
{
    struct GameCore* const core = loop->core;

    for( ;; )
    {
        uint64_t const next_step = GameCore_NextStepUs(core);

        if( next_step >= loop->next_frame_us )
            return;
        run_tasks_until(loop, next_step);
        if( !PlatformX_WaitForStep(
                loop->px,
                GameCore_CommandBus(core),
                GameCore_GetNetwork(core),
                GameCore_GetCycle(core),
                next_step,
                loop->next_frame_us) )
            return;
        GameCore_RunStepsBetweenFrames(core, next_step);
        PlatformX_ReadCommands(loop->px);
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

/* The picture, and then what the time until the next frame is good for. */
static void
finish_frame(
    struct FrameLoop* loop,
    struct CrashReport* report)
{
    FrameLoop_DrawFrame(loop, true);
    run_steps_between_frames(loop);
    run_tasks_until(loop, loop->next_frame_us);
    update_crash_report(report, loop->core, loop->frame_number);
    PlatformX_WaitUntil(loop->px, loop->next_frame_us);
}

/* With a server that is there. */
static void
run_game(
    struct PlatformConfig const* config,
    struct FrameLoop* loop,
    struct CrashReport* report)
{
    struct AgentPort* const agent = AgentPort_Open(config);
    bool goes_on = true;

    PlatformX_SetFastForward(loop->px, false); /* --seconds counts from here */
    while( goes_on && PlatformX_IsRunning(loop->px) )
    {
        FrameLoop_BeginFrame(loop);
        goes_on = AgentPort_HandleRequests(agent, loop);
        FrameLoop_RunStep(loop);
        finish_frame(loop, report);
    }
    AgentPort_Close(agent, loop);
}

/* A recording is the server (--replay). Up to --replay-from it goes as fast as it can, with few
 * pictures. With --digest a line is printed after each server tick, and it may end after one. */
static void
run_replay(
    struct PlatformConfig const* config,
    struct FrameLoop* loop,
    struct CrashReport* report)
{
    int printed_tick = 0;
    bool goes_on = true;

    while( goes_on && PlatformX_IsRunning(loop->px) )
    {
        FrameLoop_BeginFrame(loop);
        PlatformX_SetFastForward(
            loop->px, GameCore_ServerTickCount(loop->core) < config->replay_from);
        FrameLoop_RunStep(loop);
        if( config->digest )
            goes_on = print_digest(config, loop->core, &printed_tick);
        if( !goes_on )
            PlatformX_SetFastForward(loop->px, false); /* the last picture is to be seen */
        finish_frame(loop, report);
    }
}

/* What the player has set last is written before the client is gone. Not for ever: a disk that does
 * not answer keeps no window open. */
static void
save_last_changes(struct FrameLoop* loop)
{
    enum
    {
        MAX_WAIT_US = 2000000,
        ROUND_US = 5000
    };
    uint64_t const end = PlatformX_NowUs(loop->px) + MAX_WAIT_US;

    GameCore_SaveLastChanges(loop->core);
    do
        run_tasks_until(loop, PlatformX_NowUs(loop->px) + ROUND_US);
    while( !GameCore_IsEverythingSaved(loop->core) &&
           PlatformX_SleepAndPump(loop->px, loop->io, end) );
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
    if( PlatformConfig_ReadCommandLine(&config, argc, argv) )
    {
        report = CrashReport_Begin(config.runs_dir, config.report_to);
        px = PlatformX_Open(&config);
    }
    if( px )
    {
        struct FrameLoop loop;

        FrameLoop_Open(&loop, px, &config);
        if( config.recording )
            run_replay(&config, &loop, report);
        else
            run_game(&config, &loop, report);
        save_last_changes(&loop);
        MemoryReport_PrintUsage();
        FrameLoop_Close(&loop);
    }
    PlatformX_Close(px);
    CrashReport_End(report);
    PlatformConfig_Free(&config);
    ToriMem_PagePoolRelease(); /* pages kept for reuse; none is in use */
    ToriMem_Shutdown();
    fflush(stderr);
    return px ? 0 : 1;
}
