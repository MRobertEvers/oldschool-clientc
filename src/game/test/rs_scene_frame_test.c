/*
 * The scene frame (game/rs_scene_frame.h): every wire coordinate the client
 * places into the scene goes through it. Outside a background rebuild's
 * window the logical and drawn bases are equal and every placement is the
 * conversion the client always made; inside one they differ by D, and the
 * arithmetic the translation layer will turn on (translate = 1) must place a
 * packet's coordinate on the tile of the scene that is DRAWN.
 *
 *   make -C src test-rs-scene-frame
 */
#include "game/rs_scene_frame.h"

#include <stdio.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* Lumbridge's scene: centre zone 400,404, so (400-6)*8, (404-6)*8. */
#define LUM_X 3152
#define LUM_Z 3184

static void
test_equal_bases_every_conversion_agrees(void)
{
    printf("TEST: equal bases: every placement is the plain conversion, translate or not\n");

    for( int translate = 0; translate <= 1; translate++ )
    {
        struct RS_SceneFrame f;

        RS_SceneFrame_Set(&f, LUM_X, LUM_Z, LUM_X, LUM_Z, translate);
        CHECK(RS_SceneFrame_DeltaX(&f) == 0 && RS_SceneFrame_DeltaZ(&f) == 0, "D %d,%d",
            RS_SceneFrame_DeltaX(&f), RS_SceneFrame_DeltaZ(&f));
        for( int w = -9; w < 120; w += 7 )
        {
            CHECK(RS_SceneFrame_PlaceWireX(&f, w) == w, "translate %d wire %d placed %d", translate, w,
                RS_SceneFrame_PlaceWireX(&f, w));
            CHECK(RS_SceneFrame_PlaceWireZ(&f, w) == w, "translate %d wire z %d", translate, w);
            CHECK(RS_SceneFrame_WireToDrawnX(&f, w) == w, "wire->drawn %d", w);
            CHECK(RS_SceneFrame_PlaceWireFineX(&f, w * 128 + 5) == w * 128 + 5, "fine %d", w);
            CHECK(RS_SceneFrame_PlaceAbsX(&f, LUM_X + w) == w, "abs %d placed %d", LUM_X + w,
                RS_SceneFrame_PlaceAbsX(&f, LUM_X + w));
            CHECK(RS_SceneFrame_PlaceAbsZ(&f, LUM_Z + w) == w, "abs z %d", LUM_Z + w);
            CHECK(RS_SceneFrame_AbsToDrawnX(&f, LUM_X + w) == RS_SceneFrame_AbsToWireX(&f, LUM_X + w),
                "abs->drawn and abs->wire disagree at %d", w);
            CHECK(RS_SceneFrame_PlacedToAbsX(&f, w) == LUM_X + w, "placed->abs %d", w);
            CHECK(RS_SceneFrame_PlacedToAbsZ(&f, w) == LUM_Z + w, "placed->abs z %d", w);
        }
        CHECK(RS_SceneFrame_PlacedBaseX(&f) == LUM_X && RS_SceneFrame_PlacedBaseZ(&f) == LUM_Z,
            "placed base %d,%d", RS_SceneFrame_PlacedBaseX(&f), RS_SceneFrame_PlacedBaseZ(&f));
    }
}

static void
test_translate_off_is_todays_logical_frame(void)
{
    struct RS_SceneFrame f;

    printf("TEST: bases differ, translate 0: placements are today's (the logical frame)\n");

    /* The embed_step rig window: drawn Lumbridge, logical one zone-row east
     * five zones (centre 405,404). */
    RS_SceneFrame_Set(&f, LUM_X + 40, LUM_Z, LUM_X, LUM_Z, 0);
    CHECK(RS_SceneFrame_PlaceWireX(&f, 52) == 52, "a wire tile is taken as it came: %d",
        RS_SceneFrame_PlaceWireX(&f, 52));
    CHECK(RS_SceneFrame_PlaceAbsX(&f, 3244) == 3244 - (LUM_X + 40), "abs less the LOGICAL base: %d",
        RS_SceneFrame_PlaceAbsX(&f, 3244));
    CHECK(RS_SceneFrame_PlacedToAbsX(&f, 52) == 3244, "placed back with the logical base: %d",
        RS_SceneFrame_PlacedToAbsX(&f, 52));
    CHECK(RS_SceneFrame_PlaceWireFineX(&f, 52 * 128 + 64) == 52 * 128 + 64, "fine as it came");
    CHECK(RS_SceneFrame_PlacedBaseX(&f) == LUM_X + 40, "placed base is the logical one");
}

