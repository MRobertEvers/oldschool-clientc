/*
 * The client in a browser. The main loop is the desktop's (platform/main.c), but nothing here ever
 * waits: main() makes the client and returns, and the page calls what follows (frames.js).
 *
 *     WebClient_RunFrame     from requestAnimationFrame:
 *                             while( GameCore_Step(io) )
 *                                 PumpIO(io);
 *                             DrawFrame();
 *                         and the first round of Tasks, a short one
 *     WebClient_RunTasks      from a message, until the next frame: a pump, and a round of Tasks
 *
 * Each answers when the client wants its next turn: at once, later, or not at all, for then it is
 * an answer that comes in which has the page call it. Standing still there is no message.
 *
 * A recording goes quickly up to --replay-from: until then a turn is a frame too, and the next one
 * is due at once, or when what was asked for is here.
 */
#include "cmd/cmdbus.h"
#include "core/trspk_vbo.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/frame_loop.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "platform/web/browser_page.h"
#include "platform/web/client_bus.h"
#include "platform/web/login_fields_web.h"
#include "scheduler/io_queue.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <emscripten.h>
#include <malloc.h>
#include <stdio.h>

enum
{
    /* A frame is due if it is so shortly before its time: the next refresh is 16 ms away. */
    EARLY_US = 2000,
    /* Of the round before the picture is on its way to the screen: a turn for each Task. */
    FIRST_ROUND_US = 1000,

    /* Above 0: in so many milliseconds. */
    TURN_NOW = 0,
    TURN_WHEN_CALLED = -1,
    NO_FRAME = -2, /* none is due yet */
    CLIENT_ENDED = -3
};

static struct
{
    struct PlatformConfig config;
    struct FrameLoop loop;
    struct ToriRS_CmdBus* page_bus; /* client_bus.h */
} g_client;

struct ToriRS_CmdBus*
WebClient_GetPageBus(void)
{
    assert(g_client.page_bus);
    return g_client.page_bus;
}

/* To the game, as a frame begins. */
static void
move_page_commands_to_game(void)
{
    struct ToriRS_CmdBus* const game = GameCore_CommandBus(g_client.loop.core);
    struct ToriRS_CmdHeader header;
    _Alignas(8) uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( CmdBus_Pop(g_client.page_bus, &header, payload) )
        (void)CmdBus_Push(game, header.type, payload, header.length);
}

/* A recording, before --replay-from. */
static bool
is_fast_forward(void)
{
    return g_client.config.recording &&
           GameCore_ServerTickCount(g_client.loop.core) < g_client.config.replay_from;
}

int
main(
    int argc,
    char** argv)
{
    struct PlatformX* px = NULL;

    ToriTelemetry_Init();
    ToriTelemetry_SetClock(PlatformWindow_TicksUs);
    ToriMem_Init();
    ToriMem_InstallAll();
    g_client.page_bus = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*g_client.page_bus));
    assert(g_client.page_bus);
    CmdBus_Init(g_client.page_bus);
    if( PlatformConfig_ReadCommandLine(&g_client.config, argc, argv) )
        px = PlatformX_Open(&g_client.config);
    if( !px )
        return 1;
    if( g_client.config.digest )
    {
        TORIRS_ERR("torirs4: --digest: not in a browser\n");
        return 1;
    }
    FrameLoop_Open(&g_client.loop, px, &g_client.config);
    PlatformX_SetFastForward(px, is_fast_forward());
    BrowserPage_TellRenderer(PlatformX_GetHost(px)->features.renderer.keeps_static_vertices);
    return 0;
}

/* In a frame that is longer than 20 ms the game steps between two pictures. When the next step is
 * due, or the frame ends. */
static uint64_t
run_due_step(uint64_t now)
{
    struct FrameLoop* const loop = &g_client.loop;
    struct GameCore* const core = loop->core;
    uint64_t const step = GameCore_NextStepUs(core);

    if( step >= loop->next_frame_us )
        return loop->next_frame_us;
    if( step > now )
        return step;
    if( PlatformX_WaitForStep( /* it is due: there is nothing to wait for */
            loop->px,
            GameCore_CommandBus(core),
            GameCore_GetNetwork(core),
            GameCore_GetCycle(core),
            step,
            loop->next_frame_us) )
        GameCore_RunStepsBetweenFrames(core, step);
    return loop->next_frame_us;
}

