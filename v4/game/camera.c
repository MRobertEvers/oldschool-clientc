/*
 * Where the eye is and where it looks (camera_part.h).
 */
#include "game/camera_part.h"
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
#include "world/game_world.h"
#include "world/map/heightmap.h"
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
tile_middle(int tile)
{
    return tile * 128 + 64;
}

void
CameraPart_Reset(
    struct CameraPart* c,
    struct RevConfigCameraItem const* rules)
{
    assert(c);
    assert(rules);
    memset(c, 0, sizeof(*c));
    c->still.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    c->still.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    c->still.fov_rpi2048 = TORIDRAW_PROJECTION_FOV_DEFAULT;
    c->still.near_plane_z = NEAR_PLANE;
    WorldCameraOrbit_Reset(&c->player);
    CamScript_Logout(&c->server);
    c->player.pitch = rules->pitch_flattest;
    c->zoom = rules->rest;
}

struct WorldCameraLimits
CameraPart_Limits(
    struct CameraPart const* c,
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
        .near_plane_z = c->still.near_plane_z,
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
angles_to(
    struct CameraPart const* c,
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
turn_to(
    struct CameraPart* c,
    int pitch,
    int yaw)
{
    c->fine.is = true;
    c->fine.pitch = pitch;
    c->fine.yaw = yaw & (CAM_SCRIPT_FINE_TURN - 1);
    c->still.pitch = c->fine.shown_pitch = (pitch + 4) >> 3;
    c->still.yaw = c->fine.shown_yaw = ((c->fine.yaw + 4) >> 3) & 0x7ff;
}

static void
turn_toward(
    struct CameraPart* c,
    int to_pitch,
    int to_yaw)
{
    bool const shown =
        c->fine.is && c->fine.shown_pitch == c->still.pitch && c->fine.shown_yaw == c->still.yaw;
    int const pitch = shown ? c->fine.pitch : c->still.pitch * 8;
    int const yaw = shown ? c->fine.yaw : c->still.yaw * 8;
    int rate;
    int rate2;

    CamScript_LookRates(&c->server, &rate, &rate2);
    turn_to(
        c,
        CamScript_Walk(pitch, to_pitch, rate, rate2),
        CamScript_WalkYawFine(yaw, to_yaw, rate, rate2));
}

static void
walk_toward(
    struct CameraPart* c,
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
CameraPart_LookAt(
    struct CameraPart* c,
    struct WorldCameraLimits const* limits,
    int x,
    int y,
    int z)
{
    int pitch;
    int yaw;

    assert(c);
    assert(limits);
    angles_to(c, limits, x, y, z, false, &pitch, &yaw);
    turn_to(c, pitch, yaw);
}

/* ---- the server has it ---- */

static void
move_by_server(
    struct CameraPart* c,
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
            .x = x, .y = ignores_ground ? up : World_HeightAt(map, x, z, level) - up, .z = z
        };
        return;
    }
    CamScript_MoveTarget(&c->server, &x, &z, &up);
    x = tile_middle(x);
    z = tile_middle(z);
    walk_toward(c, x, World_HeightAt(map, x, z, level) - up, z);
}

static void
turn_by_server(
    struct CameraPart* c,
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
            c->still.pitch = WorldCameraLimits_ClampPitch(limits, pitch);
        if( CamScript_RotateYawAt(&c->server, map->cycle, &yaw) )
            c->still.yaw = yaw;
        return;
    }
    if( !CamScript_LookCyclesStep(&c->server, map->cycle, &x, &z, &up) )
    {
        CamScript_LookTarget(&c->server, &x, &z, &up);
        x = tile_middle(x);
        z = tile_middle(z);
    }
    angles_to(c, limits, x, World_HeightAt(map, x, z, level) - up, z, true, &pitch, &yaw);
    turn_toward(c, pitch, yaw);
}

/* ---- the player has it ---- */

