/*
 * What of a phone's interface the handle of the plugins' window has to keep clear of
 * (platform/plugin_handle.h): with v3's rule for where it then stands.
 */
#include "platform/plugin_handle.h"
#include "ui/torirs_chrome_handle.h"
#include "ui/uitree_emit.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

enum
{
    WIDTH = 800, /* of the canvas; the window has twice as many pixels */
    HEIGHT = 400
};

static struct ToriRSChromeHandleBox g_covered[NATIVE_BLOCKED_MAX];

static struct UITreeEmitDesc
make_entry(
    int kind,
    int x,
    int y,
    int w,
    int h)
{
    return (struct UITreeEmitDesc){
        .kind = kind, .x = x, .y = y, .w = w, .h = h, .clip = { 0, 0, WIDTH, HEIGHT }
    };
}

static int
find_covered(
    struct UITreeEmitDesc* entries,
    int count)
{
    struct UITreeEmitBuffer const list = { .cmds = entries, .count = count };

    return PluginHandle_FindCovered(&list, WIDTH, HEIGHT, 2 * WIDTH, 2 * HEIGHT, g_covered);
}

static void
test_nothing(void)
{
    struct UITreeEmitDesc entries[] = {
        make_entry(UITREE_EMIT_WORLD, 0, 0, WIDTH, HEIGHT),
        make_entry(UITREE_EMIT_RECT, 0, 0, WIDTH, HEIGHT),        /* the ground of all */
        make_entry(UITREE_EMIT_RECT, 300, 150, 200, 100),         /* far from every edge */
        make_entry(UITREE_EMIT_ENTITY_OVERLAY, 0, 100, 100, 100), /* somebody's name */
        make_entry(UITREE_EMIT_RECT, 0, 100, 100, 100),
    };

    entries[4].clip = (struct UITreeEmitClip){ 300, 0, 100, 100 }; /* nothing of it is drawn */
    CHECK(find_covered(entries, 5) == 0);
}

static void
test_column(void)
{
    /* Three buttons at the left with small gaps between them, and one far below. */
    struct UITreeEmitDesc entries[] = {
        make_entry(UITREE_EMIT_SPRITE, 4, 100, 30, 30),
        make_entry(UITREE_EMIT_SPRITE, 4, 134, 30, 30),
        make_entry(UITREE_EMIT_SPRITE, 4, 168, 30, 32),
        make_entry(UITREE_EMIT_SPRITE, 4, 330, 30, 30),
    };
    struct ToriRSChromeHandleRoom room = {
        .window_w = 2 * WIDTH,
        .window_h = 2 * HEIGHT,
        .length = 92,
        .depth = 52,
        .gap = 4,
        .blocked = g_covered,
    };
    struct ToriRSChromeHandlePlace const chosen = { TORIRS_CHROME_HANDLE_LEFT, 311 };
    struct ToriRSChromeHandlePlace place;
    struct ToriRSChromeHandleBox box;

    room.blocked_count = find_covered(entries, 4);
    CHECK(room.blocked_count == 2);
    CHECK(g_covered[0].x == 0);
    CHECK(g_covered[0].w == 2 * HEIGHT * 8 / 100);
    CHECK(g_covered[0].y <= 200);
    CHECK(g_covered[0].y > 190);
    CHECK(g_covered[0].y + g_covered[0].h >= 400);
    CHECK(g_covered[0].y + g_covered[0].h < 410);
    CHECK(g_covered[1].y > 640);
    CHECK(ToriRSChromeHandle_Place(&room, &chosen, &place, &box));
    CHECK(place.edge == TORIRS_CHROME_HANDLE_LEFT);
    CHECK(box.y + box.h <= g_covered[0].y || box.y >= g_covered[0].y + g_covered[0].h);
}

static void
test_corner(void)
{
    struct UITreeEmitDesc entry = make_entry(UITREE_EMIT_RECT, WIDTH - 200, 0, 200, 150);

    CHECK(find_covered(&entry, 1) == 2);
    CHECK(g_covered[0].x + g_covered[0].w == 2 * WIDTH); /* the right edge */
    CHECK(g_covered[0].y == 0);
    CHECK(g_covered[1].y == 0); /* and the upper one */
    CHECK(g_covered[1].x + g_covered[1].w == 2 * WIDTH);
}

int
main(void)
{
    test_nothing();
    test_column();
    test_corner();
    puts("ok   the handle knows what the interface has at the edges");
    return 0;
}
