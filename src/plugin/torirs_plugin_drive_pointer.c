/*
 * quest-driver: projection, the pickset, the real minimenu click, movement and the camera.
 *
 * Owner: verbs-pointer (docs/archive/2026-09/ARCHITECT.md). Nobody else defines a function in this
 * file, and this file defines no function declared under another owner's
 * block in src/plugin/torirs_plugin_drive.h.
 *
 * click_minimenu is the PRIMARY action and this file is its machinery:
 * project, move, let a frame RENDER, confirm the pickset holds the target
 * (the pickset is stamped at the render-time hover point, so asking before
 * the move is meaningless), right-press, find the row by ACTION ID and pick
 * identity -- never by row text -- then left-press so the client's own
 * dispatcher runs. Budget one extra frame everywhere: a CmdBus push from a
 * plugin lands one loop iteration later than the TORIRS_SIM_* precedent.
 * DrivePointer_WorldOp is the LOGGED bypass, never the default.
 *
 * PENDING CROSS-GROUP SEAMS (reported, not owned here):
 *
 *   - app_plugin_world_op / app_plugin_world_walk_to / app_plugin_world_walk_near
 *     are defined in src/plugin/torirs_plugin_bridge.u.c (verbs-pointer's own
 *     slice of that shared file -- ARCHITECT.md S1/S5), which is textually
 *     part of app.c and can therefore reach app_try_move/app_try_move_npc/
 *     app_try_move_loc and app_minimenu_run_option. This TU is a separate
 *     translation unit outside the app/ layer (app/app_internal.h is
 *     layer-private, app.h is closed per ARCHITECT S5), so the three are
 *     forward-declared below rather than pulled in through a header. Report:
 *     promote them into app.h, or a small public app_plugin_world.h, once
 *     app.h reopens.
 *   - PluginDriveCore_CmdBus() is core-scheduler's seam (torirs_plugin_drive.c,
 *     closed to this file) -- QD-01 flagged this as undefined/unlinked, but
 *     core-scheduler has since landed both PluginDriveCore_SetCmdBus and
 *     PluginDriveCore_CmdBus (torirs_plugin_drive.c) and content_test.c wires
 *     the live bus through it (src/game/content_test.c:443,
 *     PluginDriveCore_SetCmdBus(bus), the same way it already hands
 *     PluginDriveCore_SetEmbed the embedded server) -- resolved, no longer a
 *     pending seam.
 *   - App_SetCameraPose and App_LocalPlayerIdle (plan S4) are declared in
 *     app.h (src/app/app_plugin_api.c), but DrivePointer_Camera and
 *     DrivePointer_PlayerIdle still do the same validation+write directly
 *     against struct App's own public fields (mirroring
 *     src/game/content_test.c and App_LocalPlayerTiles' idleness reading).
 *     The duplication has not been removed yet.
 */

#include "plugin/torirs_drive_pick.h"
#include "plugin/torirs_plugin_drive.h"

#if defined(TORIRS_EMBED_SERVER) && TORIRS_EMBED_SERVER

#include "app.h"
#include "plugin/torirs_plugin_lua.h"
#include "mem/torirs_mem.h"

#include "cmd/cmdbus.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_paint.h"
#include "game/rs_entity_sync.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_minimenu_world.h"
#include "input/torirs_input.h"
#include "painters/painters.h"
#include "render/torirs_world_projection.h"
#include "revconfig/revconfig.h"
#include "ui/uitree_component_options.h"
#include "ui/uitree_input.h"
#include "ui/uitree_minimenu.h"
#include "world/entity_pool.h"
#include "world/world.h"

#include "lauxlib.h"
#include "lua.h"
#include "engine/world_builder/scenery_element.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* See the file banner: defined in torirs_plugin_bridge.u.c (this group's
 * slice of it), which is #included into app.c and can therefore reach
 * app_try_move and app_minimenu_run_option. Not declared in any header this
 * file may include (app.h is closed; app_internal.h is app-layer-private). */
extern int app_plugin_world_op(struct App* app, enum DrivePickKind kind, int element_id, int option);
extern int app_plugin_loc_op_at(struct App* app, int loc_id, int abs_x, int abs_z, int option);
extern int app_plugin_world_walk_to(struct App* app, int abs_x, int abs_z);
extern int app_plugin_world_walk_near(struct App* app, enum DrivePickKind kind, int element_id);
extern int app_plugin_inv_op(
    struct App* app,
    int component_id,
    int slot,
    int obj_id,
    int count,
    int option,
    int subop,
    char const** out_reason);

/* app_minimenu.c's "clicked off" convergence point (its own banner: every
 * site that ends a selection funnels through here, so a mode added later
 * cannot be forgotten at one of them).  Non-static there, but app_minimenu.c
 * is #included into app.c and app_internal.h is layer-private, so it is
 * declared here for the same reason the four above are.  Used by
 * drive_pointer_inv_use_on to make sure a FAILED item-on-item leaves no armed
 * selection behind for the next verb's click to spend. */
extern int app_selection_clear(struct App* app);

/* The armed use/target selection, exactly as the real menu builder snapshots
 * it (app_minimenu.c; layer-private header, so declared here as the ones
 * above are).  drive_pointer_world_use builds its one row from it. */
extern struct RS_MinimenuSelection app_minimenu_selection(struct App const* app);

/* The three app_minimenu.c / app_if_events.c entry points the spell arming
 * below needs (drive_pointer_spell_arm).  Non-static there, declared in the
 * layer-private app_internal.h, so declared here for the same reason
 * app_selection_clear is: app_minimenu_pick_refusal is the "would the
 * dispatcher drop this pick?" question asked out loud, app_minimenu_run_option
 * is the ONE dispatcher a real menu click reaches, and
 * app_component_target_mask is the effective target mask the real menu
 * builder gates the "Cast <spell>" row on. */
extern char const* app_minimenu_pick_refusal(
    struct App const* app,
    struct UIMinimenuPick const* pick);
extern int app_minimenu_run_option(struct App* app, int option_index, int click_x, int click_y);
extern int app_component_target_mask(struct App const* app, int com_id);

/* app_world_click.c's "is the pointer over the world?" -- the ONE gate that
 * decides whether the next rendered frame arms the world pick at the pointer
 * (app_frame.c: world_mouse_in_viewport -> app_render.c's SetPick). Non-static
 * there and declared in the layer-private app_internal.h, so declared here
 * for the same reason the ones above are. Read by drive_pointer_world_gate. */
extern int app_world_mouse_gate(struct App* app, int mouse_x, int mouse_y);

/* app_camera.c's "which ROOT plane is the local player on" (aboard: the hull's
 * parent level) -- the exact value app_world_pick_finish hands the pick
 * classifier as `player_level`, which throws away every scenery hit whose
 * paint level differs and every ground-stack hit on another level
 * (torirs_pick.c). Declared here for the reason the others are; read by the
 * loc and obj projectors below. */
extern int app_cinema_level(struct App* app);

/* See the file banner: core-scheduler's seam, not landed yet. */
extern struct ToriRS_CmdBus* PluginDriveCore_CmdBus(void);

/* ------------------------------------------------------------ local player */

/* Mirrors src/app/app_world_query.c's app_local_player -- app-layer-private,
 * so re-derived here from the same two public leaf calls (RS_EntitySync_Find
 * Player + World_EntityPoolGet) rather than reached through app_internal.h. */
static struct WorldEntity_Player*
drive_pointer_local_player(struct App* app)
{
    int world_idx;

    if( !app->world )
        return NULL;
    if( !RS_EntitySync_FindPlayer(
            &app->esync, app->esync.local_pid >= 0 ? app->esync.local_pid : 2047, &world_idx, NULL) )
        return NULL;
    return World_EntityPoolGet(&app->world->entities.player, world_idx);
}

/* Defined below, beside the element-id resolver that is its other caller:
 * the loc projector ranks candidates by distance to the local player rather
 * than to the viewport centre, and needs the player's scene tile to do it. */
static int
drive_pointer_player_tile(struct App* app, int* out_x, int* out_z);

/* -------------------------------------------------------------- projection */

/* Mirrors app_world_project_at (app-layer-private): pure math over public
 * struct App fields plus the public ToriRS_WorldProjectPoint helper. Root
 * projection only -- see the file banner / U2: a loc or ground stack carries
 * no view_placement at all, and a player aboard a world-entity view is
 * refused (drive_pointer_project_ground below) rather than guessed through. */
static int
drive_pointer_project_point(
    struct App* app, int fine_x, int fine_z, int world_y, int* out_x, int* out_y)
{
    struct WorldPictureCamera eye;

    if( !app->world || !app->world_views.emit_valid )
        return 0;
    if( fine_x < 128 || fine_z < 128 )
        return 0;
    App_WorldPictureCamera(app, &eye);
    return ToriRS_WorldProjectPoint(
        &eye.camera,
        &eye.pos,
        app->world_views.emit_desc.x,
        app->world_views.emit_desc.y,
        app->world_views.emit_desc.w,
        app->world_views.emit_desc.h,
        50,
        fine_x,
        world_y,
        fine_z,
        out_x,
        out_y);
}

static int
drive_pointer_project_ground(
    struct App* app,
    int fine_x,
    int fine_z,
    int level,
    int height_above_ground,
    int* out_x,
    int* out_y)
{
    int ground_y;

    if( !app->world )
        return 0;
    ground_y = World_HeightAt(app->world, fine_x, fine_z, level);
    return drive_pointer_project_point(app, fine_x, fine_z, ground_y - height_above_ground, out_x, out_y);
}

/* Same MARGIN/centre-distance rule as App_NpcScreenPosition
 * (src/app/app_plugin_api.c:131-198): a body on the viewport's edge is half
 * under the frame, and the frame takes the click. */
static int
drive_pointer_in_viewport(struct App* app, int x, int y)
{
    enum
    {
        MARGIN = 12
    };
    struct UITreeEmitDesc const* viewport = &app->world_views.emit_desc;
    return x >= viewport->x + MARGIN && x < viewport->x + viewport->w - MARGIN &&
           y >= viewport->y + MARGIN && y < viewport->y + viewport->h - MARGIN;
}

static enum DriveResult
drive_pointer_screen_position_npc(struct App* app, int id, int* out_x, int* out_y, int* out_element_id)
{
    struct World_EntityPool* pool = &app->world->entities.npc;
    int x, y, npc_type;
    int slot;
    int found_any = 0;
    int i;
    struct WorldEntity_NPC* npc;

    /* App_NpcScreenPosition (verbs-ui, app_plugin_api.c) answers -1 for both
     * "no such npc anywhere in the pool" and "found but off-screen" (QD-17):
     * a pre-check over the same pool, using only public leaf calls, is what
     * lets not_found and not_visible stay separable without editing that
     * file. */
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* candidate = World_EntityPoolGet(pool, i);
        if( candidate && candidate->server_slot >= 0 && (id < 0 || candidate->npc_id == id) )
        {
            found_any = 1;
            break;
        }
    }
    slot = App_NpcScreenPosition(app, id, &x, &y, &npc_type);
    if( slot < 0 )
        return found_any ? DRIVE_NOT_VISIBLE : DRIVE_NOT_FOUND;
    npc = World_NpcGetByServerSlot(app->world, slot);
    if( !npc )
        return DRIVE_NOT_VISIBLE;
    *out_x = x;
    *out_y = y;
    *out_element_id = npc->element_id;
    return DRIVE_OK;
}

static enum DriveResult
drive_pointer_screen_position_loc(struct App* app, int id, int* out_x, int* out_y, int* out_element_id)
{
    struct World_EntityPool* pool;
    int best_element = -1;
    long best_distance = 0;
    int same_level_exists = 0;
    int player_level;
    int centre_x;
    int centre_z;
    int found_any = 0;
    int i;

    if( !app->world || !app->world_views.emit_valid )
        return DRIVE_NOT_VISIBLE;
    pool = &app->world->entities.scenery;
    /*
     * Ranked by distance to the LOCAL PLAYER in scene tiles, not by distance
     * to the viewport centre the way App_NpcScreenPosition ranks npcs.
     *
     * The centre rule is right for an npc, which is a body in the open; it is
     * wrong for scenery, because a loc TYPE is usually planted dozens of
     * times across the scene and the copy nearest the middle of the frame is
     * routinely a distant one standing behind a nearer, larger loc. Lumbridge
     * is the case that named this: the "tree" nearest the viewport centre was
     * 23 tiles north, its projected point landed inside the castle fountain's
     * model, and the right-click menu there offered "Examine Fountain" and
     * nothing else -- a real `covered`, on a tree the player could have
     * touched. The copy a quest test means is the one it is standing next to.
     */
    centre_x = 0;
    centre_z = 0;
    if( !drive_pointer_player_tile(app, &centre_x, &centre_z) )
    {
        centre_x = app->world_views.emit_desc.x + app->world_views.emit_desc.w / 2;
        centre_z = app->world_views.emit_desc.y + app->world_views.emit_desc.h / 2;
    }
    else
    {
        centre_x *= 128;
        centre_z *= 128;
    }
    /*
     * SEAM driver-world-pick-hunt-in-enclosed-temple-rooms (seam11): ONLY A
     * COPY ON THE PLAYER'S OWN PLANE CAN EVER BE PICKED. The pick classifier
     * keeps a scenery hit only when its paint level (World_LocPaintLevel)
     * equals the local player's root plane (torirs_pick.c, `reach_level !=
     * player_level` -> dropped), so a copy one floor up or down is drawn, can
     * project dead centre, and answers `covered` from every pose and every
     * pixel a hunt tries. The ranking below is by x/z distance alone, and in a
     * building that stacks one symbol's copies floor on floor it chose one of
     * those: Mourning's End II's `mourning_temple_circle_stairs_top` has copies
     * at 1887,4638,1 and 1890,4641,2 (m29_72.jl2), and from 1888,4642,1 the
     * level-2 copy was "nearest" -- five poses, a 99-probe hunt and six
     * approach tiles spent on a staircase no press could reach
     * (build/quest_gate/s11_exp, circle.near).
     *
     * So when ANY copy stands on the player's plane, only those copies are
     * candidates, and one that is off-screen answers not_visible (the pose
     * loop turns toward it) rather than handing back a copy on another floor.
     * When no copy is on this plane the old ranking stands unchanged: nothing
     * that pressed before can press differently.
     */
    player_level = app_cinema_level(app);
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery* loc = World_EntityPoolGet(pool, i);
        if( !loc || (id >= 0 && loc->loc_id != id) )
            continue;
        if( World_LocPaintLevel(
                app->world, loc->grid_position.x, loc->grid_position.z, loc->grid_position.level) ==
            player_level )
        {
            same_level_exists = 1;
            break;
        }
    }
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery* loc = World_EntityPoolGet(pool, i);
        int size_x;
        int size_z;
        int fine_x;
        int fine_z;
        int x, y;
        long distance;

        if( !loc || (id >= 0 && loc->loc_id != id) )
            continue;
        /* found_any tracks EXISTENCE, independent of projection (QD-17): a
         * loc that fails to project or falls outside the viewport is still
         * a match, so a caller asking for one that is nowhere in the pool
         * gets not_found instead of the same not_visible every off-screen
         * loc also answers. */
        found_any = 1;
        if( same_level_exists &&
            World_LocPaintLevel(
                app->world, loc->grid_position.x, loc->grid_position.z, loc->grid_position.level) !=
                player_level )
            continue;
        /* Footprint centroid, not a corner -- U3 is open on which screen
         * point a rotated multi-tile loc should give, and a centroid is the
         * documented simplification (docs/archive/2026-09/QUEST_DRIVER_PLAN.md S7 U3). */
        size_x = loc->size_x > 0 ? loc->size_x : 1;
        size_z = loc->size_z > 0 ? loc->size_z : 1;
        fine_x = loc->grid_position.x * 128 + size_x * 64;
        fine_z = loc->grid_position.z * 128 + size_z * 64;
        /*
         * SEAM bridge_deck_loc_hittest (seam23): the ground under a loc is the
         * height the SCENE drew it at, heightmap[cache level]
         * (world_scenery.u.c scenery_element_position_init). World_HeightAt
         * takes a WIRE level and samples one plane up on a LINK_BELOW column,
         * so handing it the pool's cache level projected a bridge-deck loc
         * (cache 1) at heightmap[2]: The Tourist Trap's clifftop climbs, at
         * 382,99 with 45 of 54 hunt pixels off the top of the viewport
         * (build/quest_gate/parity_desertrescue_d4, s23b_base1). Cache ->
         * wire first; a non-bridge column is unchanged.
         */
        if( !drive_pointer_project_ground(
                app,
                fine_x,
                fine_z,
                World_TerrainWalkLevel(
                    app->world, loc->grid_position.x, loc->grid_position.z,
                    loc->grid_position.level),
                0,
                &x,
                &y) )
            continue;
        if( !drive_pointer_in_viewport(app, x, y) )
            continue;
        /* Over the loc's own FINE position against the player's, both in
         * scene fine units -- see the ranking note above. */
        distance = (long)(fine_x - centre_x) * (fine_x - centre_x) +
                   (long)(fine_z - centre_z) * (fine_z - centre_z);
        if( best_element >= 0 && distance >= best_distance )
            continue;
        best_element = loc->element_id;
        best_distance = distance;
        *out_x = x;
        *out_y = y;
    }
    if( best_element < 0 )
        return found_any ? DRIVE_NOT_VISIBLE : DRIVE_NOT_FOUND;
    *out_element_id = best_element;
    return DRIVE_OK;
}

