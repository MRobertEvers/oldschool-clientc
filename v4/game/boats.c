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
    struct Wev* boat,
    int seq,
    int delay)
{
    SceneId* const once = &core->boats.single_animations[boat->id];

    if( *once )
        Scene_UnlockAsset(core->scene, *once);
    *once = lock_sequence(core, seq);
    boat->seq_id = seq;
    boat->seq_delay = delay;
    boat->seq_start_cycle = core->world->boats.clock + delay;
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
    while( Wevs_ViewListCount(&core->world->boats, view) > 0 )
        GameCore_RemoveBoat(core, Wevs_ViewListAt(&core->world->boats, view, 0)->id);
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
    struct Wevs* const boats = &w->boats;
    int const view = WorldviewRegistry_Active(&w->views);
    int gone[WORLDVIEW_MAX];
    int gone_count = 0;
    int base_x;
    int base_z;

    if( info->count > Wevs_ViewListCount(boats, view) )
    {
        TORIRS_LOG(
            "world: %d boats moved, and there are %d\n",
            info->count,
            Wevs_ViewListCount(boats, view));
        return;
    }
    for( int i = 0; i < Wevs_ViewListCount(boats, view); i++ )
    {
        struct Wev* const boat = Wevs_ViewListAt(boats, view, i);
        struct PktWevUpdate const* const up = i < info->count ? &info->updates[i] : NULL;

        if( !up || up->op == PKT_WEV_OP_DESPAWN )
        {
            gone[gone_count++] = boat->id;
            continue;
        }
        if( up->op == PKT_WEV_OP_ENQUEUE || up->op == PKT_WEV_OP_SNAP )
            Wev_ApplyMove(
                boat, up->dx, up->dy, up->dz, up->dangle, up->op == PKT_WEV_OP_SNAP, boats->clock);
        if( up->has_op_mask )
            boat->op_mask = (unsigned)up->op_mask;
        if( up->has_seq )
            play_boat_sequence(core, boat, up->seq_id, up->seq_delay);
    }
    for( int i = 0; i < gone_count; i++ )
        GameCore_RemoveBoat(core, gone[i]);
    for( int i = 0; i < info->spawn_count; i++ )
    {
        struct PktWevSpawn const* const boat = &info->spawns[i];
        struct WevConfigTable const* const types = Configs_BoatTypes(core->configs);
        int const same = WorldviewRegistry_SlotForWire(&w->views, boat->id);
        int added;

        if( same > WORLDVIEW_ROOT )
            GameCore_RemoveBoat(core, same);
        if( !WevConfigTable_Has(types, boat->config_id) )
        {
            TORIRS_LOG("world: a boat of type %d, which the cache has not\n", boat->config_id);
            continue;
        }
        added = GameWorld_AddDeckView(w, boat->id, boat->size_x_tiles, boat->size_z_tiles);
        if( added < 0 )
            continue;
        /* Its place counts from the corner of the map that the server speaks of. */
        GameWorld_GetServerBase(w, view, &base_x, &base_z);
        Wevs_Spawn(
            boats,
            added,
            view,
            WevConfigTable_Get(types, boat->config_id),
            boat->config_id,
            base_x * 128 + boat->x,
            base_z * 128 + boat->z,
            boat->angle,
            boat->priority_group,
            (unsigned)boat->op_mask)
            ->parent_level = w->views.views[added].parent_level;
        (void)RS_InteractionMode_TakeHeld(&core->interaction_modes, boat->id, added);
        core->boats.idle_animations[added] =
            lock_sequence(core, Wevs_Get(boats, added)->config->anim_id);
        if( boat->has_seq )
            play_boat_sequence(core, Wevs_Get(boats, added), boat->seq_id, boat->seq_delay);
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
    struct Wev* boat)
{
    double const now = core->world->boats.clock;
    struct ToriDraw_Animation const* a;

    boat->bob_y = 0;
    if( boat->seq_id >= 0 && now >= boat->seq_start_cycle )
    {
        int const frame = (int)(now - boat->seq_start_cycle);

        a = get_loaded_skeletal_animation(core, core->boats.single_animations[boat->id]);
        if( !a )
            return;
        if( frame < a->frame_count )
        {
            boat->bob_y = get_root_height(a, frame);
            return;
        }
        boat->seq_id = -1;
        boat->anim_start_cycle = now;
    }
    a = get_loaded_skeletal_animation(core, core->boats.idle_animations[boat->id]);
    if( a )
        boat->bob_y = get_root_height(a, (int)(now - boat->anim_start_cycle) % a->frame_count);
}

void
GameCore_StepBoats(struct GameCore* core)
{
    struct Wevs* const boats = &core->world->boats;

    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( Wevs_IsLive(boats, view) )
            update_boat_height(core, Wevs_Get(boats, view));
}

/* ---- which are drawn, and how ---- */

static bool
has_menu_option(struct ToriRS_Npctype const* type)
{
    for( int i = 0; i < 5; i++ )
        if( type->actions[i][0] )
            return true;
    return false;
}

static struct WevActorFootprint
make_actor_footprint(
    struct GameWorld const* w,
    struct WorldEntityFacet_ViewPlacement const* at,
    struct WorldEntityFacet_DrawPosition const* drawn,
    int size)
{
    int x = (int)drawn->x;
    int z = (int)drawn->z;

    GameWorld_DeckToRootPosition(w, at->view_id, &x, &z);
    return (struct WevActorFootprint){ w->root->_base_tile_x * 128 + x,
                                       w->root->_base_tile_z * 128 + z,
                                       size > 0 ? size : 1 };
}

/* A small boat may not hide anybody whom the player may want: it lies flat then. */
static int
list_actor_footprints(
    struct GameCore* core,
    struct WevActorFootprint* out)
{
    struct GameWorld const* const w = core->world;
    struct WorldEntity_Player const* p;
    struct WorldEntity_NPC const* n;
    int count = 0;

    for( int at = -1; (p = GameWorld_NextPlayer(w, &at)); )
        out[count++] = make_actor_footprint(w, &p->view_placement, &p->draw_position, 1);
    for( int at = -1; (n = GameWorld_NextNpc(w, &at)); )
        if( !n->multinpc_hidden && has_menu_option(Configs_Npc(core->configs, n->npc_id)) )
            out[count++] = make_actor_footprint(w, &n->view_placement, &n->draw_position, n->size);
    return count;
}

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
    struct World const* const deck = GameWorld_GetMap(core->world, view);
    int const count = PainterMap_ListIds(core->painter_maps[view], deck, NULL);
    int const changed = list_changed_loc_models(core, view, NULL);
    int* const things =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(count + changed + 1) * sizeof(*things));
    int shown = 0;
    bool waits = false;

    assert(things);
    GameCore_InvalidateBoatFootprint(core, view); /* one that waited for a loc */
    (void)PainterMap_ListIds(core->painter_maps[view], deck, things);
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
    int const aboard = Wevs_AboardView(&w->boats);
    struct WevActorFootprint* actors = NULL;
    int count = 0;

    if( Wevs_ViewListCount(&w->boats, WORLDVIEW_ROOT) == 0 )
        return;
    if( Wevs_ActorOverlapWanted(&w->boats, aboard) )
    {
        size_t const most =
            (size_t)(w->root->entities.player.count + w->root->entities.npc.count + 1);

        actors = ToriMem_Alloc(ToriMem_Scene(), most * sizeof(*actors));
        assert(actors);
        count = list_actor_footprints(core, actors);
    }
    Wevs_SelectRenderStates(&w->boats, aboard, core->cs2->world_entity_draw_limit, actors, count);
    ToriMem_Free(ToriMem_Scene(), actors);
    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( Wevs_IsLive(&w->boats, view) && w->boats.wevs[view].flattened &&
            !core->boats.footprint_is_valid[view] && GameWorld_HasMap(w, view) )
            create_boat_footprint(core, &w->boats.wevs[view]);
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

    for( int i = 0; i < Wevs_ViewListCount(&w->boats, view); i++ )
    {
        struct Wev const* const boat = Wevs_ViewListAt(&w->boats, view, i);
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