/* CAM_MODE 1: the keys move what it looks at. */
static void
move_freely(
    struct CameraPart* c,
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
        double const radians = (double)((angle - c->still.yaw) & 0x7ff) * 2.0 * M_PI / 2048.0;

        c->player.anchor_x += (float)(step * sin(radians));
        c->player.anchor_z += (float)(step * cos(radians));
    }
}

/* The highest ground of the 9 x 9 tiles round it. At the map's edge: its own. */
static int
highest_round(
    struct World const* map,
    int level,
    int x,
    int z)
{
    struct Heightmap* const heights = map->heightmap;
    int const at_x = x >> 7;
    int const at_z = z >> 7;
    int highest = World_HeightAt(map, x, z, level);

    if( at_x <= 3 || at_z <= 3 || at_x >= heights->size_x - 4 || at_z >= heights->size_z - 4 )
        return highest;
    for( int dx = -4; dx <= 4; dx++ )
        for( int dz = -4; dz <= 4; dz++ )
        {
            int const height = heightmap_get(heights, at_x + dx, at_z + dz, level);

            highest = height < highest ? height : highest; /* up is less */
        }
    return highest;
}

/* Behind whom it follows; or, after CAM_SMOOTHRESET, a step on the way there. */
static void
follow(
    struct CameraPart* c,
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
        move_freely(c, focus);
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
        (World_HeightAt(map, x, z, level) - highest_round(map, level, x, z)) * 192 / 256);
    yaw = c->player.yaw & 0x7ff;
    pitch = WorldCameraOrbit_EffectivePitch(&c->player);
    if( pitch < CamScript_ShakePitchFloor(&c->server) )
        pitch = CamScript_ShakePitchFloor(&c->server);
    ToriRS_OrbitCameraEye(x, y, z, pitch, yaw, WorldCameraOrbit_Distance(limits, pitch), &eye);
    if( !CamScript_IsScripted(&c->server) )
    {
        c->eye = eye;
        c->still.pitch = pitch;
        c->still.yaw = yaw;
        return;
    }
    walk_toward(c, eye.x, eye.y, eye.z);
    turn_toward(c, pitch * 8, yaw * 8);
    if( c->eye.x == eye.x && c->eye.y == eye.y && c->eye.z == eye.z && c->still.pitch == pitch &&
        c->still.yaw == yaw )
        CamScript_GlideArrived(&c->server);
}

/* ---- */

void
CameraPart_Step(
    struct CameraPart* c,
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
        move_by_server(c, map, level);
        turn_by_server(c, limits, map, level);
    }
    else if( focus )
        follow(c, limits, map, level, focus);
    CamScript_GlideEnd(&c->server, 1);
}

/* ---- the game's ---- */

/* Something at `x`, `z` of the view's map, at its `level`: the camera looks at it where the boat
 * has it, but not up and down with the waves. */
