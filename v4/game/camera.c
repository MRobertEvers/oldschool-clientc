/*
 * Where the eye is and where it looks (camera.h).
 */
#include "game/camera.h"

#include "game/core.h"
#include "game/rs_cs2_host.h"
#include "render/torirs_viewport_projection.h"
#include "render/torirs_world_projection.h"
#include "revconfig/revconfig.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "toridraw.h"
#include "toridraw_scene.h"
#include "torirs_viewport_letterbox.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"
#include "world/wev.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* After CAM_UNLOCK. */
#define UNLOCKED_FLATTEST 0
#define UNLOCKED_STEEPEST 520
#define NEAR_PLANE 50
/* The player's head, and the camera over it. */
#define LOOKS_OVER_GROUND 58

static int
tile_center(int tile)
{
    return tile * 128 + 64;
}

void
GameCamera_Reset(
    struct GameCamera* c,
    struct RevConfigCameraItem const* rules)
{
    assert(c);
    assert(rules);
    memset(c, 0, sizeof(*c));
    c->steady.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    c->steady.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    c->steady.fov_rpi2048 = TORIDRAW_PROJECTION_FOV_DEFAULT;
    c->steady.near_plane_z = NEAR_PLANE;
    WorldCameraOrbit_Reset(&c->player);
    CamScript_Logout(&c->server);
    c->player.pitch = rules->pitch_flattest;
    c->zoom = rules->rest;
}

struct WorldCameraLimits
GameCamera_CalculateLimits(
    struct GameCamera const* c,
    struct RevConfigCameraItem const* rules,
    int near,
    int far,
    int height)
{
    bool const unlocked = CamScript_Unlocked(&c->server) != 0;
    int over = height - TORIRS_VIEWPORT_REFERENCE_HEIGHT;

    over = over < 0 ? 0 : over > TORIRS_VIEWPORT_ZOOM_BAND ? TORIRS_VIEWPORT_ZOOM_BAND : over;
    return (struct WorldCameraLimits){
        .pitch_flattest = unlocked ? UNLOCKED_FLATTEST : rules->pitch_flattest,
        .pitch_steepest = unlocked ? UNLOCKED_STEEPEST : rules->pitch_steepest,
        .pitch_distance = rules->pitch_distance,
        .rest_zoom = c->zoom,
        .viewport_zoom_256 =
            rules->viewport_zoom ? (far - near) * over / TORIRS_VIEWPORT_ZOOM_BAND + near : 0,
        .distance_scale_percent = rules->distance_scale,
        .near_plane_z = c->steady.near_plane_z,
    };
}

/* ---- a step on the server's way: so much of what is left ---- */

static int
fine_angle(double radians)
{
    return (int)(radians * 2607.5945876176133) & (CAM_SCRIPT_FINE_TURN - 1);
}

/* From the eye to a point. `folds`: to a point over the eye it looks as flat as it may.
 * CAM_LOOKAT's jump does not fold, and looks as steeply down as it may (the reference,
 * client.java:1121). */
static void
calculate_angles_to(
    struct GameCamera const* c,
    struct WorldCameraLimits const* limits,
    int x,
    int y,
    int z,
    bool folds,
    int* out_pitch,
    int* out_yaw)
{
    double const dx = x - c->eye.x;
    double const dy = y - c->eye.y;
    double const dz = z - c->eye.z;
    int pitch = fine_angle(atan2(dy, (double)(int)sqrt(dx * dx + dz * dz)));

    if( folds && pitch > CAM_SCRIPT_FINE_TURN / 2 )
        pitch -= CAM_SCRIPT_FINE_TURN;
    if( pitch < limits->pitch_flattest * 8 )
        pitch = limits->pitch_flattest * 8;
    if( pitch > limits->pitch_steepest * 8 )
        pitch = limits->pitch_steepest * 8;
    *out_pitch = pitch;
    *out_yaw = -fine_angle(atan2(dx, dz)) & (CAM_SCRIPT_FINE_TURN - 1);
}

static void
set_angles(
    struct GameCamera* c,
    int pitch,
    int yaw)
{
    c->fine_angles.is_valid = true;
    c->fine_angles.pitch = pitch;
    c->fine_angles.yaw = yaw & (CAM_SCRIPT_FINE_TURN - 1);
    c->steady.pitch = c->fine_angles.shown_pitch = (pitch + 4) >> 3;
    c->steady.yaw = c->fine_angles.shown_yaw = ((c->fine_angles.yaw + 4) >> 3) & 0x7ff;
}

