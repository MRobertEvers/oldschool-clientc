/*
 * The picture: the Painter lists what is seen of World, those of it that move
 * are posed, and the CommandList is whole (picture.h).
 */
#include "game/paint.h"

#include "configs/configs.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "mem/torirs_mem.h"
#include "painter/drawn_map.h"
#include "painter/world_painter.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "toridraw_scene.h"
#include "world/game_world.h"
#include "world/map/heightmap.h"

#include <assert.h>

/* Of assets that nothing shows, so many bytes stay for the next one who asks. */
#define SCENE_KEEPS (16u << 20)
/* An actor who is faded so far. */
#define GONE 255

struct SceneNeeds
GameCore_SceneNeeds(struct GameCore const* core)
{
    struct RendererFeatures const* const renderer = &core->features.renderer;

    return core->host->renderer_commands
               ? (struct SceneNeeds){ renderer->uploads, renderer->vertex_maker }
               : (struct SceneNeeds){ 0 };
}

void
GameCore_OpenScene(struct GameCore* core)
{
    struct GameHost const* const host = core->host;

    assert(!core->scene);
    core->scene = Scene_New(
        Configs_Provider(core->configs),
        host->renderer_commands,
        GameCore_SceneNeeds(core),
        host->mixer_commands,
        core->revision->profile.memory.model_scratch,
        SCENE_KEEPS);
    core->movers = Scene_GroupBegin(core->scene, SCENE_MOVING, NULL);
    Scene_GroupEnd(core->scene, core->movers);
    Scene_GroupShow(core->scene, core->movers);
    core->listed = painter_buffer_new();
    GameCamera_Reset(&core->camera, &core->rules.camera);
}

int
GameCore_StartLoads(struct GameCore* core)
{
    struct ToriRS_Task* load;
    struct LookUnused unused;
    int count = 0;

    if( !core->scene )
        return 0;
    while( Looks_NextUnused(&core->world->looks, &unused) )
        if( unused.thing )
            Scene_Remove(core->scene, unused.id);
        else
            Scene_Unlock(core->scene, unused.id);
    for( ; (load = Scene_NextLoad(core->scene)); count++ )
        GameCoreScheduler_Start(core->scheduler, load);
    return count;
}

/* ---- how entities look ---- */

static void
show_filled(
    struct GameCore* core,
    SceneId asset)
{
    union SceneData const* const filled = Scene_Get(core->scene, asset);

    if( filled )
        Looks_ShowFilled(&core->world->looks, asset, filled->body.height, filled->body.reach);
}

void
GameCore_SetLook(
    struct GameCore* core,
    int entity,
    int asset)
{
    Looks_SetWanted(&core->world->looks, entity, asset);
    if( asset )
        show_filled(core, asset);
}

/* What Scene has filled since the last picture. */
static void
show_all_filled(struct GameCore* core)
{
    SceneId asset;

    while( (asset = Scene_NextFilledModel(core->scene)) )
        show_filled(core, asset);
}

/* ---- the world in the picture ---- */

/* How far one sees: a setting, which scripts write too; before that, the revision's. */
static int
draw_distance(struct GameCore* core)
{
    int const set =
        RS_CS2Host_GetOption(core->cs2, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_DRAW_DISTANCE);

    return set >= TORIRS_PAINTER_DRAW_DISTANCE_MIN && set <= TORIRS_PAINTER_DRAW_DISTANCE_MAX
               ? set
               : ToriRS_Features_PainterDrawDistance(&core->rules.features);
}

