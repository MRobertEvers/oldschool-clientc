#include "ui/torirs_chrome_handle.h"

#include <assert.h>

static int
handle_edge_length(struct ToriRSChromeHandleRoom const* room, int edge)
{
    return edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT ? room->window_h
                                                                               : room->window_w;
}

static int
handle_clamp(int v, int lo, int hi)
{
    if( v > hi )
        v = hi;
    return v < lo ? lo : v;
}

static struct ToriRSChromeHandleBox
handle_box_at(struct ToriRSChromeHandleRoom const* room, int edge, int middle)
{
    struct ToriRSChromeHandleBox box;
    int const from = middle - room->length / 2;

    assert(edge >= 0);
    assert(edge < TORIRS_CHROME_HANDLE_COUNT);
    if( edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT )
    {
        box.x = edge == TORIRS_CHROME_HANDLE_LEFT ? 0 : room->window_w - room->depth;
        box.y = from;
        box.w = room->depth;
        box.h = room->length;
    }
    else
    {
        box.x = from;
        box.y = edge == TORIRS_CHROME_HANDLE_TOP ? 0 : room->window_h - room->depth;
        box.w = room->length;
        box.h = room->depth;
    }
    return box;
}

/** The first blocked box that `box`, with its gap, runs into; -1 for none. */
static int
handle_hit(struct ToriRSChromeHandleRoom const* room, struct ToriRSChromeHandleBox box)
{
    for( int i = 0; i < room->blocked_count; i++ )
    {
        struct ToriRSChromeHandleBox const* b = &room->blocked[i];

        if( b->w > 0 && b->h > 0 && box.x < b->x + b->w + room->gap &&
            b->x < box.x + box.w + room->gap && box.y < b->y + b->h + room->gap &&
            b->y < box.y + box.h + room->gap )
            return i;
    }
    return -1;
}

/**
 * The free middle nearest to `want` in one direction, or -1. Each step jumps
 * clear of the box it ran into, so it ends after at most one per box.
 */
static int
handle_seek(struct ToriRSChromeHandleRoom const* room, int edge, int want, int direction)
{
    int const half = room->length / 2;
    int const lo = room->gap + half;
    int const hi = handle_edge_length(room, edge) - room->gap - (room->length - half);
    int const upright = edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT;
    int at = want;

    while( at >= lo && at <= hi )
    {
        int const hit = handle_hit(room, handle_box_at(room, edge, at));
        struct ToriRSChromeHandleBox const* b;
        int from;
        int size;

        if( hit < 0 )
            return at;
        b = &room->blocked[hit];
        from = upright ? b->y : b->x;
        size = upright ? b->h : b->w;
        at = direction > 0 ? from + size + room->gap + half
                           : from - room->gap - (room->length - half);
    }
    return -1;
}

static void
handle_edge_point(
    struct ToriRSChromeHandleRoom const* room, int edge, int middle, int* out_x, int* out_y)
{
    if( edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT )
    {
        *out_x = edge == TORIRS_CHROME_HANDLE_LEFT ? 0 : room->window_w;
        *out_y = middle;
    }
    else
    {
        *out_x = middle;
        *out_y = edge == TORIRS_CHROME_HANDLE_TOP ? 0 : room->window_h;
    }
}

static void
handle_check(struct ToriRSChromeHandleRoom const* room)
{
    assert(room);
    assert(room->window_w > 0);
    assert(room->window_h > 0);
    assert(room->length > 0);
    assert(room->depth > 0);
    assert(room->gap >= 0);
    assert(room->blocked_count >= 0);
    if( room->blocked_count > 0 )
        assert(room->blocked);
}

int
ToriRSChromeHandle_Place(
    struct ToriRSChromeHandleRoom const* room,
    struct ToriRSChromeHandlePlace const* chosen,
    struct ToriRSChromeHandlePlace* out_place,
    struct ToriRSChromeHandleBox* out_box)
{
    long long best = -1;
    int best_edge = 0;
    int best_middle = 0;
    int from_x;
    int from_y;

    handle_check(room);
    assert(chosen);
    assert(chosen->edge >= 0);
    assert(chosen->edge < TORIRS_CHROME_HANDLE_COUNT);
    assert(out_place);
    assert(out_box);
    handle_edge_point(
        room, chosen->edge,
        (int)((long long)chosen->along_milli * handle_edge_length(room, chosen->edge) / 1000),
        &from_x, &from_y);
    for( int edge = 0; edge < TORIRS_CHROME_HANDLE_COUNT; edge++ )
    {
        int const upright = edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT;
        int const half = room->length / 2;
        int const lo = room->gap + half;
        int const hi = handle_edge_length(room, edge) - room->gap - (room->length - half);
        int const want = handle_clamp(upright ? from_y : from_x, lo, hi);

        if( hi < lo )
            continue;
        for( int direction = -1; direction <= 1; direction += 2 )
        {
            int const at = handle_seek(room, edge, want, direction);
            long long dx;
            long long dy;
            long long far;
            int x;
            int y;

            if( at < 0 )
                continue;
            handle_edge_point(room, edge, at, &x, &y);
            dx = x - from_x;
            dy = y - from_y;
            /* Along the same edge counts as half as far: the thumb looks
             * there first. */
            far = (dx * dx + dy * dy) * (edge == chosen->edge ? 1 : 4);
            if( best < 0 || far < best )
            {
                best = far;
                best_edge = edge;
                best_middle = at;
            }
        }
    }
    if( best < 0 )
        return 0;
    out_place->edge = best_edge;
    out_place->along_milli =
        (int)((long long)best_middle * 1000 / handle_edge_length(room, best_edge));
    *out_box = handle_box_at(room, best_edge, best_middle);
    return 1;
}

struct ToriRSChromeHandlePlace
ToriRSChromeHandle_FromPoint(struct ToriRSChromeHandleRoom const* room, int x, int y)
{
    struct ToriRSChromeHandlePlace place;
    int far[TORIRS_CHROME_HANDLE_COUNT];
    int edge = 0;

    handle_check(room);
    far[TORIRS_CHROME_HANDLE_LEFT] = x;
    far[TORIRS_CHROME_HANDLE_RIGHT] = room->window_w - x;
    far[TORIRS_CHROME_HANDLE_TOP] = y;
    far[TORIRS_CHROME_HANDLE_BOTTOM] = room->window_h - y;
    for( int i = 1; i < TORIRS_CHROME_HANDLE_COUNT; i++ )
        if( far[i] < far[edge] )
            edge = i;
    place.edge = edge;
    place.along_milli =
        (int)((long long)handle_clamp(
                  edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT ? y : x, 0,
                  handle_edge_length(room, edge))
              * 1000 / handle_edge_length(room, edge));
    return place;
}

struct ToriRSChromeHandleBox
ToriRSChromeHandle_Box(
    struct ToriRSChromeHandleRoom const* room, struct ToriRSChromeHandlePlace const* place)
{
    int const half = room->length / 2;
    int const long_side = handle_edge_length(room, place->edge);

    handle_check(room);
    return handle_box_at(
        room, place->edge,
        handle_clamp(
            (int)((long long)place->along_milli * long_side / 1000), room->gap + half,
            long_side - room->gap - (room->length - half)));
}
