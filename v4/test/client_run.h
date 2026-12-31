#ifndef V4_TEST_CLIENT_RUN_H
#define V4_TEST_CLIENT_RUN_H

/* The real client in a test: a recording, a hidden window, a renderer. As platform/main.c runs it,
 * a frame at a time. Included once. */
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/platform_x.h"
#include "platform/renderer.h"
#include "test/run_frame.h"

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
        fflush(stdout);                                                                            \
        if( !holds )                                                                               \
            exit(1);                                                                               \
    } while( 0 )

enum
{
    WIDTH = 765,
    HEIGHT = 503
};

struct Run
{
    struct PlatformConfig config;
    struct PlatformX* px;
    struct GameCore* core;
    struct GameHost host; /* the platform's, and what a test puts in its place */
    int choice;           /* of the renderer */
};

static void
begin_client_test(void)
{
    setenv("TORIRS_WINDOW_HIDDEN", "1", 1);
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    ToriMem_Init();
    ToriMem_InstallAll();
}

/* All is given back, or ToriMem says so. */
static void
end_client_test(void)
{
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown();
}

/* `renderer` NULL: the usual one. The game is not made yet: Run.host may be changed first.
 * `locked`: without the clock, so that two runs are the same frame by frame. */
static void
open_client_as(
    struct Run* r,
    char const* name,
    struct Renderer const* renderer,
    bool locked)
{
    char recording[1024];
    char* args[] = { "torirs4",  "--manifest", "manifests/manifest_osrs243_replay.ini",
                     "--replay", recording,    "--unlocked",
                     "--digest" };

    snprintf(recording, sizeof(recording), "%s/.rsprox-index-cache/bin/%s", getenv("HOME"), name);
    memset(r, 0, sizeof(*r));
    CHECK(PlatformConfig_ReadCommandLine(&r->config, locked ? 7 : 6, args), "%s opens", name);
    r->config.renderer = renderer;
    r->px = PlatformX_Open(&r->config);
    CHECK(r->px, "the client opens");
    r->host = *PlatformX_GetHost(r->px);
}

static inline void
open_client(
    struct Run* r,
    char const* name,
    struct Renderer const* renderer)
{
    open_client_as(r, name, renderer, false);
}

static struct PlatformX* g_run_px;

static void
pump_client(struct IoQueue* io)
{
    PlatformX_PumpIO(g_run_px, io);
}

static IoPump g_pumps = pump_client;

static void
end_client_output(void)
{
    PlatformX_StopRendererAndSound(g_run_px);
}

static OutputEnd g_ends_output = end_client_output;

static void
begin_client(struct Run* r)
{
    g_run_px = r->px;
    r->core = GameCore_New(&r->config.game, &r->host);
}

static void
close_client(struct Run* r)
{
    free_game(r->core);
    PlatformX_Close(r->px);
    PlatformConfig_Free(&r->config);
}

/* True: another renderer runs from this frame on. */
static bool
frame(struct Run* r)
{
    uint64_t const began = PlatformX_CollectInput(
        r->px,
        GameCore_CommandBus(r->core),
        GameCore_GetNetwork(r->core),
        GameCore_GetCycle(r->core));
    uint64_t const next = began + GameCore_FrameDurationUs(r->core);
    bool const anew = PlatformX_SwitchRenderer(r->px, r->choice);
    struct PlatformFeatures const* const now = PlatformX_TakeChangedFeatures(r->px);

    if( now )
        GameCore_SetFeatures(r->core, now);
    if( anew )
        GameCore_ResendToRenderer(r->core);
    run_step(r->core, began, next);
    PlatformX_PresentPicture(r->px, GameCore_GetPicture(r->core));
    end_frame(r->core, next);
    PlatformX_WaitUntil(r->px, next);
    return anew;
}

static inline void
to_tick(
    struct Run* r,
    int tick)
{
    while( GameCore_ServerTickCount(r->core) < tick && PlatformX_IsRunning(r->px) )
        (void)frame(r);
    CHECK(GameCore_ServerTickCount(r->core) == tick, "server tick %d", tick);
}

/* What is shown. */
static inline int*
photograph(
    struct Run const* r,
    struct Renderer const* renderer)
{
    int* const pixels = ToriMem_Calloc(ToriMem_Process(), WIDTH * HEIGHT, sizeof(*pixels));

    CHECK(
        PlatformX_ReadPicture(r->px, pixels, WIDTH, HEIGHT),
        "%s has a picture to read",
        renderer->name);
    return pixels;
}

/* In percent: how many pixels are another colour, by more than what rounds. */
static inline int
unlike(
    int const* a,
    int const* b)
{
    int count = 0;
    int lit = 0;

    for( int i = 0; i < WIDTH * HEIGHT; i++ )
    {
        bool other = false;

        for( int shift = 0; shift < 24; shift += 8 )
            other |= abs((a[i] >> shift & 255) - (b[i] >> shift & 255)) > 24;
        count += other;
        lit += (a[i] & 0xffffff) != 0;
    }
    CHECK(lit > WIDTH * HEIGHT / 2, "the picture has something on it: %d pixels", lit);
    printf("     %d of %d pixels are another colour\n", count, WIDTH * HEIGHT);
    return count * 100 / (WIDTH * HEIGHT);
}

#endif