static struct WorldPainterView
view_of(struct GameCore* core)
{
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(core->world);
    struct WorldPainterView view = {
        .eye = GameCore_PictureCamera(core),
        .still = { core->camera.still, core->camera.eye },
        .by_server = CamScript_IsScripted(&core->camera.server) != 0,
        .width = core->picture.view.w,
        .height = core->picture.view.h,
        .distance = draw_distance(core),
        .shots_of_all_levels =
            core->rules.features.projectile_model == TORIRS_PROJECTILE_MODEL_REV239,
        .hides_roofs =
            RS_CS2Host_GetOption(core->cs2, RS_CS2_OPTION_GAME, RS_CS2_GAMEOPTION_HIDE_ROOFS) != 0,
        .boats = core->world,
        .flat_boats = core->boats.patch,
        .depth = core->features.renderer.tests_depth,
        .has_player = player != NULL,
    };

    if( player )
    {
        view.player_x = (int)player->draw_position.x;
        view.player_z = (int)player->draw_position.z;
        GameWorld_DeckToMap(
            core->world, player->view_placement.view_id, &view.player_x, &view.player_z);
        view.player_level = GameWorld_PlayerFloor(core->world);
        view.aboard = player->view_placement.view_id != WORLDVIEW_ROOT;
    }
    return view;
}

/* How high the sequence lifts him. (An action 0 is none, as in v3.) */
int
GameCore_SequenceHeight(
    struct GameCore* core,
    struct WorldEntityFacet_Animation const* anim)
{
    int const seq = anim->primary.anim_id > 0 && anim->primary.delay == 0 ? anim->primary.anim_id
                                                                          : anim->secondary.anim_id;

    return seq >= 0 ? Configs_Seq(core->configs, seq)->vertical_offset : 0;
}

static struct ScenePose
actor_pose(
    struct WorldEntityFacet_Animation const* anim,
    struct WorldEntityFacet_IdleAnimations const* idle)
{
    bool const acts = anim->primary.anim_id > 0 && anim->primary.delay == 0;

    return (struct ScenePose){
        .action = acts ? anim->primary.anim_id : -1,
        .action_frame = anim->primary.frame,
        .move = anim->secondary.anim_id,
        .move_frame = anim->secondary.frame,
        .walks = anim->secondary.anim_id != idle->readyanim,
    };
}

/* What the server has said of his colours for now. */
static void
colour_pose(
    struct GameCore* core,
    struct ScenePose* pose,
    struct WorldEntityTint const* tint,
    struct WorldEntityTransparency* fade)
{
    int const cycle = core->world->root->cycle;

    if( WorldEntityTint_Active(tint, cycle) )
        pose->tint =
            (struct SceneTint){ tint->hue, tint->saturation, tint->lightness, tint->weight };
    pose->fade = WorldEntityTransparency_Alpha(fade, cycle);
}

/* A graphic plays its sequence from when it began, over and over. */
static struct ScenePose
graphic_pose(
    struct GameCore* core,
    int graphic,
    int cycles)
{
    int const seq = graphic >= 0 ? Configs_Spotanim(core->configs, graphic)->seq : -1;

    return (struct ScenePose){
        .action = -1,
        .move = seq,
        .move_frame = seq >= 0 ? GameCore_SequenceFrameAt(
                                     &Configs_Seq(core->configs, seq)->info,
                                     cycles > 0 ? (uint64_t)cycles : 0,
                                     true)
                               : 0,
    };
}

/* On the ground of the map that he is on; `level`: that of a deck, where each has his own. */
static struct ToriDraw_Position
actor_place(
    struct GameCore* core,
    struct WorldLook const* look,
    struct WorldEntityFacet_DrawPosition const* at,
    int yaw,
    int level,
    struct WorldEntityFacet_Animation const* anim)
{
    struct ToriDraw_Position place = { .x = (int)at->x, .z = (int)at->z, .yaw = yaw };

    if( look->view == WORLDVIEW_ROOT )
        level = GameWorld_PlayerFloor(core->world);
    place.y = World_HeightAt(core->world->views.views[look->view].world, place.x, place.z, level) -
              GameCore_SequenceHeight(core, anim);
    return place;
}

/* Where it stands and what it does now. False: whoever changes a loc poses it itself (it stands
 * still). */
static bool
pose_of(
    struct GameCore* core,
    struct WorldLook const* look,
    struct ScenePose* pose,
    struct ToriDraw_Position* place)
{
    struct World const* const map = core->world->views.views[look->view].world;
    struct World_EntityList const* const actors = &core->world->root->entities;
    struct WorldEntityFacet_EntitySpotanims const* graphics = NULL;