static enum DriveResult
drive_pointer_screen_position_obj(struct App* app, int id, int* out_x, int* out_y, int* out_element_id)
{
    struct World_EntityPool* pool;
    int best_element = -1;
    long best_distance = 0;
    int same_level_exists = 0;
    int player_level;
    int centre_x;
    int centre_z;
    int found_any = 0;
    int i;

    if( !app->world || !app->world_views.emit_valid )
        return DRIVE_NOT_VISIBLE;
    pool = &app->world->entities.obj_stack;
    /* Ranked by distance to the LOCAL PLAYER, for the reason the loc
     * projector above gives: one obj id is commonly on the floor in several
     * places at once (a test that drops the same item twice makes two), and
     * the stack a caller means is the one it walked to. Ranking by distance
     * to the viewport centre instead chose a DIFFERENT stack from the one
     * player.click_obj had just walked up to, pressed at it across the map,
     * and reported `covered`. */
    centre_x = 0;
    centre_z = 0;
    if( !drive_pointer_player_tile(app, &centre_x, &centre_z) )
    {
        centre_x = app->world_views.emit_desc.x + app->world_views.emit_desc.w / 2;
        centre_z = app->world_views.emit_desc.y + app->world_views.emit_desc.h / 2;
    }
    else
    {
        centre_x *= 128;
        centre_z *= 128;
    }
    /* Only a stack on the player's own plane can be picked: the classifier
     * drops a ground-stack hit whose level differs (torirs_pick.c; stacks are
     * not paint-shuffled) -- the loc projector's banner above has the rule. */
    player_level = app_cinema_level(app);
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, i);
        if( stack && (id < 0 || stack->obj_id == id) && stack->grid_position.level == player_level )
        {
            same_level_exists = 1;
            break;
        }
    }
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, i);
        int x, y;
        long distance;

        if( !stack || (id >= 0 && stack->obj_id != id) )
            continue;
        /* Existence, independent of projection (QD-17) -- see the loc case
         * above. */
        found_any = 1;
        if( same_level_exists && stack->grid_position.level != player_level )
            continue;
        /* stack->draw_position, never a tile centre -- the corrected reading
         * in docs/archive/2026-09/QUEST_DRIVER_PLAN.md S0 ("pointer").
         *
         * And at the height the stack is DRAWN at, never the ground: a stack
         * on a raiseobject loc's tile (every blocking centrepiece -- a table,
         * Legends' carved rock; rscache defaults raiseobject to blocks_walk)
         * is lifted onto the loc by World_ObjRaiseGet (app_world_rebuild.c,
         * App_WorldObjStackAdd: world_y = height - raise). Projected at the
         * ground, the pixel lands on the loc's body under the item and the
         * menu there offers only the loc's rows (seam32
         * ground_obj_on_a_centrepiece_tile: the placed sapphire at
         * 2781,9291 was pressed at 382,268 with the gem drawn above it; the
         * 8-tick gem was gone before the hunt found it). Zero on flat
         * ground, so every other stack projects exactly as before. */
        if( !drive_pointer_project_ground(
                app,
                (int)stack->draw_position.x,
                (int)stack->draw_position.z,
                stack->grid_position.level,
                World_ObjRaiseGet(
                    app->world,
                    stack->grid_position.x,
                    stack->grid_position.z,
                    stack->grid_position.level),
                &x,
                &y) )
            continue;
        if( !drive_pointer_in_viewport(app, x, y) )
            continue;
        /* Over the stack's own fine draw position against the player's -- see
         * the ranking note above. */
        distance = (long)((int)stack->draw_position.x - centre_x) *
                       ((int)stack->draw_position.x - centre_x) +
                   (long)((int)stack->draw_position.z - centre_z) *
                       ((int)stack->draw_position.z - centre_z);
        if( best_element >= 0 && distance >= best_distance )
            continue;
        best_element = stack->element_id;
        best_distance = distance;
        *out_x = x;
        *out_y = y;
    }
    if( best_element < 0 )
        return found_any ? DRIVE_NOT_VISIBLE : DRIVE_NOT_FOUND;
    *out_element_id = best_element;
    return DRIVE_OK;
}

static enum DriveResult
drive_pointer_screen_position_player(struct App* app, int id, int* out_x, int* out_y, int* out_element_id)
{
    struct World_EntityPool* pool;
    int best_element = -1;
    long best_distance = 0;
    int centre_x;
    int centre_z;
    int found_any = 0;
    int i;

    if( !app->world || !app->world_views.emit_valid )
        return DRIVE_NOT_VISIBLE;
    pool = &app->world->entities.player;
    centre_x = app->world_views.emit_desc.x + app->world_views.emit_desc.w / 2;
    centre_z = app->world_views.emit_desc.y + app->world_views.emit_desc.h / 2;
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
        int x, y;
        long distance;

        if( !player || (id >= 0 && player->server_pid != id) )
            continue;
        /* Existence, independent of projection (QD-17) -- see the loc case
         * above. The U2 aboard-refusal just below is deliberately NOT
         * counted as "found": an aboard player is a root-projection refusal
         * (not_visible), the same answer this function already gave before
         * QD-17, not a new not_found. */
        found_any = 1;
        /* U2: hard-refuse an aboard target rather than project it through a
         * world-entity view -- docs/archive/2026-09/QUEST_DRIVER_PLAN.md S7 U2 leaves this
         * open, and a root-only reading is the documented choice here. */
        if( player->view_placement.view_id != 0 )
            continue;
        if( !drive_pointer_project_ground(
                app,
                (int)player->draw_position.x,
                (int)player->draw_position.z,
                player->grid_position.level,
                60,
                &x,
                &y) )
            continue;
        if( !drive_pointer_in_viewport(app, x, y) )
            continue;
        distance = (long)(x - centre_x) * (x - centre_x) + (long)(y - centre_z) * (y - centre_z);
        if( best_element >= 0 && distance >= best_distance )
            continue;
        best_element = player->element_id;
        best_distance = distance;
        *out_x = x;
        *out_y = y;
    }
    if( best_element < 0 )
        return found_any ? DRIVE_NOT_VISIBLE : DRIVE_NOT_FOUND;
    *out_element_id = best_element;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_ScreenPosition(
    struct App* app,
    enum DrivePickKind kind,
    int id,
    int* out_x,
    int* out_y,
    int* out_element_id)
{
    assert(app);
    assert(out_x);
    assert(out_y);
    assert(out_element_id);
    *out_x = 0;
    *out_y = 0;
    *out_element_id = -1;
    if( !app->world )
        return DRIVE_NOT_VISIBLE;
    switch( kind )
    {
    case DRIVE_PICK_NPC:
        return drive_pointer_screen_position_npc(app, id, out_x, out_y, out_element_id);
    case DRIVE_PICK_LOC:
    {
        enum DriveResult result = drive_pointer_screen_position_loc(app, id, out_x, out_y, out_element_id);
        int deck;
        /* A loc the root scene does not hold may stand on a deck: a boat's
         * scenery lives in its own view's world. */
        if( result != DRIVE_NOT_FOUND || id < 0 )
            return result;
        {
            int view_id = 0;
            deck = App_DeckLocScreenPosition(app, id, NULL, NULL, out_x, out_y, out_element_id, &view_id);
        }
        if( deck == -2 )
            return DRIVE_NOT_FOUND;
        return deck < 0 ? DRIVE_NOT_VISIBLE : DRIVE_OK;
    }
    case DRIVE_PICK_OBJ:
        return drive_pointer_screen_position_obj(app, id, out_x, out_y, out_element_id);
    case DRIVE_PICK_PLAYER:
        return drive_pointer_screen_position_player(app, id, out_x, out_y, out_element_id);
    default:
        return DRIVE_NOT_VISIBLE;
    }
}

enum DriveResult
DrivePointer_NpcElementScreenPosition(
    struct App* app,
    int element_id,
    int* out_x,
    int* out_y)
{
    int slot;

    assert(app);
    assert(out_x);
    assert(out_y);
    *out_x = 0;
    *out_y = 0;
    if( !app->world )
        return DRIVE_NOT_VISIBLE;
    slot = App_NpcElementScreenPosition(app, element_id, out_x, out_y);
    if( slot == -2 )
        return DRIVE_NOT_FOUND;
    if( slot < 0 )
        return DRIVE_NOT_VISIBLE;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_PickHolds(struct App* app, int element_id, int* out_held)
{
    int i;

    assert(app);
    assert(out_held);
    *out_held = 0;
    /* Render skip (app_render.c, item 1): the set must be the previous
     * frame's, as it always is with skip off -- a skipped frame is picked now,
     * late. One that cannot be (an uncommitted frame came after it) is an
     * older frame's answer and is not given: "not held" sends a level await
     * round once more. */
    if( !App_RenderSkipCatchUp(app) )
        return DRIVE_OK;
    for( i = 0; i < app->world_views.frame->world_pickset.count; i++ )
    {
        if( app->world_views.frame->world_pickset.items[i].element_id == element_id )
        {
            *out_held = 1;
            break;
        }
    }
    return DRIVE_OK;
}

/* Which pixel that set answers for, plus the viewport the frame drew with --
 * see the header's banner. Pure reads of two public struct App fields, like
 * DrivePointer_PickHolds just above. */
enum DriveResult
DrivePointer_PickPoint(struct App* app, struct DrivePickPoint* out_point)
{
    assert(app);
    assert(out_point);
    /* Render skip: as DrivePointer_PickHolds above -- caught up first, and a
     * stamp that cannot be reads as no stamp (valid 0). */
    out_point->valid = App_RenderSkipCatchUp(app) ? app->world_views.frame->world_pickset.mouse_valid : 0;
    out_point->x = app->world_views.frame->world_pickset.mouse_x;
    out_point->y = app->world_views.frame->world_pickset.mouse_y;
    /* `world_views.emit_desc` is only a rectangle once a frame has emitted the world
     * into one -- every other reader in this tree gates on world_views.emit_valid
     * (app_camera.c, app_overlay_entities.c) and this one must too, or a
     * caller is handed the previous layout's rectangle, or zeroes, with
     * nothing saying which.  A zero width is the reader's signal that there is
     * no rectangle to test a candidate pixel against (pointer.lua's
     * QD.drive._hover_inside gives the pixel the benefit of the doubt and lets
     * the probe itself answer). */
    if( app->world_views.emit_valid )
    {
        out_point->view_x = app->world_views.emit_desc.x;
        out_point->view_y = app->world_views.emit_desc.y;
        out_point->view_w = app->world_views.emit_desc.w;
        out_point->view_h = app->world_views.emit_desc.h;
    }
    else
    {
        out_point->view_x = 0;
        out_point->view_y = 0;
        out_point->view_w = 0;
        out_point->view_h = 0;
    }
    return DRIVE_OK;
}

/*
 * SEAM uzer_stairs_press_aims_where_the_renderer_draws_the_model_not_at_the_
 * stairwell_pit (matthew-mbp-m4-b66-seam1): WHERE ON SCREEN IS THIS ELEMENT'S
 * MODEL DRAWN -- as candidate pixels to probe, never as an aim.
 *
 * drive_pointer_screen_position_loc aims at a loc's footprint centroid on the
 * ground. For a model that is a rim round a hole that pixel is the hole:
 * golem_insidestairs_top (model 6071, the Uzer ruin stairs) projects into the
 * open stairwell, where nothing is drawn (TORIRS_PICK_DEBUG=all: zero hits,
 * not even terrain), and the stairs are held only 75-105 px away -- outside
 * the press hunt's +-64 px ladder, so every pose answered `covered`.
 *
 * The b65 fix MOVED the aim to a face centroid whenever its own reprojection
 * said the origin was on no face, and broke five greens: a reprojection is not
 * the renderer's pick (vampire's stairstop origin 416,241, which the renderer
 * holds, was moved off the model). So this answers no question about the
 * origin and moves nothing. It lists the screen centroids of the element's
 * visible faces, nearest `origin` first, at least DRIVE_MODEL_POINT_SPACING px
 * apart; pointer.lua probes them ONLY after the whole pose sweep and pixel
 * hunt answered `covered`, and presses one only once the renderer's own
 * pickset holds the element there (QD.drive._hover_probe). A wrong candidate
 * costs a probe, never a press, and no press that landed before can move.
 *
 * Placement is re-derived the way app_overlay_outline_element_mesh_trans
 * derives it (roll, pitch, yaw about the model origin, then the element's
 * world_position) and projected through drive_pointer_project_point, the same
 * camera app_world_project_at uses. Hidden faces (TORIDRAWHSL16_HIDDEN) are
 * skipped because the renderer's per-face pick skips them; a face with a
 * vertex behind the near plane is skipped as the pick skips a clipped one; a
 * face whose doubled area is under DRIVE_MODEL_POINT_MIN_AREA2 is a sliver.
 *
 * DRIVE_NOT_FOUND: the element is not live (a runtime state -- the loc can be
 * replaced between the hunt and this call). DRIVE_UNSUPPORTED: the handle is
 * not a full model, or has no faces. DRIVE_NOT_VISIBLE: no face centroid lands
 * inside the viewport.
 */
enum
{
    DRIVE_MODEL_POINT_SPACING = 6,
    DRIVE_MODEL_POINT_MIN_AREA2 = 24,
    DRIVE_MODEL_POINT_CAP = 32
};

struct DriveModelPoint
{
    int x;
    int y;
    long distance;
};

static int
drive_pointer_model_point_compare(void const* a, void const* b)
{
    struct DriveModelPoint const* pa = a;
    struct DriveModelPoint const* pb = b;
    if( pa->distance != pb->distance )
        return pa->distance < pb->distance ? -1 : 1;
    if( pa->y != pb->y )
        return pa->y < pb->y ? -1 : 1;
    if( pa->x != pb->x )
        return pa->x < pb->x ? -1 : 1;
    return 0;
}

static int
drive_pointer_model_vertex_screen(
    struct App* app,
    int view_id,
    struct ToriDraw_Position const* at,
    struct ToriDraw_Model const* model,
    int vertex,
    int* out_x,
    int* out_y)
{
    long long vx = model->vertices_x[vertex];
    long long vy = model->vertices_y[vertex];
    long long vz = model->vertices_z[vertex];
    long long tmp;

    /* app_overlay_outline_element_mesh_trans's order: roll (Z), pitch (X),
     * yaw (Y), 64-bit intermediates. */
    if( at->roll != 0 )
    {
        long long s = ToriDraw_Sin(at->roll);
        long long c = ToriDraw_Cos(at->roll);
        tmp = (vy * s + vx * c) >> 16;
        vy = (vy * c - vx * s) >> 16;
        vx = tmp;
    }
    if( at->pitch != 0 )
    {
        long long s = ToriDraw_Sin(at->pitch);
        long long c = ToriDraw_Cos(at->pitch);
        tmp = (vy * c - vz * s) >> 16;
        vz = (vy * s + vz * c) >> 16;
        vy = tmp;
    }
    if( at->yaw != 0 )
    {
        long long s = ToriDraw_Sin(at->yaw);
        long long c = ToriDraw_Cos(at->yaw);
        tmp = (vz * s + vx * c) >> 16;
        vz = (vz * c - vx * s) >> 16;
        vx = tmp;
    }
    /* A deck element's position is deck-local: through its hull, with the
     * vertex's rise (-y) as the height above the deck. */
    if( view_id != 0 )
        return App_DeckPointScreen(app, view_id, at->x + (int)vx, at->z + (int)vz, -(int)vy, out_x, out_y);
    return drive_pointer_project_point(
        app, at->x + (int)vx, at->z + (int)vz, at->y + (int)vy, out_x, out_y);
}

static enum DriveResult
drive_pointer_model_points(
    struct App* app,
    int element_id,
    int view_id,
    int origin_x,
    int origin_y,
    struct DriveModelPoint* out,
    int cap,
    int* out_count,
    int* out_faces)
{
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_Position place;
    struct ToriDraw_Model const* model;
    struct DriveModelPoint* all;
    int all_count = 0;
    int f;

    assert(app);
    assert(element_id >= 0);
    assert(out);
    assert(cap > 0);
    assert(out_count);
    assert(out_faces);
    *out_count = 0;
    *out_faces = 0;
    if( !app->scene || !app->world || !app->world_views.emit_valid )
        return DRIVE_NOT_VISIBLE;
    if( !ToriDraw_SceneElementIsLive(app->scene, element_id) )
        return DRIVE_NOT_FOUND;
    element = ToriDraw_SceneElementGet(app->scene, element_id);
    assert(element);
    if( !ToriDraw_ModelKindIsFull(element->model.kind) )
        return DRIVE_UNSUPPORTED;
    /* The faces as they are drawn: a draw poses the model, and a frame that
     * was not drawn (render skip) left it in an older pose. Nothing to do
     * where the last draw already put it in this one. */
    if( element->animation )
        ToriDraw_SceneElementApplyAnimationResolved(element, element_id, true, element->anim_frame, true);
    model = ToriDraw_ModelRead(element->model);
    assert(model);
    if( model->face_count <= 0 || model->vertex_count <= 0 )
        return DRIVE_UNSUPPORTED;
    assert(model->vertices_x);
    assert(model->vertices_y);
    assert(model->vertices_z);
    assert(model->face_indices_a);
    assert(model->face_indices_b);
    assert(model->face_indices_c);
    *out_faces = model->face_count;
    place = ToriDraw_SceneElementPlace(app->scene, element);

    all = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*all) * (size_t)model->face_count);
    assert(all);
    for( f = 0; f < model->face_count; f++ )
    {
        int a = (int)model->face_indices_a[f];
        int b = (int)model->face_indices_b[f];
        int c = (int)model->face_indices_c[f];
        int ax, ay, bx, by, cx, cy;
        long area2;
        int sx, sy;

        if( model->face_colors_c && model->face_colors_c[f] == TORIDRAWHSL16_HIDDEN )
            continue;
        if( a < 0 || b < 0 || c < 0 || a >= model->vertex_count || b >= model->vertex_count ||
            c >= model->vertex_count )
            continue;
        if( !drive_pointer_model_vertex_screen(app, view_id, &place, model, a, &ax, &ay) ||
            !drive_pointer_model_vertex_screen(app, view_id, &place, model, b, &bx, &by) ||
            !drive_pointer_model_vertex_screen(app, view_id, &place, model, c, &cx, &cy) )
            continue;
        area2 = (long)(bx - ax) * (cy - ay) - (long)(by - ay) * (cx - ax);
        if( area2 < 0 )
            area2 = -area2;
        if( area2 < DRIVE_MODEL_POINT_MIN_AREA2 )
            continue;
        sx = (ax + bx + cx) / 3;
        sy = (ay + by + cy) / 3;
        if( !drive_pointer_in_viewport(app, sx, sy) )
            continue;
        all[all_count].x = sx;
        all[all_count].y = sy;
        all[all_count].distance =
            (long)(sx - origin_x) * (sx - origin_x) + (long)(sy - origin_y) * (sy - origin_y);
        all_count++;
    }
    qsort(all, (size_t)all_count, sizeof(*all), drive_pointer_model_point_compare);
    for( f = 0; f < all_count && *out_count < cap; f++ )
    {
        int k;
        int near_kept = 0;
        for( k = 0; k < *out_count; k++ )
        {
            int dx = all[f].x - out[k].x;
            int dy = all[f].y - out[k].y;
            if( dx < 0 )
                dx = -dx;
            if( dy < 0 )
                dy = -dy;
            if( dx < DRIVE_MODEL_POINT_SPACING && dy < DRIVE_MODEL_POINT_SPACING )
            {
                near_kept = 1;
                break;
            }
        }
        if( near_kept )
            continue;
        out[*out_count] = all[f];
        (*out_count)++;
    }
    ToriMem_Free(ToriMem_Plugins(), all);
    return *out_count > 0 ? DRIVE_OK : DRIVE_NOT_VISIBLE;
}

