#ifndef V4_GAME_CAMERA_H
#define V4_GAME_CAMERA_H

/*
 * GameCore's work for the camera (camera.c; the server's packets for it: packets_camera.c): who
 * controls it, whom it follows, and what the ground is like where it goes. The arithmetic is
 * camera/camera.h's.
 *
 * The server moves it (CAM_*), or the player behind whom it follows, or the player's keys alone
 * (CAM_MODE 1), and none of them knows of the others.
 */
#include "camera/camera.h"

#include <stdbool.h>

struct GameCore;
struct RevConfigCameraItem;
struct RevPacket;
struct World;

struct CameraRules
GameCore_MakeCameraRules(struct RevConfigCameraItem const* from);
/* As before anyone touched it: at a login. */
void
GameCore_ResetCamera(struct GameCore* core);
/* One step of 20 ms on `map`. `focus` NULL: there is nobody to follow, and only the server moves
 * the camera. */
void
GameCamera_Step(
    struct Camera* c,
    struct WorldCameraLimits const* limits,
    struct World const* map,
    int level,
    struct CameraFocus const* focus);

struct WorldCameraLimits
GameCore_GetCameraLimits(struct GameCore const* core);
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

/* Notches of the mouse wheel; more than 0 is nearer, within the revision's limits. */
void
GameCore_ZoomCamera(
    struct GameCore* core,
    int notches);
/* The camera for drawing, with the shake. */
struct WorldPictureCamera
GameCore_GetPictureCamera(struct GameCore const* core);

/* packets_camera.c: CAM_*, HINT_ARROW, the round map's two packets, and the server's rules for the
 * menu. False: not one of them. */
bool
GameCore_HandleCameraPacket(
    struct GameCore* core,
    struct RevPacket const* packet);

#endif
