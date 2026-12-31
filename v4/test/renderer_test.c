/* The renderer that runs (platform/renderer_run.c), in the real client with a hidden window: one
 * that does not start, one that is changed for another while the client runs, and one that loses
 * its GPU in the middle of a map. What is drawn after it is as before it. After many maps the GPU
 * holds no more than v3 allows (held_test.c). The vertices that Scene has made are v3's. The
 * software one has none made for it, and nothing uploaded. And if nobody reads what Scene writes,
 * little waits for him. */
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
#include "platform/renderer_gpu.h"
#include "platform/renderer_run.h"
#include "render/torirs_renderer_kind.h"
#include "scene/scene.h"
#include "telemetry/telemetry.h"

#include <SDL.h>

#define RECORDING "idx4683.bin"

/* ---- OpenGL 3, but for what is made to go wrong ---- */

static struct RendererGpu* g_gpu; /* of the last one that has started */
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
    return g_gpu = Renderer_GL3.start(window, width, height);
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
    g_fragile.is_lost = fragile_lost;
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
        PlatformX_GetHost(r.px)->features.renderer.default_kind == TORIRS_RENDERER_KIND_SOFTWARE,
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
    CHECK(r.core->features.renderer.has_depth_test, "OpenGL lists what is seen in no order");
    r.choice = TORIRS_RENDERER_KIND_SOFTWARE + 1;
    CHECK(frame(&r), "the software one is chosen, and runs from the next frame on");
    CHECK(!r.core->features.renderer.has_depth_test, "the painter has been told");
    CHECK(!frame(&r), "once");
    to_tick(&r, 50);
    ToriMem_Free(ToriMem_Process(), photograph(&r, &Renderer_Soft));

    r.choice = TORIRS_RENDERER_KIND_D3D9 + 1;
    CHECK(!frame(&r), "one that this client has not is not started");
    CHECK(
        r.core->features.renderer.rejected_choice == r.choice && !frame(&r),
        "the settings are told, once");

    g_starts = false;
    r.choice = 0;
    CHECK(frame(&r), "OpenGL is chosen again, and does not start");
    CHECK(
        r.core->features.renderer.kind == TORIRS_RENDERER_KIND_SOFTWARE, "the one before goes on");
    CHECK(!frame(&r), "and it is not tried in every frame");
    g_starts = true;
    r.choice = TORIRS_RENDERER_KIND_OPENGL3_DEPTH + 1;
    CHECK(frame(&r) && r.core->features.renderer.has_depth_test, "chosen by its name it starts");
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

/* A walk through seven maps. A zone that has left the map is held or goes. If it stayed bound,
 * v3's table would be full after some sixty maps, and v3 would end the program. */
static void
gives_zones_back(void)
{
    struct TRSPK_Bake const* bake;
    struct Run r;
    int bound = 0;
    int shown = 0;

    open_run(&r);
    to_tick(&r, 150);
    bake = trspk_bake_host_active();
    for( uint32_t i = 0; i < bake->zones->high; i++ )
    {
        bound += bake->zones->zones[i].state != TRSPK_ZONE_FREE && bake->zones->zones[i].bound;
        shown += bake->zones->zones[i].presented;
    }
    CHECK(
        shown > 0 && bound == shown,
        "after the walk %d zones may not go from the GPU, and the map has %d",
        bound,
        shown);
    CHECK(
        !trspk_zone_over_budget(bake),
        "and %.0f MB for them, as v3 allows",
        (double)trspk_bake_pool_bytes(bake) / 1048576.0);
    close_client(&r);
}

/* TORIRS_BAKE_TRACE: as each thing of a zone goes up, v3 makes its vertices once more. */
static void
has_the_vertices_of_v3(void)
{
    uint32_t records = 0;
    uint32_t different = 0;
    struct Run r;

    setenv("TORIRS_BAKE_TRACE", "1", 1);
    ToriTelemetry_Init();
    open_run(&r);
    to_tick(&r, 100);
    CHECK(RendererGpu_GetVertexCheck(g_gpu, &records, &different), "the check is on");
    CHECK(
        records > 50000 && different == 0,
        "%u things of zones went up, %u of them with other vertices than v3's",
        records,
        different);
    close_client(&r);
    unsetenv("TORIRS_BAKE_TRACE");
    ToriTelemetry_Init();
}

