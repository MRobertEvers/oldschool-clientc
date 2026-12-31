/* What a client of 2004 puts over an actor. Its places are its own, by the pixel; and it has no
 * types of bars and hits, but one of each. */
#include "overlays/overlays.h"
#include "overlays/overlays_own.h"

#include <assert.h>
#include <stdio.h>

enum
{
    BAR_WIDTH = 30,
    BAR_UP = 3,
    ICON_FIRST = 30, /* from there each stands under the last */
    ICON_STEP = 25,
    HALF = 12
};

static void
put_bar(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int const x = a->over.x - BAR_WIDTH / 2;
    int const y = a->over.y - BAR_UP;
    int full = a->health * BAR_WIDTH / a->health_most;

    full = full > BAR_WIDTH ? BAR_WIDTH : full;
    Overlays_PutRect(o, x, y, full, OVERLAY_GREEN);
    Overlays_PutRect(o, x + full, y, BAR_WIDTH - full, OVERLAY_RED);
}

static void
put_hits(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    static int const k_right[OVERLAY_HITS] = { 0, 0, -15, 15 };
    static int const k_up[OVERLAY_HITS] = { 0, 20, 10, 10 };
    char text[16];

    for( int i = 0; i < OVERLAY_HITS; i++ )
    {
        int const x = a->middle.x + k_right[i];
        int const y = a->middle.y - k_up[i];

        if( !a->hits[i].is )
            continue;
        Overlays_PutSprite(o, x - HALF, y - HALF, &a->hits[i].sprite);
        snprintf(text, sizeof(text), "%d", a->hits[i].damage);
        if( o->look->small.font )
            Overlays_PutShadowed(o, x - 1, y + 3, &o->look->small, text);
    }
}

int
Overlays_AddOldActor(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int up = ICON_FIRST;

    assert(o);
    assert(o->look);
    assert(a);
    for( int i = 0; a->player && i < a->icon_count; i++, up -= ICON_STEP )
        if( a->icons[i].id && a->over.is )
            Overlays_PutSprite(o, a->over.x - HALF, a->over.y - up, &a->icons[i]);
    Overlays_SpeakOld(o, a);
    if( a->health_most > 0 && a->over.is )
        put_bar(o, a);
    if( a->middle.is )
        put_hits(o, a);
    return up;
}
