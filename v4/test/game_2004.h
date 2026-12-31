#ifndef V4_TEST_GAME_2004_H
#define V4_TEST_GAME_2004_H

/*
 * A game of 2004 for the tests, with a cache on this machine (test/cache_2004.h) and no server. It
 * needs CHECK of the test that includes it. Who wants pictures defines GAME_2004_RENDERER before.
 */
#include "game/core.h"
#include "game/game_core.h"
#include "platform/config.h"
#include "platform/platform_window.h"
#include "platform/platform_x.h"
#include "test/cache_2004.h"
#include "test/run_frame.h"

#ifndef GAME_2004_RENDERER
#define GAME_2004_RENDERER "null"
#endif

static struct PlatformX* g_px;
static struct PlatformConfig g_config;
static struct GameCore* g_core;

static inline void
pump_platform(struct IoQueue* io)
{
    PlatformX_PumpIO(g_px, io);
}

static inline void
start_game(void)
{
    char path[] = "/tmp/v4_old_game_XXXXXX";
    char dir[1100];
    char both[1200]; /* a manifest has the one line, or the other */
    char here[1024];
    char const* const lines[] = { both, dir, "user=", "pass=" };
    char* argv[] = { "old_game", "--manifest", path, "--renderer", GAME_2004_RENDERER };
    uint64_t const until = PlatformWindow_Ticks64() + 60000;
    int const file = mkstemp(path);

    CHECK(file >= 0);
    close(file);
    CHECK(getcwd(here, sizeof(here)));
    if( old_cache_dir()[0] == '/' )
        here[0] = '\0';
    snprintf(dir, sizeof(dir), "dir=%s/%s", here, old_cache_dir());
    snprintf(both, sizeof(both), "source=disk\n%s", dir);
    CHECK(write_old_manifest(path, lines, 4));
    g_pumps = pump_platform;
    CHECK(PlatformConfig_ReadCommandLine(&g_config, 5, argv));
    g_px = PlatformX_Open(&g_config);
    CHECK(g_px);
    g_core = GameCore_New(&g_config.game, PlatformX_GetHost(g_px));
    while( g_core->starting )
    {
        uint64_t const began = PlatformX_CollectInput(
            g_px,
            GameCore_CommandBus(g_core),
            GameCore_GetNetwork(g_core),
            GameCore_GetCycle(g_core));

        run_frame(g_core, began, began + 20000);
        CHECK(PlatformWindow_Ticks64() < until);
    }
    unlink(path);
}

static inline void
end_game(void)
{
    free_game(g_core);
    PlatformX_Close(g_px);
    PlatformConfig_Free(&g_config);
}

#endif