static void
test_translate_on_places_on_the_drawn_scene(void)
{
    /* D per axis: a walk east (+40, 0), a walk south-west (-32, -40), the
     * embed_goto teleport (+8, +192: Lumbridge to Varrock), and a jump into
     * an instance thousands of tiles off (the rev-241 recording's first). */
    static int const deltas[][2] = { { 40, 0 }, { -32, -40 }, { 8, 192 }, { 7360, 7120 } };

    printf("TEST: bases differ, translate 1: every placement lands on the drawn scene\n");

    for( unsigned i = 0; i < sizeof(deltas) / sizeof(deltas[0]); i++ )
    {
        int const dx = deltas[i][0];
        int const dz = deltas[i][1];
        struct RS_SceneFrame f;
        struct RS_SceneFrame off;

        RS_SceneFrame_Set(&f, LUM_X + dx, LUM_Z + dz, LUM_X, LUM_Z, 1);
        RS_SceneFrame_Set(&off, LUM_X + dx, LUM_Z + dz, LUM_X, LUM_Z, 0);
        CHECK(RS_SceneFrame_DeltaX(&f) == dx && RS_SceneFrame_DeltaZ(&f) == dz, "D %d,%d",
            RS_SceneFrame_DeltaX(&f), RS_SceneFrame_DeltaZ(&f));
        for( int w = 0; w < 104; w += 13 )
        {
            int const abs_x = LUM_X + dx + w;
            int const abs_z = LUM_Z + dz + w;

            /* A wire-local tile is relative to the logical base: on the drawn
             * scene it is D further on. */
            CHECK(RS_SceneFrame_WireToAbsX(&f, w) == abs_x, "wire->abs %d", w);
            CHECK(RS_SceneFrame_PlaceWireX(&f, w) == w + dx, "D %d,%d wire %d placed %d", dx, dz, w,
                RS_SceneFrame_PlaceWireX(&f, w));
            CHECK(RS_SceneFrame_PlaceWireZ(&f, w) == w + dz, "z wire %d placed %d", w,
                RS_SceneFrame_PlaceWireZ(&f, w));
            /* The same tile sent absolute lands on the same drawn tile. */
            CHECK(RS_SceneFrame_PlaceAbsX(&f, abs_x) == RS_SceneFrame_PlaceWireX(&f, w),
                "abs %d and wire %d disagree", abs_x, w);
            CHECK(RS_SceneFrame_PlaceAbsZ(&f, abs_z) == RS_SceneFrame_PlaceWireZ(&f, w),
                "abs z %d and wire %d disagree", abs_z, w);
            CHECK(RS_SceneFrame_AbsToDrawnX(&f, abs_x) == RS_SceneFrame_PlaceAbsX(&f, abs_x),
                "abs->drawn %d", abs_x);
            /* Back out: the placed tile is the absolute tile the wire meant,
             * under either setting. */
            CHECK(RS_SceneFrame_PlacedToAbsX(&f, RS_SceneFrame_PlaceWireX(&f, w)) == abs_x,
                "round trip wire %d", w);
            CHECK(RS_SceneFrame_PlacedToAbsX(&off, RS_SceneFrame_PlaceWireX(&off, w)) == abs_x,
                "round trip wire %d, translate 0", w);
            CHECK(RS_SceneFrame_PlaceAbsX(&f, RS_SceneFrame_PlacedToAbsX(&f, w)) == w,
                "round trip placed %d", w);
            CHECK(RS_SceneFrame_PlaceAbsX(&off, RS_SceneFrame_PlacedToAbsX(&off, w)) == w,
                "round trip placed %d, translate 0", w);
            CHECK(RS_SceneFrame_DrawnToAbsX(&f, RS_SceneFrame_PlaceWireX(&f, w)) == abs_x,
                "drawn->abs %d", w);
            /* A fine position moves by D whole tiles, the sub-tile kept. */
            CHECK(RS_SceneFrame_PlaceWireFineX(&f, w * 128 + 37) == (w + dx) * 128 + 37, "fine %d", w);
            CHECK(RS_SceneFrame_PlaceWireFineZ(&f, w * 128 + 91) == (w + dz) * 128 + 91, "fine z %d", w);
        }
        CHECK(RS_SceneFrame_PlacedBaseX(&f) == LUM_X && RS_SceneFrame_PlacedBaseZ(&f) == LUM_Z,
            "placed base is the drawn one");
    }
}

static void
test_zones_stay_whole_and_the_old_scene_bounds(void)
{
    struct RS_SceneFrame f;

    printf("TEST: a zone moved by D is still a zone; inside/outside the old scene\n");

    RS_SceneFrame_Set(&f, LUM_X + 40, LUM_Z - 16, LUM_X, LUM_Z, 1);
    for( int zone = 0; zone < 104; zone += 8 )
    {
        int const px = RS_SceneFrame_PlaceWireX(&f, zone);
        int const pz = RS_SceneFrame_PlaceWireZ(&f, zone);

        CHECK((px & 7) == 0 && (pz & 7) == 0, "zone base %d placed %d,%d is not 8-aligned", zone, px, pz);
    }
    /* The new scene's east edge is past the old one: wire x 70 + 40 = 110. */
    CHECK(!RS_SceneFrame_InScene(RS_SceneFrame_PlaceWireX(&f, 70), 10, 104), "x 110 is outside");
    CHECK(RS_SceneFrame_InScene(RS_SceneFrame_PlaceWireX(&f, 60), 10, 104), "x 100 is inside");
    /* And its south strip is below the old scene: wire z 8 - 16 = -8. */
    CHECK(!RS_SceneFrame_InScene(10, RS_SceneFrame_PlaceWireZ(&f, 8), 104), "z -8 is outside");
    CHECK(RS_SceneFrame_InScene(0, 0, 104) && RS_SceneFrame_InScene(103, 103, 104), "corners inside");
    CHECK(!RS_SceneFrame_InScene(104, 0, 104) && !RS_SceneFrame_InScene(0, -1, 104), "edges outside");
}

int
main(void)
{
    test_equal_bases_every_conversion_agrees();
    test_translate_off_is_todays_logical_frame();
    test_translate_on_places_on_the_drawn_scene();
    test_zones_stay_whole_and_the_old_scene_bounds();
    if( g_failures )
    {
        printf("rs_scene_frame_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("rs_scene_frame_test: all passed\n");
    return 0;
}
