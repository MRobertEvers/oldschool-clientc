/*
 * The picture: the Painter lists what is seen of World, those of it that move
 * are posed, and the CommandList is whole (picture.h).
 */
#include "game/paint.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "game/scene_loads.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "sailing/boats.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "settings/settings.h"
#include "toridraw_scene.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"
#include "world/map/heightmap.h"
#include "world/sequence_timing.h"

#include <assert.h>

/* An actor who is faded so far. */
#define GONE 255

struct SceneRendererNeeds
GameCore_GetSceneNeeds(struct GameCore const* core)
{
    struct RendererFeatures const* const renderer = &core->features.renderer;

    return core->host->renderer_commands
               ? (struct SceneRendererNeeds){ renderer->needs_uploads, renderer->vertex_maker }
               : (struct SceneRendererNeeds){ 0 };
}

void
GameCore_CreateScene(struct GameCore* core)
{
    struct GameHost const* const host = core->host;

    assert(!core->scene);
    core->scene = Scene_New(
        host->renderer_commands,
        GameCore_GetSceneNeeds(core),
        host->mixer_commands,
        core->revision->profile.memory.model_scratch,
        RevisionRules_CacheLimits(&core->revision->profile).scene_bytes);
    core->dynamic_group = Scene_BeginGroup(core->scene, SCENE_GROUP_DYNAMIC, NULL);
    Scene_EndGroup(core->scene, core->dynamic_group);
    Scene_ShowGroup(core->scene, core->dynamic_group);
    core->world_paint_order = painter_buffer_new();
    GameCore_ResetCamera(core);
}

int
GameCore_StartSceneTasks(struct GameCore* core)
{
    struct ToriRS_Task* load;
    struct EntityModelUnused unused;
    int count = 0;

    if( !core->scene )
        return 0;
    while( EntityModels_TakeUnused(&core->world->entity_models, &unused) )
        if( unused.is_instance )
            Scene_RemoveInstance(core->scene, unused.id);
        else
            Scene_UnlockAsset(core->scene, unused.id);
    for( ; (load = SceneLoads_CreateNextTask(core->scene, Configs_Provider(core->configs)));
         count++ )
        GameCoreScheduler_StartTask(core->scheduler, load);
    return count;
}

/* ---- how entities look ---- */

static void
show_if_ready(
    struct GameCore* core,
    SceneId asset)
{
    union SceneData const* const filled = Scene_GetAsset(core->scene, asset);

    if( filled )
        EntityModels_ShowLoaded(
            &core->world->entity_models,
            asset,
            filled->posable_model.height,
            filled->posable_model.reach);
}

void
GameCore_SetEntityModel(
    struct GameCore* core,
    int entity,
    int asset)
{
    EntityModels_RequestModel(&core->world->entity_models, entity, asset);
    if( asset )
        show_if_ready(core, asset);
}

/* What Scene has filled since the last picture. */
static void
show_ready_models(struct GameCore* core)
{
    SceneId asset;

    while( (asset = Scene_TakeReadyModel(core->scene)) )
        show_if_ready(core, asset);
}

/* ---- the world in the picture ---- */

/* What the revision says of the graphics that actors wear (revconfig/README.md, actor_spotanims):
 * is each of them one model with the actor? */
static bool
are_worn_graphics_merged(struct GameCore const* core)
{
    return core->revision->actor_spotanims == TORIRS_ACTOR_SPOTANIMS_MERGED ||
           (core->revision->actor_spotanims == TORIRS_ACTOR_SPOTANIMS_SEPARATE_WITH_DEPTH &&
            !core->features.renderer.has_depth_test);
}

/* How far one sees: a setting, which scripts write too; before that, the revision's. */
static int
get_draw_distance(struct GameCore* core)
{
    int const chosen = Settings_GetDrawDistance(core->settings);

    return chosen > 0 ? chosen : ToriRS_Features_PainterDrawDistance(&core->rules.features);
}

