/*
 * A BOAT'S DECK: the small world a view of its own draws inside the root scene. Its map
 * comes with REBUILD_WORLDENTITY and is made, read and shown as the root's is, by a
 * world stream of its view's (app_world_stream.h). Here is what the game does of it, at
 * the packet and at the commit.
 *
 * THE PACKETS go on behind it. A zone packet for a deck that has no scene yet waits for
 * it by itself (zone_exec_or_hold, app_gameproto_exec.c), and actors may step aboard
 * before: the deck's World is an empty scene at its place from the packet on. A deck that
 * is built again keeps its old scene until the new one is there, as the root does.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"
#include "app/app_world_stream.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_paint.h"
#include "telemetry/telemetry.h"
#include "world/world.h"

/* An empty scene at the deck's place: before its first, and if it moves. */
static void
deck_empty_at(
    struct App* app,
    struct Worldview* view,
    int zone_x,
    int zone_z,
    int scene_size)
{
    App_WorldStreamLeave(app, view->id);
    App_WorldDrainEntityRemovedFor(app, view->world);
    World_ResetScene(view->world, zone_x, zone_z, scene_size);
    WorldPaint_Reset(view->builder->paint);
}

void
App_WorldDeckStart(
    struct App* app,
    int view_id,
    int base_x,
    int base_z,
    int const* squares_xz,
    int square_count,
    int32_t const* zones)
{
    struct Worldview* const view = WorldviewRegistry_Get(&app->worldviews, view_id);
    /* A World's scene is square: of a view that is not, the zones over are void. */
    int const scene_size =
        view->size_x_tiles > view->size_z_tiles ? view->size_x_tiles : view->size_z_tiles;
    /* World_ResetScene puts the base at (centre - size / 16) * 8. */
    int const zone_x = base_x / 8 + scene_size / 16;
    int const zone_z = base_z / 8 + scene_size / 16;
    struct WorldAsk ask = { .view = view_id };

    assert(view_id != WORLDVIEW_ROOT);
    assert(base_x % 8 == 0);
    assert(base_z % 8 == 0);
    if( ToriTelemetry_DebugEnv("TORIRS_WEV_DEBUG") )
        TORIRS_ERR(
            "wev: REBUILD view %d base %d,%d scene %d tiles, %d source square(s)\n",
            view_id,
            base_x,
            base_z,
            scene_size,
            square_count);
    view->base_x = base_x;
    view->base_z = base_z;
    if( view->world->_base_tile_x != base_x || view->world->_base_tile_z != base_z )
        deck_empty_at(app, view, zone_x, zone_z, scene_size);
    WorldAsk_Centre(&ask, zone_x, zone_z, scene_size, squares_xz, square_count, zones);
    App_WorldAskRules(app, &ask);
    /* Which level is built is the root's rule. */
    ask.lowmem.build_current_level = 0;
    WorldAsk_TakeVarps(&ask, &app->varps);
    /* One still under way is superseded. */
    app_world_stream_end(app, view_id, false);
    app_world_stream_begin(app, view_id);
    app_world_stream_want(app, &ask);
}

void
app_world_deck_commit(
    struct AppWorldStream* s,
    WorldStreamId region,
    WorldStreamId before)
{
    struct App* const app = s->app;
    struct World* const world = app_world_stream_builder(s)->world;

    App_WorldDrainEntityRemovedFor(app, world);
    app_world_region_commit(s, region, before);
    assert(world->load_complete);
    /* Its locs' LOC_ADD triggers, its ground stacks' models, its loc changes put back on
     * the scene made from the map, its textures. */
    App_WorldViewLoadFinish(app, s->view, 1);
    app_world_stream_end(app, s->view, true);
    if( ToriTelemetry_DebugEnv("TORIRS_WEV_DEBUG") )
        TORIRS_ERR(
            "wev: REBUILD view %d landed, world base %d,%d\n",
            s->view,
            world->_base_tile_x,
            world->_base_tile_z);
    RedrawRequest_Raise(&app->redraw_request);
}
