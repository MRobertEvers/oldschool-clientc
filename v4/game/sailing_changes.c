#include "game/sailing_changes.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/rs_cs2_host.h"
#include "game/rs_interaction_mode.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "playerdata/menu_options.h"
#include "playerdata/variables.h"
#include "revision/revision.h"
#include "sailing/boats.h"
#include "scene/scene.h"
#include "session/session.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>

/* ---- they come and go ---- */

static SceneId
lock_sequence(
    struct GameCore* core,
    int id)
{
    return id > 0 ? Scene_LockAsset(core->scene, SCENE_ANIMATION, id) : 0;
}

/* Once; then it rocks again. -1: that it plays now ends. */
static void
play_boat_sequence(
    struct GameCore* core,
    int view,
    int seq,
    int delay)
{
    SceneId* const once = &core->boats.single_animations[view];

    if( *once )
        Scene_UnlockAsset(core->scene, *once);
    *once = lock_sequence(core, seq);
    GameWorld_PlayBoatSequence(core->world, view, seq, delay);
}

void
GameCore_InvalidateBoatFootprint(
    struct GameCore* core,
    int view)
{
    if( core->boats.footprints[view] )
        Scene_RemoveInstance(core->scene, core->boats.footprints[view]);
    core->boats.footprints[view] = 0;
    core->boats.footprint_is_valid[view] = false;
}

static void
release_boat_assets(
    struct GameCore* core,
    int view)
{
    struct Boats* const boats = &core->boats;

    if( boats->idle_animations[view] )
        Scene_UnlockAsset(core->scene, boats->idle_animations[view]);
    if( boats->single_animations[view] )
        Scene_UnlockAsset(core->scene, boats->single_animations[view]);
    boats->idle_animations[view] = boats->single_animations[view] = 0;
    GameCore_InvalidateBoatFootprint(core, view);
}

void
GameCore_ReleaseBoatAssets(struct GameCore* core)
{
    for( int view = 0; view < WORLDVIEW_MAX; view++ )
        release_boat_assets(core, view);
}

void
GameCore_RemoveBoat(
    struct GameCore* core,
    int view)
{
    struct Wev const* carried;

    while( (carried = GameWorld_GetBoatInView(core->world, view, 0)) )
        GameCore_RemoveBoat(core, carried->id);
    GameCore_CancelMapLoading(core, view);
    GameCore_ReleaseZones(core, view);
    GameCore_ClearPendingLocs(core, view);
    release_boat_assets(core, view);
    GameWorld_RemoveBoat(core->world, view);
    MapLoading_RemoveView(&core->map_loading, view);
    PlayerData_ResetInteractionModesOfView(core->player_data, view);
}

/* The boats of the view, in the order in which they came; those past the count have gone. */
void
GameCore_ApplyBoatInfo(
    struct GameCore* core,
    struct PktWorldEntityInfo const* info)
{
    struct GameWorld* const w = core->world;
    int const view = GameWorld_GetPacketView(w);
    struct Wev const* boat;
    int gone[WORLDVIEW_MAX];
    int gone_count = 0;

