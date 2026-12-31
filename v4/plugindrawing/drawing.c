#include "plugindrawing/drawing.h"

#include "mem/torirs_mem.h"
#include "plugin/torirs_plugin_host.h"
#include "render/panel_overlay_stage.h"
#include "render/torirs_polygon.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

#define OPAQUE 0xff000000u

void
PluginDrawing_Free(struct PluginDrawing* d)
{
    assert(d);
    ToriMem_Free(ToriMem_Plugins(), d->items);
    *d = (struct PluginDrawing){ 0 };
}

int
PluginDrawing_AddItem(
    struct PluginDrawing* d,
    struct UITreeEntityOverlay const* item)
{
    assert(d);
    assert(item);
    if( d->panel_stage )
        return PanelOverlayStage_Push(d->panel_stage, item);
    if( d->count == d->cap )
    {
        d->cap = d->cap ? d->cap * 2 : 64;
        d->items = ToriMem_Realloc(ToriMem_Plugins(), d->items, (size_t)d->cap * sizeof(*d->items));
        assert(d->items);
    }
    d->items[d->count++] = *item;
    return 1;
}

static int
get_min(
    int a,
    int b)
{
    return a < b ? a : b;
}

int
PluginDrawing_AddLine(
    struct PluginDrawing* d,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb,
    int width)
{
    assert(width > 0);
    return PluginDrawing_AddItem(
        d,
        &(struct UITreeEntityOverlay){
            .kind = UITREE_ENTITY_OVERLAY_LINE,
            .x = get_min(x0, x1),
            .y = get_min(y0, y1),
            .w = abs(x1 - x0),
            .h = abs(y1 - y0),
            .color = rgb | OPAQUE,
            .line_width = (uint8_t)get_min(width, 255),
            .line_direction = (x0 < x1) != (y0 < y1),
        });
}

int
PluginDrawing_AddRect(
    struct PluginDrawing* d,
    int x,
    int y,
    int w,
    int h,
    uint32_t rgb,
    int alpha)
{
    int const xs[4] = { x, x + w, x + w, x };
    int const ys[4] = { y, y, y + h, y + h };

    if( alpha <= 0 )
        return PluginDrawing_AddPolygon(d, xs, ys, 4, 0, 0, rgb, TORIRS_TILE_OUTLINE_WIDTH_DEFAULT);
    return PluginDrawing_AddItem(
        d,
        &(struct UITreeEntityOverlay){
            .kind = UITREE_ENTITY_OVERLAY_RECT,
            .x = x,
            .y = y,
            .w = w,
            .h = h,
            .color = rgb | OPAQUE,
            .trans = 255 - get_min(alpha, 255),
        });
}

/* ---- a filled polygon ---- */

/* The list's own filled polygon is a convex one. */
static int
fill_convex(
    struct PluginDrawing* d,
    int const* xs,
    int const* ys,
    int count,
    uint32_t rgb,
    int alpha)
{
    PluginDrawing_AddItem(
        d,
        &(struct UITreeEntityOverlay){
            .kind = UITREE_ENTITY_OVERLAY_POLY_BEGIN,
            .color = rgb | OPAQUE,
            .trans = 255 - get_min(alpha, 255),
        });
    for( int i = 0; i < count; i++ )
        PluginDrawing_AddItem(
            d,
            &(struct UITreeEntityOverlay){
                .kind = UITREE_ENTITY_OVERLAY_POLY_POINT, .x = xs[i], .y = ys[i] });
    PluginDrawing_AddItem(
        d, &(struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_POLY_END });
    return count + 2;
}

/* It turns one way at every corner, and only once around: a star turns twice. */
static bool
is_convex(
    int const* xs,
    int const* ys,
    int count)
{
    int turn = 0;
    int ups = 0;
    int last_up = 0;

    for( int i = 0; i < count; i++ )
    {
        int const j = (i + 1) % count;
        int const k = (i + 2) % count;
        int64_t const cross = ((int64_t)xs[j] - xs[i]) * ((int64_t)ys[k] - ys[j]) -
                              ((int64_t)ys[j] - ys[i]) * ((int64_t)xs[k] - xs[j]);
        int const way = (cross > 0) - (cross < 0);
        int const up = (ys[j] > ys[i]) - (ys[j] < ys[i]);

        if( way && turn && way != turn )
            return false;
        turn = way ? way : turn;
        ups += up && last_up && up != last_up;
        last_up = up ? up : last_up;
    }
    return ups <= 2;
}

/* One edge of the polygon, from its upper end to its lower one. */
struct PolygonEdge
{
    int x0;
    int y0;
    int x1;
    int y1;
    double middle; /* where it crosses the middle of the strip */
};

static double
get_edge_x(
    struct PolygonEdge const* e,
    double y)
{
    return e->x0 + (double)(e->x1 - e->x0) * (y - e->y0) / (e->y1 - e->y0);
}