/*
 * SEAM driver-world-pick-hunt-in-enclosed-temple-rooms (seam11): WOULD a frame
 * hittest the world at (x, y)?
 *
 * The pick is armed only where app_world_mouse_gate says the pointer is over
 * the world (app_frame.c -> app_render.c's SetPick); everywhere else the frame
 * RESETS the pickset and no stamp ever lands, so a probe there waits its whole
 * deadline for nothing and pointer.lua's hunt counted it as "the world is not
 * picking". In the resizable frame the world viewport is the whole canvas and
 * the chatbox, the minimap's orbs and the side panel are drawn OVER it
 * (measured: Mourning's End II's Temple of Light, projections at y 359-418
 * under the chatbox), so the viewport rectangle pick_point answers is not the
 * set of pixels a probe can use. This asks the gate itself -- the same
 * function the frame asks, not a copy of its rules -- and, when it refuses,
 * names the first layer that refuses so the row can say "under the chatbox"
 * instead of "not picking".
 *
 * `why` is a fixed string: "world" (the gate passes), "outside" (outside the
 * world widget's rectangle or clip), "modal" (a viewport interface owns it),
 * "menu" (a minimenu is open -- it owns the whole canvas until it closes),
 * "ui" (a component that blocks the world or takes the click; its
 * component_id in *out_component_id), or "gate" (refused for a reason not
 * re-derived here: chrome, the world map surface, the world not active).
 */