    *pose = (struct ScenePose){ .action = -1, .move = -1 };
    if( look->of == LOOK_OF_PLAYER )
    {
        struct WorldEntity_Player* const p = World_EntityPoolGet(&actors->player, look->at);
        struct WorldEntityFacet_Animation const* const anim =
            World_EntityDrawnAnimation(&p->animation, &p->freeze);

        *pose = actor_pose(anim, &p->idle_animations);
        colour_pose(core, pose, &p->tint, &p->transparency);
        *place = actor_place(
            core, look, &p->draw_position, p->orientation.yaw, p->grid_position.level, anim);
        graphics = &p->spotanims;
    }
    else if( look->of == LOOK_OF_NPC )
    {
        struct WorldEntity_NPC* const n = World_EntityPoolGet(&actors->npc, look->at);
        struct WorldEntityFacet_Animation const* const anim =
            World_EntityDrawnAnimation(&n->animation, &n->freeze);

        *pose = actor_pose(anim, &n->idle_animations);
        colour_pose(core, pose, &n->tint, &n->transparency);
        *place = actor_place(
            core,
            look,
            &n->draw_position,
            n->orientation.yaw,
            look->view != WORLDVIEW_ROOT ? GameWorld_DeckLevel(core->world, look->view) : 0,
            anim);
        graphics = &n->spotanims;
    }
    else if( look->of == LOOK_OF_ITEM )
    {
        struct WorldEntity_ObjStack const* const item =
            World_EntityPoolGet(&map->entities.obj_stack, look->at);
        int const x = item->grid_position.x;
        int const z = item->grid_position.z;
        int const level = item->grid_position.level;

        *place = (struct ToriDraw_Position){ .x = x * 128 + 64, .z = z * 128 + 64 };
        place->y =
            World_HeightAt(map, place->x, place->z, level) - World_ObjRaiseGet(map, x, z, level);
    }
    else if( look->of == LOOK_OF_PROJECTILE )
    {
        struct WorldEntity_Projectile const* const shot =
            World_EntityPoolGet(&actors->projectile, look->at);

        *place = (struct ToriDraw_Position){
            .x = (int)shot->x,
            .y = (int)shot->y,
            .z = (int)shot->z,
            .pitch = shot->orientation.pitch,
            .yaw = shot->orientation.yaw,
        };
        *pose = graphic_pose(core, shot->spotanim_id, shot->cycle - shot->t1 + 1);
    }
    else if( look->of == LOOK_OF_GRAPHIC )
    {
        struct WorldEntity_Spotanim const* const g =
            World_EntityPoolGet(&map->entities.spotanim, look->at);

        *place = (struct ToriDraw_Position){
            .x = (int)g->draw_position.x,
            .y = (int)g->draw_position.y,
            .z = (int)g->draw_position.z,
            .yaw = g->orientation.yaw,
        };
        *pose = graphic_pose(core, g->spotanim_id, g->active_cycle);
    }
    else
        return false;
    if( look->worn >= 0 )
    {
        struct WorldEntityFacet_EntitySpotanim const* const g = &graphics->items[look->worn];

        *pose = graphic_pose(core, g->id, 0);
        pose->move_frame = g->frame;
        place->y -= g->height;
    }
    return true;
}

struct ToriDraw_Model const*
GameCore_PoseEntity(
    struct GameCore* core,
    struct WorldLook* look)
{
    struct World const* const map = core->world->views.views[look->view].world;
    struct ScenePose pose;
    struct ToriDraw_Position place;

