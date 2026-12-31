/*
 * Where the eye is and where it looks (camera.h).
 */
#include "camera/camera.h"

#include "render/torirs_viewport_projection.h"
#include "render/torirs_world_projection.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* After CAM_UNLOCK. */
#define UNLOCKED_FLATTEST 0
#define UNLOCKED_STEEPEST 520
#define NEAR_PLANE 50
/* The player's head, and the camera over it. */
#define LOOKS_OVER_GROUND 58
/* The way to the focus: this share of it in a step; at once if it is longer than that. */
#define FOCUS_STEP_SHARE (1.0f / 16.0f)
#define FOCUS_JUMP_DISTANCE 500.0f

static int
tile_center(int tile)
{
    return tile * 128 + 64;
}

/* ---- its settings ---- */

void
Camera_Reset(
    struct Camera* c,
    struct CameraRules const* rules)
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
    c->zoom = rules->rest_zoom;
}

struct WorldCameraLimits
Camera_CalculateLimits(
    struct Camera const* c,
    struct CameraRules const* rules,
    int near,
    int far,
    int view_height)
{
    bool unlocked;
    int over = view_height - TORIRS_VIEWPORT_REFERENCE_HEIGHT;

    assert(c);
    assert(rules);
    unlocked = CamScript_Unlocked(&c->server) != 0;
    over = over < 0 ? 0 : over > TORIRS_VIEWPORT_ZOOM_BAND ? TORIRS_VIEWPORT_ZOOM_BAND : over;
    return (struct WorldCameraLimits){
        .pitch_flattest = unlocked ? UNLOCKED_FLATTEST : rules->pitch_flattest,
        .pitch_steepest = unlocked ? UNLOCKED_STEEPEST : rules->pitch_steepest,
        .pitch_distance = rules->pitch_distance,
        .rest_zoom = c->zoom,
        .viewport_zoom_256 =
            rules->zooms_with_height ? (far - near) * over / TORIRS_VIEWPORT_ZOOM_BAND + near : 0,
        .distance_scale_percent = rules->distance_scale_percent,
        .near_plane_z = c->steady.near_plane_z,
    };
}

int
Camera_ClampZoom(
    struct CameraRules const* rules,
    int zoom)
{
    assert(rules);
    if( zoom < rules->zoom_closest )
        zoom = rules->zoom_closest;
    return zoom > rules->zoom_furthest ? rules->zoom_furthest : zoom;
}

void
Camera_ZoomByNotches(
    struct Camera* c,
    struct CameraRules const* rules,
    int notches)
{
    assert(c);
    assert(rules);
    if( rules->zoom_closest < rules->zoom_furthest )
        c->zoom = Camera_ClampZoom(rules, c->zoom - notches * rules->wheel_step);
}

/* ---- angles ---- */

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
    struct Camera const* c,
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
    struct Camera* c,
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
    struct Camera* c,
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
    struct Camera* c,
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

/* ---- a step of 20 ms ---- */

void
Camera_BeginStep(struct Camera* c)
{
    assert(c);
    CamScript_ShakeAdvance(&c->server);
    CamScript_RollShake(&c->server);
    CamScript_GlideFrameBegin(&c->server);
}

void
Camera_EndStep(struct Camera* c)
{
    assert(c);
    CamScript_GlideEnd(&c->server, 1);
}

/* ---- the server has it ---- */

struct CameraTarget
Camera_FindScriptedEyeTarget(
    struct Camera const* c,
    int cycle)
{
    struct CameraTarget target = { 0 };
    int ignores_ground;

    assert(c);
    if( CamScript_MoveCyclesAt(
            &c->server, cycle, &target.x, &target.z, &target.height, &ignores_ground) )
    {
        target.ignores_ground = ignores_ground != 0;
        target.is_immediate = true;
        return target;
    }
    CamScript_MoveTarget(&c->server, &target.x, &target.z, &target.height);
    target.x = tile_center(target.x);
    target.z = tile_center(target.z);
    return target;
}

static int
calculate_target_y(
    struct CameraTarget const* target,
    int ground)
{
    return target->ignores_ground ? target->height : ground - target->height;
}

void
Camera_StepEyeTowardTarget(
    struct Camera* c,
    struct CameraTarget const* target,
    int ground)
{
    int y;

    assert(c);
    assert(target);
    y = calculate_target_y(target, ground);
    if( target->is_immediate )
        c->eye = (struct ToriDraw_Position){ .x = target->x, .y = y, .z = target->z };
    else
        step_eye_toward(c, target->x, y, target->z);
}

bool
Camera_StepTimedTurn(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    int cycle)
{
    int pitch;
    int yaw;

    assert(c);
    assert(limits);
    if( !CamScript_Rotating(&c->server) )
        return false;
    if( CamScript_RotatePitchAt(&c->server, cycle, &pitch) )
        c->steady.pitch = WorldCameraLimits_ClampPitch(limits, pitch);
    if( CamScript_RotateYawAt(&c->server, cycle, &yaw) )
        c->steady.yaw = yaw;
    return true;
}

struct CameraTarget
Camera_StepScriptedLookTarget(
    struct Camera* c,
    int cycle)
{
    struct CameraTarget target = { 0 };

    assert(c);
    if( !CamScript_LookCyclesStep(&c->server, cycle, &target.x, &target.z, &target.height) )
    {
        CamScript_LookTarget(&c->server, &target.x, &target.z, &target.height);
        target.x = tile_center(target.x);
        target.z = tile_center(target.z);
    }
    return target;
}