static enum DriveResult
drive_pointer_world_gate(
    struct App* app,
    int x,
    int y,
    int* out_in_world,
    char const** out_why,
    int* out_component_id)
{
    struct UITreeEmitDesc const* desc;
    int blocks_world = 0;
    int32_t interactive_hit = -1;

    assert(app);
    assert(out_in_world);
    assert(out_why);
    assert(out_component_id);
    *out_component_id = -1;
    *out_in_world = app_world_mouse_gate(app, x, y) ? 1 : 0;
    if( *out_in_world )
    {
        *out_why = "world";
        return DRIVE_OK;
    }
    desc = &app->world_views.emit_desc;
    if( !app->world_views.emit_valid || desc->w <= 0 || desc->h <= 0 || x < desc->x || x >= desc->x + desc->w ||
        y < desc->y || y >= desc->y + desc->h || x < desc->clip.x || x >= desc->clip.x + desc->clip.w ||
        y < desc->clip.y || y >= desc->clip.y + desc->clip.h )
    {
        *out_why = "outside";
        return DRIVE_OK;
    }
    if( app->slots.main_modal_id != -1 )
    {
        *out_why = "modal";
        return DRIVE_OK;
    }
    /* Not a rule of the gate's own -- the open menu reaches it as a tree layer
     * -- but the reason a reader needs: a covered press leaves its menu up, and
     * while it is up no pixel anywhere is the world's. */
    if( app->world_views.frame->minimenu->visible )
    {
        *out_why = "menu";
        return DRIVE_OK;
    }
    if( app->tree )
    {
        UITree_PointQuery(app->tree, &app->ui_host, x, y, &blocks_world, &interactive_hit);
        if( blocks_world || interactive_hit >= 0 )
        {
            *out_why = "ui";
            if( interactive_hit >= 0 && (uint32_t)interactive_hit < app->tree->component_count )
                *out_component_id = UITree_CompComponentId(app->tree, interactive_hit);
            return DRIVE_OK;
        }
    }
    *out_why = "gate";
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MouseMove(struct App* app, int x, int y)
{
    struct ToriRS_CmdBus* bus;

    assert(app);
    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;
    if( !CmdBus_PushMouseMove(bus, (int16_t)x, (int16_t)y) )
        return DRIVE_REFUSED;
    /* Render skip (app_render.c, item 1): the push drains NEXT frame and is
     * resolved there against the pickset THIS frame stamps (menu build,
     * default action, hover), so this frame is owed its pick. */
    App_RenderSkipRequestPick(app);
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MouseButton(struct App* app, int button, int down, int x, int y)
{
    struct ToriRS_CmdBus* bus;
    uint32_t type = down ? TORIRS_CMD_INPUT_MOUSE_DOWN : TORIRS_CMD_INPUT_MOUSE_UP;

    assert(app);
    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;
    if( !CmdBus_PushMouseButton(bus, type, (uint8_t)button, (int16_t)x, (int16_t)y) )
        return DRIVE_REFUSED;
    /* Render skip: as DrivePointer_MouseMove above. */
    App_RenderSkipRequestPick(app);
    return DRIVE_OK;
}

/* One wheel notch where the pointer is: +1 up, -1 down (the wheel's own
 * command, as the platform layer sends it). Over a component with an
 * onscrollwheel hook it scrolls that list; over the world it zooms. */
static enum DriveResult
drive_pointer_mouse_wheel(struct App* app, int notch)
{
    struct ToriRS_CmdBus* bus;

    assert(app);
    assert(notch == 1 || notch == -1);
    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;
    if( !CmdBus_PushMouseWheel(bus, (int16_t)notch) )
        return DRIVE_REFUSED;
    App_RenderSkipRequestPick(app);
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MenuVisible(struct App* app, int* out_visible)
{
    assert(app);
    assert(out_visible);
    *out_visible = app->world_views.frame->minimenu->visible ? 1 : 0;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MenuRows(struct App* app, struct DriveMenuRow* out, int cap, int* out_count)
{
    struct UIMinimenu const* menu;
    int n;
    int i;

    assert(app);
    assert(out);
    assert(cap > 0);
    assert(out_count);
    menu = app->world_views.frame->minimenu;
    if( !menu->visible )
    {
        *out_count = 0;
        return DRIVE_OK;
    }
    n = menu->option_count < cap ? menu->option_count : cap;
    for( i = 0; i < n; i++ )
    {
        struct UIMinimenuOption const* opt = &menu->options[i];
        memset(&out[i], 0, sizeof(out[i]));
        out[i].action = UIMinimenu_ActionNormalize(opt->action);
        out[i].pick_kind = (int)opt->pick.kind;
        out[i].target_id = opt->pick.id;
        out[i].component_id = opt->pick.id;
        out[i].slot = opt->action_index;
        out[i].centre_x = menu->x + menu->width / 2;
        out[i].centre_y = UIMinimenu_OptionY(menu, i);
        snprintf(out[i].text, sizeof(out[i].text), "%s", opt->text);
    }
    *out_count = n;
    return DRIVE_OK;
}

/* enum DrivePickKind -> enum UIMinimenuPickKind. UI_MINIMENU_PICK_NONE for
 * anything this contract does not name -- DrivePointer_MenuRowFind then
 * matches nothing, which is the correct DRIVE_NO_ROW rather than a crash. */
static enum UIMinimenuPickKind
drive_pointer_ui_kind(enum DrivePickKind kind)
{
    switch( kind )
    {
    case DRIVE_PICK_NPC:
        return UI_MINIMENU_PICK_NPC;
    case DRIVE_PICK_PLAYER:
        return UI_MINIMENU_PICK_PLAYER;
    case DRIVE_PICK_LOC:
        return UI_MINIMENU_PICK_SCENERY;
    case DRIVE_PICK_OBJ:
        return UI_MINIMENU_PICK_OBJ;
    default:
        return UI_MINIMENU_PICK_NONE;
    }
}

enum DriveResult
DrivePointer_MenuRowFind(
    struct App* app,
    int action,
    enum DrivePickKind kind,
    int target_id,
    struct DriveMenuRow* out_row)
{
    struct UIMinimenu const* menu;
    enum UIMinimenuPickKind ui_kind;
    int i;

    assert(app);
    assert(out_row);
    memset(out_row, 0, sizeof(*out_row));
    menu = app->world_views.frame->minimenu;
    if( !menu->visible )
        return DRIVE_NOT_VISIBLE;
    ui_kind = drive_pointer_ui_kind(kind);
    for( i = 0; i < menu->option_count; i++ )
    {
        struct UIMinimenuOption const* opt = &menu->options[i];
        int normalized;

        if( opt->pick.kind != ui_kind )
            continue;
        /* Pick IDENTITY, never row text and never row order (design doc). */
        if( opt->pick.id != target_id )
            continue;
        normalized = UIMinimenu_ActionNormalize(opt->action);
        /* action < 0 is the WILDCARD (header contract): the collapsed
         * use-item row matches on pick identity alone. */
        if( action >= 0 && normalized != action )
            continue;
        out_row->action = normalized;
        out_row->pick_kind = (int)kind;
        out_row->target_id = target_id;
        out_row->component_id = opt->pick.id;
        out_row->slot = opt->action_index;
        /* The row is found to be pressed: bring it into a popup that is
         * scrolled (taller than the screen), or its centre hits nothing. */
        if( UIMinimenu_RevealOption(app->world_views.frame->minimenu, i) )
            RedrawRequest_Raise(&app->redraw_request);
        out_row->centre_x = menu->x + menu->width / 2;
        out_row->centre_y = UIMinimenu_OptionY(menu, i);
        snprintf(out_row->text, sizeof(out_row->text), "%s", opt->text);
        return DRIVE_OK;
    }
    return DRIVE_NO_ROW;
}

/* Player op ids, mirroring rs_minimenu_world.c's own opplayer_action_for_slot
 * (static there, and outside verbs-pointer's export list -- ARCHITECT.md S1
 * names only opnpc/oploc/opobj). Not part of the phase-1 world-interact verb
 * set (no player.op verb exists yet), kept here only so
 * DrivePointer_ActionForSlot answers DRIVE_PICK_PLAYER instead of silently
 * mismatching a future caller. */
static int
drive_pointer_opplayer_action_for_slot(int slot)
{
    static int const ids[8] = {
        REVCONFIG_MINIMENU_OPPLAYER1,
        REVCONFIG_MINIMENU_OPPLAYER2,
        REVCONFIG_MINIMENU_OPPLAYER3,
        REVCONFIG_MINIMENU_OPPLAYER4,
        REVCONFIG_MINIMENU_OPPLAYER5,
        REVCONFIG_MINIMENU_OPPLAYER6,
        REVCONFIG_MINIMENU_OPPLAYER7,
        REVCONFIG_MINIMENU_OPPLAYER8,
    };
    return (slot >= 0 && slot < 8) ? ids[slot] : REVCONFIG_MINIMENU_OPPLAYER1;
}

/*
 * op number (1..5) -> the action id the client's own builder would use for
 * that op slot, via the exported opnpc/oploc/opobj_action_for_slot
 * (src/game/rs_minimenu_world.c). `slot` is 0-based (op number - 1), matching
 * those functions directly -- the Lua composition converts. `slot` < 0 means
 * EXAMINE: the only way to reach OP*6 without a numeric client op string
 * living in Lua (ARCHITECT.md S2 naming rule), since click_minimenu's
 * `option` may be the string "examine".
 */
enum DriveResult
DrivePointer_ActionForSlot(enum DrivePickKind kind, int slot, int* out_action)
{
    assert(out_action);
    switch( kind )
    {
    case DRIVE_PICK_NPC:
        *out_action = slot < 0 ? REVCONFIG_MINIMENU_OPNPC6 : opnpc_action_for_slot(slot);
        return DRIVE_OK;
    case DRIVE_PICK_LOC:
        *out_action = slot < 0 ? REVCONFIG_MINIMENU_OPLOC6 : oploc_action_for_slot(slot);
        return DRIVE_OK;
    case DRIVE_PICK_OBJ:
        *out_action = slot < 0 ? REVCONFIG_MINIMENU_OPOBJ6 : opobj_action_for_slot(slot);
        return DRIVE_OK;
    case DRIVE_PICK_PLAYER:
        if( slot < 0 )
        {
            *out_action = -1;
            return DRIVE_UNSUPPORTED;
        }
        *out_action = drive_pointer_opplayer_action_for_slot(slot);
        return DRIVE_OK;
    default:
        *out_action = -1;
        return DRIVE_UNSUPPORTED;
    }
}

/* ------------------------------------------- type id -> live element id */

/*
 * Everything a quest test names is a CONTENT SYMBOL, so `target.id` is an
 * npc_id / loc_id / obj_id -- while every dispatcher below the minimenu is
 * keyed by ELEMENT id (World_NpcGetByElementId and friends). The projectors
 * above have always done that conversion on the way to a pixel; the two
 * bypasses did not, and handed the type id straight to a by-element lookup,
 * which is exactly why drive.op answered not_found on an npc standing in
 * front of the player ("op 1 -> nil -- npc 3106").
 *
 * Nearest the local player wins, on the same reasoning App_NpcScreenPosition
 * picks the candidate nearest the viewport centre: with several of a type in
 * the scene, the one a test means is the one it is standing next to. The
 * distance is over SCENE tiles, which is all three pools' common frame.
 */
static int
drive_pointer_player_tile(struct App* app, int* out_x, int* out_z)
{
    struct WorldEntity_Player const* player;

    assert(app);
    assert(out_x);
    assert(out_z);
    player = drive_pointer_local_player(app);
    if( !player )
        return 0;
    *out_x = player->grid_position.x;
    *out_z = player->grid_position.z;
    return 1;
}

enum DriveResult
DrivePointer_ElementId(struct App* app, enum DrivePickKind kind, int id, int* out_element_id)
{
    struct World_EntityPool* pool;
    int origin_x = 0;
    int origin_z = 0;
    int origin_level = 0;
    int have_origin;
    int best = -1;
    int best_distance = 0;
    int best_x = 0;
    int best_z = 0;
    int best_slot = 0;
    int i;

    assert(app);
    assert(out_element_id);
    *out_element_id = -1;
    if( !app->world )
        return DRIVE_NOT_FOUND;
    have_origin = drive_pointer_player_tile(app, &origin_x, &origin_z);
    {
        struct WorldEntity_Player* me = drive_pointer_local_player(app);
        origin_level = me ? me->grid_position.level : 0;
    }
    if( kind == DRIVE_PICK_NPC )
        pool = &app->world->entities.npc;
    else if( kind == DRIVE_PICK_LOC )
        pool = &app->world->entities.scenery;
    else if( kind == DRIVE_PICK_OBJ )
        pool = &app->world->entities.obj_stack;
    else if( kind == DRIVE_PICK_PLAYER )
        pool = &app->world->entities.player;
    else
        return DRIVE_UNSUPPORTED;
    for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        void* entry = World_EntityPoolGet(pool, i);
        int element_id;
        int tile_x;
        int tile_z;
        int tile_level;
        int slot = 0;
        int distance;

        if( !entry )
            continue;
        if( kind == DRIVE_PICK_NPC )
        {
            struct WorldEntity_NPC* npc = entry;
            /* npc_id OR base_npc_id, the same pair QD.npc.by_symbol matches
             * on: a multiNpc's wrapper is the id a test can name, and the
             * child is what the local varp state selected. */
            if( npc->server_slot < 0 )
                continue;
            if( id >= 0 && npc->npc_id != id && npc->base_npc_id != id )
                continue;
            if( npc->multinpc_hidden )
                continue;
            element_id = npc->element_id;
            tile_x = npc->grid_position.x;
            tile_z = npc->grid_position.z;
            tile_level = npc->grid_position.level;
            slot = npc->server_slot;
        }
        else if( kind == DRIVE_PICK_LOC )
        {
            struct WorldEntity_Scenery* loc = entry;
            if( id >= 0 && loc->loc_id != id )
                continue;
            element_id = loc->element_id;
            tile_x = loc->grid_position.x;
            tile_z = loc->grid_position.z;
            tile_level = loc->grid_position.level;
        }
        else if( kind == DRIVE_PICK_OBJ )
        {
            struct WorldEntity_ObjStack* stack = entry;
            if( id >= 0 && stack->obj_id != id )
                continue;
            element_id = stack->element_id;
            tile_x = stack->grid_position.x;
            tile_z = stack->grid_position.z;
            tile_level = stack->grid_position.level;
        }
        else
        {
            struct WorldEntity_Player* player = entry;
            if( id >= 0 && player->server_pid != id )
                continue;
            element_id = player->element_id;
            tile_x = player->grid_position.x;
            tile_z = player->grid_position.z;
            tile_level = player->grid_position.level;
            slot = player->server_pid;
        }
        /* The nearest copy by the rule both lanes share (torirs_drive_pick.h). */
        distance = have_origin
                       ? DrivePick_Distance(tile_x, tile_z, tile_level, origin_x, origin_z, origin_level)
                       : 0;
        if( !DrivePick_Better(best >= 0, distance, tile_x, tile_z, slot, best_distance, best_x, best_z,
                              best_slot) )
            continue;
        best = element_id;
        best_distance = distance;
        best_x = tile_x;
        best_z = tile_z;
        best_slot = slot;
    }
    if( best < 0 )
        return DRIVE_NOT_FOUND;
    *out_element_id = best;
    return DRIVE_OK;
}

/*
 * Does this target OFFER op `option`?
 *
 * app_minimenu_ui_pick_live answers 1 unconditionally for a world pick (it
 * only validates UI and INV_SLOT ones), so the fabricated row a bypass builds
 * is dispatched whatever number it carries, the packet goes out naming an op
 * the entity does not have, and the server answers nothing at all -- a verb
 * that looks like it worked and did not. The row builders in
 * src/game/rs_minimenu_world.c are the authority on which ops exist, and this
 * asks them the same three questions they ask: the npc's visible_ops mask and
 * op name, the loc's interned config ops, the obj stack's ops -- including
 * add_obj_rows' synthesized "Take", which exists only for slot index 2 and
 * only when that slot is empty.
 */
enum DriveResult
DrivePointer_OpAvailable(
    struct App* app, enum DrivePickKind kind, int id, int option, int* out_available)
{
    int element_id = -1;
    int slot = option - 1;
    enum DriveResult resolved;

    assert(app);
    assert(out_available);
    *out_available = 0;
    resolved = DrivePointer_ElementId(app, kind, id, &element_id);
    if( resolved != DRIVE_OK )
        return resolved;
    /* Examine is built for every world target unconditionally (each of the
     * three builders ends with its own OP*6 row), so it is always available
     * and has no slot to test. */
    if( option <= 0 )
    {
        *out_available = 1;
        return DRIVE_OK;
    }
    if( slot < 0 || slot > 4 )
        return DRIVE_OK;
    /* The server's hide-ops (World.hidden_ops) take every op off that kind's
     * menu and leave Examine (rs_minimenu_world.c, the same three builders). */
    if( (kind == DRIVE_PICK_NPC && app->world->hidden_ops.npc) ||
        (kind == DRIVE_PICK_LOC && app->world->hidden_ops.loc) ||
        (kind == DRIVE_PICK_OBJ && app->world->hidden_ops.obj) )
        return DRIVE_OK;
    if( kind == DRIVE_PICK_NPC )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByElementId(app->world, element_id, NULL);
        if( !npc )
            return DRIVE_NOT_FOUND;
        *out_available =
            (npc->visible_ops & (1u << slot)) != 0 && npc->labels->actions[slot].name[0] != '\0';
        return DRIVE_OK;
    }
    if( kind == DRIVE_PICK_LOC )
    {
        struct WorldEntity_Scenery* loc = SceneryElement_Get(app->world, element_id);
        if( !loc || !loc->info )
            return DRIVE_NOT_FOUND;
        *out_available = loc->info->actions[slot].name[0] != '\0';
        return DRIVE_OK;
    }
    if( kind == DRIVE_PICK_OBJ )
    {
        struct WorldEntity_ObjStack* stack = World_ObjStackGetByElementId(app->world, element_id);
        if( !stack )
            return DRIVE_NOT_FOUND;
        /* add_obj_rows: the defaulted "Take" is emitted for slot index 2 when
         * the config leaves that slot empty, and for no other slot. */
        *out_available = stack->actions[slot].name[0] != '\0' || slot == 2;
        return DRIVE_OK;
    }
    return DRIVE_UNSUPPORTED;
}

/* The copy a world verb acts on: the named element when the script names one
 * (it must exist, be of the type, and be in view, as on scriptrun), else the
 * first copy of the type DrivePointer_ElementId finds. */
static enum DriveResult
drive_pointer_world_element(
    struct App* app, enum DrivePickKind kind, int id, int want_element, int* out_element_id)
{
    assert(app);
    assert(out_element_id);
    if( want_element >= 0 )
    {
        struct World_EntityPool* pool;
        int found = 0;
        int i;

        if( !app->world )
            return DRIVE_NOT_FOUND;
        pool = kind == DRIVE_PICK_NPC   ? &app->world->entities.npc
               : kind == DRIVE_PICK_LOC ? &app->world->entities.scenery
                                        : &app->world->entities.obj_stack;
        for( i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        {
            void* entry = World_EntityPoolGet(pool, i);

            if( !entry )
                continue;
            if( kind == DRIVE_PICK_NPC )
            {
                struct WorldEntity_NPC* npc = entry;
                found = npc->element_id == want_element && npc->server_slot >= 0 &&
                        (id < 0 || npc->npc_id == id || npc->base_npc_id == id);
            }
            else if( kind == DRIVE_PICK_LOC )
            {
                struct WorldEntity_Scenery* loc = entry;
                found = loc->element_id == want_element;
            }
            else
            {
                struct WorldEntity_ObjStack* stack = entry;
                found = stack->element_id == want_element;
            }
            if( found )
                break;
        }
        if( !found )
            return DRIVE_NOT_FOUND;
        *out_element_id = want_element;
    }
    else
    {
        /* `id` is a CONTENT TYPE id (see DrivePointer_ElementId): the bridge
         * takes an element id, and handing it the type id is what made this
         * answer not_found for every npc in the world. */
        return DrivePointer_ElementId(app, kind, id, out_element_id);
    }
    return DRIVE_OK;
}

/*
 * The press on a loc the server placed that the scene does not show yet (a
 * zone change waiting on its models; DriveUi_Locs answers it from the change
 * itself, element 0). The nearest such copy of `id`, as DriveUi_Locs orders
 * them, and its config's op row; the packet is the OPLOC scriptrun's
 * d_world_op sends for it (app_plugin_loc_op_at).
 */
enum
{
    DRIVE_POINTER_LOC_ROWS = 8192
};

/* drive_pointer_pending_loc_op's work, the scene's locs listed into `rows`. */
static enum DriveResult
drive_pointer_pending_loc_op_with(struct App* app, int id, int option, struct DriveLocRow* rows)
{
    struct ToriRS_Location* cfg;
    enum DriveResult result;
    int count = 0;
    int i;

    assert(app);
    /* (examine and an armed use: the scene's pick path only) */
    if( option < 1 || option > 5 )
        return DRIVE_NOT_FOUND;
    result = DriveUi_Locs(app, 0, rows, DRIVE_POINTER_LOC_ROWS, &count);
    if( result != DRIVE_OK )
        return result;
    for( i = 0; i < count; i++ )
        if( rows[i].loc_id == id && rows[i].element_id == 0 )
            break;
    if( i == count )
        return DRIVE_NOT_FOUND;
    assert(app->provider);
    cfg = CacheProvider_LocationGet(app->provider, id);
    /* The lane loads the config before it lands the change; between the
     * packet and that, the row cannot be named (DriveUi_Locs's collision
     * read says so too). */
    if( !cfg )
        return DRIVE_NOT_FOUND;
    if( cfg->actions[option - 1][0] == '\0' )
        return DRIVE_NO_ROW;
    if( !app_plugin_loc_op_at(app, id, rows[i].tile_x, rows[i].tile_z, option) )
        return DRIVE_NOT_FOUND;
    return DRIVE_OK;
}

static enum DriveResult
drive_pointer_pending_loc_op(struct App* app, int id, int option)
{
    /* Per press (8192 rows), not a static every process carries. */
    struct DriveLocRow* rows = ToriMem_Alloc(ToriMem_Plugins(), DRIVE_POINTER_LOC_ROWS * sizeof(*rows));
    enum DriveResult result;

    assert(rows);
    result = drive_pointer_pending_loc_op_with(app, id, option, rows);
    ToriMem_Free(ToriMem_Plugins(), rows);
    return result;
}

/*
 * Is the resolved copy inside the painter's draw box (torirs_drive_pick.h
 * DrivePick_Pressable)? A copy the painter does not draw has no pixel a
 * player can press; scriptrun's d_world_op refuses the same copies.
 */
static int
drive_pointer_element_pressable(struct App* app, enum DrivePickKind kind, int element_id)
{
    int px = 0;
    int pz = 0;
    int tx;
    int tz;
    int reach = DRIVE_PICK_DRAW_DISTANCE_DEFAULT;

    assert(app);
    assert(app->world);
    if( !drive_pointer_player_tile(app, &px, &pz) )
        return 1;
    if( kind == DRIVE_PICK_NPC )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByElementId(app->world, element_id, NULL);
        if( !npc )
            return 1;
        tx = npc->grid_position.x;
        tz = npc->grid_position.z;
    }
    else if( kind == DRIVE_PICK_LOC )
    {
        struct WorldEntity_Scenery* loc = SceneryElement_Get(app->world, element_id);
        if( !loc )
            return 1;
        tx = loc->grid_position.x;
        tz = loc->grid_position.z;
    }
    else
    {
        struct WorldEntity_ObjStack* stack = World_ObjStackGetByElementId(app->world, element_id);
        if( !stack )
            return 1;
        tx = stack->grid_position.x;
        tz = stack->grid_position.z;
    }
    if( app->world_builder->paint->painter )
        reach = painter_get_draw_distance(app->world_builder->paint->painter);
    return DrivePick_Pressable(tx, tz, px, pz, reach);
}

enum DriveResult
DrivePointer_WorldOp(struct App* app, enum DrivePickKind kind, int id, int option, int want_element)
{
    int element_id = -1;
    int available = 0;
    enum DriveResult resolved;

    assert(app);
    if( kind != DRIVE_PICK_NPC && kind != DRIVE_PICK_LOC && kind != DRIVE_PICK_OBJ )
        return DRIVE_UNSUPPORTED;
    /* A loc row's element 0 is DriveUi_Locs's "drawn by nothing yet" (a
     * change still waiting on its models), and scriptrun's d_world_op reads an
     * element of 0 as naming no copy: the nearest copy, the pending ones
     * included (below). */
    if( kind == DRIVE_PICK_LOC && want_element == 0 )
        want_element = -1;
    /*
     * THE COPY THE SCRIPT NAMED. scriptrun's d_world_op takes an optional
     * element id and acts on that copy or answers not_found; this lane took
     * the type alone and acted on the NEAREST copy, so a solver that chose
     * one of two reds by position attacked the other on the live lane, the
     * red retaliated against a different raider, and the two lanes' tick
     * logs parted (2026-10-09, t+422 of seed sa). A named element must
     * exist, be of the type, and be in view, as on scriptrun.
     */
    resolved = drive_pointer_world_element(app, kind, id, want_element, &element_id);
    if( resolved == DRIVE_NOT_FOUND && kind == DRIVE_PICK_LOC && want_element < 0 )
        return drive_pointer_pending_loc_op(app, id, option);
    if( resolved != DRIVE_OK )
        return resolved;
    if( !drive_pointer_element_pressable(app, kind, element_id) )
        return DRIVE_NOT_VISIBLE;
    resolved = DrivePointer_OpAvailable(app, kind, id, option, &available);
    if( resolved != DRIVE_OK )
        return resolved;
    if( !available )
        return DRIVE_NO_ROW;
    if( !app_plugin_world_op(app, kind, element_id, option) )
        return DRIVE_NOT_FOUND;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_InvOp(
    struct App* app,
    int component_id,
    int slot,
    int obj_id,
    int count,
    int option,
    int subop,
    char const** out_reason)
{
    assert(app);
    assert(out_reason);
    *out_reason = NULL;
    if( option > 5 )
    {
        *out_reason = "option above 5 is not an OPHELD row";
        return DRIVE_UNSUPPORTED;
    }
    /*
     * A refusal from the dispatcher is REFUSED, never NOT_FOUND, and it
     * carries the reason: the caller's alternative is to watch for an effect
     * that was never going to arrive and report the silence as the server's.
     */
    if( !app_plugin_inv_op(app, component_id, slot, obj_id, count, option, subop, out_reason) )
    {
        assert(*out_reason);
        return DRIVE_REFUSED;
    }
    /*
     * The arming half of use_on has an observable effect in this process and
     * nothing else does: OPHELD1..5 leave as a packet whose answer arrives
     * ticks later (the Lua verb awaits that), while OPHELDT_START's whole job
     * is to put this item into app->target_select.obj. Checking it here is what stops
     * "the dispatcher ran" from being mistaken for "the item is armed" -- a
     * cell whose config never offered a Use row runs the same code and arms
     * nothing.
     */
    if( option < 0 && (!app->target_select.obj.active || app->target_select.obj.obj_id != obj_id) )
        return DRIVE_REFUSED;
    return DRIVE_OK;
}

/*
 * ARM THIS CELL'S "Use" SELECTION, WHATEVER IS ARMED NOW -- the entry point a
 * caller needs when it must arm a second time and cannot know whether the
 * first arming is still live.
 *
 * Why DrivePointer_InvOp(..., option < 0) cannot be that entry point.
 *
 * app_minimenu_inv_action's held-item branch runs BEFORE the switch on the
 * action, so with a selection already armed EVERY inventory row -- the "Use"
 * row included -- is encoded as an OPHELDU of the clicked cell on the armed
 * one and clears the selection (app_minimenu.c, the branch above
 * REVCONFIG_MINIMENU_TGT_HELD).  Re-arming the SAME cell through that path
 * therefore sends "use this item on itself", a packet no real menu can
 * produce (rs_minimenu_build.c omits the row for the arming cell), and leaves
 * the held item clear -- after which InvOp's own `option < 0 && !target_select.obj.active`
 * check answers DRIVE_REFUSED.  That is what made the quest driver's use_on
 * refuse to re-arm between far-side retry presses at all, and so land an
 * ordinary op row on a target whose arming had not survived the retry
 * (build/quest_gate/golem row 58, build/quest_gate/fishingcompo row 30,
 * 2026-09-20).
 *
 * So this decides against app->target_select.obj FIRST and only then touches the client:
 *
 *   - already armed with THIS cell holding THIS obj: the arming survived,
 *     nothing at all is sent, `*out_was_armed` says so.  A caller that
 *     re-arms before every press is then free of charge in the case that
 *     needed no re-arm, which is the measured cog `redcog` case the driver's
 *     own banner records;
 *   - armed with something else: that selection is dropped here
 *     (app_selection_clear, the reference's own doAction tail) before the
 *     "Use" row is taken, because leaving it lit would spend it on the next
 *     world click and the OPHELDU above would fire instead of the arming;
 *   - nothing armed: the ordinary OPHELDT_START path, with InvOp's own proof
 *     that the held item came back holding this obj.
 *
 * `out_was_armed` is optional; every other argument names the cell exactly as
 * DrivePointer_InvOp does.  InvOp's refusal sentence is read here only to
 * satisfy its contract: an arming has no detail channel of its own, and the
 * word it answers (DRIVE_REFUSED rather than a bare DRIVE_NOT_FOUND) already
 * says the client declined the cell.
 */
enum DriveResult
DrivePointer_InvArm(
    struct App* app, int component_id, int slot, int obj_id, int count, int* out_was_armed)
{
    char const* out_reason = NULL;

    assert(app);
    if( out_was_armed )
        *out_was_armed = 0;
    if( app->target_select.obj.active && app->target_select.obj.component_id == component_id &&
        app->target_select.obj.slot == slot && app->target_select.obj.obj_id == obj_id )
    {
        if( out_was_armed )
            *out_was_armed = 1;
        return DRIVE_OK;
    }
    if( app->target_select.obj.active )
        app_selection_clear(app);
    return DrivePointer_InvOp(app, component_id, slot, obj_id, count, -1, 0, &out_reason);
}

/*
 * THE SECOND HALF OF AN ITEM-ON-ITEM (player.use_item_on_item's phase 2): the
 * click that lands on the OTHER backpack cell while a "Use" selection is
 * armed, so the CLIENT encodes OPHELDU -- app_minimenu_inv_action's first
 * branch, net_out_opheldu(clicked obj/slot/component, armed obj/slot/
 * component) -- and no packet is ever synthesised here.
 *
 * Why this is not just another DrivePointer_InvOp call.
 *
 * app_plugin_inv_op's `option` chooses an ACTION, and the held-item branch in
 * app_minimenu_inv_action runs BEFORE the switch that reads it, so with a
 * selection armed every option value produces the same OPHELDU.  That makes
 * the option irrelevant when the arming held and load-bearing when it did
 * not: option 1 is rev-239's backpack op 1, the shift-click-drop chain, so a
 * Lua verb that armed, lost the arming, and then "clicked" the target cell
 * with op 1 would put the target item on the FLOOR and report it as a use.
 * This passes 0 (Examine) for that reason and then proves the value was never
 * read: the held-item branch is the only thing in that function that CLEARS the
 * selection, so `target_select.obj.active` false on the far side is the client saying it
 * encoded the OPHELDU, and `target_select.obj.active` still true means the row never ran
 * at all (app_minimenu_ui_pick_live rejected the cell -- the backpack tab is
 * not the shown one, or the cell holds something else now) and NOTHING was
 * sent, Examine included.
 *
 * `component_id`/`slot` name the cell that is CLICKED; the armed cell is
 * whatever the caller's arming half (DrivePointer_InvOp with option < 0) put
 * in app->target_select.obj.  Refusing when the two are the same cell mirrors the real
 * menu builder, which omits the "Use A with B" row for the very cell that
 * armed the selection (rs_minimenu_build.c add_inv_slot_select_row, "can't
 * use an item on itself") -- a row the player cannot see is a row this must
 * not click.
 *
 * Every failure path clears the selection before returning.  An arming that
 * stays live is consumed by the NEXT world click whatever it hits, which
 * would turn an unrelated later verb into a use-on; a verb that failed must
 * not leave that behind it.
 */
static enum DriveResult
drive_pointer_inv_use_on(struct App* app, int component_id, int slot, int obj_id, int count)
{
    char const* refusal = NULL;

    assert(app);
    if( !app->target_select.obj.active )
        return DRIVE_REFUSED;
    if( app->target_select.obj.component_id == component_id && app->target_select.obj.slot == slot )
    {
        app_selection_clear(app);
        return DRIVE_NO_ROW;
    }
    if( !app_plugin_inv_op(app, component_id, slot, obj_id, count, 0, 0, &refusal) )
    {
        app_selection_clear(app);
        return DRIVE_NOT_FOUND;
    }
    if( app->target_select.obj.active )
    {
        app_selection_clear(app);
        return DRIVE_REFUSED;
    }
    return DRIVE_OK;
}

/*
 * ARM A SPELL FROM ITS SPELLBOOK COMPONENT -- api_drive.spell_arm, the
 * app->target_select.target twin of DrivePointer_InvArm (seam cast_spell_on_npc,
 * 2026-09-27).
 *
 * WHY THE DRIVER NEEDED ITS OWN ENTRY POINT.  A player casts Wind Strike on a
 * goblin in two clicks: the spell's own "Cast <spell>" row in the magic tab
 * (REVCONFIG_MINIMENU_TGT_BUTTON, which app_minimenu_run_option turns into
 * app->target_select.target -- app_minimenu.c's "Arm target mode from a spell/prayer
 * button" branch), then the one collapsed "Cast <spell> -> <npc>" row on the
 * target (add_world_select_row, TGT_NPC), which is what sends OPNPCT.  The
 * second click is an ordinary click_minimenu "select" press, exactly as
 * use_on's second phase is.  The FIRST click had no way in:
 * api_drive.if_click reaches app_plugin_click_node, which builds IF_BUTTON
 * for op >= 1 and if_button_action_for_type(button_type) for op 0 -- and an
 * IF3 spellbook component decodes button_type 0, so every press of a rev-239
 * spell through it sent a plain IF_BUTTON and armed nothing.  No driver read
 * gives a component's screen rectangle either, so a real right-click on the
 * spell was not reachable from Lua.
 *
 * WHAT THIS DOES, and why it is the same press and not a second one.  It
 * builds the ONE row the real menu builder would put on this component and
 * runs it through app_minimenu_run_option, the dispatcher a real click on
 * that row reaches -- the scratch-menu shape app_plugin_inv_op and
 * app_plugin_click_node already use.  It refuses, rather than arms, whenever
 * the real menu would NOT have offered the row:
 *
 *   - the component is not in the tree (DRIVE_NOT_FOUND);
 *   - it offers no Cast row: an IF1 BUTTON_TARGET with an empty target verb,
 *     or an IF3 component whose EFFECTIVE target mask (the server's
 *     IF_SETEVENTS bits, app_component_target_mask -- the number
 *     rs_minimenu_build's component_offers_if3_target reads) is 0 or whose
 *     target verb is empty (DRIVE_REFUSED);
 *   - the dispatcher would drop the pick in silence -- display-hidden, the
 *     magic tab not the shown one (app_minimenu_pick_refusal, DRIVE_REFUSED
 *     with its sentence);
 *   - the row ran and target_select.target did not come back holding THIS component
 *     (DRIVE_REFUSED): "the dispatcher ran" is never mistaken for "the spell
 *     is armed".
 *
 * Idempotent like InvArm: a live arming of THIS component sends nothing and
 * says so, so the Lua verb can re-arm before every retry press for free.  A
 * different live selection (a held item, another spell) is dropped first
 * through app_selection_clear, the reference's own doAction tail -- the held item
 * and the armed spell are mutually exclusive.
 */
static enum DriveResult
drive_pointer_spell_arm(
    struct App* app,
    int component_id,
    int* out_was_armed,
    char const** out_reason)
{
    struct UIMinimenu scratch;
    struct UIMinimenu saved;
    struct UIMinimenuPick pick;
    int c;
    char const* verb;
    int32_t node;
    int offers;

    assert(app);
    assert(out_was_armed);
    assert(out_reason);
    *out_was_armed = 0;
    *out_reason = NULL;
    if( !app->tree )
    {
        *out_reason = "no interface tree yet";
        return DRIVE_NOT_VISIBLE;
    }
    node = UITree_FindByComponentId(app->tree, component_id);
    if( node < 0 )
    {
        *out_reason = "that component id is not in the interface tree";
        return DRIVE_NOT_FOUND;
    }
    if( app->target_select.target.active && app->target_select.target.component_id == component_id )
    {
        *out_was_armed = 1;
        return DRIVE_OK;
    }
    c = node;
    verb = UITree_MenuTargetVerb(app->tree, c).text;
    if( UITree_CompButtonType(app->tree, c) == REVCONFIG_BUTTON_TYPE_TARGET )
        offers = verb[0] != '\0';
    else
        offers = verb[0] != '\0' && app_component_target_mask(app, component_id) != 0;
    if( !offers )
    {
        *out_reason = "the component offers no Cast row (no target verb, or a target mask of 0)";
        return DRIVE_REFUSED;
    }

    memset(&pick, 0, sizeof(pick));
    pick.kind = UI_MINIMENU_PICK_UI;
    pick.id = component_id;
    pick.has_node_identity = 1;
    pick.node_index = node;
    pick.node_incarnation = UITree_CompIncarnation(app->tree, c);
    *out_reason = app_minimenu_pick_refusal(app, &pick);
    if( *out_reason )
    {
        /* Name the node that hid it: "display-hidden" alone sent the
         * conformance cast rows' reader through every ancestor by hand. */
        static char why[256];
        int32_t hid = -1;
        char const* flag = NULL;

        if( UITree_NodeOrAncestorDisplayHiddenWhy(app->tree, node, 0, &hid, &flag) && hid >= 0 )
        {
            int const com = UITree_CompComponentId(app->tree, hid);
            int mounted = -1;

            /* A side panel the tab switch leaves hidden is one with nothing
             * mounted in it (toplevel_sidebutton_switch_916 unhides only
             * `if_hassub`), so say what the container holds. */
            for( int i = 0; i < app->tree->interface_parent_count; i++ )
                if( app->tree->interface_parents[i].container_uid == com )
                    mounted = app->tree->interface_parents[i].group_id;
            snprintf(why, sizeof(why), "%s (%s on %d:%d%s; %s %d)", *out_reason, flag, com >> 16,
                     com & 0xffff, hid == node ? ", the cell itself" : "",
                     mounted >= 0 ? "it holds interface" : "nothing mounted in it, cell's interface",
                     mounted >= 0 ? mounted : component_id >> 16);
            *out_reason = why;
        }
        return DRIVE_REFUSED;
    }

    if( UITargetSelect_Armed(&app->target_select) )
        app_selection_clear(app);

    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    if( !UIMinimenu_AddOption(&scratch, "", REVCONFIG_MINIMENU_TGT_BUTTON, -1, pick) )
    {
        *out_reason = "the scratch minimenu would not take the row";
        return DRIVE_REFUSED;
    }
    saved = *app->world_views.frame->minimenu;
    *app->world_views.frame->minimenu = scratch;
    app_minimenu_run_option(app, 0, 0, 0);
    *app->world_views.frame->minimenu = saved;

    if( !app->target_select.target.active || app->target_select.target.component_id != component_id )
    {
        *out_reason = "the Cast row ran and targetsel did not come back armed with it";
        return DRIVE_REFUSED;
    }
    return DRIVE_OK;
}

/*
 * CAST THE ARMED SPELL ON A CARRIED ITEM -- api_drive.inv_cast, the held-item
 * twin of the world "Cast <spell> -> <target>" press (seam
 * recruitmentdrive_spawn_artifact_and_held_cast, seam27, 2026-09-28).
 *
 * A player casts Superheat Item or Low Level Alchemy in two clicks: the
 * spell's own "Cast" row (drive_pointer_spell_arm above arms app->target_select.target)
 * and then the "<spell> -> <item>" row the backpack cell offers while that
 * target mode is live -- rs_minimenu_build.c add_inv_slot_select_row, action
 * REVCONFIG_MINIMENU_TGT_HELD -- which app_minimenu_inv_action turns into
 * OPHELDT.  Neither existing entry point reaches that row: app_plugin_inv_op
 * builds OPHELD1..6 or OPHELDT_START only (the latter would ARM a Use
 * selection and drop the spell), and no driver read gives a backpack cell's
 * screen rectangle for a real click.
 *
 * So this builds the ONE row the real menu builder would put on this cell and
 * runs it through app_minimenu_run_option, the dispatcher a real click on the
 * row reaches -- drive_pointer_spell_arm's scratch-menu shape.  It refuses
 * (sending nothing) wherever the real menu would not have offered the row:
 *
 *   - no spell is armed (DRIVE_REFUSED);
 *   - the armed spell's target mask lacks the held-item bit
 *     (features->target_mask_held, 0x10 classic -- the builder's own test;
 *     DRIVE_REFUSED): the real cell then offers no cast row at all;
 *   - the dispatcher would drop the pick in silence -- the backpack not the
 *     shown tab, the cell display-hidden or holding something else
 *     (app_minimenu_pick_refusal, DRIVE_REFUSED with its sentence);
 *   - the row ran and the spell is still armed (DRIVE_REFUSED): the OPHELDT
 *     branch is the only thing on that path that consumes the armed spell, so a
 *     live arming afterwards means nothing was sent.
 *
 * Every failure after the arming check clears the selection, as
 * drive_pointer_inv_use_on does: a spell left armed would be spent by the
 * next verb's click on whatever it hits.
 */
static enum DriveResult
drive_pointer_inv_cast(
    struct App* app,
    int component_id,
    int slot,
    int obj_id,
    int count,
    char const** out_reason)
{
    struct UIMinimenu scratch;
    struct UIMinimenu saved;
    struct UIMinimenuPick pick;
    int held_bit;

    assert(app);
    assert(out_reason);
    *out_reason = NULL;
    if( !app->target_select.target.active )
    {
        *out_reason = "no spell is armed (api_drive.spell_arm first)";
        return DRIVE_REFUSED;
    }
    held_bit = ToriRS_Features_Resolved(&app->features) && app->features.target_mask_held != 0
                   ? app->features.target_mask_held
                   : TORIRS_TARGET_MASK_HELD_CLASSIC;
    if( (app->target_select.target.mask & held_bit) == 0 )
    {
        app_selection_clear(app);
        *out_reason = "the armed spell's target mask has no held-item bit: the cell offers no cast row";
        return DRIVE_REFUSED;
    }
    if( !app->tree || UITree_FindByComponentId(app->tree, component_id) < 0 )
    {
        app_selection_clear(app);
        *out_reason = "that component id is not in the interface tree";
        return DRIVE_NOT_FOUND;
    }

    memset(&pick, 0, sizeof(pick));
    pick.kind = UI_MINIMENU_PICK_INV_SLOT;
    pick.id = component_id;
    pick.secondary_id = slot;
    pick.tertiary_id = obj_id;
    pick.quaternary_id = count;
    *out_reason = app_minimenu_pick_refusal(app, &pick);
    if( *out_reason )
    {
        app_selection_clear(app);
        return DRIVE_REFUSED;
    }

    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    if( !UIMinimenu_AddOption(&scratch, "", REVCONFIG_MINIMENU_TGT_HELD, 0, pick) )
    {
        app_selection_clear(app);
        *out_reason = "the scratch minimenu would not take the row";
        return DRIVE_REFUSED;
    }
    saved = *app->world_views.frame->minimenu;
    *app->world_views.frame->minimenu = scratch;
    app_minimenu_run_option(app, 0, 0, 0);
    *app->world_views.frame->minimenu = saved;

    if( app->target_select.target.active )
    {
        app_selection_clear(app);
        *out_reason = "the cast row ran and the spell stayed armed: nothing was sent";
        return DRIVE_REFUSED;
    }
    return DRIVE_OK;
}

/*
 * CAST A SPELL ON AN NPC -- api_drive.cast_npc, the live twin of scriptrun's
 * d_cast_npc (torirs_server_scriptrun.c).  The ToB loop casts Ice Barrage as
 * one verb in one tick; the live lane had no such verb, so the freezer's
 * first cast was a Lua error and the room went on without it (2026-10-09,
 * watch tobmaide3 p1: "attempt to call a nil value (field 'cast_npc')").
 *
 * The two clicks a player makes, in one call: the spell's own "Cast" row
 * (drive_pointer_spell_arm, with every refusal it carries -- the magic tab not
 * shown, no target verb) and the npc's one collapsed "Cast <spell> -> <npc>"
 * row (add_world_select_row, REVCONFIG_MINIMENU_TGT_NPC), run through
 * app_minimenu_run_option as app_plugin_world_op runs an op row.  That branch
 * sends OPNPCT and then clears the selection whatever it sent, so what it
 * would send on is checked first: the armed mask must hold the npc bit (the
 * builder offers no cast row otherwise) and the copy must hold a server slot.
 * The copy is the named element, else the first of the type, as world_op.
 * Rune and level checks are the server's, as on scriptrun.
 */
static enum DriveResult
drive_pointer_cast_npc(
    struct App* app,
    int npc_type,
    int component_id,
    int want_element,
    char const** out_reason)
{
    struct UIMinimenu scratch;
    struct UIMinimenu saved;
    struct UIMinimenuPick pick;
    struct WorldEntity_NPC* npc;
    enum DriveResult result;
    int element_id = -1;
    int was_armed = 0;

    assert(app);
    assert(out_reason);
    *out_reason = NULL;
    if( !app->world )
    {
        *out_reason = "no world yet";
        return DRIVE_NOT_FOUND;
    }
    result = drive_pointer_world_element(app, DRIVE_PICK_NPC, npc_type, want_element, &element_id);
    if( result != DRIVE_OK )
    {
        *out_reason = want_element >= 0 ? "that npc copy is not in view" : "no such npc in view";
        return result;
    }
    npc = World_NpcGetByElementId(app->world, element_id, NULL);
    if( !npc || npc->server_slot < 0 )
    {
        *out_reason = "the npc holds no server slot";
        return DRIVE_NOT_FOUND;
    }
    result = drive_pointer_spell_arm(app, component_id, &was_armed, out_reason);
    if( result != DRIVE_OK )
        return result;
    if( (app->target_select.target.mask & TORIRS_TARGET_MASK_NPC) == 0 )
    {
        app_selection_clear(app);
        *out_reason = "the armed spell's target mask has no npc bit: the npc offers no cast row";
        return DRIVE_REFUSED;
    }

    memset(&pick, 0, sizeof(pick));
    pick.kind = UI_MINIMENU_PICK_NPC;
    pick.id = element_id;
    pick.secondary_id = npc->npc_id;
    pick.tertiary_id = npc->grid_position.x;
    pick.quaternary_id = npc->grid_position.z;
    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    if( !UIMinimenu_AddOption(&scratch, "", REVCONFIG_MINIMENU_TGT_NPC, 0, pick) )
    {
        app_selection_clear(app);
        *out_reason = "the scratch minimenu would not take the row";
        return DRIVE_REFUSED;
    }
    saved = *app->world_views.frame->minimenu;
    *app->world_views.frame->minimenu = scratch;
    app_minimenu_run_option(app, 0, 0, 0);
    *app->world_views.frame->minimenu = saved;
    return DRIVE_OK;
}

/*
 * USE THE ARMED SELECTION ON A WORLD COPY -- api_drive.world_use, the live
 * twin of scriptrun's d_world_use (2026-10-16).  With an item held ("Use") or
 * a spell armed ("Cast"), the real menu on any npc/loc/obj collapses to the
 * ONE row add_world_select_row builds (USEHELD_ON* / TGT_*); this runs that
 * row through app_minimenu_run_option, as app_plugin_world_op runs an op row,
 * so the driver presses the copy it named instead of projecting it, moving the
 * pointer over it and reading a menu.  It refuses where the real menu offers no
 * such row: nothing armed, or a spell whose target mask has no bit for `kind`.
 */
static enum DriveResult
drive_pointer_world_use(
    struct App* app,
    enum DrivePickKind kind,
    int id,
    int want_element,
    char const** out_reason)
{
    struct UIMinimenu scratch;
    struct UIMinimenu saved;
    struct UIMinimenuPick pick;
    struct RS_MinimenuSelection sel;
    enum DriveResult result;
    int element_id = -1;
    int use_action;
    int tgt_action;
    int mask_bit;

    assert(app);
    assert(out_reason);
    *out_reason = NULL;
    if( !app->world )
    {
        *out_reason = "no world yet";
        return DRIVE_NOT_FOUND;
    }
    if( kind == DRIVE_PICK_LOC && want_element == 0 )
        want_element = -1;
    result = drive_pointer_world_element(app, kind, id, want_element, &element_id);
    if( result != DRIVE_OK )
    {
        *out_reason = want_element >= 0 ? "that copy is not in view" : "no such copy in view";
        return result;
    }
    if( !drive_pointer_element_pressable(app, kind, element_id) )
    {
        *out_reason = "the copy is beyond the draw distance: the client does not draw it";
        return DRIVE_NOT_VISIBLE;
    }
    memset(&pick, 0, sizeof(pick));
    pick.id = element_id;
    if( kind == DRIVE_PICK_NPC )
    {
        struct WorldEntity_NPC* npc = World_NpcGetByElementId(app->world, element_id, NULL);
        if( !npc || npc->server_slot < 0 )
        {
            *out_reason = "the npc holds no server slot";
            return DRIVE_NOT_FOUND;
        }
        pick.kind = UI_MINIMENU_PICK_NPC;
        pick.secondary_id = npc->npc_id;
        pick.tertiary_id = npc->grid_position.x;
        pick.quaternary_id = npc->grid_position.z;
        use_action = REVCONFIG_MINIMENU_USEHELD_ONNPC;
        tgt_action = REVCONFIG_MINIMENU_TGT_NPC;
        mask_bit = 0x2;
    }
    else if( kind == DRIVE_PICK_LOC )
    {
        struct WorldEntity_Scenery* loc = SceneryElement_Get(app->world, element_id);
        if( !loc )
            return DRIVE_NOT_FOUND;
        pick.kind = UI_MINIMENU_PICK_SCENERY;
        pick.secondary_id = loc->loc_id;
        pick.tertiary_id = loc->grid_position.x;
        pick.quaternary_id = loc->grid_position.z;
        use_action = REVCONFIG_MINIMENU_USEHELD_ONLOC;
        tgt_action = REVCONFIG_MINIMENU_TGT_LOC;
        mask_bit = 0x4;
    }
    else if( kind == DRIVE_PICK_OBJ )
    {
        struct WorldEntity_ObjStack* stack = World_ObjStackGetByElementId(app->world, element_id);
        if( !stack )
            return DRIVE_NOT_FOUND;
        pick.kind = UI_MINIMENU_PICK_OBJ;
        pick.secondary_id = stack->obj_id;
        pick.tertiary_id = stack->grid_position.x;
        pick.quaternary_id = stack->grid_position.z;
        use_action = REVCONFIG_MINIMENU_USEHELD_ONOBJ;
        tgt_action = REVCONFIG_MINIMENU_TGT_OBJ;
        mask_bit = 0x1;
    }
    else
        return DRIVE_UNSUPPORTED;

    sel = app_minimenu_selection(app);
    UIMinimenu_Reset(&scratch);
    scratch.font_id = app->world_views.frame->minimenu->font_id;
    if( sel.mode == RS_MINIMENU_SELECT_USE_ITEM )
    {
        if( !UIMinimenu_AddOption(&scratch, "", use_action, 0, pick) )
            return DRIVE_REFUSED;
    }
    else if( sel.mode == RS_MINIMENU_SELECT_TARGET )
    {
        if( (sel.target_mask & mask_bit) == 0 )
        {
            *out_reason = "the armed spell's target mask has no bit for this kind: no cast row";
            return DRIVE_NO_ROW;
        }
        if( !UIMinimenu_AddOption(&scratch, "", tgt_action, 0, pick) )
            return DRIVE_REFUSED;
    }
    else
    {
        *out_reason = "nothing is armed: arm an item (inv_arm) or a spell (spell_arm) first";
        return DRIVE_REFUSED;
    }
    saved = *app->world_views.frame->minimenu;
    *app->world_views.frame->minimenu = scratch;
    app_minimenu_run_option(app, 0, 0, 0);
    *app->world_views.frame->minimenu = saved;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MoveTo(struct App* app, int tile_x, int tile_z)
{
    assert(app);
    if( !app_plugin_world_walk_to(app, tile_x, tile_z) )
        return DRIVE_REFUSED;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_MoveNear(struct App* app, enum DrivePickKind kind, int id)
{
    int element_id = -1;
    enum DriveResult resolved;

    assert(app);
    if( kind != DRIVE_PICK_NPC && kind != DRIVE_PICK_LOC )
        return DRIVE_UNSUPPORTED;
    /* Same type-id/element-id conversion DrivePointer_WorldOp needs: the
     * bridge routes by element id and player.walk_near was passing the
     * content type id, so it answered not_found on every target. */
    resolved = DrivePointer_ElementId(app, kind, id, &element_id);
    if( resolved != DRIVE_OK )
        return resolved;
    if( !app_plugin_world_walk_near(app, kind, element_id) )
        return DRIVE_NOT_FOUND;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_Camera(struct App* app, int yaw, int pitch, int zoom)
{
    assert(app);
    /* Mirrors src/game/content_test.c's validation+write -- see the file
     * banner. */
    if( pitch < 128 || pitch > 383 || zoom < -1000 || zoom > 10000 )
        return DRIVE_REFUSED;
    /* Render skip (app_render.c): the write below lands on world_camera at
     * once, so a skipped frame that may still be picked late must be picked
     * now, with the camera it had -- a catch-up after this would pick the
     * previous frame through the NEW camera, which no frame with skip off ever
     * does. */
    (void)App_RenderSkipCatchUp(app);
    app->world_views.frame->orbit.yaw = app->world_views.frame->world_camera.yaw = yaw & 2047;
    app->world_views.frame->orbit.pitch = app->world_views.frame->world_camera.pitch = pitch;
    app->world_views.frame->world_cam_zoom = zoom;
    app->world_views.frame->orbit.yaw_velocity = 0;
    app->world_views.frame->orbit.pitch_velocity = 0;
    RedrawRequest_Raise(&app->redraw_request);
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_CameraPose(
    struct App* app, int* out_yaw, int* out_pitch, int* out_zoom, int* out_owned)
{
    assert(app);
    assert(out_yaw);
    assert(out_pitch);
    assert(out_zoom);
    assert(out_owned);
    /* The same three fields DrivePointer_Camera writes, so a pose read here
     * and written back through it is a no-op on the next follow step. */
    *out_yaw = app->world_views.frame->orbit.yaw & 2047;
    *out_pitch = app->world_views.frame->orbit.pitch;
    *out_zoom = app->world_views.frame->world_cam_zoom;
    /* app_world_camera_follow's own early returns, in its own order: while
     * either holds, the follow step never reads the orbit angles. */
    *out_owned = !app->world_views.frame->camera_unlocked && !CamScript_IsScripted(&app->cam_script) && app->net;
    return DRIVE_OK;
}

/* ------------------------------------------------------ the camera TURN
 *
 * seam25 watched_camera_and_shots (owner, 2026-10-05: "The scripts should
 * also attempt to turn the camera, rather than snap"). DrivePointer_Camera
 * above is a SNAP: it writes the three numbers and zeroes the velocities.
 * A watched client turns instead, the way a person does: by HOLDING the
 * arrow keys through the bus a real key press takes (CmdBus_PushKey, the
 * same push torirs_touch.c's pan makes), so app_world_camera_keys reads them
 * into cam_key_* and WorldCameraOrbit_StepAngles moves the orbit at the
 * key's own impulse; zoom moves one scroll-wheel notch at a time
 * (CmdBus_PushMouseWheel, the wheel's own path, which only zooms while the
 * pointer is over the world -- a notch that changed nothing marks the zoom
 * as done rather than pushing forever).
 *
 * One call is one poll: the caller (QD.drive.camera_aim, the only caller)
 * makes it once a frame and stops when what it asked for is true.  Each
 * call holds whichever arrows still close the gap, the shortest way round,
 * and releases an arrow once the gap is inside the distance the orbit
 * coasts after a release (the velocity halves each step: about |v| units).
 * DrivePointer_CameraTurnRelease lets go of everything; the caller makes it
 * on every way out of a turn. */
enum
{
    DRIVE_TURN_KEY_LEFT = 1,
    DRIVE_TURN_KEY_RIGHT = 2,
    DRIVE_TURN_KEY_UP = 4,
    DRIVE_TURN_KEY_DOWN = 8,
    /* Inside these the pose is "there": a yaw a sixty-fourth of a turn off
     * still frames what the exact yaw frames. */
    DRIVE_TURN_YAW_SLACK = 32,
    DRIVE_TURN_PITCH_SLACK = 8,
    /* Polls, each with a client cycle behind it (the orbit steps once a cycle,
     * so a frame that ran none proves nothing), an arrow may be held with the
     * angle not moving before the angle
     * counts as against its limit (pitch is clamped by the revision's band
     * and by the terrain; a key whose push the client ignores -- a text field
     * holding focus -- looks the same). */
    DRIVE_TURN_STUCK_POLLS = 4,
};

static int g_turn_keys_held;
static int g_turn_last_yaw = -1;
static int g_turn_last_pitch = -1;
static int g_turn_last_cycle = -1;
static int g_turn_yaw_still;
static int g_turn_pitch_still;
static int g_turn_wheel_pending;
static int g_turn_wheel_zoom_before;
static int g_turn_zoom_done;

static void
drive_turn_key(struct ToriRS_CmdBus* bus, int mask, int key, int hold)
{
    assert(bus);
    if( hold && !(g_turn_keys_held & mask) )
    {
        /* A full bus leaves the mask clear, so the next poll asks again. */
        if( CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)key) )
            g_turn_keys_held |= mask;
    }
    else if( !hold && (g_turn_keys_held & mask) )
    {
        if( CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)key) )
            g_turn_keys_held &= ~mask;
    }
}

static enum DriveResult
DrivePointer_CameraTurnRelease(struct App* app)
{
    struct ToriRS_CmdBus* bus;

    assert(app);
    (void)app; /* the bus is the driver's, not the App's; NDEBUG drops the assert */
    bus = PluginDriveCore_CmdBus();
    if( bus )
    {
        drive_turn_key(bus, DRIVE_TURN_KEY_LEFT, TORIRSK_LEFT, 0);
        drive_turn_key(bus, DRIVE_TURN_KEY_RIGHT, TORIRSK_RIGHT, 0);
        drive_turn_key(bus, DRIVE_TURN_KEY_UP, TORIRSK_UP, 0);
        drive_turn_key(bus, DRIVE_TURN_KEY_DOWN, TORIRSK_DOWN, 0);
    }
    g_turn_keys_held = 0;
    g_turn_last_yaw = -1;
    g_turn_last_pitch = -1;
    g_turn_last_cycle = -1;
    g_turn_yaw_still = 0;
    g_turn_pitch_still = 0;
    g_turn_wheel_pending = 0;
    g_turn_zoom_done = 0;
    return DRIVE_OK;
}

/* One poll of a turn toward (yaw, pitch, zoom).  *out_arrived is 1 when
 * every axis is there or against its limit; the per-axis flags say which. */
static enum DriveResult
DrivePointer_CameraTurnToward(
    struct App* app,
    int yaw,
    int pitch,
    int zoom,
    int* out_yaw_arrived,
    int* out_pitch_arrived,
    int* out_zoom_arrived)
{
    struct ToriRS_CmdBus* bus;
    struct WorldCameraOrbit const* orbit;
    int yaw_gap;
    int pitch_gap;
    int yaw_coast;
    int pitch_coast;
    int yaw_arrived;
    int pitch_arrived;
    int zoom_gap;
    int wheel_step;

    assert(app);
    assert(out_yaw_arrived);
    assert(out_pitch_arrived);
    assert(out_zoom_arrived);
    /* DrivePointer_Camera's own validation, so a pose one refuses the other
     * refuses too, in both modes. */
    if( pitch < 128 || pitch > 383 || zoom < -1000 || zoom > 10000 )
        return DRIVE_REFUSED;
    /* The arrows only steer the FOLLOW camera (app_world_camera_keys turns a
     * scripted or unlocked one directly, at its own rate): a turn there is
     * not the player's turn, and the caller snaps as it always did. */
    if( app->world_views.frame->camera_unlocked || CamScript_IsScripted(&app->cam_script) || !app->net )
        return DRIVE_REFUSED;
    bus = PluginDriveCore_CmdBus();
    if( !bus )
        return DRIVE_UNSUPPORTED;

    orbit = &app->world_views.frame->orbit;
    /* Shortest way round: the gap folded into [-1024, 1023]. */
    yaw_gap = (((yaw & 2047) - (orbit->yaw & 2047) + 1024) & 2047) - 1024;
    pitch_gap = pitch - orbit->pitch;
    yaw_coast = orbit->yaw_velocity < 0 ? -orbit->yaw_velocity : orbit->yaw_velocity;
    pitch_coast = orbit->pitch_velocity < 0 ? -orbit->pitch_velocity : orbit->pitch_velocity;

    /* An angle that has not moved for DRIVE_TURN_STUCK_POLLS polls while its
     * arrow was held is against its limit. */
    if( !app->world || (int)app->world->cycle != g_turn_last_cycle )
    {
        if( (g_turn_keys_held & (DRIVE_TURN_KEY_LEFT | DRIVE_TURN_KEY_RIGHT)) &&
            (orbit->yaw & 2047) == g_turn_last_yaw )
            g_turn_yaw_still++;
        else
            g_turn_yaw_still = 0;
        if( (g_turn_keys_held & (DRIVE_TURN_KEY_UP | DRIVE_TURN_KEY_DOWN)) &&
            orbit->pitch == g_turn_last_pitch )
            g_turn_pitch_still++;
        else
            g_turn_pitch_still = 0;
        g_turn_last_yaw = orbit->yaw & 2047;
        g_turn_last_pitch = orbit->pitch;
        g_turn_last_cycle = app->world ? (int)app->world->cycle : -1;
    }

    yaw_arrived = (yaw_gap < 0 ? -yaw_gap : yaw_gap) <= DRIVE_TURN_YAW_SLACK ||
                  g_turn_yaw_still >= DRIVE_TURN_STUCK_POLLS;
    pitch_arrived = (pitch_gap < 0 ? -pitch_gap : pitch_gap) <= DRIVE_TURN_PITCH_SLACK ||
                    g_turn_pitch_still >= DRIVE_TURN_STUCK_POLLS;

    /* Right raises the yaw, left lowers it (WorldCameraOrbit_StepAngles);
     * up raises the pitch.  Held while the gap is wider than the coast. */
    drive_turn_key(bus, DRIVE_TURN_KEY_RIGHT, TORIRSK_RIGHT, !yaw_arrived && yaw_gap > yaw_coast);
    drive_turn_key(bus, DRIVE_TURN_KEY_LEFT, TORIRSK_LEFT, !yaw_arrived && yaw_gap < -yaw_coast);
    drive_turn_key(bus, DRIVE_TURN_KEY_UP, TORIRSK_UP, !pitch_arrived && pitch_gap > pitch_coast);
    drive_turn_key(bus, DRIVE_TURN_KEY_DOWN, TORIRSK_DOWN, !pitch_arrived && pitch_gap < -pitch_coast);

    /* Zoom: one wheel notch, then one poll to see it land (a push is drained
     * on the next loop iteration), then the next.  A notch that moved
     * nothing -- the band's end, or the pointer off the world -- ends the
     * zoom for this turn. */
    wheel_step = app->revconfig_profile.camera.wheel_step;
    zoom_gap = zoom - app->world_views.frame->world_cam_zoom;
    if( g_turn_wheel_pending )
    {
        g_turn_wheel_pending++;
        if( g_turn_wheel_pending > 3 )
        {
            if( app->world_views.frame->world_cam_zoom == g_turn_wheel_zoom_before )
                g_turn_zoom_done = 1;
            g_turn_wheel_pending = 0;
        }
    }
    if( !g_turn_wheel_pending && !g_turn_zoom_done && wheel_step > 0 &&
        (zoom_gap < 0 ? -zoom_gap : zoom_gap) * 2 > wheel_step )
    {
        /* The wheel zooms only with the pointer over the world (app_camera.c's
         * app_world_mouse_gate); anywhere else a notch would scroll a panel.
         * The last frame's pick point is where the pointer rests. */
        if( !app->world_views.frame->world_pickset.mouse_valid ||
            !app_world_mouse_gate(
                app, app->world_views.frame->world_pickset.mouse_x, app->world_views.frame->world_pickset.mouse_y) )
            g_turn_zoom_done = 1;
    }
    if( !g_turn_wheel_pending && !g_turn_zoom_done && wheel_step > 0 &&
        (zoom_gap < 0 ? -zoom_gap : zoom_gap) * 2 > wheel_step )
    {
        /* The wheel subtracts: a notch up (+1) brings the eye in. */
        if( CmdBus_PushMouseWheel(bus, (int16_t)(zoom_gap < 0 ? 1 : -1)) )
        {
            g_turn_wheel_pending = 1;
            g_turn_wheel_zoom_before = app->world_views.frame->world_cam_zoom;
        }
    }
    *out_yaw_arrived = yaw_arrived;
    *out_pitch_arrived = pitch_arrived;
    *out_zoom_arrived = g_turn_zoom_done || wheel_step <= 0 ||
                        (zoom_gap < 0 ? -zoom_gap : zoom_gap) * 2 <= wheel_step;
    return DRIVE_OK;
}

enum DriveResult
DrivePointer_PlayerIdle(struct App* app, int* out_idle, int* out_standing)
{
    struct WorldEntity_Player const* player;

    assert(app);
    assert(out_idle);
    assert(out_standing);
    player = drive_pointer_local_player(app);
    /* Movement idleness only (header contract): route_length == 0 AND
     * minimap.flag_tile_x < 0, checked together because they can settle a
     * tick apart. No local player synced yet reads as "not idle" rather than
     * a contract violation -- a quest test can call this before login
     * finishes the world sync. */
    *out_standing = player && player->pathing.route_length == 0 ? 1 : 0;
    *out_idle = *out_standing && app->minimap.flag_tile_x < 0 ? 1 : 0;
    return DRIVE_OK;
}

/* --------------------------------------------------------------- Lua glue */

/* "npc" / "player" / "loc" / "obj" -> enum DrivePickKind, or -1 for a typo --
 * a Lua thunk turns -1 into a raised error naming the string, the same
 * pattern torirs_plugin_drive.c's drive_symbol_kind_from_name uses. */
static int
drive_pointer_kind_from_name(char const* name)
{
    if( !strcmp(name, "npc") )
        return DRIVE_PICK_NPC;
    if( !strcmp(name, "player") )
        return DRIVE_PICK_PLAYER;
    if( !strcmp(name, "loc") )
        return DRIVE_PICK_LOC;
    if( !strcmp(name, "obj") )
        return DRIVE_PICK_OBJ;
    return -1;
}

static void
drive_pointer_push_menu_row(struct lua_State* L, struct DriveMenuRow const* row)
{
    lua_createtable(L, 0, 7);
    lua_pushinteger(L, row->action);
    lua_setfield(L, -2, "action");
    lua_pushinteger(L, row->pick_kind);
    lua_setfield(L, -2, "pick_kind");
    lua_pushinteger(L, row->target_id);
    lua_setfield(L, -2, "target_id");
    lua_pushinteger(L, row->component_id);
    lua_setfield(L, -2, "component_id");
    lua_pushinteger(L, row->slot);
    lua_setfield(L, -2, "slot");
    lua_pushinteger(L, row->centre_x);
    lua_setfield(L, -2, "centre_x");
    lua_pushinteger(L, row->centre_y);
    lua_setfield(L, -2, "centre_y");
    lua_pushstring(L, row->text);
    lua_setfield(L, -2, "text");
}

static int
lua_drive_screen_position(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int id = PluginDrive_ArgInt(L, 2);
    int kind = drive_pointer_kind_from_name(kind_name);
    int x = 0, y = 0, element_id = -1;
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.screen_position: unknown kind '%s'", kind_name);
    /* An optional third argument names ONE npc copy by its scene element:
     * without it the type's copy nearest the viewport's centre answers, which
     * is another copy whenever several share the type. */
    element_id = PluginDrive_ArgOptInt(L, 3, -1);
    if( element_id >= 0 )
    {
        if( kind != DRIVE_PICK_NPC )
            return luaL_error(L, "drive.screen_position: an element is named for npcs only");
        result = DrivePointer_NpcElementScreenPosition(app, element_id, &x, &y);
    }
    else
        result = DrivePointer_ScreenPosition(app, (enum DrivePickKind)kind, id, &x, &y, &element_id);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, y);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, element_id);
    lua_setfield(L, -2, "element_id");
    return 2;
}

/* api_drive.deck_loc_point(name[, op[, loc_id]]) -> result, {x, y,
 * element_id, points = {{x, y}, ...}}: the deck loc whose name contains
 * `name` (nil or "": any name), that offers `op` (nil: any), of type
 * `loc_id` when given (nil: any type), where its footprint is drawn, and the screen
 * centroids of its model's visible faces pushed through the hull, nearest
 * the footprint first (drive_pointer_model_points) -- the pixels its model
 * covers, to press, instead of a spiral around the deck. */
static int
lua_drive_deck_loc_point(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* name = lua_isnoneornil(L, 1) ? NULL : PluginDrive_ArgString(L, 1);
    char const* op = lua_isnoneornil(L, 2) ? NULL : PluginDrive_ArgString(L, 2);
    int loc_id = lua_isnoneornil(L, 3) ? -1 : PluginDrive_ArgInt(L, 3);
    int x = 0, y = 0, element_id = -1, view_id = 0;
    struct DriveModelPoint points[DRIVE_MODEL_POINT_CAP];
    int count = 0, faces = 0;
    int found;

    assert(app);
    if( name && name[0] == '\0' )
        name = NULL;
    if( !name && !op && loc_id < 0 )
        return luaL_error(L, "drive.deck_loc_point: a name, an op or a loc id is required");
    found = App_DeckLocScreenPosition(app, loc_id, name, op, &x, &y, &element_id, &view_id);
    if( found < 0 )
    {
        lua_pushstring(L, found == -2 ? "not_found" : "not_visible");
        lua_pushnil(L);
        return 2;
    }
    lua_pushstring(L, "ok");
    lua_createtable(L, 0, 3);
    lua_pushinteger(L, x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, y);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, element_id);
    lua_setfield(L, -2, "element_id");
    drive_pointer_model_points(app, element_id, view_id, x, y, points, DRIVE_MODEL_POINT_CAP, &count, &faces);
    lua_createtable(L, count, 0);
    for( int i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, points[i].x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, points[i].y);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "points");
    return 2;
}

