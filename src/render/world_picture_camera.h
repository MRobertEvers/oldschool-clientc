#ifndef SRC_RENDER_WORLD_PICTURE_CAMERA_H
#define SRC_RENDER_WORLD_PICTURE_CAMERA_H

/*
 * The camera a world view's picture is drawn with: the view's own camera, moved
 * by the camera shake (CAM_SHAKE) where one runs.
 *
 * The view's camera is the still one: the follow camera and the scripted walks
 * ease it from where it was, and the compass, the minimap, the audio listener
 * and the scripts read it. The shake never reaches it, or its y would climb
 * away a little more every frame. The reference moves its camera by the five
 * jitters, draws the scene, and puts it back (osrs239 class71.java:51-79 and
 * 157-161).
 *
 * Pure: nothing is rolled, stored or put back here. The roll is
 * CamScript_RollShake's, and the same roll gives the same camera however often
 * it is asked for.
 */

#include "toridraw_types.h"

struct CamScript;
struct WorldCameraLimits;

struct WorldPictureCamera
{
    struct ToriDraw_Camera camera;
    /** The eye, in scene fine units. */
    struct ToriDraw_Position pos;
};

/**
 * `still` and `still_pos` (a view's world_camera and world_camera_pos) with the
 * last roll's jitter on every axis that shakes: x, y, z, yaw, pitch. The yaw
 * wraps at a turn and the pitch stays inside the revision's band. With no shake
 * the two are copied as they are.
 */
void
WorldPictureCamera_Make(
    struct WorldPictureCamera* out,
    struct ToriDraw_Camera const* still,
    struct ToriDraw_Position const* still_pos,
    struct CamScript const* shake,
    struct WorldCameraLimits const* limits);

#endif /* SRC_RENDER_WORLD_PICTURE_CAMERA_H */