/* A pump and a round of Tasks, until then at most. */
static int
run_tasks(uint64_t most_us)
{
    struct FrameLoop* const loop = &g_client.loop;
    uint64_t const now = PlatformX_NowUs(loop->px);
    uint64_t until;
    bool is_short;

    if( now >= loop->next_frame_us )
        return TURN_WHEN_CALLED; /* a frame is due */
    until = run_due_step(now);
    is_short = most_us < until - now;
    PlatformX_PumpIO(loop->px, loop->io);
    FrameLoop_RunTasks(loop, is_short ? now + most_us : until);
    /* What did not fit into a short one has the rest of the frame. */
    if( is_short && GameCore_GetTasksStopReason(loop->core) != TASKS_IDLE )
        return TURN_NOW;
    return until < loop->next_frame_us ? (int)((until - now) / 1000u) + 1 : TURN_WHEN_CALLED;
}

/* The two halves of a frame are the module's own functions, though no page calls them: else all
 * that is called once is folded into WebClient_RunFrame, and Safari never optimizes a function of
 * more than 100,000 bytes (docs/platform_quirks.md, WEB-WASM-001; the link tests it). */
EMSCRIPTEN_KEEPALIVE void
WebClient_Step(void)
{
    FrameLoop_RunStep(&g_client.loop);
}

/* `is_seen`: false for a hidden page. */
EMSCRIPTEN_KEEPALIVE void
WebClient_DrawFrame(bool is_seen)
{
    FrameLoop_DrawFrame(&g_client.loop, is_seen);
}

static int
run_frame(bool is_seen)
{
    struct FrameLoop* const loop = &g_client.loop;
    bool const hurries = is_fast_forward();
    struct SessionToKeep kept;

    if( !PlatformX_IsRunning(loop->px) )
        return CLIENT_ENDED;
    move_page_commands_to_game();
    FrameLoop_BeginFrame(loop);
    PlatformX_SetFastForward(loop->px, hurries);
    if( loop->changed_features )
        BrowserPage_TellRenderer(loop->changed_features->renderer.keeps_static_vertices);
    WebClient_Step();
    WebClient_DrawFrame(is_seen);
    LoginFields_PlaceOverForm(loop->px, loop->core);
    if( GameCore_TakeSessionToKeep(loop->core, &kept) )
        BrowserPage_KeepSession(kept.user, kept.key);
    if( hurries ) /* the rest of the frame is left out: its Tasks have their time before */
    {
        PlatformX_PumpIO(loop->px, loop->io);
        FrameLoop_RunTasks(loop, loop->next_frame_us);
    }
    PlatformX_FinishFrame(loop->px, loop->next_frame_us);
    if( !hurries )
        return run_tasks(FIRST_ROUND_US);
    /* Not away from what is being read for it: a desktop has that before its next frame. */
    return GameCore_GetTasksStopReason(loop->core) == TASKS_WAIT_FOR_IO ? TURN_WHEN_CALLED
                                                                        : TURN_NOW;
}

EMSCRIPTEN_KEEPALIVE int
WebClient_RunFrame(bool is_seen)
{
    if( PlatformX_NowUs(g_client.loop.px) + EARLY_US < g_client.loop.next_frame_us )
        return NO_FRAME;
    return run_frame(is_seen);
}

EMSCRIPTEN_KEEPALIVE int
WebClient_RunTasks(void)
{
    return is_fast_forward() ? run_frame(true) : run_tasks(UINT64_MAX);
}

/* It was in the world, in this session. */
EMSCRIPTEN_KEEPALIVE bool
WebClient_HasPlayed(void)
{
    return g_client.loop.core && GameCore_ServerTickCount(g_client.loop.core) > 0;
}

/* The page has found out that its GPU is not to be trusted. */
EMSCRIPTEN_KEEPALIVE void
WebClient_GiveUpRenderer(void)
{
    PlatformX_MarkRendererFailed(g_client.loop.px);
}

/* Bytes that are in use of the heap, which itself never shrinks. */
EMSCRIPTEN_KEEPALIVE double
WebClient_GetHeapInUse(void)
{
    return (double)mallinfo().uordblks;
}

/* The most that it has ever taken of the heap, for all of them at once. */
EMSCRIPTEN_KEEPALIVE double
WebClient_GetHeapPeak(void)
{
    return (double)mallinfo().usmblks;
}

/* Whose they are, as JSON. The page frees it. */
EMSCRIPTEN_KEEPALIVE char*
WebClient_WriteMemoryTreeJson(void)
{
    return ToriMem_TreeJson(3, 256 * 1024);
}

/* The page may be gone in the next moment: what the player has set last is on its way before this
 * returns. The game goes on, if the page does. */
EMSCRIPTEN_KEEPALIVE void
WebClient_SaveChanges(void)
{
    GameCore_SaveLastChanges(g_client.loop.core);
    FrameLoop_RunTasks(&g_client.loop, 0);
}
