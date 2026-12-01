/*
 * The scene frame of a world view (game/rs_scene_frame.h, App_SceneFrame in
 * app.h): the two bases every wire coordinate is converted between.
 *
 * One translation unit of the App layer (app/app_internal.h).
 */

#include "app/app_internal.h"

/*
 * Whether the root's placements are translated onto the drawn scene: while a
 * background rebuild is pending -- its window, the only time the logical
 * and drawn bases differ with packets being executed -- and only when
 * translation is on (TORIRS_WORLD_JOB_TRANSLATE, app_rebuild_rig.c).
 */
static int
app_scene_frame_translates(struct App const* app)
{
    return app_rebuild_rig_translate() && App_WorldJobPending(app);
}

void
App_SceneFrame(
    struct App const* app,
    int view,
    struct RS_SceneFrame* out)
{
    assert(app);
    assert(out);
    if( view == WORLDVIEW_ROOT )
    {
        /* The logical base moves at the REBUILD packet
         * (App_WorldRebuildBegin); the drawn one when its scene is swapped
         * in or built in place. */
        RS_SceneFrame_Set(
            out,
            RS_RebuildRegion_SceneBaseX(&app->rebuild_region),
            RS_RebuildRegion_SceneBaseZ(&app->rebuild_region),
            app->world ? app->world->_base_tile_x : 0,
            app->world ? app->world->_base_tile_z : 0,
            app_scene_frame_translates(app));
        return;
    }
    {
        struct World const* world = WorldviewRegistry_Get((struct WorldviewRegistry*)&app->worldviews, view)->world;

        assert(world);
        RS_SceneFrame_Set(out, world->_base_tile_x, world->_base_tile_z, world->_base_tile_x, world->_base_tile_z, 0);
    }
}
