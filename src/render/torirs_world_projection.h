#ifndef TORIRS_WORLD_PROJECTION_H
#define TORIRS_WORLD_PROJECTION_H

#include <assert.h>
#include <math.h>
#include <stdint.h>

#include "impl/projection/projection.scalar_reference.h"
#include "toridraw_math.h"
#include "toridraw_types.h"

/* n / d for a positive int d, in 32 bits whenever n fits in one -- every
 * point inside a scene -- and in 64 only past that. The same truncating
 * quotient either way; on ARMv7 a 64-bit divide is __aeabi_ldivmod ->
 * __divmoddi4 -> __udivmoddi4, three calls where the 32-bit one is one, and
 * an entity overlay asks this twice per entity per frame. */
static inline int64_t
torirs_world_projection_div(int64_t n, int d)
{
    assert(d > 0);
    if( n >= INT32_MIN && n <= INT32_MAX )
        return (int32_t)n / d;
    return n / d;
}

/**
 * Pure camera-relative world-point projection shared by App overlays and the
 * deterministic UITree redraw harness.
 *
 * Coordinates use the client's world convention (up is negative Y). The
 * caller owns world/terrain bounds checks and supplies the absolute point and
 * viewport. `near_plane_z` is explicit so this helper cannot silently disagree
 * with the renderer configuration.
 */
static inline int
ToriRS_WorldProjectPoint(
    struct ToriDraw_Camera const* camera,
    struct ToriDraw_Position const* eye,
    int viewport_x,
    int viewport_y,
    int viewport_w,
    int viewport_h,
    int near_plane_z,
    int world_x,
    int world_y,
    int world_z,
    int* out_x,
    int* out_y)
{
    int dx, dy, dz, tmp;
    int sin_pitch, cos_pitch, sin_yaw, cos_yaw;
    int scale;

    if( viewport_w <= 0 || viewport_h <= 0 )
        return 0;
    assert(camera);
    assert(eye);
    assert(out_x);
    assert(out_y);

    dx = world_x - eye->x;
    dy = world_y - eye->y;
    dz = world_z - eye->z;

    sin_pitch = ToriDraw_Sin(camera->pitch);
    cos_pitch = ToriDraw_Cos(camera->pitch);
    sin_yaw = ToriDraw_Sin(camera->yaw);
    cos_yaw = ToriDraw_Cos(camera->yaw);

    /* The products in 64 bits. A point and eye inside one scene are at most
     * ~13,000 units apart and every product fits an int, so this is the same
     * arithmetic there; a point (or an eye, as on a replay back-step's first
     * frame) thousands of tiles away overflowed int, which is undefined. The
     * reference projects in floats, where it does not wrap either. */
    tmp = (int)(((int64_t)dz * sin_yaw + (int64_t)dx * cos_yaw) >> 16);
    dz = (int)(((int64_t)dz * cos_yaw - (int64_t)dx * sin_yaw) >> 16);
    dx = tmp;

    tmp = (int)(((int64_t)dy * cos_pitch - (int64_t)dz * sin_pitch) >> 16);
    dz = (int)(((int64_t)dy * sin_pitch + (int64_t)dz * cos_pitch) >> 16);
    dy = tmp;

    if( near_plane_z <= 0 )
        near_plane_z = 50;
    if( dz < near_plane_z )
        return 0;

    if( camera->projection_mode == TORIDRAW_PROJECTION_MODE_FOV )
        scale = toridraw_projection_scale_from_fov(camera->fov_rpi2048);
    else
        scale = camera->projection_scale;
    if( scale <= 0 )
        scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;

    {
        int64_t const sx = torirs_world_projection_div((int64_t)dx * scale, dz);
        int64_t const sy = torirs_world_projection_div((int64_t)dy * scale, dz);
        /* Millions of pixels off the viewport is not a point on it. */
        if( sx < -(1 << 24) || sx > (1 << 24) || sy < -(1 << 24) || sy > (1 << 24) )
            return 0;
        *out_x = viewport_x + viewport_w / 2 + (int)sx;
        *out_y = viewport_y + viewport_h / 2 + (int)sy;
    }
    return 1;
}

/** Inverse of the point projector at a horizontal world plane. Sailing uses
 * the cursor ray at the boat's height, rather than a tile's rounded center.
 * Parallel rays and intersections behind the eye are ordinary misses. */
static inline int
ToriRS_WorldUnprojectPlane(
    struct ToriDraw_Camera const* camera,
    struct ToriDraw_Position const* eye,
    int viewport_x, int viewport_y, int viewport_w, int viewport_h,
    int screen_x, int screen_y, int plane_y,
    double* out_x, double* out_z)
{
    assert(camera);
    assert(eye);
    assert(out_x);
    assert(out_z);
    if( viewport_w <= 0 || viewport_h <= 0 ) return 0;
    int scale = camera->projection_mode == TORIDRAW_PROJECTION_MODE_FOV
                    ? toridraw_projection_scale_from_fov(camera->fov_rpi2048)
                    : camera->projection_scale;
    if( scale <= 0 ) scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    double rx = (double)(screen_x - viewport_x - viewport_w / 2) / scale;
    double ry = (double)(screen_y - viewport_y - viewport_h / 2) / scale;
    double cp = ToriDraw_Cos(camera->pitch) / 65536.0;
    double sp = ToriDraw_Sin(camera->pitch) / 65536.0;
    double cy = ToriDraw_Cos(camera->yaw) / 65536.0;
    double sy = ToriDraw_Sin(camera->yaw) / 65536.0;
    double dy = ry * cp + sp;
    double pz = cp - ry * sp;
    if( fabs(dy) < 0.00001 ) return 0;
    double distance = (plane_y - eye->y) / dy;
    if( distance <= 0.0 ) return 0;
    *out_x = eye->x + (rx * cy - pz * sy) * distance;
    *out_z = eye->z + (pz * cy + rx * sy) * distance;
    return 1;
}

/** Construct the reference follow-camera eye around an already-settled orbit
 * anchor. `pitch`, `yaw`, and `distance` use the same integer units as App. */
static inline void
ToriRS_OrbitCameraEye(
    int target_x,
    int target_y,
    int target_z,
    int pitch,
    int yaw,
    int distance,
    struct ToriDraw_Position* out_eye)
{
    int off_x = 0;
    int off_y = 0;
    int off_z = distance;
    int inv_pitch = (2048 - pitch) & 0x7ff;
    int inv_yaw = (2048 - yaw) & 0x7ff;

    assert(out_eye);
    if( inv_pitch != 0 )
    {
        int sin = ToriDraw_Sin(inv_pitch);
        int cos = ToriDraw_Cos(inv_pitch);
        int tmp = (off_y * cos - distance * sin) >> 16;
        off_z = (off_y * sin + distance * cos) >> 16;
        off_y = tmp;
    }
    if( inv_yaw != 0 )
    {
        int sin = ToriDraw_Sin(inv_yaw);
        int cos = ToriDraw_Cos(inv_yaw);
        int tmp = (off_z * sin + off_x * cos) >> 16;
        off_z = (off_z * cos - off_x * sin) >> 16;
        off_x = tmp;
    }

    out_eye->x = target_x - off_x;
    out_eye->y = target_y - off_y;
    out_eye->z = target_z - off_z;
}

#endif
