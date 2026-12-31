/*
 * THE ZONE PACKETS HELD FOR A WINDOW THAT IS COMING: what the scene in use has no
 * place for (zone_exec_or_hold, app_gameproto_exec.c), by the absolute tile of its
 * zone, in the order it came. They run once that window is in use, a few at a time
 * as the world stream says (app_world_stream.c), and what comes meanwhile for a
 * zone with one still held is held behind it.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_gameproto_exec.h"
#include "app/app_internal.h"
#include "game/rs_server_state.h"
#include "mem/torirs_mem.h"

struct AppWorldHeldPacket
{
    struct PktZoneSubPacket packet;
    int base_x;
    int base_z;
    int level;
    /* The root World's cycle when it came: an effect it carries is aged by what it
     * waited. */
    int cycle;
};

static int
held_count(struct AppRebuildWindow const* window)
{
    return window->held_end - window->held_next;
}

static void
held_empty(struct App* app)
{
    app->rebuild_window.held_next = 0;
    app->rebuild_window.held_end = 0;
    app_world_stream_held(app, 0);
}

void
App_WorldHeldAdd(
    struct App* app,
    struct PktZoneSubPacket const* packet,
    int base_x,
    int base_z,
    int level)
{
    struct AppRebuildWindow* const window = &app->rebuild_window;

    assert(app);
    assert(packet);
    if( window->held_end == window->held_capacity )
    {
        window->held_capacity = window->held_capacity ? window->held_capacity * 2 : 64;
        window->held = ToriMem_Realloc(
            ToriMem_Process(), window->held, (size_t)window->held_capacity * sizeof(*window->held));
        assert(window->held);
    }
    window->held[window->held_end++] = (struct AppWorldHeldPacket){
        .packet = *packet,
        .base_x = base_x,
        .base_z = base_z,
        .level = level,
        .cycle = app->world ? app->world->cycle : 0,
    };
    app_world_stream_held(app, held_count(window));
}

int
App_WorldHeldCount(struct App const* app)
{
    assert(app);
    return held_count(&app->rebuild_window);
}

bool
App_WorldHeldAt(
    struct App const* app,
    int base_x,
    int base_z,
    int level)
{
    struct AppRebuildWindow const* const window = &app->rebuild_window;

    assert(app);
    for( int i = window->held_next; i < window->held_end; i++ )
        if( window->held[i].base_x == base_x && window->held[i].base_z == base_z &&
            window->held[i].level == level )
            return true;
    return false;
}

void
App_WorldHeldRun(
    struct App* app,
    int count)
{
    struct AppRebuildWindow* const window = &app->rebuild_window;
    struct RS_ServerState state;

    assert(app);
    assert(count > 0);
    assert(count <= held_count(window));
    App_ServerStateBind(app, &state);
    for( ; count > 0; count-- )
    {
        /* Out of the list first: it is not behind itself. */
        struct AppWorldHeldPacket const held = window->held[window->held_next++];

        App_GameProto_ApplyHeldZoneOp(
            app,
            &state,
            &held.packet,
            held.base_x,
            held.base_z,
            held.level,
            WORLDVIEW_ROOT,
            app->world ? app->world->cycle - held.cycle : 0);
    }
    if( held_count(window) == 0 )
        held_empty(app);
    RedrawRequest_Raise(&app->redraw_request);
}

void
App_WorldHeldDrop(struct App* app)
{
    assert(app);
    ToriMem_Free(ToriMem_Process(), app->rebuild_window.held);
    app->rebuild_window.held = NULL;
    app->rebuild_window.held_capacity = 0;
    held_empty(app);
}
