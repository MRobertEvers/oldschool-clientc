#include "plugindrawing/outlines.h"

#include "graphics/convex_hull.h"
#include "render/torirs_world_projection.h"

#include <assert.h>
#include <stdint.h>

enum
{
    NEAR_PLANE = 50,                    /* as for the client's own overlays */
    DIRECTIONS = PLUGIN_OUTLINE_POINTS, /* in which a model's outline is measured */
    ANGLE_BETWEEN_TWO = 2048 / DIRECTIONS
};

bool
PluginProjection_FindPoint(
    struct PluginProjection const* p,
    int x,
    int z,
    int y,
    int* canvas_x,
    int* canvas_y)
{
    assert(p);
    if( x < 128 || z < 128 )
        return false;
    return ToriRS_WorldProjectPoint(
        &p->camera,
        &p->eye,
        p->x,
        p->y,
        p->width,
        p->height,
        NEAR_PLANE,
        x,
        y,
        z,
        canvas_x,
        canvas_y);
}

int
PluginOutline_FindRoundPoints(
    int const* point_xs,
    int const* point_ys,
    int count,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS])
{
    assert(count >= 0);
    assert(count <= PLUGIN_OUTLINE_POINTS);
    return count < 2 ? 0 : ToriDraw_ConvexHull(point_xs, point_ys, count, xs, ys);
}

int
PluginOutline_FindRoundBox(
    struct PluginProjection const* p,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS])
{
    struct ToriDraw_BoundsCylinder const* const bounds = ToriDraw_ModelGetBoundsCylinder(model);
    int corner_xs[8];
    int corner_ys[8];
    int count = 0;

    assert(place);
    if( !bounds || bounds->radius <= 0 )
        return 0;
    for( int i = 0; i < 8; i++ )
        count += PluginProjection_FindPoint(
            p,
            place->x + (i & 1 ? bounds->radius : -bounds->radius),
            place->z + (i & 2 ? bounds->radius : -bounds->radius),
            place->y + (i & 4 ? bounds->min_y : bounds->max_y),
            &corner_xs[count],
            &corner_ys[count]);
    return PluginOutline_FindRoundPoints(corner_xs, corner_ys, count, xs, ys);
}

/* Turns the point (*a, b) and returns its new b. */
static int64_t
rotate_point(
    int64_t* a,
    int64_t b,
    int angle)
{
    int64_t const sin = ToriDraw_Sin(angle & 2047);
    int64_t const cos = ToriDraw_Cos(angle & 2047);
    int64_t const before = *a;

    *a = (b * sin + before * cos) >> 16;
    return (b * cos - before * sin) >> 16;
}

int
PluginOutline_FindRoundModel(
    struct PluginProjection const* p,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS])
{
    vertexint_t const* const vx = ToriDraw_ModelGetVerticesX(model);
    vertexint_t const* const vy = ToriDraw_ModelGetVerticesY(model);
    vertexint_t const* const vz = ToriDraw_ModelGetVerticesZ(model);
    int const vertices = ToriDraw_ModelGetVertexCount(model);
    /* In each direction the vertex that lies the farthest. */
    int64_t farthest[DIRECTIONS];
    int far_xs[DIRECTIONS];
    int far_ys[DIRECTIONS];
    int count = 0;
    bool any = false;

    assert(place);
    if( !vx || !vy || !vz )
        return 0;
    for( int v = 0; v < vertices; v++ )
    {
        int64_t x = vx[v];
        int64_t y = vy[v];
        int64_t z = vz[v];
        int canvas_x;
        int canvas_y;

        if( place->roll )
            y = rotate_point(&x, y, place->roll);
        if( place->pitch )
            y = -rotate_point(&z, -y, place->pitch);
        if( place->yaw )
            z = rotate_point(&x, z, place->yaw);
        if( !PluginProjection_FindPoint(
                p, place->x + (int)x, place->z + (int)z, place->y + (int)y, &canvas_x, &canvas_y) )
            continue;
        for( int i = 0; i < DIRECTIONS; i++ )
        {
            int const angle = i * ANGLE_BETWEEN_TWO;
            int64_t const distance =
                (int64_t)canvas_x * ToriDraw_Cos(angle) + (int64_t)canvas_y * ToriDraw_Sin(angle);

            if( any && distance <= farthest[i] )
                continue;
            farthest[i] = distance;
            far_xs[i] = canvas_x;
            far_ys[i] = canvas_y;
        }
        any = true;
    }
    if( !any )
        return 0;
    /* Each once: v3's hull does not like two in one place. */
    for( int i = 0; i < DIRECTIONS; i++ )
    {
        bool again = false;

        for( int j = 0; j < count && !again; j++ )
            again = far_xs[j] == far_xs[i] && far_ys[j] == far_ys[i];
        if( again )
            continue;
        far_xs[count] = far_xs[i];
        far_ys[count++] = far_ys[i];
    }
    return PluginOutline_FindRoundPoints(far_xs, far_ys, count, xs, ys);
}

int
PluginOutline_MeasureHeight(struct ToriDraw_ModelHandle model)
{
    vertexint_t const* const y = ToriDraw_ModelGetVerticesY(model);
    int const vertices = y ? ToriDraw_ModelGetVertexCount(model) : 0;
    int height = 0;

    for( int i = 0; i < vertices; i++ )
        height = -(int)y[i] > height ? -(int)y[i] : height;
    return height;
}