/* api_drive.mouse_wheel(notch) -> result: one wheel notch (+1 up, -1 down)
 * at the pointer's current position; move the pointer there first. */
static int
lua_drive_mouse_wheel(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int notch = PluginDrive_ArgInt(L, 1);

    assert(app);
    if( notch != 1 && notch != -1 )
        return luaL_error(L, "drive.mouse_wheel: notch must be 1 or -1, got %d", notch);
    lua_pushstring(L, DriveResultName(drive_pointer_mouse_wheel(app, notch)));
    return 1;
}

static int
lua_drive_pick_holds(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int element_id = PluginDrive_ArgInt(L, 1);
    int held = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_PickHolds(app, element_id, &held);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, held);
    return 2;
}

static int
lua_drive_pick_point(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct DrivePickPoint point;
    enum DriveResult result;

    assert(app);
    memset(&point, 0, sizeof(point));
    result = DrivePointer_PickPoint(app, &point);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, 0, 7);
    lua_pushboolean(L, point.valid);
    lua_setfield(L, -2, "valid");
    lua_pushinteger(L, point.x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, point.y);
    lua_setfield(L, -2, "y");
    lua_pushinteger(L, point.view_x);
    lua_setfield(L, -2, "view_x");
    lua_pushinteger(L, point.view_y);
    lua_setfield(L, -2, "view_y");
    lua_pushinteger(L, point.view_w);
    lua_setfield(L, -2, "view_w");
    lua_pushinteger(L, point.view_h);
    lua_setfield(L, -2, "view_h");
    return 2;
}