    if( info->count > GameWorld_CountBoatsInView(w, view) )
    {
        TORIRS_LOG(
            "world: %d boats moved, and there are %d\n",
            info->count,
            GameWorld_CountBoatsInView(w, view));
        return;
    }
    for( int i = 0; (boat = GameWorld_GetBoatInView(w, view, i)); i++ )
    {
        struct PktWevUpdate const* const up = i < info->count ? &info->updates[i] : NULL;

        if( !up || up->op == PKT_WEV_OP_DESPAWN )
        {
            gone[gone_count++] = boat->id;
            continue;
        }
        if( up->op == PKT_WEV_OP_ENQUEUE || up->op == PKT_WEV_OP_SNAP )
            GameWorld_MoveBoat(
                w,
                boat->id,
                &(struct BoatMove){
                    up->dx, up->dy, up->dz, up->dangle, up->op == PKT_WEV_OP_SNAP });
        if( up->has_op_mask )
            GameWorld_SetBoatOps(w, boat->id, up->op_mask);
        if( up->has_seq )
            play_boat_sequence(core, boat->id, up->seq_id, up->seq_delay);
    }
    for( int i = 0; i < gone_count; i++ )
        GameCore_RemoveBoat(core, gone[i]);
    for( int i = 0; i < info->spawn_count; i++ )
    {
        struct PktWevSpawn const* const spawn = &info->spawns[i];
        struct WevConfigTable const* const types = Configs_BoatTypes(core->configs);
        int const same = GameWorld_FindViewOfBoat(w, spawn->id);
        int added;

        if( same > WORLDVIEW_ROOT )
            GameCore_RemoveBoat(core, same);
        if( !WevConfigTable_Has(types, spawn->config_id) )
        {
            TORIRS_LOG("world: a boat of type %d, which the cache has not\n", spawn->config_id);
            continue;
        }
        added = GameWorld_AddBoat(
            w,
            &(struct NewBoat){ .id = spawn->id,
                               .size_x = spawn->size_x_tiles,
                               .size_z = spawn->size_z_tiles,
                               .type = WevConfigTable_Get(types, spawn->config_id),
                               .type_id = spawn->config_id,
                               .x = spawn->x,
                               .z = spawn->z,
                               .angle = spawn->angle,
                               .priority_group = spawn->priority_group,
                               .op_mask = spawn->op_mask });
        if( added < 0 )
            continue;
        PlayerData_ApplyKeptInteractionModes(core->player_data, spawn->id, added);
        core->boats.idle_animations[added] =
            lock_sequence(core, GameWorld_GetBoat(w, added)->config->anim_id);
        if( spawn->has_seq )
            play_boat_sequence(core, added, spawn->seq_id, spawn->seq_delay);
    }
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
}

/* ---- the waves ---- */

/* NULL: it has none, or it is not loaded yet. */
static struct ToriDraw_Animation const*
find_loaded_animation(
    struct GameCore const* core,
    SceneId id)
{
    union SceneData const* const data = id ? Scene_GetAsset(core->scene, id) : NULL;

    return data ? data->animation : NULL;
}

static void
update_boat_height(
    struct GameCore* core,
    struct Wev const* boat)
{
    int const view = boat->id;
    int height;

    while( !SailingBoat_CalculateBob(
        boat,
        GameWorld_GetBoatClock(core->world),
        find_loaded_animation(core, core->boats.single_animations[view]),
        find_loaded_animation(core, core->boats.idle_animations[view]),
        &height) )
        GameWorld_EndBoatSequence(core->world, view);
    GameWorld_SetBoatBob(core->world, view, height);
}

void
GameCore_StepBoats(struct GameCore* core)
{
    struct Wev const* boat;

    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( (boat = GameWorld_GetBoat(core->world, view)) )
            update_boat_height(core, boat);
}

/* ---- which are drawn, and how ---- */

/* A loc that plays a sequence, or was changed: its thing, as it is before the sequence begins, as
 * in v3. 0: there is none. `*waits`: not yet. */
static SceneId
get_still_instance(
    struct GameCore* core,
    struct EntityModel* look,
    bool* waits)
{
    struct ScenePose const still = { .action_sequence = -1, .base_sequence = -1 };
    struct ToriDraw_Position const place = {
        .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw
    };

    union SceneData const* const body =
        look->requested_asset ? Scene_GetAsset(core->scene, look->requested_asset) : NULL;

    *waits |=
        look->requested_asset && !body && !Scene_IsMissing(core->scene, look->requested_asset);
    if( !body )
        return 0;
    assert(look->shown_asset == look->requested_asset);
    (void)Scene_ShowPosedModel(
        core->scene, core->dynamic_group, &look->instance, look->shown_asset, &still, &place);
    return look->instance;
}

static void
create_boat_footprint(
    struct GameCore* core,
    struct Wev const* boat)
{
    int const view = boat->id;
    int const count = PainterMap_ListIds(core->painter_maps[view], NULL);
    int const changed = SailingBoat_ListChangedLocs(core->world, view, NULL);
    int* const things =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(count + changed + 1) * sizeof(*things));
    int shown = 0;
    bool waits = false;

    assert(things);
    GameCore_InvalidateBoatFootprint(core, view); /* one that waited for a loc */
    (void)PainterMap_ListIds(core->painter_maps[view], things);
    (void)SailingBoat_ListChangedLocs(core->world, view, things + count);
    for( int i = count; i < count + changed; i++ )
        things[i] |= WORLD_PAINTER_ENTITY;
    for( int i = 0; i < count + changed; i++ )
    {
        struct EntityModel* const look =
            things[i] & WORLD_PAINTER_ENTITY
                ? EntityModels_FindByNumber(
                      &core->world->entity_models, things[i] & ~WORLD_PAINTER_ENTITY)
                : NULL;

        int const thing = look ? get_still_instance(core, look, &waits) : things[i];

        if( thing )
            things[shown++] = thing;
    }
    core->boats.footprints[view] =
        Scene_AddFootprint(core->scene, core->dynamic_group, things, shown, boat->config->flat_hsl);
    core->boats.footprint_is_valid[view] = !waits;
    ToriMem_Free(ToriMem_Scene(), things);
}