static struct WorldPainterView
make_painter_view(struct GameCore* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct WorldPainterView view = {
        .eye = GameCore_GetPictureCamera(core),
        .steady_eye = { core->camera.steady, core->camera.eye },
        .is_cutscene = CamScript_IsScripted(&core->camera.server) != 0,
        .width = core->picture.world_entry.w,
        .height = core->picture.world_entry.h,
        .distance = get_draw_distance(core),
        .projectiles_on_all_levels =
            core->rules.features.projectile_model == TORIRS_PROJECTILE_MODEL_REV239,
        .hides_roofs = Settings_AreRoofsHidden(core->settings),
        .boats = core->world,
        .boat_footprints = core->boats.footprints,
        .merges_worn_graphics = are_worn_graphics_merged(core),
        .has_depth_test = core->features.renderer.has_depth_test,
        .has_player = player != NULL,
    };

    if( player )
    {
        view.player_x = (int)player->draw_position.x;
        view.player_z = (int)player->draw_position.z;
        GameWorld_DeckToRootPosition(
            core->world, player->view_placement.view_id, &view.player_x, &view.player_z);
        view.player_level = GameWorld_GetPlayerLevel(core->world);
        view.is_on_boat = player->view_placement.view_id != WORLDVIEW_ROOT;
    }
    return view;
}

/* How high the sequence lifts him. (An action 0 is none, as in v3.) */
int
GameCore_GetSequenceHeight(
    struct GameCore* core,
    struct WorldEntityFacet_Animation const* anim)
{
    int const seq =
        GameWorld_IsActionPlaying(anim) ? anim->primary.anim_id : anim->secondary.anim_id;

    return seq >= 0 ? Configs_Seq(core->configs, seq)->vertical_offset : 0;
}

static struct ScenePose
make_actor_pose(
    struct WorldEntityFacet_Animation const* anim,
    struct WorldEntityFacet_IdleAnimations const* idle)
{
    bool const acts = GameWorld_IsActionPlaying(anim);

    return (struct ScenePose){
        .action_sequence = acts ? anim->primary.anim_id : -1,
        .action_frame = anim->primary.frame,
        .base_sequence = anim->secondary.anim_id,
        .base_frame = anim->secondary.frame,
        .base_is_walk = anim->secondary.anim_id != idle->readyanim,
    };
}

/* What the server has said of his colours for now. */
static void
add_tint_and_fade(
    struct GameCore* core,
    struct ScenePose* pose,
    struct WorldEntityTint const* tint,
    struct WorldEntityTransparency const* fade)
{
    int const cycle = GameWorld_GetRootMap(core->world)->cycle;

    if( WorldEntityTint_Active(tint, cycle) )
        pose->tint =
            (struct SceneTint){ tint->hue, tint->saturation, tint->lightness, tint->weight };
    pose->fade = GameWorld_UpdateTransparency(core->world, fade);
}

/* A graphic plays its sequence from when it began, over and over. */
static struct ScenePose
make_spotanim_pose(
    struct GameCore* core,
    int graphic,
    int cycles)
{
    int const seq = graphic >= 0 ? Configs_Spotanim(core->configs, graphic)->seq : -1;

    return (struct ScenePose){
        .action_sequence = -1,
        .base_sequence = seq,
        .base_frame = seq >= 0 ? SequenceTiming_FindFrame(
                                     &Configs_Seq(core->configs, seq)->info,
                                     cycles > 0 ? (uint64_t)cycles : 0,
                                     true)
                               : 0,
    };
}

/* On the ground of the map that he is on; `level`: that of a deck, where each has his own. */
static struct ToriDraw_Position
get_actor_position(
    struct GameCore* core,
    int view,
    struct WorldEntityFacet_DrawPosition const* at,
    int yaw,
    int level,
    struct WorldEntityFacet_Animation const* anim)
{
    struct ToriDraw_Position place = { .x = (int)at->x, .z = (int)at->z, .yaw = yaw };

    if( view == WORLDVIEW_ROOT )
        level = GameWorld_GetPlayerLevel(core->world);
    place.y = Ground_GetHeight(GameWorld_GetMap(core->world, view), place.x, place.z, level) -
              GameCore_GetSequenceHeight(core, anim);
    return place;
}

