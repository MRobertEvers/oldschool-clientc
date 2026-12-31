/* What a client of 2004 puts over an actor. Its places are its own, by the pixel; and it has no
 * types of bars and hits, but one of each. */
#include "overlays/overlays.h"
#include "overlays/overlays_internal.h"

#include <assert.h>
#include <stdio.h>

enum
{
    BAR_WIDTH = 30,
    BAR_UP = 3,
    ICON_FIRST = 30, /* from there each stands under the last */
    ICON_STEP = 25,
    HALF_ICON_SIZE = 12
};

static void
add_health_bar(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int const x = a->above_head.x - BAR_WIDTH / 2;
    int const y = a->above_head.y - BAR_UP;
    int full = a->health * BAR_WIDTH / a->health_max;

    full = full > BAR_WIDTH ? BAR_WIDTH : full;
    Overlays_AddRect(o, x, y, full, OVERLAY_GREEN);
    Overlays_AddRect(o, x + full, y, BAR_WIDTH - full, OVERLAY_RED);
}

static void
add_hitsplats(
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

        if( !a->hits[i].is_set )
            continue;
        Overlays_AddSprite(o, x - HALF_ICON_SIZE, y - HALF_ICON_SIZE, &a->hits[i].sprite);
        snprintf(text, sizeof(text), "%d", a->hits[i].damage);
        if( o->settings->small.font )
            Overlays_AddShadowedText(o, x - 1, y + 3, &o->settings->small, text);
    }
}

int
Overlays_AddActor2004(
    struct Overlays* o,
    struct OverlayActor const* a)
{
    int up = ICON_FIRST;

    assert(o);
    assert(o->settings);
    assert(a);
    for( int i = 0; a->is_player && i < a->icon_count; i++, up -= ICON_STEP )
        if( a->icons[i].id && a->above_head.is_visible )
            Overlays_AddSprite(
                o, a->above_head.x - HALF_ICON_SIZE, a->above_head.y - up, &a->icons[i]);
    Overlays_AddSpeech2004(o, a);
    if( a->health_max > 0 && a->above_head.is_visible )
        add_health_bar(o, a);
    if( a->middle.is_visible )
        add_hitsplats(o, a);
    return up;
}