void
GameCore_SelectVisibleBoats(struct GameCore* core)
{
    struct GameWorld* const w = core->world;
    struct Wev const* boat;

    GameWorld_SelectFlatBoats(w, core->cs2->world_entity_draw_limit);
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( (boat = GameWorld_GetBoat(w, view)) && boat->flattened &&
            !core->boats.footprint_is_valid[view] && GameWorld_HasMap(w, view) )
            create_boat_footprint(core, boat);
}

/* ---- the helm ---- */

/* The boat that the local player is on. NULL: none. */
static struct Wev const*
find_boarded_boat(struct GameCore* core)
{
    return GameWorld_GetBoat(core->world, GameWorld_GetPlayerBoat(core->world));
}

static bool
can_steer(struct GameCore* core)
{
    return SailingHelm_CanSteer(
        &core->sailing_helm, PlayerData_GetVarps(core->player_data), find_boarded_boat(core));
}

bool
GameCore_FindHeadingAtPoint(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading)
{
    struct UITreeEmitDesc const* const view = &core->picture.world_entry;
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldPictureCamera eye;

    if( view->kind != UITREE_EMIT_WORLD || !can_steer(core) )
        return false;
    eye = GameCore_GetPictureCamera(core);
    return SailingHelm_FindHeading(
        find_boarded_boat(core),
        &(struct SailingHelmView){ .camera = &eye.camera,
                                   .eye = &eye.pos,
                                   .x = view->x,
                                   .y = view->y,
                                   .width = view->w,
                                   .height = view->h,
                                   .corner_x = map->_base_tile_x * 128,
                                   .corner_z = map->_base_tile_z * 128 },
        x,
        y,
        out_heading);
}

void
GameCore_SendHeading(
    struct GameCore* core,
    int heading)
{
    if( !can_steer(core) )
        return;
    SESSION_SEND(
        core->session,
        net_out_set_heading(net->rev, net->opcode_cipher, buf, sizeof(buf), heading));
    SailingHelm_SetSelectedHeading(&core->sailing_helm, heading, core->step_count);
    core->picture_dirty = true;
}

static void
add_arrow(
    struct GameCore* core,
    struct WorldPainterView* view,
    struct SailingArrow const* arrow)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    int* const entity = &core->boats.arrows[arrow->which];
    struct EntityModel* look =
        *entity ? EntityModels_FindModel(&core->world->entity_models, *entity) : NULL;

    if( !look )
    {
        *entity = GameWorld_NewEntityId(core->world);
        GameCore_SetEntityModel(
            core, *entity, Scene_LockAsset(core->scene, SCENE_MODEL, arrow->model));
        look = EntityModels_FindModel(&core->world->entity_models, *entity);
    }
    look->x = arrow->x;
    look->y = arrow->y;
    look->z = arrow->z;
    look->yaw = arrow->yaw;
    view->arrows[view->arrow_count++] =
        (struct WorldPainterArrow){ .entity = *entity,
                                    .x = arrow->x - map->_base_tile_x * 128,
                                    .z = arrow->z - map->_base_tile_z * 128,
                                    .level = arrow->level };
}

void
GameCore_AddHelmArrows(
    struct GameCore* core,
    struct WorldPainterView* view)
{
    struct SailingArrow arrows[RS_SAILING_HUD_ARROWS];
    int const count = SailingHelm_ListArrows(
        &core->sailing_helm,
        PlayerData_GetVarps(core->player_data),
        find_boarded_boat(core),
        &view->eye.camera,
        view->height,
        core->step_count,
        arrows);

    for( int i = 0; i < count; i++ )
        add_arrow(core, view, &arrows[i]);
}