static void
software_wants_nothing(void)
{
    struct SceneCounts counts;
    struct Run r;

    open_client(&r, RECORDING, &Renderer_Soft);
    begin_client(&r);
    to_tick(&r, 60);
    counts = Scene_GetCounts(r.core->scene);
    CHECK(
        counts.vertex_steps == 0 && counts.uploads == 0,
        "the software one: %u bakes, %u uploads",
        counts.vertex_steps,
        counts.uploads);
    close_client(&r);
}

/* As when the app is behind another one, and the game goes on: a minute and a half with several
 * maps. */
static void
is_not_read(void)
{
    struct SceneCommands* const unread = SceneCommands_New();
    int most_unread = 0;
    int most_waiting = 0;
    struct Run r;

    open_client(&r, RECORDING, &Renderer_Soft);
    r.host.renderer_commands = unread;
    begin_client(&r);
    while( GameCore_ServerTickCount(r.core) < 150 && PlatformX_IsRunning(r.px) )
    {
        int waiting;
        int written;

        (void)frame(&r);
        written = CommandBuffer_CountUnread(&unread->buffer);
        waiting = r.core->scene ? Scene_GetCounts(r.core->scene).deferred_frees : 0;
        most_unread = written > most_unread ? written : most_unread;
        most_waiting = waiting > most_waiting ? waiting : most_waiting;
    }
    CHECK(
        most_unread <= SCENE_MAX_UNREAD && most_waiting < 20000,
        "nobody reads for %d ticks: at most %d commands, and %d things that wait to be freed",
        GameCore_ServerTickCount(r.core),
        most_unread,
        most_waiting);
    CHECK(
        CommandBuffer_CountUnread(&unread->buffer) == 1 &&
            Scene_GetCounts(r.core->scene).deferred_frees == 0,
        "and at the end one, and none");
    close_client(&r);
    SceneCommands_Free(unread);
}

/* The player's switch: whatever was named or is chosen, no OpenGL. What he chose he has again
 * without it. */
static void
low_memory_is_software(void)
{
    int const choice = TORIRS_RENDERER_KIND_OPENGL3_DEPTH + 1;
    struct RendererFeatures const* is;
    struct Run r;

    setenv("TORIRS_LOW_MEMORY", "1", 1);
    open_client(&r, RECORDING, &Renderer_GL3);
    begin_client(&r);
    is = &r.core->features.renderer;
    (void)frame(&r);
    CHECK(is->kind == TORIRS_RENDERER_KIND_SOFTWARE, "low memory: gl3 is named, soft draws");
    CHECK(
        is->available == TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_SOFTWARE),
        "and is all that there is to choose");
    CHECK(!SDL_GL_GetCurrentContext(), "there is no context");
    r.choice = choice;
    for( int i = 0; i < 100; i++ )
        (void)frame(&r);
    CHECK(
        is->kind == TORIRS_RENDERER_KIND_SOFTWARE && is->rejected_choice == choice,
        "gl3 is chosen: it stays soft, and says so");
    close_client(&r);
    unsetenv("TORIRS_LOW_MEMORY");

    open_client(&r, RECORDING, &Renderer_GL3);
    begin_client(&r);
    is = &r.core->features.renderer;
    (void)frame(&r);
    CHECK(is->kind == TORIRS_RENDERER_KIND_OPENGL3_DEPTH, "without it gl3 draws");
    close_client(&r);
}

int
main(void)
{
    int* wanted;

    begin_client_test();
    low_memory_is_software();
    does_not_start();
    wanted = undisturbed(80);
    is_changed(wanted);
    loses_its_gpu(wanted);
    gives_zones_back();
    has_the_vertices_of_v3();
    software_wants_nothing();
    is_not_read();
    ToriMem_Free(ToriMem_Process(), wanted);
    end_client_test();
    return 0;
}