static void
step_angles_toward(
    struct GameCamera* c,
    int to_pitch,
    int to_yaw)
{
    bool const shown = c->fine_angles.is_valid && c->fine_angles.shown_pitch == c->steady.pitch &&
                       c->fine_angles.shown_yaw == c->steady.yaw;
    int const pitch = shown ? c->fine_angles.pitch : c->steady.pitch * 8;
    int const yaw = shown ? c->fine_angles.yaw : c->steady.yaw * 8;
    int rate;
    int rate2;

    CamScript_LookRates(&c->server, &rate, &rate2);
    set_angles(
        c,
        CamScript_Walk(pitch, to_pitch, rate, rate2),
        CamScript_WalkYawFine(yaw, to_yaw, rate, rate2));
}

static void
step_eye_toward(
    struct GameCamera* c,
    int x,
    int y,
    int z)
{
    int rate;
    int rate2;

    CamScript_MoveRates(&c->server, &rate, &rate2);
    c->eye.x = CamScript_Walk(c->eye.x, x, rate, rate2);
    c->eye.y = CamScript_Walk(c->eye.y, y, rate, rate2);
    c->eye.z = CamScript_Walk(c->eye.z, z, rate, rate2);
}

void
GameCamera_LookAt(
    struct GameCamera* c,
    struct WorldCameraLimits const* limits,
    int x,
    int y,
    int z)
{
    int pitch;
    int yaw;

    assert(c);
    assert(limits);
    calculate_angles_to(c, limits, x, y, z, false, &pitch, &yaw);
    set_angles(c, pitch, yaw);
}

/* ---- the server has it ---- */

static void
step_scripted_eye(
    struct GameCamera* c,
    struct World const* map,
    int level)
{
    int x;
    int z;
    int up; /* over the ground there, or the place itself */
    int ignores_ground;

    if( CamScript_MoveCyclesAt(&c->server, map->cycle, &x, &z, &up, &ignores_ground) )
    {
        c->eye = (struct ToriDraw_Position){
            .x = x, .y = ignores_ground ? up : Ground_GetHeight(map, x, z, level) - up, .z = z
        };
        return;
    }
    CamScript_MoveTarget(&c->server, &x, &z, &up);
    x = tile_center(x);
    z = tile_center(z);
    step_eye_toward(c, x, Ground_GetHeight(map, x, z, level) - up, z);
}

static void
step_scripted_angles(
    struct GameCamera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level)
{
    int x;
    int z;
    int up;
    int pitch;
    int yaw;

    if( CamScript_Rotating(&c->server) )
    {
        if( CamScript_RotatePitchAt(&c->server, map->cycle, &pitch) )
            c->steady.pitch = WorldCameraLimits_ClampPitch(limits, pitch);
        if( CamScript_RotateYawAt(&c->server, map->cycle, &yaw) )
            c->steady.yaw = yaw;
        return;
    }
    if( !CamScript_LookCyclesStep(&c->server, map->cycle, &x, &z, &up) )
    {
        CamScript_LookTarget(&c->server, &x, &z, &up);
        x = tile_center(x);
        z = tile_center(z);
    }
    calculate_angles_to(
        c, limits, x, Ground_GetHeight(map, x, z, level) - up, z, true, &pitch, &yaw);
    step_angles_toward(c, pitch, yaw);
}

/* ---- the player has it ---- */

/* CAM_MODE 1: the keys move what it looks at. */
static void
step_free_camera(
    struct GameCamera* c,
    struct CameraFocus const* focus)
{
    int step;
    int angle;

    if( CamScript_OculusRecentrePending(&c->server) )
    {
        c->player.anchor_x = (float)focus->x;
        c->player.anchor_z = (float)focus->z;
        CamScript_OculusRecentred(&c->server, focus->ground - 50);
    }
    if( CamScript_OculusStep(&c->server, &step, &angle) && angle >= 0 )
    {
        double const radians = (double)((angle - c->steady.yaw) & 0x7ff) * 2.0 * M_PI / 2048.0;

        c->player.anchor_x += (float)(step * sin(radians));
        c->player.anchor_z += (float)(step * cos(radians));
    }
}

/* Behind whom it follows; or, after CAM_SMOOTHRESET, a step on the way there. */
static void
follow_focus(
    struct GameCamera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus)
{
    struct ToriDraw_Position eye = { 0 };
    int y = focus->ground - LOOKS_OVER_GROUND;
    int x;
    int z;
    int pitch;
    int yaw;