    /* Nothing yet; or the renderer has lost everything, and is just told again. */
    if( !look->shown || !Scene_Get(core->scene, look->shown) )
        return NULL;
    if( pose_of(core, look, &pose, &place) )
    {
        place.x += map->_base_tile_x * 128;
        place.z += map->_base_tile_z * 128;
    }
    else if( look->of == LOOK_OF_LOC )
        GameCore_PoseLoc(core, look, &pose, &place);
    else
    {
        assert(look->of == LOOK_OF_ARROW);
        place = (struct ToriDraw_Position){
            .x = look->x, .y = look->y, .z = look->z, .yaw = look->yaw
        };
        GameCore_PosePluginObject(core, look->entity, &pose);
    }
    if( pose.fade >= GONE )
        return NULL; /* what he wears is still there */
    return Scene_ShowBody(core->scene, core->movers, &look->thing, look->shown, &pose, &place);
}

/* Those of the list that move: each is posed only now, for it is seen; and it goes by its SceneId
 * from here on. */
static void
pose_listed(struct GameCore* core)
{
    for( int i = 0; i < core->listed->command_count; i++ )
    {
        int32_t* const id = &core->listed->commands[i]._element_id;
        struct WorldLook* look;

        if( *id < 0 || !(*id & WORLD_PAINTER_ENTITY) )
            continue;
        look = Looks_ByNumber(&core->world->looks, *id & ~WORLD_PAINTER_ENTITY);
        *id = GameCore_PoseEntity(core, look) ? look->thing
                                              : 0; /* its first sequence may not be here yet */
    }
}

/* CAM_SKYBOX. */
void
GameCore_SetSky(
    struct GameCore* core,
    int model)
{
    if( core->sky_wanted && core->sky_wanted != core->sky_shown )
        Scene_Unlock(core->scene, core->sky_wanted);
    core->sky_wanted = model >= 0 ? Scene_Lock(core->scene, SCENE_MODEL, model) : 0;
    if( core->sky_wanted && core->sky_wanted == core->sky_shown )
        Scene_Unlock(core->scene, core->sky_wanted); /* one lock for both */
    core->seen_changed = true;
}

/* The one before stays until the wanted one is here. */
static void
show_sky(struct GameCore* core)
{
    SceneId const wanted = core->sky_wanted;
    union SceneData const* sky;

    if( wanted != core->sky_shown &&
        (!wanted || Scene_Get(core->scene, wanted) || Scene_IsMissing(core->scene, wanted)) )
    {
        if( core->sky_shown )
            Scene_Unlock(core->scene, core->sky_shown);
        core->sky_shown = wanted;
    }
    sky = core->sky_shown ? Scene_Get(core->scene, core->sky_shown) : NULL;
    if( sky )
        core->picture.frame.skybox = sky->model;
}

static void
paint_world(
    struct GameCore* core,
    struct World* map)
{
    struct Picture* const picture = &core->picture;
    struct WorldPainterView view = view_of(core);
    struct WorldPictureCamera const* const eye = &view.eye;

    show_all_filled(core);
    view.drawn = core->drawn;
    GameCore_PutArrows(core, &view);
    GameCore_PutPluginObjects(core, &view);
    GameCore_SelectVisibleBoats(core);
    WorldPainter_Paint(
        map, core->drawn[WORLDVIEW_ROOT]->grid, &core->world->looks, &view, core->listed);
    pose_listed(core);
    GameCore_PlaceDecks(core);
    ToriRS_FrameSetWorld(
        &picture->frame, NULL, NULL, &eye->camera, eye->pos.x, eye->pos.y, eye->pos.z);
    show_sky(core);
    picture->with_depth = core->with_depth;
    picture->world = core->listed;
    picture->zone_x = map->_base_tile_x >> 3;
    picture->zone_z = map->_base_tile_z >> 3;
    picture->zones = map->_scene_size >> 3;
    picture->player_zone_x = picture->zone_x + (view.player_x >> 10);
    picture->player_zone_z = picture->zone_z + (view.player_z >> 10);
}

static bool
draws_world(struct GameCore const* core)
{
    return core->scene && core->drawn[WORLDVIEW_ROOT] &&
           core->picture.view.kind == UITREE_EMIT_WORLD && !GameCore_IsWorldAwaited(core);
}

