/*
 * Who controls the camera, whom it follows, and the ground where it goes (camera.h).
 */
#include "game/camera.h"

#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "render/torirs_viewport_projection.h"
#include "revconfig/revconfig.h"
#include "scene/scene.h"
#include "toridraw_scene.h"
#include "world/boats.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"
#include "world/wev.h"

#include <assert.h>

struct CameraRules
GameCore_MakeCameraRules(struct RevConfigCameraItem const* from)
{
    assert(from);
    return (struct CameraRules){
        .pitch_flattest = from->pitch_flattest,
        .pitch_steepest = from->pitch_steepest,
        .pitch_distance = from->pitch_distance,
        .distance_scale_percent = from->distance_scale,
        .rest_zoom = from->rest,
        .zoom_closest = from->zoom_closest,
        .zoom_furthest = from->zoom_furthest,
        .wheel_step = from->wheel_step,
        .zooms_with_height = from->viewport_zoom != 0,
    };
}

void
GameCore_ResetCamera(struct GameCore* core)
{
    struct CameraRules const rules = GameCore_MakeCameraRules(&core->rules.camera);

    Camera_Reset(&core->camera, &rules);
}

/* ---- who controls it ---- */

static int
get_target_ground(
    struct World const* map,
    int level,
    struct CameraTarget const* target)
{
    return Ground_GetHeight(map, target->x, target->z, level);
}

static void
step_scripted_camera(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level)
{
    struct CameraTarget target = Camera_FindScriptedEyeTarget(c, map->cycle);

    Camera_StepEyeTowardTarget(c, &target, get_target_ground(map, level, &target));
    if( Camera_StepTimedTurn(c, limits, map->cycle) )
        return;
    target = Camera_StepScriptedLookTarget(c, map->cycle);
    Camera_StepAnglesTowardTarget(c, limits, &target, get_target_ground(map, level, &target));
}

static void
step_player_camera(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus)
{
    struct ToriDraw_Position const point = CamScript_FreeCamera(&c->server)
                                               ? Camera_StepFreeCamera(c, focus)
                                               : Camera_StepTowardFocus(c, focus);

    Camera_StepBehindPoint(
        c,
        limits,
        &point,
        Ground_GetHeight(map, point.x, point.z, level) -
            Ground_GetHighestAround(map, point.x, point.z, level));
}

void
GameCamera_Step(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus)
{
    assert(c);
    assert(limits);
    assert(map);
    Camera_BeginStep(c);
    if( CamScript_HoldsEye(&c->server) )
        step_scripted_camera(c, limits, map, level);
    else if( focus )
        step_player_camera(c, limits, map, level, focus);
    Camera_EndStep(c);
}

/* ---- whom it follows ---- */

/* Something at `x`, `z` of the view's map, at its `level`: the camera looks at it where the boat
 * has it, but not up and down with the waves. */
static struct CameraFocus
make_focus(
    struct GameWorld const* w,
    int view,
    int x,
    int z,
    int level)
{
    struct CameraFocus focus = { .x = x,
                                 .z = z,
                                 .ground = GameWorld_GroundHeightAt(w, view, x, z, level, false) };

    GameWorld_DeckToRootPosition(w, view, &focus.x, &focus.z);
    return focus;
}

/* Whom it follows: the player, or whom CAM_TARGET named. False: he is not here. */
static bool
find_focus(
    struct GameCore const* core,
    struct World const* map,
    struct CameraFocus* focus)
{
    struct GameWorld* const w = core->world;
    struct WorldEntity_Player const* const player = GameWorld_LocalPlayer(w);
    int type;
    int which;
    int at;
    int at_z;

