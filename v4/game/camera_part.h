#ifndef V4_GAME_CAMERA_PART_H
#define V4_GAME_CAMERA_PART_H

/*
 * GameCore's part for the camera (camera.c; the server's packets for it: packets_camera.c).
 *
 * Two move it, and neither knows of the other: the server (v3's CamScript: where to, how fast, and
 * the shake) and the player (v3's WorldCameraOrbit: behind whom it follows, by his keys and mouse).
 * Who of them has it, the way back from the one to the other, and what the ground is like where it
 * goes is GameCore's to say. What comes of it is `still` and `eye`.
 *
 * Places are fine units of the map in use, a tile is 128; up is less y.
 */
#include "render/cam_script.h"
#include "render/world_camera_orbit.h"
#include "render/world_picture_camera.h"

#include <stdbool.h>

struct GameCore;
struct RevConfigCameraItem;
struct RevPacket;
struct World;

struct CameraPart
{
    struct CamScript server;
    struct WorldCameraOrbit player;
    struct WorldCameraKeys keys;  /* held now */
    int zoom;                     /* how far back it sits, as the wheel moved it */
    struct ToriDraw_Camera still; /* without the shake */
    struct ToriDraw_Position eye;
    /* The server's look turns in eighths of `still`'s units. Good while `still` shows them. */
    struct
    {
        bool is;
        int pitch;
        int yaw;
        int shown_pitch;
        int shown_yaw;
    } fine;
};

/* Whom it follows. */
struct CameraFocus
{
    int x;
    int z;
    int ground; /* there */
};

/* As before anyone touched it: at a login. */
void
CameraPart_Reset(
    struct CameraPart* c,
    struct RevConfigCameraItem const* rules);
/* What it may do now. `near`, `far`: how much farther back it sits in a low and in a high view of
 * the world (VIEWPORT_SETZOOM), and `height` that view's. */
struct WorldCameraLimits
CameraPart_Limits(
    struct CameraPart const* c,
    struct RevConfigCameraItem const* rules,
    int near,
    int far,
    int height);
/* How far back it may sit. */
int
CameraPart_ClampZoom(
    struct RevConfigCameraItem const* rules,
    int zoom);
/* 20 ms. `focus` NULL: nobody is here to be followed, and it stays unless the server moves it. */
void
CameraPart_Step(
    struct CameraPart* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus);
/* CAM_LOOKAT, at once. */
void
CameraPart_LookAt(
    struct CameraPart* c,
    struct WorldCameraLimits const* limits,
    int x,
    int y,
    int z);

struct WorldCameraLimits
GameCore_CameraLimits(struct GameCore const* core);
/* 20 ms, after World's. */
void
GameCore_StepCamera(struct GameCore* core);
/* The mouse's: units of its angles; and notches of the wheel, > 0 is nearer, as far as the revision
 * lets it. */
void
GameCore_DragCamera(
    struct GameCore* core,
    int right,
    int down);
void
GameCore_WheelCamera(
    struct GameCore* core,
    int notches);
/* The map moved under it: tiles. */
void
GameCore_ShiftCamera(
    struct GameCore* core,
    int tiles_x,
    int tiles_z);
/* What the picture is drawn with: with the shake. */
struct WorldPictureCamera
GameCore_PictureCamera(struct GameCore const* core);

/* packets_camera.c: CAM_*, HINT_ARROW, the round map's two packets, and the server's rules for the
 * menu. False: not one of them. */
bool
GameCore_HandleCameraPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

#endif