/* After a teleport nothing of the new map can be seen for some frames. The real client's last
 * picture stands on the screen then, for as long as it takes. Here the interface goes on, so it is
 * the world that is kept: v3's rule says when (render/viewport_blank.h), and the renderer does it.
 * v3's is black after ten seconds, so it is told no time. An instance may have other zones at the
 * same place, so it is kept for each. */
static struct ViewportBlankFrame
held_world_frame(struct GameCore const* core)
{
    struct WorldAsk const* const wanted = GameWorld_RequestedMap(core->world, WORLDVIEW_ROOT);
    struct WorldAsk const* const map = GameWorld_MapInUse(core->world, WORLDVIEW_ROOT);
    bool const is_drawn = draws_world(core);

    return (struct ViewportBlankFrame){
        .viewport = core->picture.view.kind == UITREE_EMIT_WORLD,
        .world = is_drawn,
        .blanked = !is_drawn,
        .ends = wanted && map &&
                (wanted->kind == WORLD_BUILD_INSTANCE || map->kind == WORLD_BUILD_INSTANCE ||
                 GameCore_WillWorldBeAwaited(core)),
        .world_id = (uint32_t)core->maps.views[WORLDVIEW_ROOT].in_use + 1,
    };
}

/* v3's keeps the first picture after the wish. Until the new map is put in the player may turn the
 * camera for some frames more, so here each of them is kept over the one before. Without a world
 * and with nothing kept, as in a login, its place is black: that is DRAW too. */
static enum ToriRS_WorldHoldOp
hold_world(
    struct GameCore* core,
    struct ViewportBlankFrame const* frame)
{
    enum ToriRS_WorldHoldOp const op = ViewportBlank_Step(&core->held_world, frame);

    if( frame->world )
        return frame->ends ? TORIRS_WORLD_HOLD_KEEP : op;
    return frame->viewport ? TORIRS_WORLD_HOLD_DRAW : op;
}

bool
GameCore_IsLastPictureOwed(struct GameCore const* core)
{
    struct ViewportBlankFrame const frame = held_world_frame(core);

    /* Without a clock what is near is there in the same frame. */
    return !core->config.frame_locked && ViewportBlank_Owed(&core->held_world, &frame);
}

void
GameCore_Paint(struct GameCore* core)
{
    struct Picture* const picture = &core->picture;
    bool const has_map = core->scene && core->drawn[WORLDVIEW_ROOT];
    struct ViewportBlankFrame const held = held_world_frame(core);

    /* After a logout the last picture of the game stands until the title can be drawn, as in v3. */
    if( !core->starting && Title_IsOpen(&core->title) && !Title_IsShown(&core->title) )
    {
        core->painted = false;
        return;
    }
    core->painted = core->seen_changed || ViewportBlank_Owed(&core->held_world, &held) ||
                    core->entries.world_map || /* that glides and flashes by itself */
                    core->loading_box.shown != GameCore_IsLoadingBoxNeeded(core);
    core->seen_changed = false;
    if( !core->painted )
        return;
    picture->width = core->config.canvas_width;
    picture->height = core->config.canvas_height;
    picture->loading_percent = core->loading_percent;
    picture->loading_words = core->loading_words[0] ? core->loading_words : NULL;
    picture->world = NULL;
    picture->mark_count = 0;
    GameCore_CollectPluginRequests(core);
    ToriRS_FrameInit(&picture->frame);
    ToriRS_FrameSetCanvas(&picture->frame, picture->width, picture->height);
    if( picture->interface )
        ToriRS_FrameSetEmitBuffer(&picture->frame, picture->interface);
    else if( has_map )
        ToriRS_FrameSetEmit(&picture->frame, &picture->view, 1);
    if( held.world )
        paint_world(core, core->world->root);
    ToriRS_FrameSetWorldHold(&picture->frame, hold_world(core, &held));
    if( core->scene )
    {
        GameCore_SetFontIcons(core);
        GameCore_PaintMiniMap(core);
        GameCore_PaintWorldMap(core);
        GameCore_PaintOverlays(core); /* the Painter has marked who stands where */
        GameCore_PluginsPaintCanvas(core);
        GameCore_PaintLoadingBox(core);
    }
}