    if( CamScript_FreeCamera(&c->server) )
    {
        step_free_camera(c, focus);
        y = CamScript_OculusFocusY(&c->server, y);
    }
    else
        Wev_SmoothCameraFocus(&c->player.anchor_x, &c->player.anchor_z, focus->x, focus->z, 1.0f);
    WorldCameraOrbit_StepAngles(&c->player, &c->keys, limits);
    x = (int)c->player.anchor_x;
    z = (int)c->player.anchor_z;
    WorldCameraOrbit_EaseTerrainClamp(
        &c->player,
        limits,
        (Ground_GetHeight(map, x, z, level) - Ground_GetHighestAround(map, x, z, level)) * 192 /
            256);
    yaw = c->player.yaw & 0x7ff;
    pitch = WorldCameraOrbit_EffectivePitch(&c->player);
    if( pitch < CamScript_ShakePitchFloor(&c->server) )
        pitch = CamScript_ShakePitchFloor(&c->server);
    ToriRS_OrbitCameraEye(x, y, z, pitch, yaw, WorldCameraOrbit_Distance(limits, pitch), &eye);
    if( !CamScript_IsScripted(&c->server) )
    {
        c->eye = eye;
        c->steady.pitch = pitch;
        c->steady.yaw = yaw;
        return;
    }
    step_eye_toward(c, eye.x, eye.y, eye.z);
    step_angles_toward(c, pitch * 8, yaw * 8);
    if( c->eye.x == eye.x && c->eye.y == eye.y && c->eye.z == eye.z && c->steady.pitch == pitch &&
        c->steady.yaw == yaw )
        CamScript_GlideArrived(&c->server);
}

/* ---- */

void
GameCamera_Step(
    struct GameCamera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus)
{
    assert(c);
    assert(limits);
    assert(map);
    CamScript_ShakeAdvance(&c->server);
    CamScript_RollShake(&c->server);
    CamScript_GlideFrameBegin(&c->server);
    if( CamScript_HoldsEye(&c->server) )
    {
        step_scripted_eye(c, map, level);
        step_scripted_angles(c, limits, map, level);
    }
    else if( focus )
        follow_focus(c, limits, map, level, focus);
    CamScript_GlideEnd(&c->server, 1);
}

/* ---- the game's ---- */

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
            int const view = WorldviewRegistry_HomeViewForAbsTile(
                &w->views, which >> 14 & 0x3fff, which & 0x3fff, &at, &at_z);

            if( view != WORLDVIEW_ROOT )
            {
                x = at;
                z = at_z;
            }
            *focus = make_focus(w, view, x * 128 + 64, z * 128 + 64, 0);
        }
        else if( type == CAM_SCRIPT_TARGET_WORLDENTITY )
        {
            int const view = WorldviewRegistry_SlotForWire(&w->views, which);
            struct Wev const* const boat = view > WORLDVIEW_ROOT ? &w->boats.wevs[view] : NULL;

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

int
GameCamera_ClampZoom(
    struct RevConfigCameraItem const* rules,
    int zoom)
{
    assert(rules);
    if( zoom < rules->zoom_closest )
        zoom = rules->zoom_closest;
    return zoom > rules->zoom_furthest ? rules->zoom_furthest : zoom;
}

struct WorldCameraLimits
GameCore_GetCameraLimits(struct GameCore const* core)
{
    struct RS_CS2Host const* const said = core->cs2;

    return GameCamera_CalculateLimits(
        &core->camera,
        &core->rules.camera,
        said->viewport_zoom,
        said->viewport_zoom_max,
        core->picture.world_entry.h);
}

static void
set_player_angles(
    struct GameCamera* c,
    int pitch,
    int yaw)
{
    c->player.pitch = pitch;
    c->player.yaw = yaw & 0x7ff;
    c->player.pitch_velocity = 0;
    c->player.yaw_velocity = 0;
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
        set_player_angles(&core->camera, pitch, yaw);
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
    struct GameCamera* const c = &core->camera;
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);

    if( right != 0 || down != 0 )
        set_player_angles(
            c,
            WorldCameraLimits_ClampPitch(&limits, c->player.pitch + down),
            c->player.yaw - right);
}

void
GameCore_ZoomCamera(
    struct GameCore* core,
    int notches)
{
    struct RevConfigCameraItem const* const rules = &core->rules.camera;

    if( rules->wheel == REVCONFIG_CAMERA_WHEEL_LIVE && rules->zoom_closest < rules->zoom_furthest )
        core->camera.zoom =
            GameCamera_ClampZoom(rules, core->camera.zoom - notches * rules->wheel_step);
}

void
GameCore_ShiftCameraToMap(
    struct GameCore* core,
    int tiles_x,
    int tiles_z)
{
    struct GameCamera* const c = &core->camera;

    c->player.anchor_x -= (float)(tiles_x * 128);
    c->player.anchor_z -= (float)(tiles_z * 128);
    c->eye.x -= tiles_x * 128;
    c->eye.z -= tiles_z * 128;
    CamScript_Shift(&c->server, tiles_x, tiles_z);
}

struct WorldPictureCamera
GameCore_GetPictureCamera(struct GameCore const* core)
{
    struct GameCamera const* const c = &core->camera;
    struct WorldCameraLimits const limits = GameCore_GetCameraLimits(core);
    struct WorldPictureCamera made;

    WorldPictureCamera_Make(&made, &c->steady, &c->eye, &c->server, &limits);
    return made;
}