/* Where more players are in view than the revision's low memory mode allows ([detail]
 * crowd_players), another player who only stands there is drawn without graphics, and in 2004
 * without moving. */
static bool
is_idle_in_crowd(
    struct GameCore const* core,
    struct WorldEntity_Player const* player)
{
    int const most = core->revision->lowmem.crowd_players;
    struct WorldEntity_Player const* const me = GameWorld_LocalPlayer(core->world);
    int const cycle = (int)core->world->cycle;
    bool const wears_loc = player->loc_merge_id >= 0 && cycle >= player->loc_start_cycle &&
                           cycle < player->loc_stop_cycle;

    return most > 0 && player != me && !wears_loc &&
           GameWorld_CountPlayers(core->world) - (me ? 1 : 0) > most &&
           player->animation.secondary.anim_id == (int)player->idle_animations.readyanim;
}

/* Where it stands and what it does now. False: whoever changes a loc poses it itself (it stands
 * still). */
static bool
get_entity_pose(
    struct GameCore* core,
    struct PaintedEntity const* where,
    struct ScenePose* pose,
    struct ToriDraw_Position* place)
{
    struct World const* const map = GameWorld_GetMap(core->world, where->view);
    struct WorldEntityFacet_EntitySpotanims const* graphics = NULL;

    *pose = (struct ScenePose){ .action_sequence = -1, .base_sequence = -1 };
    if( where->kind == ENTITY_MODEL_PLAYER )
    {
        struct WorldEntity_Player const* const p =
            GameWorld_GetPlayer(core->world, where->pool_index);
        struct WorldEntityFacet_Animation const* const anim =
            GameWorld_GetDrawnAnimation(&p->animation, &p->freeze);

        if( !core->revision->lowmem.crowd_idle_static || !is_idle_in_crowd(core, p) )
            *pose = make_actor_pose(anim, &p->idle_animations);
        add_tint_and_fade(core, pose, &p->tint, &p->transparency);
        *place = get_actor_position(
            core, where->view, &p->draw_position, p->orientation.yaw, p->grid_position.level, anim);
        graphics = &p->spotanims;
    }
    else if( where->kind == ENTITY_MODEL_NPC )
    {
        struct WorldEntity_NPC const* const n = GameWorld_GetNpc(core->world, where->pool_index);
        struct WorldEntityFacet_Animation const* const anim =
            GameWorld_GetDrawnAnimation(&n->animation, &n->freeze);

        *pose = make_actor_pose(anim, &n->idle_animations);
        add_tint_and_fade(core, pose, &n->tint, &n->transparency);
        *place = get_actor_position(
            core,
            where->view,
            &n->draw_position,
            n->orientation.yaw,
            where->view != WORLDVIEW_ROOT ? GameWorld_GetDeckLevel(core->world, where->view) : 0,
            anim);
        graphics = &n->spotanims;
    }
    else if( where->kind == ENTITY_MODEL_ITEM )
    {
        struct WorldEntity_ObjStack const* const item = GameWorld_GetItem(map, where->pool_index);

        *place = (struct ToriDraw_Position){ .x = item->grid_position.x * 128 + 64,
                                             .y = Ground_GetItemHeight(map, item),
                                             .z = item->grid_position.z * 128 + 64 };
    }
    else if( where->kind == ENTITY_MODEL_PROJECTILE )
    {
        struct WorldEntity_Projectile const* const shot =
            GameWorld_GetProjectile(core->world, where->pool_index);

        *place = (struct ToriDraw_Position){
            .x = (int)shot->x,
            .y = (int)shot->y,
            .z = (int)shot->z,
            .pitch = shot->orientation.pitch,
            .yaw = shot->orientation.yaw,
        };
        *pose = make_spotanim_pose(core, shot->spotanim_id, shot->cycle - shot->t1 + 1);
    }
    else if( where->kind == ENTITY_MODEL_SPOTANIM )
    {
        struct WorldEntity_Spotanim const* const g = GameWorld_GetGraphic(map, where->pool_index);

        *place = (struct ToriDraw_Position){
            .x = (int)g->draw_position.x,
            .y = (int)g->draw_position.y,
            .z = (int)g->draw_position.z,
            .yaw = g->orientation.yaw,
        };
        *pose = make_spotanim_pose(core, g->spotanim_id, g->active_cycle);
    }
    else
        return false;
    if( where->worn >= 0 )
    {
        struct WorldEntityFacet_EntitySpotanim const* const g = &graphics->items[where->worn];

        *pose = make_spotanim_pose(core, g->id, 0);
        pose->base_frame = g->frame;
        place->y -= g->height;
    }
    return true;
}