void
Camera_StepAnglesTowardTarget(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct CameraTarget const* target,
    int ground)
{
    int pitch;
    int yaw;

    assert(c);
    assert(limits);
    assert(target);
    calculate_angles_to(
        c, limits, target->x, calculate_target_y(target, ground), target->z, true, &pitch, &yaw);
    step_angles_toward(c, pitch, yaw);
}

/* ---- the player has it ---- */

struct ToriDraw_Position
Camera_StepTowardFocus(
    struct Camera* c,
    struct CameraFocus const* focus)
{
    float to_x;
    float to_z;

    assert(c);
    assert(focus);
    to_x = (float)focus->x - c->player.anchor_x;
    to_z = (float)focus->z - c->player.anchor_z;
    if( fabsf(to_x) > FOCUS_JUMP_DISTANCE || fabsf(to_z) > FOCUS_JUMP_DISTANCE )
    {
        c->player.anchor_x = (float)focus->x;
        c->player.anchor_z = (float)focus->z;
    }
    else
    {
        c->player.anchor_x += to_x * FOCUS_STEP_SHARE;
        c->player.anchor_z += to_z * FOCUS_STEP_SHARE;
    }
    return (struct ToriDraw_Position){ .x = (int)c->player.anchor_x,
                                       .y = focus->ground - LOOKS_OVER_GROUND,
                                       .z = (int)c->player.anchor_z };
}

struct ToriDraw_Position
Camera_StepFreeCamera(
    struct Camera* c,
    struct CameraFocus const* focus)
{
    int step;
    int angle;

    assert(c);
    assert(focus);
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
    return (struct ToriDraw_Position){
        .x = (int)c->player.anchor_x,
        .y = CamScript_OculusFocusY(&c->server, focus->ground - LOOKS_OVER_GROUND),
        .z = (int)c->player.anchor_z,
    };
}

void
Camera_StepBehindPoint(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct ToriDraw_Position const* point,
    int ground_rise)
{
    struct ToriDraw_Position eye = { 0 };
    int pitch;
    int yaw;

    assert(c);
    assert(limits);
    assert(point);
    WorldCameraOrbit_StepAngles(&c->player, &c->keys, limits);
    WorldCameraOrbit_EaseTerrainClamp(&c->player, limits, ground_rise * 192 / 256);
    yaw = c->player.yaw & 0x7ff;
    pitch = WorldCameraOrbit_EffectivePitch(&c->player);
    if( pitch < CamScript_ShakePitchFloor(&c->server) )
        pitch = CamScript_ShakePitchFloor(&c->server);
    ToriRS_OrbitCameraEye(
        point->x, point->y, point->z, pitch, yaw, WorldCameraOrbit_Distance(limits, pitch), &eye);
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

/* ---- between two steps ---- */

void
Camera_LookAtPoint(
    struct Camera* c,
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

void
Camera_StartTimedTurn(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct CameraTimedTurn const* turn)
{
    double dx;
    double dy;
    double dz;
    int pitch;

    assert(c);
    assert(limits);
    assert(turn);
    dx = turn->x - c->eye.x;
    dy = turn->y - c->eye.y;
    dz = turn->z - c->eye.z;
    pitch = (int)(atan2(dy, (double)(int)sqrt(dx * dx + dz * dz)) * 325.949) & 0x7ff;
    CamScript_RotateCycles(
        &c->server,
        c->steady.pitch,
        WorldCameraLimits_ClampPitch(limits, pitch),
        c->steady.yaw,
        (int)(atan2(dx, dz) * -325.949) & 0x7ff,
        turn->look_height,
        turn->start_cycle,
        turn->duration,
        turn->easing);
}

void
Camera_SetPlayerAngles(
    struct Camera* c,
    int pitch,
    int yaw)
{
    assert(c);
    c->player.pitch = pitch;
    c->player.yaw = yaw & 0x7ff;
    c->player.pitch_velocity = 0;
    c->player.yaw_velocity = 0;
}

void
Camera_TurnByDrag(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    int right,
    int down)
{
    assert(c);
    assert(limits);
    if( right != 0 || down != 0 )
        Camera_SetPlayerAngles(
            c, WorldCameraLimits_ClampPitch(limits, c->player.pitch + down), c->player.yaw - right);
}

void
Camera_ShiftToMap(
    struct Camera* c,
    int tiles_x,
    int tiles_z)
{
    assert(c);
    c->player.anchor_x -= (float)(tiles_x * 128);
    c->player.anchor_z -= (float)(tiles_z * 128);
    c->eye.x -= tiles_x * 128;
    c->eye.z -= tiles_z * 128;
    CamScript_Shift(&c->server, tiles_x, tiles_z);
}

/* ---- for drawing ---- */

struct WorldPictureCamera
Camera_MakePictureCamera(
    struct Camera const* c,
    struct WorldCameraLimits const* limits)
{
    struct WorldPictureCamera made;

    assert(c);
    assert(limits);
    WorldPictureCamera_Make(&made, &c->steady, &c->eye, &c->server, limits);
    return made;
}
