/* The boats (boats.h). */
#include "game/boats.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/paint.h"
#include "game/rs_cs2_host.h"
#include "game/world_changes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw_animation.h"
#include "toridraw_math.h"
#include "world/boats.h"
#include "world/entities.h"

#include <assert.h>
#include <math.h>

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
    RS_InteractionMode_ResetView(&core->interaction_modes, view);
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
        (void)RS_InteractionMode_TakeHeld(&core->interaction_modes, spawn->id, added);
        core->boats.idle_animations[added] =
            lock_sequence(core, GameWorld_GetBoat(w, added)->config->anim_id);
        if( spawn->has_seq )
            play_boat_sequence(core, added, spawn->seq_id, spawn->seq_delay);
    }
    GameCore_HandleWorldEvents(core);
    core->picture_dirty = true;
}

/* ---- the waves ---- */

/* Its bones, whose root goes up and down. NULL: they are not here yet. */
static struct ToriDraw_Animation const*
get_loaded_skeletal_animation(
    struct GameCore const* core,
    SceneId sequence)
{
    union SceneData const* const data = sequence ? Scene_GetAsset(core->scene, sequence) : NULL;
    struct ToriDraw_Animation const* const a = data ? data->animation : NULL;

    return a && a->is_skeletal && a->skeletal && a->frame_count > 0 &&
                   a->skeletal->frame_count > 0 && a->skeletal->bone_count > 0
               ? a
               : NULL;
}

static int
get_root_height(
    struct ToriDraw_Animation const* a,
    int frame)
{
    int const last = a->skeletal->frame_count - 1;

    return -(int)lroundf(
        ToriDraw_SkeletalTrackMatrix(&a->skeletal->palette, frame > last ? last : frame, 0)[13]);
}

static void
update_boat_height(
    struct GameCore* core,
    struct Wev const* boat)
{
    double const now = GameWorld_GetBoatClock(core->world);
    struct ToriDraw_Animation const* a;

    GameWorld_SetBoatBob(core->world, boat->id, 0);
    if( boat->seq_id >= 0 && now >= boat->seq_start_cycle )
    {
        int const frame = (int)(now - boat->seq_start_cycle);

        a = get_loaded_skeletal_animation(core, core->boats.single_animations[boat->id]);
        if( !a )
            return;
        if( frame < a->frame_count )
        {
            GameWorld_SetBoatBob(core->world, boat->id, get_root_height(a, frame));
            return;
        }
        GameWorld_EndBoatSequence(core->world, boat->id);
    }
    a = get_loaded_skeletal_animation(core, core->boats.idle_animations[boat->id]);
    if( a )
        GameWorld_SetBoatBob(
            core->world,
            boat->id,
            get_root_height(a, (int)(now - boat->anim_start_cycle) % a->frame_count));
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

/* The locs that packets changed are not of the grid itself. */
static int
list_changed_loc_models(
    struct GameCore* core,
    int view,
    int* out)
{
    struct World const* const deck = GameWorld_GetMap(core->world, view);
    struct WorldEntity_Scenery const* loc;
    int count = 0;

    for( int at = -1; (loc = GameWorld_NextLoc(deck, &at)); )
    {
        struct EntityModel const* const look =
            loc->runtime_spawn
                ? EntityModels_FindModel(&core->world->entity_models, loc->element_id)
                : NULL;

        if( look && out )
            out[count] = look->number | WORLD_PAINTER_ENTITY;
        count += look != NULL;
    }
    return count;
}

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
        core->scene, core->dynamic_group, &look->thing, look->shown_asset, &still, &place);
    return look->thing;
}

static void
create_boat_footprint(
    struct GameCore* core,
    struct Wev const* boat)
{
    int const view = boat->id;
    int const count = PainterMap_ListIds(core->painter_maps[view], NULL);
    int const changed = list_changed_loc_models(core, view, NULL);
    int* const things =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(count + changed + 1) * sizeof(*things));
    int shown = 0;
    bool waits = false;

    assert(things);
    GameCore_InvalidateBoatFootprint(core, view); /* one that waited for a loc */
    (void)PainterMap_ListIds(core->painter_maps[view], things);
    (void)list_changed_loc_models(core, view, things + count);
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

/* ---- where ---- */

/* Those that float on this map, and theirs. */
static void
calculate_deck_positions(
    struct GameCore* core,
    int view,
    struct PictureDeck const* on)
{
    struct GameWorld* const w = core->world;
    struct Wev const* boat;

    for( int i = 0; (boat = GameWorld_GetBoatInView(w, view, i)); i++ )
    {
        struct World const* const map = GameWorld_GetMap(w, boat->id);
        struct PictureDeck* const deck = &core->picture.decks[boat->id];
        float const height = boat->flattened ? 0.01f : 1.0f;
        int const down = boat->flattened ? -1200 : 0;
        struct WevDeckBox box;
        int x = 0;
        int z = 0;

        if( !GameWorld_HasMap(w, boat->id) )
            continue;
        GameWorld_GetDeckBounds(w, boat->id, &box);
        Wev_ParentFromDeck(&box, 0, 0, &x, &z); /* its corner, on the map that it is on */
        *deck = (struct PictureDeck){
            .parent = view,
            .origin_x = map->_base_tile_x * 128,
            .origin_z = map->_base_tile_z * 128,
            .yaw = (on->yaw + box.angle) & 0x7ff,
            .height_scale = on->height_scale * height,
        };
        deck->x = on->x + ((x * ToriDraw_Cos(on->yaw) + z * ToriDraw_Sin(on->yaw)) >> 16);
        deck->z = on->z + ((z * ToriDraw_Cos(on->yaw) - x * ToriDraw_Sin(on->yaw)) >> 16);
        deck->y = on->y +
                  (int)(on->height_scale * ((float)(boat->y + boat->bob_y) + height * (float)down));
        calculate_deck_positions(core, boat->id, deck);
    }
}

void
GameCore_UpdateDeckPositions(struct GameCore* core)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct PictureDeck const root = { .x = map->_base_tile_x * 128,
                                      .z = map->_base_tile_z * 128,
                                      .height_scale = 1.0f };

    calculate_deck_positions(core, WORLDVIEW_ROOT, &root);
}
