#include "core/trspk_vbo.h"
#include "game/game_core.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/last_run.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>

static void
storage_grew(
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
process_begin(void)
{
    signal(SIGPIPE, SIG_IGN); /* a peer that is gone fails the write instead */
    LastRun_TakeStderr();
    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);
    ToriMem_Init();
    ToriMem_SetStatsDump(ToriTelemetry_Level(TORI_TELEM_SRC_MEM) > 0);
    ToriMem_InstallAll();
    TRSPK_SetStorageHook(storage_grew);
}

/* After the Turn in which a server tick ended (compare/digest.h: THE MOMENT). False: it was the
 * last one asked for. */
static bool
say_digest(
    struct PlatformConfig const* config,
    struct GameCore const* core,
    int* said)
{
    int const tick = GameCore_ServerTicks(core);
    FILE* dump = NULL;

    if( tick == *said )
        return true;
    assert(tick == *said + 1); /* NetReplay holds the packets of a second one */
    *said = tick;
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
interface_owns(
    void* core,
    int x,
    int y)
{
    return GameCore_InterfaceOwns(core, x, y);
}

/* What only a phone does. */
static void
be_a_phone(
    struct PlatformX* px,
    struct GameCore* core)
{
    uint64_t const slept_ms = PlatformX_Slept(px);
    bool shown;

    if( slept_ms > 0 )
        GameCore_Slept(core, slept_ms);
    if( PlatformX_CameBack(px) )
        GameCore_TellRendererAgain(core);
    if( GameCore_TakeKeyboard(core, &shown) )
        PlatformX_ShowKeyboard(px, shown);
}

/* Tasks go on, and the game's steps are done when they are due. */
static void
until_next_picture(
    struct PlatformX* px,
    struct GameCore* core,
    uint64_t next)
{
    bool more = true;

    while( more )
    {
        uint64_t const step = GameCore_NextStepUs(core);
        uint64_t const until = step < next ? step : next;

        while( GameCore_GoesOn(core, until) && PlatformX_Nap(px, until) )
            ;
        more = PlatformX_CollectWire(
            px, GameCore_Bus(core), GameCore_Network(core), GameCore_Cycle(core), step, next);
        if( more )
            GameCore_Between(core, step);
    }
}

/* Once in fifty frames. */
static void
note(
    struct LastRun* last,
    struct GameCore const* core,
    uint64_t frame)
{
    char state[512];

    LastRun_Step(last);
    if( !last || frame % 50 != 0 )
        return;
    GameCore_Describe(core, state, sizeof(state));
    LastRun_Note(last, state);
}

static void
run(
    struct PlatformConfig const* config,
    struct PlatformX* px,
    struct GameCore* core,
    struct LastRun* last)
{
    uint64_t frame = 0;
    int said = 0;
    bool more = true;

    PlatformX_SetOwner(px, interface_owns, core);
    while( more && PlatformX_Running(px) )
    {
        uint64_t const began =
            PlatformX_Collect(px, GameCore_Bus(core), GameCore_Network(core), GameCore_Cycle(core));
        uint64_t const next = began + GameCore_FrameUs(core);
        bool const drawn_anew = PlatformX_FollowRenderer(px, GameCore_WantedRenderer(core));
        struct PlatformFeatures const* const now = PlatformX_NewFeatures(px);

        if( now )
            GameCore_SetFeatures(core, now);
        if( drawn_anew )
            GameCore_TellRendererAgain(core);
        be_a_phone(px, core);
        PlatformX_Hurry(px, GameCore_ServerTicks(core) < config->replay_from);
        GameCore_Turn(core, began, next);
        more = !config->digest || say_digest(config, core, &said);
        if( !more )
            PlatformX_Hurry(px, false); /* the last picture is to be seen */
        PlatformX_Present(px, GameCore_Picture(core));
        GameCore_Drawn(core, next);
        until_next_picture(px, core, next);
        note(last, core, frame++);
        PlatformX_WaitUntil(px, next);
    }
}

int
main(
    int argc,
    char** argv)
{
    struct PlatformConfig config;
    struct PlatformX* px = NULL;
    struct LastRun* last = NULL;

    process_begin();
    if( PlatformConfig_Read(&config, argc, argv) )
    {
        last = LastRun_Begin(config.runs_dir, config.report_to);
        px = PlatformX_Open(&config);
    }
    if( px )
    {
        struct GameCore* const core = GameCore_New(&config.game, PlatformX_Host(px));

        run(&config, px, core, last);
        GameCore_Free(core);
    }
    PlatformX_Close(px);
    LastRun_End(last);
    PlatformConfig_Free(&config);
    ToriMem_PagePoolRelease(); /* pages kept for reuse; none is in use */
    ToriMem_Shutdown();
    fflush(stderr);
    return px ? 0 : 1;
}
