/*
 * Editing the world at runtime: the game's seams, the npc and ground-item
 * spawn queues (spotanims and projectiles are app/app_tasks_effects.c; loc
 * changes and merges are app/app_tasks_locs.c); and the map editor's, a change
 * of the records the world is made from.
 *
 * One translation unit of the App layer. Everything here may read and write
 * `struct App`; what crosses to another unit of the layer is declared in
 * app/app_internal.h, and nothing outside the layer may include either.
 */

#include "app/app_internal.h"
#include "app/app_world_stream.h"
#include "engine/world_builder/world_patch.h"

void
app_world_spawn_npc(
    struct App* app,
    int tile_x,
    int tile_z,
    int level,
    char const* args)
{
    struct SpawnContinuation* task = app_spawn_continuation_new(app, APP_SPAWN_NPC, tile_x, tile_z, level);
    task->npc_id =
        ToriRS_EnvNamedArgOrEnv(args, "id", "TORIRS_SPAWN_NPC", 3106 /* OSRS-era "Man" */);
    app_spawn_continuation(app, task);
}

/* Hotkey 7: ground item on the hovered tile — the same App_WorldObjStackAdd
 * the zone OBJ_ADD packet drives, so the right-click rows it produces are the
 * live path. TORIRS_SPAWN_OBJ overrides the id. */
void
app_world_spawn_obj(
    struct App* app,
    int tile_x,
    int tile_z,
    int level,
    char const* args)
{
    struct SpawnContinuation* task = app_spawn_continuation_new(app, APP_SPAWN_OBJ, tile_x, tile_z, level);
    task->obj_id = ToriRS_EnvNamedArgOrEnv(
        args, "id", "TORIRS_SPAWN_OBJ", 1265 /* bronze pickaxe: named, with ground ops */);
    app_spawn_continuation(app, task);
}

/* Loc changes and merges are continuations: app/app_tasks_locs.c. */

/* ---- the map editor's ------------------------------------------------------- */

int
app_world_has_square(
    struct App const* app,
    int map_x,
    int map_z)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);
    struct WorldAsk const* ask;

    if( !s || s->region == WORLD_STREAM_NONE )
        return 0;
    ask = &app_world_region_named(s, s->region)->ask;
    for( int i = 0; i < ask->square_count; i++ )
        if( ask->squares[i * 2] == map_x && ask->squares[i * 2 + 1] == map_z )
            return 1;
    return 0;
}

/*
 * The records the world was made from are other in places, and the
 * world is to show it: the zones they touch are made again (world_patch.h), here and
 * now, so that an edit is in the picture of its frame as far as this thread makes it.
 */
void
app_world_edits_show(
    struct App* app,
    struct WorldEdits* edits)
{
    struct AppWorldStream* const s = app_world_stream_of(app, WORLDVIEW_ROOT);

    assert(edits);
    if( edits->count == 0 || !s || !app_world_stream_edit(s, edits) )
        return;
    edits->count = 0;
    /* What it stands on, it goes on with in the frames to come. */
    (void)App_WorldStreamFinish(app, WORLDVIEW_ROOT);
}

void
app_world_edit_commit(
    struct AppWorldStream* s,
    WorldStreamId region,
    WorldStreamId before)
{
    struct WorldBuilder* const builder = app_world_stream_builder(s);

    App_WorldDrainEntityRemovedFor(s->app, builder->world);
    app_world_region_commit_patch(s, region, before);
    /* The painter's movers of this cycle went with the old static set. */
    WorldPaint_RegisterDynamics(builder->paint);
}