/* api_drive.world_gate(x, y) -> ("ok", {world = bool, why = string,
 * component_id = int}). See drive_pointer_world_gate. */
static int
lua_drive_world_gate(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int x = PluginDrive_ArgInt(L, 1);
    int y = PluginDrive_ArgInt(L, 2);
    int in_world = 0;
    int component_id = -1;
    char const* why = "gate";
    enum DriveResult result;

    assert(app);
    result = drive_pointer_world_gate(app, x, y, &in_world, &why, &component_id);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, 0, 3);
    lua_pushboolean(L, in_world);
    lua_setfield(L, -2, "world");
    lua_pushstring(L, why);
    lua_setfield(L, -2, "why");
    lua_pushinteger(L, component_id);
    lua_setfield(L, -2, "component_id");
    return 2;
}

static int
lua_drive_mouse_move(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int x = PluginDrive_ArgInt(L, 1);
    int y = PluginDrive_ArgInt(L, 2);
    enum DriveResult result;

    assert(app);
    result = DrivePointer_MouseMove(app, x, y);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_mouse_button(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* button_name = PluginDrive_ArgString(L, 1);
    int down = PluginDrive_ArgInt(L, 2);
    int x = PluginDrive_ArgInt(L, 3);
    int y = PluginDrive_ArgInt(L, 4);
    int button;
    enum DriveResult result;

    assert(app);
    if( !strcmp(button_name, "left") )
        button = TORIRSM_LEFT;
    else if( !strcmp(button_name, "right") )
        button = TORIRSM_RIGHT;
    else if( !strcmp(button_name, "middle") )
        button = TORIRSM_MIDDLE;
    else
        return luaL_error(L, "drive.mouse_button: unknown button '%s'", button_name);
    result = DrivePointer_MouseButton(app, button, down, x, y);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_menu_visible(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int visible = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_MenuVisible(app, &visible);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, visible);
    return 2;
}

static int
lua_drive_menu_rows(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct DriveMenuRow rows[UITREE_MINIMENU_MAX_OPTIONS];
    int count = 0;
    enum DriveResult result;
    int i;

    assert(app);
    result = DrivePointer_MenuRows(app, rows, UITREE_MINIMENU_MAX_OPTIONS, &count);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, count, 0);
    for( i = 0; i < count; i++ )
    {
        drive_pointer_push_menu_row(L, &rows[i]);
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}

static int
lua_drive_menu_row_find(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int action = PluginDrive_ArgOptInt(L, 1, -1);
    char const* kind_name = PluginDrive_ArgString(L, 2);
    int target_id = PluginDrive_ArgInt(L, 3);
    int kind = drive_pointer_kind_from_name(kind_name);
    struct DriveMenuRow row;
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.menu_row_find: unknown kind '%s'", kind_name);
    result = DrivePointer_MenuRowFind(app, action, (enum DrivePickKind)kind, target_id, &row);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    drive_pointer_push_menu_row(L, &row);
    return 2;
}

static int
lua_drive_action_for_slot(struct lua_State* L)
{
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int slot = PluginDrive_ArgInt(L, 2);
    int kind = drive_pointer_kind_from_name(kind_name);
    int action = -1;
    enum DriveResult result;

    if( kind < 0 )
        return luaL_error(L, "drive.action_for_slot: unknown kind '%s'", kind_name);
    result = DrivePointer_ActionForSlot((enum DrivePickKind)kind, slot, &action);
    lua_pushstring(L, DriveResultName(result));
    if( result != DRIVE_OK )
    {
        lua_pushnil(L);
        return 2;
    }
    lua_pushinteger(L, action);
    return 2;
}

static int
lua_drive_world_op(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int id = PluginDrive_ArgInt(L, 2);
    int option = PluginDrive_ArgInt(L, 3);
    int kind = drive_pointer_kind_from_name(kind_name);
    int want_element = PluginDrive_ArgOptInt(L, 4, -1);
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.world_op: unknown kind '%s'", kind_name);
    result = DrivePointer_WorldOp(app, (enum DrivePickKind)kind, id, option, want_element);
    return PluginDrive_PushResult(L, result, NULL);
}

/* api_drive.world_use(kind, id, [element_id]) -> (result, detail): the armed
 * item/spell on that copy, as one menu row.  See drive_pointer_world_use. */
static int
lua_drive_world_use(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int id = PluginDrive_ArgInt(L, 2);
    int kind = drive_pointer_kind_from_name(kind_name);
    int want_element = PluginDrive_ArgOptInt(L, 3, -1);
    char const* reason = NULL;
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.world_use: unknown kind '%s'", kind_name);
    result = drive_pointer_world_use(app, (enum DrivePickKind)kind, id, want_element, &reason);
    return PluginDrive_PushResult(L, result, reason);
}

static int
lua_drive_inv_op(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int component_id = PluginDrive_ArgInt(L, 1);
    int slot = PluginDrive_ArgInt(L, 2);
    int obj_id = PluginDrive_ArgInt(L, 3);
    int count = PluginDrive_ArgInt(L, 4);
    int option = PluginDrive_ArgInt(L, 5);
    int subop = PluginDrive_ArgOptInt(L, 6, 0);
    char const* refusal = NULL;
    enum DriveResult result;

    assert(app);
    if( subop < 0 || subop > 0x100 )
        return luaL_error(L, "drive.inv_op: subop %d is not 0 (none) or a 1-based submenu entry", subop);
    result = DrivePointer_InvOp(app, component_id, slot, obj_id, count, option, subop, &refusal);
    return PluginDrive_PushResult(L, result, refusal);
}

/* api_drive.inv_arm(component_id, slot, obj_id, count) -> (result, detail).
 * use_on's phase 1, idempotent: the detail says whether an arming was already
 * live ("already armed, nothing sent") or this call took the "Use" row.  See
 * DrivePointer_InvArm for why re-arming through inv_op cannot work. */
static int
lua_drive_inv_arm(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int component_id = PluginDrive_ArgInt(L, 1);
    int slot = PluginDrive_ArgInt(L, 2);
    int obj_id = PluginDrive_ArgInt(L, 3);
    int count = PluginDrive_ArgInt(L, 4);
    int was_armed = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_InvArm(app, component_id, slot, obj_id, count, &was_armed);
    return PluginDrive_PushResult(
        L, result, was_armed ? "already armed, nothing sent" : "armed by this call");
}

/* api_drive.inv_use_on(component_id, slot, obj_id, count) -> (result, nil).
 * The clicked cell only: the armed one is already in app->target_select.obj, put there
 * by the caller's own api_drive.inv_op(..., -1).  See
 * drive_pointer_inv_use_on. */
static int
lua_drive_inv_use_on(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int component_id = PluginDrive_ArgInt(L, 1);
    int slot = PluginDrive_ArgInt(L, 2);
    int obj_id = PluginDrive_ArgInt(L, 3);
    int count = PluginDrive_ArgInt(L, 4);
    enum DriveResult result;

    assert(app);
    result = drive_pointer_inv_use_on(app, component_id, slot, obj_id, count);
    return PluginDrive_PushResult(L, result, NULL);
}

/* api_drive.inv_cast(component_id, slot, obj_id, count) -> (result, detail).
 * The backpack cell the ARMED spell is cast on; detail is the refusal
 * sentence, or nil on ok.  See drive_pointer_inv_cast. */
static int
lua_drive_inv_cast(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int component_id = PluginDrive_ArgInt(L, 1);
    int slot = PluginDrive_ArgInt(L, 2);
    int obj_id = PluginDrive_ArgInt(L, 3);
    int count = PluginDrive_ArgInt(L, 4);
    char const* reason = NULL;
    enum DriveResult result;

    assert(app);
    result = drive_pointer_inv_cast(app, component_id, slot, obj_id, count, &reason);
    return PluginDrive_PushResult(L, result, reason);
}

/* api_drive.spell_arm(component_id) -> (result, detail).  detail is
 * "already armed, nothing sent", "armed by this call: <the client's own
 * target_select.target.op>", or the refusal sentence.  See drive_pointer_spell_arm. */
static int
lua_drive_spell_arm(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int component_id = PluginDrive_ArgInt(L, 1);
    int was_armed = 0;
    char const* reason = NULL;
    char detail[160];
    enum DriveResult result;

    assert(app);
    result = drive_pointer_spell_arm(app, component_id, &was_armed, &reason);
    if( result != DRIVE_OK )
        return PluginDrive_PushResult(L, result, reason);
    if( was_armed )
        return PluginDrive_PushResult(L, result, "already armed, nothing sent");
    snprintf(detail, sizeof(detail), "armed by this call: %s", app->target_select.target.op);
    return PluginDrive_PushResult(L, result, detail);
}

/* api_drive.cast_npc(npc_type, spell_component, [element_id]) -> (result,
 * detail).  detail is the refusal sentence, or nil on ok.  See
 * drive_pointer_cast_npc. */
static int
lua_drive_cast_npc(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int npc_type = PluginDrive_ArgInt(L, 1);
    int component_id = PluginDrive_ArgInt(L, 2);
    int want_element = PluginDrive_ArgOptInt(L, 3, -1);
    char const* reason = NULL;
    enum DriveResult result;

    assert(app);
    result = drive_pointer_cast_npc(app, npc_type, component_id, want_element, &reason);
    return PluginDrive_PushResult(L, result, reason);
}

static int
lua_drive_op_available(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int id = PluginDrive_ArgInt(L, 2);
    int option = PluginDrive_ArgInt(L, 3);
    int kind = drive_pointer_kind_from_name(kind_name);
    int available = 0;
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.op_available: unknown kind '%s'", kind_name);
    result = DrivePointer_OpAvailable(app, (enum DrivePickKind)kind, id, option, &available);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, available);
    return 2;
}

