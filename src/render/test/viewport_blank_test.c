/*
 * The picture that stands in for a world that is not there: copied once a
 * teleport, drawn until the new world is, and gone.
 *
 * Wrong one way the screen flashes black at every teleport; wrong another way
 * the renderer copies the viewport on frames that will never need it, holds the
 * memory for good, or shows the world of two teleports ago.
 *
 * Run: make -C src test-viewport-blank
 */

#include "render/viewport_blank.h"

#include <stdio.h>

static int g_failures;

#define CHECK(cond, what)                                                                          \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define NONE TORIRS_WORLD_HOLD_NONE
#define KEEP TORIRS_WORLD_HOLD_KEEP
#define DRAW TORIRS_WORLD_HOLD_DRAW
#define DROP TORIRS_WORLD_HOLD_DROP

static struct ViewportBlank g_blank;
static struct ViewportBlankFrame g_frame;

static enum ToriRS_WorldHoldOp
step(void)
{
    g_frame.now_us += 20000;
    return ViewportBlank_Step(&g_blank, &g_frame);
}

/* World `id` drawn, nothing coming. */
static void
playing(uint32_t id)
{
    g_frame = (struct ViewportBlankFrame){ .viewport = true, .world = true, .world_id = id, .now_us = g_frame.now_us };
}

static void
wanted(void)
{
    g_frame.ends = true;
    g_frame.blanked = true;
}

static void
committed(uint32_t id)
{
    g_frame.world = false;
    g_frame.ends = false;
    g_frame.world_id = id;
}

static void
test_once_a_teleport(void)
{
    int copies = 0;

    g_blank = (struct ViewportBlank){ 0 };
    playing(1);
    for( int i = 0; i < 100; i++ )
        copies += step() != NONE;
    CHECK(copies == 0, "standing or walking nothing is copied, drawn or dropped");
    wanted();
    CHECK(ViewportBlank_Owed(&g_blank, &g_frame), "a frame is owed as soon as the world's end is known");
    CHECK(step() == KEEP, "it is kept");
    CHECK(!ViewportBlank_Owed(&g_blank, &g_frame), "and paid");
    for( int i = 0; i < 5; i++ )
        CHECK(step() == NONE, "once, however long the new world takes");
    committed(2);
    for( int i = 0; i < 5; i++ )
        CHECK(step() == DRAW && ViewportBlank_Held(&g_blank), "it stands until the new world is there");
    playing(2);
    CHECK(step() == DROP && !ViewportBlank_Held(&g_blank), "then it goes");
    CHECK(step() == NONE, "once");
}

static void
test_next_teleport_before_the_last_is_over(void)
{
    g_blank = (struct ViewportBlank){ 0 };
    playing(1);
    wanted();
    CHECK(step() == KEEP, "kept of the first world");
    playing(2);
    wanted();
    CHECK(step() == KEEP, "the second world is another picture");
    CHECK(step() == NONE, "once of that too");
    playing(2);
    CHECK(step() == DROP, "a world no longer wanted: nothing is held for it");
}

static void
test_no_picture(void)
{
    g_blank = (struct ViewportBlank){ 0 };
    playing(1);
    committed(2);
    g_frame.blanked = true;
    CHECK(step() == NONE && !ViewportBlank_Held(&g_blank), "the first world has none");

    playing(1);
    wanted();
    (void)step();
    committed(2);
    g_frame.now_us += VIEWPORT_BLANK_HOLD_MAX_US;
    CHECK(step() == DROP, "a load that never ends lets it go");
    CHECK(step() == NONE, "and does not take it up again");

    playing(1);
    wanted();
    (void)step();
    g_frame.viewport = false;
    CHECK(step() == DROP, "nor is it shown after a logout");
}

static void
test_box(void)
{
    g_blank = (struct ViewportBlank){ 0 };
    playing(1);
    (void)step();
    CHECK(!ViewportBlank_BoxDue(&g_blank, g_frame.now_us + 1000000), "not blanked: no box");
    wanted();
    (void)step();
    CHECK(!ViewportBlank_BoxDue(&g_blank, g_frame.now_us + VIEWPORT_BLANK_BOX_AFTER_US - 1), "a short blank says nothing");
    CHECK(ViewportBlank_BoxDue(&g_blank, g_frame.now_us + VIEWPORT_BLANK_BOX_AFTER_US), "a longer one does");
}

int
main(void)
{
    test_once_a_teleport();
    test_next_teleport_before_the_last_is_over();
    test_no_picture();
    test_box();
    if( g_failures )
    {
        printf("viewport_blank_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("viewport_blank_test: ok\n");
    return 0;
}
