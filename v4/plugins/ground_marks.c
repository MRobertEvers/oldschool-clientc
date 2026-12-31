/* The tiles that plugins mark as part of the ground, as triangles in the world: for a renderer that
 * tests depth. */
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
#include "render/torirs_render.h"

#include <assert.h>
#include <math.h>

enum
{
    LIFT = 3, /* over the ground, or the two would fight for the depth */
    TRIANGLE_VERTICES = 6,
    MARK_RECTANGLES = 5 /* its inside, and four sides */
};

static struct ToriRS_WorldOverlayVertex*
add_rectangle(
    struct ToriRS_WorldOverlayVertex* out,
    float x0,
    float x1,
    float z0,
    float z1,
    float y,
    uint32_t argb)
{
    float const xs[TRIANGLE_VERTICES] = { x0, x1, x1, x0, x1, x0 };
    float const zs[TRIANGLE_VERTICES] = { z0, z0, z1, z0, z1, z1 };

    for( int i = 0; i < TRIANGLE_VERTICES; i++ )
        *out++ = (struct ToriRS_WorldOverlayVertex){ xs[i], y, zs[i], argb };
    return out;
}

/* Four strips on the ground, each about as many pixels wide as asked for where it is, and past the
 * corners by half of that, so that they close. */
static struct ToriRS_WorldOverlayVertex*
add_border(
    struct ToriRS_WorldOverlayVertex* out,
    struct PluginGroundMark const* mark,
    int camera_x,
    int camera_z)
{
    float const x = (float)mark->x * 128;
    float const z = (float)mark->z * 128;
    float const y = (float)(mark->y - LIFT);
    double const distance = hypot(x + 64 - camera_x, z + 64 - camera_z);
    float const half = (float)(fmax(1.5, distance / 760.0) * mark->line_width);

    out = add_rectangle(out, x - half, x + 128 + half, z - half, z + half, y, mark->line_colour);
    out = add_rectangle(
        out, x + 128 - half, x + 128 + half, z - half, z + 128 + half, y, mark->line_colour);
    out = add_rectangle(
        out, x - half, x + 128 + half, z + 128 - half, z + 128 + half, y, mark->line_colour);
    return add_rectangle(out, x - half, x + half, z - half, z + 128 + half, y, mark->line_colour);
}

int
Plugins_BuildMarkTriangles(
    struct Plugins* p,
    int camera_x,
    int camera_z,
    int* first_line)
{
    struct ToriRS_WorldOverlayVertex* next;

    assert(p);
    assert(first_line);
    ToriMem_Free(ToriMem_Plugins(), p->mark_triangles);
    p->mark_triangles = NULL;
    *first_line = 0;
    if( p->ground_mark_count == 0 )
        return 0;
    p->mark_triangles = next = ToriMem_Alloc(
        ToriMem_Plugins(),
        (size_t)p->ground_mark_count * MARK_RECTANGLES * TRIANGLE_VERTICES *
            sizeof(*p->mark_triangles));
    assert(next);
    for( int i = 0; i < p->ground_mark_count; i++ )
    {
        struct PluginGroundMark const* const mark = &p->ground_marks[i];

        if( mark->fill_colour )
            next = add_rectangle(
                next,
                (float)mark->x * 128,
                (float)mark->x * 128 + 128,
                (float)mark->z * 128,
                (float)mark->z * 128 + 128,
                (float)(mark->y - LIFT),
                mark->fill_colour);
    }
    *first_line = (int)(next - p->mark_triangles);
    for( int i = 0; i < p->ground_mark_count; i++ )
        if( p->ground_marks[i].line_width > 0 )
            next = add_border(next, &p->ground_marks[i], camera_x, camera_z);
    return (int)(next - p->mark_triangles);
}
