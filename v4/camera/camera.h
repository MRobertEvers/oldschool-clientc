#ifndef V4_CAMERA_CAMERA_H
#define V4_CAMERA_CAMERA_H

/*
 * The arithmetic of the camera: where the eye is and where it looks, a step of 20 ms at a time.
 *
 * It knows no world, and nobody who could be followed. It is given plain values: the point to
 * follow, the height of the ground, the keys, the limits. Who controls the camera is decided by the
 * caller, who calls the functions of that one between Camera_BeginStep and Camera_EndStep:
 *
 *     the server     Camera_FindScriptedEyeTarget, Camera_StepEyeTowardTarget, and unless
 *                    Camera_StepTimedTurn has turned it: Camera_StepScriptedLookTarget,
 *                    Camera_StepAnglesTowardTarget
 *     the player     Camera_StepTowardFocus, Camera_StepBehindPoint
 *     free camera    Camera_StepFreeCamera, Camera_StepBehindPoint
 *
 * Two of them have a state of their own: the server (v3's CamScript: where to, how fast, and the
 * shake) and the player (v3's WorldCameraOrbit). What comes of it is `steady` and `eye`.
 *
 * Places are fine units of the map in use, a tile is 128; up is less y. Angles: 2048 to a turn.
 */
#include "render/cam_script.h"
#include "render/world_camera_orbit.h"
#include "render/world_picture_camera.h"

#include <stdbool.h>

/* What the revision says of its camera. */
struct CameraRules
{
    int pitch_flattest;
    int pitch_steepest;
    int pitch_distance;         /* so much further back for each unit of pitch */
    int distance_scale_percent; /* of the whole distance */
    int rest_zoom;              /* before anybody has turned the wheel */
    int zoom_closest;
    int zoom_furthest;
    int wheel_step;         /* of the zoom, for one notch */
    bool zooms_with_height; /* a high view of the world has another distance than a low one */
};

struct Camera
{
    struct CamScript server;
    struct WorldCameraOrbit player;
    struct WorldCameraKeys keys;   /* held now */
    int zoom;                      /* how far back it sits, as the wheel moved it */
    struct ToriDraw_Camera steady; /* without the shake */
    struct ToriDraw_Position eye;
    /* The server's look turns in eighths of `steady`'s units. Good while `steady` shows them. */
    struct
    {
        bool is_valid;
        int pitch;
        int yaw;
        int shown_pitch;
        int shown_yaw;
    } fine_angles;
};

/* Whom it follows. */
struct CameraFocus
{
    int x;
    int z;
    int ground; /* there */
};

/* Where the server wants the eye, or what it is to look at. */
struct CameraTarget
{
    int x;
    int z;
    int height;          /* over the ground there */
    bool ignores_ground; /* `height` is the y itself */
    bool is_immediate;   /* the eye is put there; else it takes a step on the way */
};

/* CAM_ROTATETO_COORDINATE: a turn to look at a point, in so many cycles. */
struct CameraTimedTurn
{
    int x;
    int y;
    int z;
    int look_height; /* of the point over the ground, for what the server says next */
    int start_cycle;
    int duration;
    int easing; /* CamScript_Ease */
};

/* ---- its settings ---- */

/* As before anyone touched it: at a login. */
void
Camera_Reset(
    struct Camera* c,
    struct CameraRules const* rules);
/* How the camera may move now. `near`, `far`: extra distance in a low and in a high view of the
 * world (VIEWPORT_SETZOOM); `view_height`: height of the view in pixels. */
struct WorldCameraLimits
Camera_CalculateLimits(
    struct Camera const* c,
    struct CameraRules const* rules,
    int near,
    int far,
    int view_height);
/* How far back it may sit. */
int
Camera_ClampZoom(
    struct CameraRules const* rules,
    int zoom);
/* Notches of the mouse wheel; more than 0 is nearer, within the rules' limits. */
void
Camera_ZoomByNotches(
    struct Camera* c,
    struct CameraRules const* rules,
    int notches);

/* ---- a step of 20 ms ---- */

/* Moves the shake on. */
void
Camera_BeginStep(struct Camera* c);
/* Ends the server's control, once the camera is back behind the focus after CAM_SMOOTHRESET. */
void
Camera_EndStep(struct Camera* c);

/* `cycle`: the map's, which the server's timed movements count in. */
struct CameraTarget
Camera_FindScriptedEyeTarget(
    struct Camera const* c,
    int cycle);
/* `ground`: height of the ground at the target, here and below. */
void
Camera_StepEyeTowardTarget(
    struct Camera* c,
    struct CameraTarget const* target,
    int ground);
/* A turn that the server gave a time to. False: there is none, and it looks at a target. */
bool
Camera_StepTimedTurn(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    int cycle);
/* Moves what the server lets it look at, if that moves, and returns it. */
struct CameraTarget
Camera_StepScriptedLookTarget(
    struct Camera* c,
    int cycle);
void
Camera_StepAnglesTowardTarget(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct CameraTarget const* target,
    int ground);

/* The point that it looks at goes after the focus, a sixteenth of the way, and is returned. */
struct ToriDraw_Position
Camera_StepTowardFocus(
    struct Camera* c,
    struct CameraFocus const* focus);
/* CAM_MODE 1: the same point, moved by the keys. The focus is where it goes when it is called
 * back. */
struct ToriDraw_Position
Camera_StepFreeCamera(
    struct Camera* c,
    struct CameraFocus const* focus);
/* Turns by the keys and puts the eye behind `point`; or, after CAM_SMOOTHRESET, a step on the way
 * there. `ground_rise`: how much higher than at `point` the ground is near it; the camera then
 * looks from higher up. */
void
Camera_StepBehindPoint(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct ToriDraw_Position const* point,
    int ground_rise);

/* ---- between two steps ---- */

/* CAM_LOOKAT, at once. */
void
Camera_LookAtPoint(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    int x,
    int y,
    int z);
void
Camera_StartTimedTurn(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct CameraTimedTurn const* turn);
/* The player's angles, at rest. `pitch` is not held inside the limits. */
void
Camera_SetPlayerAngles(
    struct Camera* c,
    int pitch,
    int yaw);
/* The mouse's: units of the angles. */
void
Camera_TurnByDrag(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    int right,
    int down);
/* The map's corner has moved by so many tiles. */
void
Camera_ShiftToMap(
    struct Camera* c,
    int tiles_x,
    int tiles_z);

/* ---- for drawing ---- */

/* `steady` and `eye`, with the shake. */
struct WorldPictureCamera
Camera_MakePictureCamera(
    struct Camera const* c,
    struct WorldCameraLimits const* limits);

#endif