    /* One whose tile is not on this map waits for the one that comes, and the camera with him. */
    if( !player || player->view_placement.parked )
        return false;
    *focus = make_focus(
        w,
        player->view_placement.view_id,
        (int)player->draw_position.x,
        (int)player->draw_position.z,
        player->grid_position.level);
    if( CamScript_Target(&core->camera.server, &type, &which) )
    {
        struct WorldEntity_Player const* other;
        struct WorldEntity_NPC const* npc;

        if( type == CAM_SCRIPT_TARGET_PLAYER && (other = GameWorld_FindPlayer(w, which)) )
        {
            *focus = make_focus(
                w,
                other->view_placement.view_id,
                (int)other->draw_position.x,
                (int)other->draw_position.z,
                other->grid_position.level);
        }
        else if( type == CAM_SCRIPT_TARGET_NPC && (npc = GameWorld_FindNpc(w, which)) )
        {
            *focus = make_focus(
                w,
                npc->view_placement.view_id,
                (int)npc->draw_position.x,
                (int)npc->draw_position.z,
                npc->grid_position.level);
        }
        else if( type == CAM_SCRIPT_TARGET_COORD )
        {
            int x = (which >> 14 & 0x3fff) - map->_base_tile_x;
            int z = (which & 0x3fff) - map->_base_tile_z;
            int const view =
                GameWorld_FindDeckAtTile(w, which >> 14 & 0x3fff, which & 0x3fff, &at, &at_z);

            if( view != WORLDVIEW_ROOT )
            {
                x = at;
                z = at_z;
            }
            *focus = make_focus(w, view, x * 128 + 64, z * 128 + 64, 0);
        }
        else if( type == CAM_SCRIPT_TARGET_WORLDENTITY )
        {
            struct Wev const* const boat = GameWorld_GetBoat(w, GameWorld_FindViewOfBoat(w, which));

            if( boat && boat->parent_view_id == WORLDVIEW_ROOT )
                *focus = make_focus(
                    w,
                    WORLDVIEW_ROOT,
                    boat->x - map->_base_tile_x * 128,
                    boat->z - map->_base_tile_z * 128,
                    boat->parent_level);
        }
    }
    return true;
}

/* ---- the game's ---- */

struct WorldCameraLimits
GameCore_GetCameraLimits(struct GameCore const* core)
{
    struct RS_CS2Host const* const said = core->cs2;
    struct CameraRules const rules = GameCore_MakeCameraRules(&core->rules.camera);

    return Camera_CalculateLimits(
        &core->camera,
        &rules,
        said->viewport_zoom,
        said->viewport_zoom_max,
        core->picture.world_entry.h);
}

/* What scripts have said of the view: how large the world is in it, and CAM_FORCEANGLE. */
static void
apply_script_camera(struct GameCore* core)
{
    struct RS_CS2Host* const said = core->cs2;
    struct ToriRS_ViewportClamp const clamp = { said->viewport_fov_min,
                                                said->viewport_fov_max_clamp,
                                                said->viewport_aspect_min,
                                                said->viewport_aspect_max };
    struct ToriRS_ViewportProjection const projection = ToriRS_ProjectionForViewport(
        TORIRS_ENV_SCALE_AUTO,
        -1,
        core->rules.camera.viewport_zoom,
        true,
        core->picture.world_entry.w,
        core->picture.world_entry.h,
        said->viewport_zoom_near,
        said->viewport_zoom_far,
        &clamp);
    int pitch;
    int yaw;

    if( projection.action == TORIRS_VIEWPORT_PROJECTION_SCALE )
        core->camera.steady.projection_scale = projection.scale;
    if( RS_CS2Host_TakeCameraForce(said, &pitch, &yaw) )
        Camera_SetPlayerAngles(&core->camera, pitch, yaw);
}

void
GameCore_StepCamera(struct GameCore* core)
{
    struct CameraFocus focus;
    struct WorldCameraLimits limits;
    bool follows;

    if( !core->scene || !GameWorld_HasMap(core->world, WORLDVIEW_ROOT) )
        return;
    /* Water flows and fire burns. */
    ToriDraw_SceneTexState(Scene_GetToriDrawScene(core->scene))->scroll_cycles++;
    core->picture_dirty = true;
    apply_script_camera(core);
    limits = GameCore_GetCameraLimits(core);
    follows = find_focus(core, GameWorld_GetRootMap(core->world), &focus);
    GameCamera_Step(
        &core->camera,
        &limits,
        GameWorld_GetRootMap(core->world),
        GameWorld_GetPlayerLevel(core->world),
        follows ? &focus : NULL);
}

void
GameCore_DragCamera(
    struct GameCore* core,
    int right,
    int down)
{
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);

    Camera_TurnByDrag(&core->camera, &limits, right, down);
}

void
GameCore_ZoomCamera(
    struct GameCore* core,
    int notches)
{
    struct CameraRules const rules = GameCore_MakeCameraRules(&core->rules.camera);

    if( core->rules.camera.wheel == REVCONFIG_CAMERA_WHEEL_LIVE )
        Camera_ZoomByNotches(&core->camera, &rules, notches);
}

struct WorldPictureCamera
GameCore_GetPictureCamera(struct GameCore const* core)
{
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);

    return Camera_MakePictureCamera(&core->camera, &limits);
}