static int
lua_drive_move_to(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int tile_x = PluginDrive_ArgInt(L, 1);
    int tile_z = PluginDrive_ArgInt(L, 2);
    enum DriveResult result;

    assert(app);
    result = DrivePointer_MoveTo(app, tile_x, tile_z);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_move_near(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    char const* kind_name = PluginDrive_ArgString(L, 1);
    int id = PluginDrive_ArgInt(L, 2);
    int kind = drive_pointer_kind_from_name(kind_name);
    enum DriveResult result;

    assert(app);
    if( kind < 0 )
        return luaL_error(L, "drive.move_near: unknown kind '%s'", kind_name);
    result = DrivePointer_MoveNear(app, (enum DrivePickKind)kind, id);
    return PluginDrive_PushResult(L, result, NULL);
}

static int
lua_drive_camera(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int yaw = PluginDrive_ArgInt(L, 1);
    int pitch = PluginDrive_ArgInt(L, 2);
    int zoom = PluginDrive_ArgInt(L, 3);
    enum DriveResult result;

    assert(app);
    result = DrivePointer_Camera(app, yaw, pitch, zoom);
    return PluginDrive_PushResult(L, result, NULL);
}

/* api.drive.camera_pose() -> ("ok", {yaw=, pitch=, zoom=, owned=}). */
static int
lua_drive_camera_pose(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int yaw = 0, pitch = 0, zoom = 0, owned = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_CameraPose(app, &yaw, &pitch, &zoom, &owned);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    lua_pushinteger(L, yaw);
    lua_setfield(L, -2, "yaw");
    lua_pushinteger(L, pitch);
    lua_setfield(L, -2, "pitch");
    lua_pushinteger(L, zoom);
    lua_setfield(L, -2, "zoom");
    lua_pushboolean(L, owned);
    lua_setfield(L, -2, "owned");
    return 2;
}

/* api.drive.camera_turn_toward(yaw, pitch, zoom) -> ("ok", {yaw=, pitch=,
 * zoom=, arrived=, yaw_arrived=, pitch_arrived=, zoom_arrived=}).  One poll
 * of a TURN (DrivePointer_CameraTurnToward): holds the arrows and rolls the
 * wheel a person would, once a frame.  The pose read back is the live one.
 * QD.drive.camera_aim is its only caller. */
static int
lua_drive_camera_turn_toward(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int yaw = PluginDrive_ArgInt(L, 1);
    int pitch = PluginDrive_ArgInt(L, 2);
    int zoom = PluginDrive_ArgInt(L, 3);
    int yaw_arrived = 0, pitch_arrived = 0, zoom_arrived = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_CameraTurnToward(
        app, yaw, pitch, zoom, &yaw_arrived, &pitch_arrived, &zoom_arrived);
    if( result != DRIVE_OK )
        return PluginDrive_PushResult(L, result, NULL);
    lua_pushstring(L, DriveResultName(result));
    lua_newtable(L);
    lua_pushinteger(L, app->world_views.frame->orbit.yaw & 2047);
    lua_setfield(L, -2, "yaw");
    lua_pushinteger(L, app->world_views.frame->orbit.pitch);
    lua_setfield(L, -2, "pitch");
    lua_pushinteger(L, app->world_views.frame->world_cam_zoom);
    lua_setfield(L, -2, "zoom");
    lua_pushboolean(L, yaw_arrived && pitch_arrived && zoom_arrived);
    lua_setfield(L, -2, "arrived");
    lua_pushboolean(L, yaw_arrived);
    lua_setfield(L, -2, "yaw_arrived");
    lua_pushboolean(L, pitch_arrived);
    lua_setfield(L, -2, "pitch_arrived");
    lua_pushboolean(L, zoom_arrived);
    lua_setfield(L, -2, "zoom_arrived");
    return 2;
}

/* api.drive.camera_turn_release() -> "ok".  Lets go of every arrow a turn
 * holds; made on every way out of a turn. */
static int
lua_drive_camera_turn_release(struct lua_State* L)
{
    struct App* app = PluginDrive_App();

    assert(app);
    return PluginDrive_PushResult(L, DrivePointer_CameraTurnRelease(app), NULL);
}

/* ------------------------------------------------------ the camera READ side
 *
 * seam32 cutscene_verb_and_camera_read: no test could read the camera, so a
 * quest whose cutscene set its stage and moved nothing passed every row. The
 * packet handlers in rs_gameproto_exec.c stamp every CAM_* packet into
 * app->cam_script (render/cam_script.h: CamScript_Serial + the event ring,
 * world tiles); these two verbs hand them to quest_driver/world.lua
 * (t.world.camera) and quest_driver/cutscene.lua (t.cutscene.await). */

static char const*
drive_camera_op_name(int op)
{
    switch( op )
    {
    case CAM_SCRIPT_OP_MOVETO:
        return "moveto";
    case CAM_SCRIPT_OP_LOOKAT:
        return "lookat";
    case CAM_SCRIPT_OP_SHAKE:
        return "shake";
    case CAM_SCRIPT_OP_RESET:
        return "reset";
    case CAM_SCRIPT_OP_SMOOTHRESET:
        return "smoothreset";
    case CAM_SCRIPT_OP_ROTATEBY:
        return "rotateby";
    case CAM_SCRIPT_OP_ROTATETO:
        return "rotateto";
    case CAM_SCRIPT_OP_LOOKAT_CYCLES:
        return "lookat_cycles";
    default:
        return NULL;
    }
}

static void
drive_camera_push_event(struct lua_State* L, struct CamScriptEvent const* event)
{
    assert(L);
    assert(event);
    lua_newtable(L);
    lua_pushinteger(L, event->serial);
    lua_setfield(L, -2, "serial");
    lua_pushstring(L, drive_camera_op_name(event->op));
    lua_setfield(L, -2, "op");
    lua_pushinteger(L, event->tick);
    lua_setfield(L, -2, "tick");
    if( event->op == CAM_SCRIPT_OP_MOVETO || event->op == CAM_SCRIPT_OP_LOOKAT )
    {
        lua_pushinteger(L, event->world_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, event->world_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "height");
        lua_pushinteger(L, event->rate);
        lua_setfield(L, -2, "speed");
        lua_pushinteger(L, event->rate2);
        lua_setfield(L, -2, "speed2");
    }
    else if( event->op == CAM_SCRIPT_OP_SHAKE )
    {
        lua_pushinteger(L, event->rate);
        lua_setfield(L, -2, "axis");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "amplitude");
        lua_pushinteger(L, event->rate2);
        lua_setfield(L, -2, "speed");
    }
}