static struct CameraFocus
focus_at(
    struct GameWorld const* w,
    int view,
    int x,
    int z,
    int level)
{
    struct CameraFocus focus = { .x = x,
                                 .z = z,
                                 .ground = GameWorld_GroundAt(w, view, x, z, level, false) };

    GameWorld_DeckToMap(w, view, &focus.x, &focus.z);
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
    *focus = focus_at(
        w,
        player->view_placement.view_id,
        (int)player->draw_position.x,
        (int)player->draw_position.z,
        player->grid_position.level);
    if( CamScript_Target(&core->camera.server, &type, &which) )
    {
        if( type == CAM_SCRIPT_TARGET_PLAYER &&
            RS_EntitySync_FindPlayer(&w->sync, which, &at, NULL) )
        {
            struct WorldEntity_Player const* const other =
                World_EntityPoolGet(&w->root->entities.player, at);

            *focus = focus_at(
                w,
                other->view_placement.view_id,
                (int)other->draw_position.x,
                (int)other->draw_position.z,
                other->grid_position.level);
        }
        else if(
            type == CAM_SCRIPT_TARGET_NPC && RS_EntitySync_FindNpc(&w->sync, which, &at, NULL) )
        {
            struct WorldEntity_NPC const* const npc =
                World_EntityPoolGet(&w->root->entities.npc, at);

            *focus = focus_at(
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
            *focus = focus_at(w, view, x * 128 + 64, z * 128 + 64, 0);
        }
        else if( type == CAM_SCRIPT_TARGET_WORLDENTITY )
        {
            int const view = WorldviewRegistry_SlotForWire(&w->views, which);
            struct Wev const* const boat = view > WORLDVIEW_ROOT ? &w->boats.wevs[view] : NULL;

            if( boat && boat->parent_view_id == WORLDVIEW_ROOT )
                *focus = focus_at(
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
CameraPart_ClampZoom(
    struct RevConfigCameraItem const* rules,
    int zoom)
{
    assert(rules);
    if( zoom < rules->zoom_closest )
        zoom = rules->zoom_closest;
    return zoom > rules->zoom_furthest ? rules->zoom_furthest : zoom;
}

struct WorldCameraLimits
GameCore_CameraLimits(struct GameCore const* core)
{
    struct RS_CS2Host const* const said = core->cs2;

    return CameraPart_Limits(
        &core->camera,
        &core->rules.camera,
        said->viewport_zoom,
        said->viewport_zoom_max,
        core->picture.view.h);
}

static void
turn_player(
    struct CameraPart* c,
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
        core->picture.view.w,
        core->picture.view.h,
        said->viewport_zoom_near,
        said->viewport_zoom_far,
        &clamp);
    int pitch;
    int yaw;

    if( projection.action == TORIRS_VIEWPORT_PROJECTION_SCALE )
        core->camera.still.projection_scale = projection.scale;
    if( RS_CS2Host_TakeCameraForce(said, &pitch, &yaw) )
        turn_player(&core->camera, pitch, yaw);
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
    ToriDraw_SceneTexState(Scene_ToriDraw(core->scene))->scroll_cycles++;
    core->seen_changed = true;
    apply_script_camera(core);
    limits = GameCore_CameraLimits(core);
    follows = find_focus(core, core->world->root, &focus);
    CameraPart_Step(
        &core->camera,
        &limits,
        core->world->root,
        GameWorld_PlayerFloor(core->world),
        follows ? &focus : NULL);
}

void
GameCore_DragCamera(
    struct GameCore* core,
    int right,
    int down)
{
    struct CameraPart* const c = &core->camera;
    struct WorldCameraLimits const limits = GameCore_CameraLimits(core);

    if( right != 0 || down != 0 )
        turn_player(
            c,
            WorldCameraLimits_ClampPitch(&limits, c->player.pitch + down),
            c->player.yaw - right);
}

void
GameCore_WheelCamera(
    struct GameCore* core,
    int notches)
{
    struct RevConfigCameraItem const* const rules = &core->rules.camera;

    if( rules->wheel == REVCONFIG_CAMERA_WHEEL_LIVE && rules->zoom_closest < rules->zoom_furthest )
        core->camera.zoom =
            CameraPart_ClampZoom(rules, core->camera.zoom - notches * rules->wheel_step);
}

void
GameCore_ShiftCamera(
    struct GameCore* core,
    int tiles_x,
    int tiles_z)
{
    struct CameraPart* const c = &core->camera;

    c->player.anchor_x -= (float)(tiles_x * 128);
    c->player.anchor_z -= (float)(tiles_z * 128);
    c->eye.x -= tiles_x * 128;
    c->eye.z -= tiles_z * 128;
    CamScript_Shift(&c->server, tiles_x, tiles_z);
}

struct WorldPictureCamera
GameCore_PictureCamera(struct GameCore const* core)
{
    struct CameraPart const* const c = &core->camera;
    struct WorldCameraLimits const limits = GameCore_CameraLimits(core);
    struct WorldPictureCamera made;

    WorldPictureCamera_Make(&made, &c->still, &c->eye, &c->server, &limits);
    return made;
}