static int
compare_edge_middles(
    void const* a,
    void const* b)
{
    double const d =
        ((struct PolygonEdge const*)a)->middle - ((struct PolygonEdge const*)b)->middle;

    return (d > 0) - (d < 0);
}

static int
compare_ints(
    void const* a,
    void const* b)
{
    return (*(int const*)a > *(int const*)b) - (*(int const*)a < *(int const*)b);
}

/* The edges that run through the whole strip, from left to right. */
static int
find_edges_through_strip(
    int const* xs,
    int const* ys,
    int count,
    int top,
    int bottom,
    struct PolygonEdge* out)
{
    int n = 0;

    for( int i = 0; i < count; i++ )
    {
        int const j = (i + 1) % count;
        int const a = ys[i] <= ys[j] ? i : j;
        int const b = a == i ? j : i;
        struct PolygonEdge e = { xs[a], ys[a], xs[b], ys[b], 0 };

        if( e.y0 == e.y1 || e.y0 > top || e.y1 < bottom )
            continue;
        e.middle = get_edge_x(&e, (top + bottom) * 0.5);
        out[n++] = e;
    }
    qsort(out, (size_t)n, sizeof(*out), compare_edge_middles);
    return n;
}

/* Two that cross inside it: the strip ends there. */
static int
find_first_crossing(
    struct PolygonEdge const* edges,
    int count,
    int top,
    int bottom)
{
    for( int i = 0; i + 1 < count; i++ )
    {
        double const above = get_edge_x(&edges[i + 1], top) - get_edge_x(&edges[i], top);
        double const below = get_edge_x(&edges[i + 1], bottom) - get_edge_x(&edges[i], bottom);
        int row;

        if( above * below >= 0 )
            continue;
        row = top + (int)((bottom - top) * above / (above - below) + 0.5);
        if( row > top && row < bottom )
            bottom = row;
    }
    return bottom;
}

/* In strips from corner to corner. In one there are only edges that run through it, so between the
 * first and the second, the third and the fourth, it is inside. */
static int
fill_irregular_polygon(
    struct PluginDrawing* d,
    int const* xs,
    int const* ys,
    int count,
    uint32_t rgb,
    int alpha)
{
    int rows[TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX];
    struct PolygonEdge* const edges =
        ToriMem_Alloc(ToriMem_Plugins(), (size_t)count * sizeof(*edges)); /* too many for a stack */
    int taken = 0;

    assert(edges);
    memcpy(rows, ys, (size_t)count * sizeof(*rows));
    qsort(rows, (size_t)count, sizeof(*rows), compare_ints);
    for( int i = 0; i + 1 < count; i++ )
        for( int top = rows[i]; top < rows[i + 1]; )
        {
            int bottom = rows[i + 1];
            int n = find_edges_through_strip(xs, ys, count, top, bottom, edges);
            int const crossing = find_first_crossing(edges, n, top, bottom);

            if( crossing < bottom )
            {
                bottom = crossing;
                for( int e = 0; e < n; e++ )
                    edges[e].middle = get_edge_x(&edges[e], (top + bottom) * 0.5);
                qsort(edges, (size_t)n, sizeof(*edges), compare_edge_middles);
            }
            for( int e = 0; e + 1 < n; e += 2 )
            {
                int const px[4] = { (int)get_edge_x(&edges[e], top),
                                    (int)get_edge_x(&edges[e + 1], top),
                                    (int)get_edge_x(&edges[e + 1], bottom),
                                    (int)get_edge_x(&edges[e], bottom) };
                int const py[4] = { top, top, bottom, bottom };

                taken += fill_convex(d, px, py, 4, rgb, alpha);
            }
            top = bottom;
        }
    ToriMem_Free(ToriMem_Plugins(), edges);
    return taken;
}

int
PluginDrawing_AddPolygon(
    struct PluginDrawing* d,
    int const* xs,
    int const* ys,
    int count,
    uint32_t fill_rgb,
    int fill_alpha,
    uint32_t outline_rgb,
    int outline_width)
{
    int taken = 0;

    assert(d);
    assert(xs);
    assert(ys);
    assert(count > 0);
    assert(count <= TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX);
    if( fill_alpha > 0 && count >= 3 )
        taken += count <= TORIRS_POLYGON_MAX_POINTS && is_convex(xs, ys, count)
                     ? fill_convex(d, xs, ys, count, fill_rgb, fill_alpha)
                     : fill_irregular_polygon(d, xs, ys, count, fill_rgb, fill_alpha);
    if( outline_width > 0 )
        for( int i = 0; i < (count == 2 ? 1 : count) && count > 1; i++ )
            taken += PluginDrawing_AddLine(
                d,
                xs[i],
                ys[i],
                xs[(i + 1) % count],
                ys[(i + 1) % count],
                outline_rgb,
                outline_width);
    return taken;
}