struct ToriDraw_Model const*
GameCore_PoseEntity(
    struct GameCore* core,
    struct EntityModel* look,
    struct PaintedEntity const* where)
{
    struct World const* const map = GameWorld_GetMap(core->world, where->view);
    struct ScenePose pose;
    struct ToriDraw_Position place;

    /* Nothing yet; or the renderer has lost everything, and is just told again. */
    if( !look->shown_asset || !Scene_GetAsset(core->scene, look->shown_asset) )
        return NULL;
    if( where->kind == ENTITY_MODEL_PLAYER && where->worn >= 0 &&
        is_idle_in_crowd(core, GameWorld_GetPlayer(core->world, where->pool_index)) )
        return NULL;
    if( get_entity_pose(core, where, &pose, &place) )
    {
        place.x += map->_base_tile_x * 128;
        place.z += map->_base_tile_z * 128;
    }
    else if( where->kind == ENTITY_MODEL_LOC )
        GameCore_PoseLoc(core, look, &pose, &place);
    else
    {
        assert(where->kind == ENTITY_MODEL_ARROW);
        place = (struct ToriDraw_Position){
            .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw
        };
        GameCore_PosePluginObject(core, look->entity, &pose);
    }
    if( pose.fade >= GONE )
        return NULL; /* what he wears is still there */
    return Scene_ShowPosedModel(
        core->scene, core->dynamic_group, &look->instance, look->shown_asset, &pose, &place);
}

/* Poses the graphics that this actor wears, who is posed already, and makes one model of them all.
 * Returns the instance that shows it. */
static SceneId
merge_worn_graphics(
    struct GameCore* core,
    SceneId actor,
    struct PaintedEntity const* where)
{
    struct WorldEntityFacet_EntitySpotanims const* const graphics =
        where->kind == ENTITY_MODEL_PLAYER
            ? &GameWorld_GetPlayer(core->world, where->pool_index)->spotanims
            : &GameWorld_GetNpc(core->world, where->pool_index)->spotanims;
    int const cycle = GameWorld_GetRootMap(core->world)->cycle;
    SceneId posed[WORLD_SPOTANIM_SLOT_MAX];
    int count = 0;

    for( int i = 0; i < graphics->count; i++ )
    {
        struct WorldEntityFacet_EntitySpotanim const* const graphic = &graphics->items[i];
        struct PaintedEntity const worn = { where->kind, where->pool_index, i, where->view };
        struct EntityModel* const look =
            graphic->element_id > 0 && GameWorld_IsWornGraphicPlaying(graphic, cycle)
                ? EntityModels_FindModel(&core->world->entity_models, graphic->element_id)
                : NULL;

        if( look && GameCore_PoseEntity(core, look, &worn) )
            posed[count++] = look->instance;
    }
    return Scene_MergePosedInstances(core->scene, actor, posed, count);
}

/* Those of the list that move: each is posed only now, for it is seen; and it goes by its SceneId
 * from here on. */
