#include "render/world_picture_camera.h"

#include "render/cam_script.h"
#include "render/world_camera_orbit.h"

#include <assert.h>

/* The axes in CAM_SHAKE's order (class71.java:61-79). */
enum
{
    SHAKE_AXIS_X = 0,
    SHAKE_AXIS_Y = 1,
    SHAKE_AXIS_Z = 2,
    SHAKE_AXIS_YAW = 3,
    SHAKE_AXIS_PITCH = 4,
};

void
WorldPictureCamera_Make(
    struct WorldPictureCamera* out,
    struct ToriDraw_Camera const* still,
    struct ToriDraw_Position const* still_pos,
    struct CamScript const* shake,
    struct WorldCameraLimits const* limits)
{
    int jitter;

    assert(out);
    assert(still);
    assert(still_pos);
    assert(shake);
    assert(limits);
    out->camera = *still;
    out->pos = *still_pos;
    if( CamScript_ShakeJitter(shake, SHAKE_AXIS_X, &jitter) )
        out->pos.x += jitter;
    if( CamScript_ShakeJitter(shake, SHAKE_AXIS_Y, &jitter) )
        out->pos.y += jitter;
    if( CamScript_ShakeJitter(shake, SHAKE_AXIS_Z, &jitter) )
        out->pos.z += jitter;
    if( CamScript_ShakeJitter(shake, SHAKE_AXIS_YAW, &jitter) )
        out->camera.yaw = (out->camera.yaw + jitter) & 0x7ff;
    if( CamScript_ShakeJitter(shake, SHAKE_AXIS_PITCH, &jitter) )
        out->camera.pitch = WorldCameraLimits_ClampPitch(limits, out->camera.pitch + jitter);
}
