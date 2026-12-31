/* The renderer that runs (platform/renderer_run.c), in the real client with a hidden window: one
 * that does not start, one that is changed for another while the client runs, and one that loses
 * its GPU in the middle of a map. What is drawn after it is as before it. And after many maps the
 * GPU holds the zones of the last one alone. */
#include "client_run.h"
#include "core/trspk_bake.h"
#include "game/core.h"
#include "game/game_core.h"
#include "game/game_host.h"
#include "game/picture.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/config.h"
#include "platform/platform_x.h"
#include "platform/renderer_run.h"
#include "render/torirs_renderer_kind.h"

#define RECORDING "idx4683.bin"

/* ---- OpenGL 3, but for what is made to go wrong ---- */

static bool g_starts;
static bool g_lost;
static int g_started;

static void*
fragile_start(
    struct PlatformWindow* window,
    int width,
    int height)
{
    g_lost = false;
    if( !g_starts )
        return NULL;
    g_started++;
    return Renderer_GL3.start(window, width, height);
}

static bool
fragile_lost(void* self)
{
    return g_lost;
}

static struct Renderer g_fragile;

static void
open_run(struct Run* r)
{
    g_fragile = Renderer_GL3;
    g_fragile.start = fragile_start;
    g_fragile.lost = fragile_lost;
    open_client(r, RECORDING, &g_fragile);
    begin_client(r);
}

/* The same moment of the recording, drawn by a client in which nothing went wrong. */
static int*
undisturbed(int tick)
{
    struct Run r;
    int* pixels;

    open_run(&r);
    to_tick(&r, tick);
    pixels = photograph(&r, &g_fragile);
    close_client(&r);
    return pixels;
}

/* ---- the tests ---- */

static void
does_not_start(void)
{
    struct Run r;

    g_starts = false;
    open_run(&r);
    CHECK(
        PlatformX_GetHost(r.px)->features.renderer.kind == TORIRS_RENDERER_KIND_SOFTWARE,
        "one that does not start: the software one runs");
    CHECK(
        PlatformX_GetHost(r.px)->features.renderer.usual == TORIRS_RENDERER_KIND_SOFTWARE,
        "and is the usual one from then on");
    to_tick(&r, 40);
    ToriMem_Free(ToriMem_Process(), photograph(&r, &Renderer_Soft));
    close_client(&r);
    g_starts = true;
}

static void
is_changed(int const* wanted)
{
    struct Run r;
    int* got;

    open_run(&r);
    to_tick(&r, 40);
    CHECK(r.core->features.renderer.tests_depth, "OpenGL lists what is seen in no order");
    r.choice = TORIRS_RENDERER_KIND_SOFTWARE + 1;
    CHECK(frame(&r), "the software one is chosen, and runs from the next frame on");
    CHECK(!r.core->features.renderer.tests_depth, "the painter has been told");
    CHECK(!frame(&r), "once");
    to_tick(&r, 50);
    ToriMem_Free(ToriMem_Process(), photograph(&r, &Renderer_Soft));

    r.choice = TORIRS_RENDERER_KIND_D3D9 + 1;
    CHECK(!frame(&r), "one that this client has not is not started");
    CHECK(
        r.core->features.renderer.refused == r.choice && !frame(&r), "the settings are told, once");

    g_starts = false;
    r.choice = 0;
    CHECK(frame(&r), "OpenGL is chosen again, and does not start");
    CHECK(
        r.core->features.renderer.kind == TORIRS_RENDERER_KIND_SOFTWARE, "the one before goes on");
    CHECK(!frame(&r), "and it is not tried in every frame");
    g_starts = true;
    r.choice = TORIRS_RENDERER_KIND_OPENGL3_DEPTH + 1;
    CHECK(frame(&r) && r.core->features.renderer.tests_depth, "chosen by its name it starts");
    to_tick(&r, 80);
    got = photograph(&r, &g_fragile);
    CHECK(unlike(wanted, got) < 1, "what it draws is as if it had always run");
    close_client(&r);
    ToriMem_Free(ToriMem_Process(), got);
}

static void
loses_its_gpu(int const* wanted)
{
    int const before = g_started;
    struct Run r;
    int* got;

    open_run(&r);
    to_tick(&r, 60);
    g_lost = true;
    CHECK(frame(&r), "the GPU is lost in the middle of the map: another start");
    CHECK(g_started == before + 2, "of the same one");
    to_tick(&r, 80);
    got = photograph(&r, &g_fragile);
    CHECK(unlike(wanted, got) < 1, "what it draws is as if nothing had been");
    g_starts = false;
    g_lost = true;
    CHECK(frame(&r), "it is lost once more, and does not come back");
    CHECK(
        r.core->features.renderer.kind == TORIRS_RENDERER_KIND_SOFTWARE,
        "the software one goes on");
    to_tick(&r, 90);
    ToriMem_Free(ToriMem_Process(), photograph(&r, &Renderer_Soft));
    close_client(&r);
    ToriMem_Free(ToriMem_Process(), got);
    g_starts = true;
}

/* A walk through seven maps. A zone that was drawn goes after its last picture. If it stays, v3's
 * table is full after some sixty maps, and v3 ends the program. */
static void
gives_zones_back(void)
{
    struct TRSPK_Bake const* bake;
    struct Run r;
    int zones = 0;
    int shown = 0;

    open_run(&r);
    to_tick(&r, 150);
    bake = trspk_bake_host_active();
    for( uint32_t i = 0; i < bake->zones->high; i++ )
    {
        zones += bake->zones->zones[i].state != TRSPK_ZONE_FREE;
        shown += bake->zones->zones[i].presented;
    }
    CHECK(
        shown > 0 && zones == shown,
        "after the walk the GPU has %d zones, of which the map has %d",
        zones,
        shown);
    CHECK(
        !trspk_zone_over_budget(bake),
        "and %.0f MB for them, as v3 allows",
        (double)trspk_bake_pool_bytes(bake) / 1048576.0);
    close_client(&r);
}

int
main(void)
{
    int* wanted;

    begin_client_test();
    does_not_start();
    wanted = undisturbed(80);
    is_changed(wanted);
    loses_its_gpu(wanted);
    gives_zones_back();
    ToriMem_Free(ToriMem_Process(), wanted);
    end_client_test();
    return 0;
}