static void
pose_visible_entities(struct GameCore* core)
{
    bool const merges = are_worn_graphics_merged(core);

    for( int i = 0; i < core->world_paint_order->command_count; i++ )
    {
        int32_t* const id = &core->world_paint_order->commands[i]._element_id;
        struct PaintedEntity where;
        struct EntityModel* look;

        if( *id < 0 || !(*id & WORLD_PAINTER_ENTITY) )
            continue;
        look = EntityModels_FindByNumber(&core->world->entity_models, *id & ~WORLD_PAINTER_ENTITY);
        where = WorldPainter_GetPaintedEntity(core->painter, look);
        *id = GameCore_PoseEntity(core, look, &where)
                  ? look->instance
                  : 0; /* its first sequence may not be here yet */
        if( merges && *id && where.worn < 0 &&
            (where.kind == ENTITY_MODEL_PLAYER || where.kind == ENTITY_MODEL_NPC) )
            *id = merge_worn_graphics(core, *id, &where);
    }
}

/* CAM_SKYBOX. */
void
GameCore_SetSky(
    struct GameCore* core,
    int model)
{
    if( core->requested_sky && core->requested_sky != core->shown_sky )
        Scene_UnlockAsset(core->scene, core->requested_sky);
    core->requested_sky = model >= 0 ? Scene_LockAsset(core->scene, SCENE_MODEL, model) : 0;
    if( core->requested_sky && core->requested_sky == core->shown_sky )
        Scene_UnlockAsset(core->scene, core->requested_sky); /* one lock for both */
    core->picture_dirty = true;
}

/* The one before stays until the wanted one is here. */
static void
update_sky(struct GameCore* core)
{
    SceneId const wanted = core->requested_sky;
    union SceneData const* sky;

    if( wanted != core->shown_sky &&
        (!wanted || Scene_GetAsset(core->scene, wanted) || Scene_IsMissing(core->scene, wanted)) )
    {
        if( core->shown_sky )
            Scene_UnlockAsset(core->scene, core->shown_sky);
        core->shown_sky = wanted;
    }
    sky = core->shown_sky ? Scene_GetAsset(core->scene, core->shown_sky) : NULL;
    if( sky )
        core->picture.v3_frame.skybox = sky->model;
}

static void
paint_world(
    struct GameCore* core,
    struct World const* map)
{
    struct Picture* const picture = &core->picture;
    struct WorldPainterView view = make_painter_view(core);
    struct WorldPictureCamera const* const eye = &view.eye;

    show_ready_models(core);
    view.deck_maps = core->painter_maps;
    GameCore_AddHelmArrows(core, &view);
    GameCore_PlacePluginObjects(core, &view);
    GameCore_SelectVisibleBoats(core);
    WorldPainter_BuildPaintOrder(
        core->painter,
        map,
        core->painter_maps[WORLDVIEW_ROOT]->grid,
        &core->world->entity_models,
        &view,
        core->world_paint_order);
    pose_visible_entities(core);
    SailingBoat_CalculateDeckPositions(core->world, core->picture.decks);
    ToriRS_FrameSetWorld(
        &picture->v3_frame, NULL, NULL, &eye->camera, eye->pos.x, eye->pos.y, eye->pos.z);
    update_sky(core);
    picture->has_depth_test = core->has_depth_test;
    picture->world_order = core->world_paint_order;
    picture->zone_x = map->_base_tile_x >> 3;
    picture->zone_z = map->_base_tile_z >> 3;
    picture->zone_count_per_side = map->_scene_size >> 3;
    picture->player_zone_x = picture->zone_x + (view.player_x >> 10);
    picture->player_zone_z = picture->zone_z + (view.player_z >> 10);
}

static bool
can_draw_world(struct GameCore const* core)
{
    return core->scene && core->painter_maps[WORLDVIEW_ROOT] &&
           core->picture.world_entry.kind == UITREE_EMIT_WORLD && !GameCore_IsWorldHidden(core);
}

/* After a teleport nothing of the new map can be seen for some frames. The real client's last
 * picture stands on the screen then, for as long as it takes. Here the interface goes on, so it is
 * the world that is kept: v3's rule says when (render/viewport_blank.h), and the renderer does it.
 * v3's is black after ten seconds, so it is told no time. An instance may have other zones at the
 * same place, so it is kept for each. */
