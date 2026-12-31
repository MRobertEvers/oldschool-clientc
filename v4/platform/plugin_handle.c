/* As v3 has it: src/app/app_chrome.c, app_chrome_handle_blocked. */
#include "platform/plugin_handle.h"

#include "game/picture.h"
#include "ui/torirs_chrome_handle.h"
#include "ui/uitree_emit.h"

#include <assert.h>
#include <string.h>

enum
{
    CELLS = 128,      /* along an edge: a few pixels each, on the phones there are */
    GAP_CELLS = 6,    /* a smaller gap has no room for the handle, and is covered too */
    BAND_PERCENT = 8, /* of the height: so far from its edge the handle reaches */
    STEADY = 4        /* pictures, until the surfaces are told */
};

struct Span
{
    int from;
    int to;
};

static void
mark_cells(
    unsigned char cells[CELLS],
    int from,
    int to,
    int length)
{
    int first = from * CELLS / length;
    int end = (to * CELLS + length - 1) / length;

    first = first < 0 ? 0 : first;
    end = end > CELLS ? CELLS : end;
    if( end > first )
        memset(cells + first, 1, (size_t)(end - first));
}

/* The next stretch of marked cells from `at` on, over gaps that are too small. False: no more. */
static bool
find_covered_span(
    unsigned char const cells[CELLS],
    int at,
    struct Span* span)
{
    int clear = 0;

    while( at < CELLS && !cells[at] )
        at++;
    if( at == CELLS )
        return false;
    span->from = at;
    for( ; at < CELLS && clear < GAP_CELLS; at++ )
    {
        clear = cells[at] ? 0 : clear + 1;
        if( cells[at] )
            span->to = at + 1;
    }
    return true;
}

/* False: it is not drawn there, or is no part of the interface, or is the ground of all of it. */
static bool
clip_to_screen(
    struct UITreeEmitDesc const* entry,
    int canvas_width,
    int canvas_height,
    struct Span* x,
    struct Span* y)
{
    struct UITreeEmitClip const* const clip = &entry->clip;

    if( entry->kind == UITREE_EMIT_NONE || entry->kind == UITREE_EMIT_WORLD ||
        entry->kind == UITREE_EMIT_WORLDMAP || entry->kind == UITREE_EMIT_ENTITY_OVERLAY ||
        entry->kind == UITREE_EMIT_DEBUG_OVERLAY )
        return false;
    x->from = entry->x > clip->x ? entry->x : clip->x;
    y->from = entry->y > clip->y ? entry->y : clip->y;
    x->to = entry->x + entry->w < clip->x + clip->w ? entry->x + entry->w : clip->x + clip->w;
    y->to = entry->y + entry->h < clip->y + clip->h ? entry->y + entry->h : clip->y + clip->h;
    return x->to > x->from && y->to > y->from &&
           ((x->to - x->from) * 4 <= canvas_width * 3 ||
            (y->to - y->from) * 4 <= canvas_height * 3);
}

static struct ToriRSChromeHandleBox
make_box(
    int edge,
    struct Span const* cells,
    int width,
    int height)
{
    int const band = height * BAND_PERCENT / 100;
    bool const upright = edge == TORIRS_CHROME_HANDLE_LEFT || edge == TORIRS_CHROME_HANDLE_RIGHT;
    int const length = upright ? height : width;
    int const from = cells->from * length / CELLS;
    int const to = (cells->to * length + CELLS - 1) / CELLS;

    return upright
               ? (struct ToriRSChromeHandleBox){ edge == TORIRS_CHROME_HANDLE_LEFT ? 0
                                                                                   : width - band,
                                                 from,
                                                 band,
                                                 to - from }
               : (struct ToriRSChromeHandleBox){
                     from, edge == TORIRS_CHROME_HANDLE_TOP ? 0 : height - band, to - from, band
                 };
}

int
PluginHandle_FindCovered(
    struct UITreeEmitBuffer const* interface,
    int canvas_width,
    int canvas_height,
    int width,
    int height,
    struct ToriRSChromeHandleBox covered[NATIVE_BLOCKED_MAX])
{
    unsigned char cells[TORIRS_CHROME_HANDLE_COUNT][CELLS] = { 0 };
    int const band = canvas_height * BAND_PERCENT / 100;
    int count = 0;

    assert(interface);
    assert(canvas_width > 0);
    assert(canvas_height > 0);
    assert(covered);
    for( int i = 0; i < interface->count; i++ )
    {
        struct Span x;
        struct Span y;

        if( !clip_to_screen(&interface->cmds[i], canvas_width, canvas_height, &x, &y) )
            continue;
        if( x.from < band )
            mark_cells(cells[TORIRS_CHROME_HANDLE_LEFT], y.from, y.to, canvas_height);
        if( x.to > canvas_width - band )
            mark_cells(cells[TORIRS_CHROME_HANDLE_RIGHT], y.from, y.to, canvas_height);
        if( y.from < band )
            mark_cells(cells[TORIRS_CHROME_HANDLE_TOP], x.from, x.to, canvas_width);
        if( y.to > canvas_height - band )
            mark_cells(cells[TORIRS_CHROME_HANDLE_BOTTOM], x.from, x.to, canvas_width);
    }
    for( int edge = 0; edge < TORIRS_CHROME_HANDLE_COUNT; edge++ )
        for( struct Span span = { 0 };
             count < NATIVE_BLOCKED_MAX && find_covered_span(cells[edge], span.to, &span); )
            covered[count++] = make_box(edge, &span, width, height);
    return count;
}

void
PluginHandle_KeepClear(
    struct PluginHandle* h,
    struct Picture const* picture)
{
    struct ToriRSChromeHandleBox covered[NATIVE_BLOCKED_MAX];
    int width;
    int height;
    int count;

    assert(h);
    assert(picture);
    if( !ToriRSChromeExec_NativeWantsBlocked() || !picture->interface_list ||
        !ToriRSChromeExec_NativeWindowSize(&width, &height) )
        return;
    if( picture->interface_version != h->measured || width != h->width || height != h->height )
    {
        h->measured = picture->interface_version;
        h->width = width;
        h->height = height;
        count = PluginHandle_FindCovered(
            picture->interface_list, picture->width, picture->height, width, height, covered);
        if( count != h->count ||
            memcmp(covered, h->covered, (size_t)count * sizeof(covered[0])) != 0 )
        {
            memcpy(h->covered, covered, (size_t)count * sizeof(covered[0]));
            h->count = count;
            h->unchanged = 0;
            return;
        }
    }
    if( h->unchanged < STEADY && ++h->unchanged == STEADY )
        ToriRSChromeExec_NativeSetBlocked(h->covered, h->count);
}