/* api.drive.camera_state() -> ("ok", {x, z, level, yaw, pitch, zoom,
 * server_driven, serial, last_op, last_target = {x, z, height}}).
 *
 * x/z are the EYE's world tile (the scene-local eye plus the scene base);
 * yaw/pitch are the angles the frame is drawn with, scripted or not.
 * server_driven is CamScript_IsScripted: a MOVETO/LOOKAT arrived and neither a
 * CAM_RESET nor a scene rebuild (app_world_rebuild.c clears it) has ended it.
 * last_target is the newest MOVETO/LOOKAT still in the ring, nil if none. */
static int
lua_drive_camera_state(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct CamScript const* cam;
    int base_x = 0, base_z = 0;
    int tile_x = 0, tile_z = 0, level = 0;

    assert(app);
    cam = &app->cam_script;
    if( app->world )
    {
        base_x = app->world->_base_tile_x;
        base_z = app->world->_base_tile_z;
    }
    if( DriveUi_PlayerTile(app, &tile_x, &tile_z, &level) != DRIVE_OK )
        level = 0;

    lua_pushstring(L, DriveResultName(DRIVE_OK));
    lua_newtable(L);
    lua_pushinteger(L, (app->world_views.frame->world_camera_pos.x >> 7) + base_x);
    lua_setfield(L, -2, "x");
    lua_pushinteger(L, (app->world_views.frame->world_camera_pos.z >> 7) + base_z);
    lua_setfield(L, -2, "z");
    lua_pushinteger(L, level);
    lua_setfield(L, -2, "level");
    lua_pushinteger(L, app->world_views.frame->world_camera.yaw & 2047);
    lua_setfield(L, -2, "yaw");
    lua_pushinteger(L, app->world_views.frame->world_camera.pitch);
    lua_setfield(L, -2, "pitch");
    lua_pushinteger(L, app->world_views.frame->world_cam_zoom);
    lua_setfield(L, -2, "zoom");
    lua_pushboolean(L, CamScript_IsScripted(cam) != 0);
    lua_setfield(L, -2, "server_driven");
    lua_pushinteger(L, CamScript_Serial(cam));
    lua_setfield(L, -2, "serial");
    if( CamScript_Serial(cam) > 0 )
    {
        struct CamScriptEvent const* newest = CamScript_Event(cam, CamScript_Serial(cam));
        lua_pushstring(L, drive_camera_op_name(newest->op));
        lua_setfield(L, -2, "last_op");
    }
    /* The newest framing packet still held in the ring: a shake or a reset
     * after it does not erase where the shot was last aimed. */
    for( int serial = CamScript_Serial(cam);
         serial > 0 && serial > CamScript_Serial(cam) - CAM_SCRIPT_EVENTS;
         serial-- )
    {
        struct CamScriptEvent const* event = CamScript_Event(cam, serial);
        if( event->op != CAM_SCRIPT_OP_MOVETO && event->op != CAM_SCRIPT_OP_LOOKAT )
            continue;
        lua_newtable(L);
        lua_pushinteger(L, event->world_x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, event->world_z);
        lua_setfield(L, -2, "z");
        lua_pushinteger(L, event->height);
        lua_setfield(L, -2, "height");
        lua_pushstring(L, drive_camera_op_name(event->op));
        lua_setfield(L, -2, "op");
        lua_setfield(L, -2, "last_target");
        break;
    }
    return 2;
}

/* api.drive.camera_events(since) -> ("ok", {event...}, oldest).
 *
 * Every camera packet with serial > `since`, oldest first, each
 * {serial, op, tick, x, z, height, speed, speed2} (a shake carries axis,
 * amplitude, speed instead of a tile). `oldest` is the lowest serial the ring
 * still holds: a caller whose `since` is below oldest - 1 has lost packets
 * and must say so rather than read a gap as silence. */
static int
lua_drive_camera_events(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    struct CamScript const* cam;
    int since = PluginDrive_ArgInt(L, 1);
    int oldest;
    int index = 1;

    assert(app);
    cam = &app->cam_script;
    oldest = CamScript_Serial(cam) - CAM_SCRIPT_EVENTS + 1;
    if( oldest < 1 )
        oldest = 1;
    lua_pushstring(L, DriveResultName(DRIVE_OK));
    lua_newtable(L);
    for( int serial = since + 1 > oldest ? since + 1 : oldest; serial <= CamScript_Serial(cam); serial++ )
    {
        drive_camera_push_event(L, CamScript_Event(cam, serial));
        lua_rawseti(L, -2, index++);
    }
    lua_pushinteger(L, oldest);
    return 3;
}

/* api_drive.player_idle() -> (result, idle, standing): `standing` is the empty
 * route alone, `idle` that and no map flag. */
static int
lua_drive_player_idle(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int idle = 0;
    int standing = 0;
    enum DriveResult result;

    assert(app);
    result = DrivePointer_PlayerIdle(app, &idle, &standing);
    lua_pushstring(L, DriveResultName(result));
    lua_pushboolean(L, idle);
    lua_pushboolean(L, standing);
    return 3;
}

/* api_drive.model_points(element_id, origin_x, origin_y[, max=12]) ->
 * (result, {faces = n, {x =, y =}, ...}). The screen centroids of the
 * element's visible faces, nearest the origin first -- candidates to PROBE,
 * never pixels to press; see drive_pointer_model_points. `faces` is the
 * model's face count (0 when there is no model to read). */
static int
lua_drive_model_points(struct lua_State* L)
{
    struct App* app = PluginDrive_App();
    int element_id = PluginDrive_ArgInt(L, 1);
    int origin_x = PluginDrive_ArgInt(L, 2);
    int origin_y = PluginDrive_ArgInt(L, 3);
    int max = PluginDrive_ArgOptInt(L, 4, 12);
    struct DriveModelPoint points[DRIVE_MODEL_POINT_CAP];
    int count = 0;
    int faces = 0;
    enum DriveResult result;
    int i;

    assert(app);
    if( element_id < 0 )
        return luaL_error(L, "drive.model_points: element_id %d is not an element", element_id);
    if( max < 1 || max > DRIVE_MODEL_POINT_CAP )
        return luaL_error(L, "drive.model_points: max %d outside 1..%d", max, DRIVE_MODEL_POINT_CAP);
    result = drive_pointer_model_points(
        app, element_id, 0, origin_x, origin_y, points, max, &count, &faces);
    lua_pushstring(L, DriveResultName(result));
    lua_createtable(L, count, 1);
    lua_pushinteger(L, faces);
    lua_setfield(L, -2, "faces");
    for( i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 2);
        lua_pushinteger(L, points[i].x);
        lua_setfield(L, -2, "x");
        lua_pushinteger(L, points[i].y);
        lua_setfield(L, -2, "y");
        lua_rawseti(L, -2, i + 1);
    }
    return 2;
}


static struct LuaFn const LUA_DRIVE_POINTER_FNS[] = {
    {"screen_position", lua_drive_screen_position},
    {"deck_loc_point", lua_drive_deck_loc_point},
    {"mouse_wheel", lua_drive_mouse_wheel},
    {"pick_holds", lua_drive_pick_holds},
    {"pick_point", lua_drive_pick_point},
    {"world_gate", lua_drive_world_gate},
    {"mouse_move", lua_drive_mouse_move},
    {"mouse_button", lua_drive_mouse_button},
    {"menu_visible", lua_drive_menu_visible},
    {"menu_rows", lua_drive_menu_rows},
    {"menu_row_find", lua_drive_menu_row_find},
    {"action_for_slot", lua_drive_action_for_slot},
    {"world_op", lua_drive_world_op},
    {"world_use", lua_drive_world_use},
    {"op_available", lua_drive_op_available},
    {"inv_op", lua_drive_inv_op},
    {"inv_arm", lua_drive_inv_arm},
    {"inv_use_on", lua_drive_inv_use_on},
    {"spell_arm", lua_drive_spell_arm},
    {"cast_npc", lua_drive_cast_npc},
    {"inv_cast", lua_drive_inv_cast},
    {"move_to", lua_drive_move_to},
    {"move_near", lua_drive_move_near},
    {"camera", lua_drive_camera},
    {"camera_pose", lua_drive_camera_pose},
    {"camera_turn_toward", lua_drive_camera_turn_toward},
    {"camera_turn_release", lua_drive_camera_turn_release},
    {"camera_state", lua_drive_camera_state},
    {"camera_events", lua_drive_camera_events},
    {"player_idle", lua_drive_player_idle},
    {"model_points", lua_drive_model_points},
    {NULL, NULL},
};

void
PluginDrivePointer_RegisterLua(struct lua_State* L, void* script)
{
    assert(L);
    assert(script);
    /* A turn's arrows outlive the script that held them when it ends inside
     * the turn (a Stop, a script error): a watched client reloads the
     * quest-driver plugin at the next frame boundary, which re-registers
     * here, so the camera never keeps spinning into the next Play. */
    if( g_turn_keys_held )
        (void)DrivePointer_CameraTurnRelease(PluginDrive_App());
    PluginLua_AppendModule(L, script, LUA_DRIVE_POINTER_FNS);
}

#else /* !TORIRS_EMBED_SERVER */

/* No embedded server, no driver. The registrar stays so the module assembly
 * in torirs_plugin_drive.c needs no second spelling. */
void
PluginDrivePointer_RegisterLua(struct lua_State* L, void* script)
{
    (void)L;
    (void)script;
}

#endif /* TORIRS_EMBED_SERVER */