static struct ViewportBlankFrame
make_viewport_frame(struct GameCore const* core)
{
    struct WorldAsk const* const wanted = GameWorld_GetRequestedMap(core->world, WORLDVIEW_ROOT);
    struct WorldAsk const* const map = GameWorld_GetCurrentMap(core->world, WORLDVIEW_ROOT);
    bool const is_drawn = can_draw_world(core);

    return (struct ViewportBlankFrame){
        .viewport = core->picture.world_entry.kind == UITREE_EMIT_WORLD,
        .world = is_drawn,
        .blanked = !is_drawn,
        .ends = wanted && map &&
                (wanted->kind == WORLD_BUILD_INSTANCE || map->kind == WORLD_BUILD_INSTANCE ||
                 GameCore_WouldWorldBeHidden(core)),
        .world_id = (uint32_t)core->map_loading.views[WORLDVIEW_ROOT].current_number + 1,
    };
}

/* v3's keeps the first picture after the wish. Until the new map is put in the player may turn the
 * camera for some frames more, so here each of them is kept over the one before. Without a world
 * and with nothing kept, as in a login, its place is black: that is DRAW too. */
static enum ToriRS_WorldHoldOp
choose_world_hold(
    struct GameCore* core,
    struct ViewportBlankFrame const* frame)
{
    enum ToriRS_WorldHoldOp const op = ViewportBlank_Step(&core->last_world_picture, frame);

    if( frame->world )
        return frame->ends ? TORIRS_WORLD_HOLD_KEEP : op;
    return frame->viewport ? TORIRS_WORLD_HOLD_DRAW : op;
}

bool
GameCore_NeedsPictureBeforeMap(struct GameCore const* core)
{
    struct ViewportBlankFrame const frame = make_viewport_frame(core);

    /* Without a clock what is near is there in the same frame. */
    return !core->config.frame_locked && ViewportBlank_Owed(&core->last_world_picture, &frame);
}

void
GameCore_PaintPicture(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    bool const has_map = core->scene && core->painter_maps[WORLDVIEW_ROOT];
    struct ViewportBlankFrame const held = make_viewport_frame(core);

    /* After a logout the last picture of the game stands until the title can be drawn, as in v3. */
    if( !core->starting && Title_IsOpen(&core->title) && !Title_IsShown(&core->title) )
    {
        core->was_painted = false;
        return;
    }
    core->was_painted = core->picture_dirty ||
                        ViewportBlank_Owed(&core->last_world_picture, &held) ||
                        core->entries.world_map || /* that glides and flashes by itself */
                        core->loading_box.shown != GameCore_NeedsLoadingBox(core);
    core->picture_dirty = false;
    if( !core->was_painted )
        return;
    picture->width = core->config.canvas_width;
    picture->height = core->config.canvas_height;
    picture->loading_percent = core->loading_percent;
    picture->loading_text = core->loading_text[0] ? core->loading_text : NULL;
    picture->world_order = NULL;
    picture->ground_mark_count = 0;
    GameCore_CollectPluginRequests(core);
    ToriRS_FrameInit(&picture->v3_frame);
    ToriRS_FrameSetCanvas(&picture->v3_frame, picture->width, picture->height);
    if( picture->interface_list )
        ToriRS_FrameSetEmitBuffer(&picture->v3_frame, picture->interface_list);
    else if( has_map )
        ToriRS_FrameSetEmit(&picture->v3_frame, &picture->world_entry, 1);
    if( held.world )
        paint_world(core, GameWorld_GetRootMap(core->world));
    ToriRS_FrameSetWorldHold(&picture->v3_frame, choose_world_hold(core, &held));
    if( core->scene )
    {
        GameCore_InstallFontIcons(core);
        GameCore_PaintMiniMap(core);
        GameCore_PaintWorldMap(core);
        GameCore_PaintOverlays(core); /* the Painter has marked who stands where */
        GameCore_PaintPluginsOverInterface(core);
        GameCore_PaintLoadingBox(core);
    }
}
