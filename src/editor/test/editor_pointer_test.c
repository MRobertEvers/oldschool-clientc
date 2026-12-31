/*
 * The editor's one pointer convention (editor/editor_pointer.h) and the
 * Preview camera that follows it.
 *
 * Three rules a person feels at once and nothing downstream checks: a mouse
 * wheel must never be read as a trackpad's scroll (it would orbit the model
 * instead of zooming), a model swept past straight down must not turn over
 * its own top, and a middle press that turned the view is never half of the
 * double middle-click that frames it again.
 *
 *   make -C src test-editor-pointer
 */
#include "editor/editor_pointer.h"
#include "editor/editor_preview_camera.h"

#include <stdio.h>
#include <string.h>

static int g_failures;
static int g_checks;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        g_checks++;                                                                                \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static struct EditorPointerWheelInput
wheel_input(int wheel, float sdx, float sdy, int trackpad, int ctrl, float pinch)
{
    struct EditorPointerWheelInput in;
    memset(&in, 0, sizeof(in));
    in.wheel = wheel;
    in.scroll_dx = sdx;
    in.scroll_dy = sdy;
    in.trackpad = trackpad;
    in.ctrl = ctrl;
    in.pinch_scale = pinch;
    return in;
}

static void
test_the_wheel_and_the_trackpad_are_told_apart(void)
{
    struct EditorPointerWheelInput in;

    printf("TEST: a wheel zooms, a trackpad's scroll moves, a pinch zooms\n");

    /* A mouse notch as Windows sends it: the integer wheel and 48 px of exact
     * scroll beside it, NOT flagged as a trackpad. A zoom, never a move. */
    in = wheel_input(1, 0.0f, 48.0f, 0, 0, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_ZOOM, "a mouse notch is not a zoom");
    CHECK(EditorPointer_ZoomNotches(&in, 48) == 1.0, "a mouse notch is not one notch");

    /* A precision touchpad's fraction of a notch, flagged: a move. */
    in = wheel_input(0, 3.0f, -7.5f, 1, 0, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_MOVE, "a trackpad scroll is not a move");
    /* ... and the integer notch it rounded out to is the scroll's, not a
     * second zoom. */
    in = wheel_input(1, 0.0f, 50.0f, 1, 0, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_MOVE, "a trackpad's rounded notch became a zoom");

    /* A Windows touchpad's pinch is Ctrl + its scroll: a zoom by the exact
     * fraction of a notch. */
    in = wheel_input(0, 0.0f, 12.0f, 1, 1, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_ZOOM, "ctrl + trackpad scroll is not a zoom");
    CHECK(EditorPointer_ZoomNotches(&in, 48) == 0.25, "ctrl + 12 px is not a quarter notch (%g)",
        EditorPointer_ZoomNotches(&in, 48));
    /* Ctrl + a mouse wheel: a zoom too. */
    in = wheel_input(-2, 0.0f, -96.0f, 0, 1, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_ZOOM, "ctrl + wheel is not a zoom");
    CHECK(EditorPointer_ZoomNotches(&in, 48) == -2.0, "ctrl + two notches down is not -2");

    /* A measured pinch wins over the wheel echo a browser sends with it. */
    in = wheel_input(1, 0.0f, 10.0f, 1, 1, 1.2f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_PINCH, "a measured pinch is not a pinch");

    in = wheel_input(0, 0.0f, 0.0f, 0, 0, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_NONE, "nothing is not nothing");
    /* Exact deltas from something the platform could not call a trackpad
     * and no notch: nothing, rather than a guess. */
    in = wheel_input(0, 0.0f, 5.0f, 0, 0, 0.0f);
    CHECK(EditorPointer_WheelKind(&in) == EDITOR_POINTER_WHEEL_NONE, "an unflagged exact scroll was guessed at");
}

static void
test_the_zoom_step_is_smooth_and_symmetric(void)
{
    int const in = EditorPointer_WheelZoomQ16(1.0);
    int const out = EditorPointer_WheelZoomQ16(-1.0);

    printf("TEST: a notch is one small ratio, and back is its inverse\n");
    CHECK(in > 65536 && in < 65536 * 13 / 10, "a notch away is not a small step closer (%d)", in);
    CHECK(out < 65536 && out > 65536 * 7 / 10, "a notch toward is not a small step back (%d)", out);
    CHECK((long long)in * out / 65536 > 65536 - 8 && (long long)in * out / 65536 < 65536 + 8,
        "in then out does not come back (%d x %d)", in, out);
    CHECK(EditorPointer_WheelZoomQ16(0.0) == 65536, "no notch moved the zoom");
    CHECK(EditorPointer_WheelZoomQ16(-400.0) >= 1, "a huge zoom out is not at least 1");
    CHECK(EditorPointer_WheelZoomQ16(400.0) > 0, "a huge zoom in overflowed");
}

static void
test_the_pitch_stops_short_of_the_poles(void)
{
    printf("TEST: the pitch is clamped, not wrapped\n");
    CHECK(EditorPointer_PitchStep(160, 40) == 200, "a small step did not take");
    CHECK(EditorPointer_PitchStep(160, 4000) == EDITOR_POINTER_PITCH_LIMIT, "down past the pole was not held (%d)",
        EditorPointer_PitchStep(160, 4000));
    CHECK(EditorPointer_PitchStep(160, -4000) == (2048 - EDITOR_POINTER_PITCH_LIMIT),
        "up past the pole was not held (%d)", EditorPointer_PitchStep(160, -4000));
    /* From below the horizon (pitch stored as 2047 = -1) it keeps going down
     * the right way. */
    CHECK(EditorPointer_PitchStep(2047, -10) == 2048 - 11, "a step from below the horizon wrapped wrong");
    CHECK(EditorPointer_PitchStep(2047, 3) == 2, "a step across the horizon wrapped wrong");
}

static void
test_a_drag_is_not_half_a_double_click(void)
{
    struct EditorPointerDrag d;
    int dx;
    int dy;

    printf("TEST: the middle button's drag state, and its double click\n");
    memset(&d, 0, sizeof(d));

    /* Click, click: a double. */
    CHECK(!EditorPointerDrag_Press(&d, 100, 100, 1000), "the first press was a double");
    CHECK(d.active, "a press is not active");
    EditorPointerDrag_Release(&d, 1050);
    CHECK(!d.active, "a release left it active");
    CHECK(EditorPointerDrag_Press(&d, 102, 99, 1200), "two quick clicks were not a double");
    EditorPointerDrag_Release(&d, 1250);
    /* A third quick click starts over: it is not a second double. */
    CHECK(!EditorPointerDrag_Press(&d, 102, 99, 1300), "a third click was a double again");
    EditorPointerDrag_Release(&d, 1320);

    /* Too slow. */
    memset(&d, 0, sizeof(d));
    (void)EditorPointerDrag_Press(&d, 100, 100, 1000);
    EditorPointerDrag_Release(&d, 1050);
    CHECK(!EditorPointerDrag_Press(&d, 100, 100, 1050 + EDITOR_POINTER_DOUBLE_MS + 1), "a slow second click was a double");
    EditorPointerDrag_Release(&d, 2000);

    /* Too far apart. */
    memset(&d, 0, sizeof(d));
    (void)EditorPointerDrag_Press(&d, 100, 100, 1000);
    EditorPointerDrag_Release(&d, 1050);
    CHECK(!EditorPointerDrag_Press(&d, 100 + EDITOR_POINTER_DOUBLE_SLOP_PX + 1, 100, 1100),
        "a click elsewhere was a double");
    EditorPointerDrag_Release(&d, 1120);

    /* A drag, then a click: the drag turned the view and is not a click. */
    memset(&d, 0, sizeof(d));
    (void)EditorPointerDrag_Press(&d, 100, 100, 1000);
    CHECK(EditorPointerDrag_Move(&d, 130, 90, &dx, &dy) && dx == 30 && dy == -10, "a move's travel is wrong (%d, %d)",
        dx, dy);
    CHECK(d.dragged, "a 30 px move is not a drag");
    CHECK(!EditorPointerDrag_Move(&d, 130, 90, &dx, &dy) && dx == 0 && dy == 0, "standing still moved");
    CHECK(EditorPointerDrag_Move(&d, 100, 100, &dx, &dy) && dx == -30 && dy == 10, "the way back is wrong");
    EditorPointerDrag_Release(&d, 1100);
    CHECK(!EditorPointerDrag_Press(&d, 100, 100, 1150), "a drag then a click was a double");
    EditorPointerDrag_Release(&d, 1160);

    /* A jitter inside the slop is still a click. */
    memset(&d, 0, sizeof(d));
    (void)EditorPointerDrag_Press(&d, 100, 100, 1000);
    (void)EditorPointerDrag_Move(&d, 102, 101, &dx, &dy);
    CHECK(!d.dragged, "a 2 px jitter became a drag");
    EditorPointerDrag_Release(&d, 1040);
    CHECK(EditorPointerDrag_Press(&d, 101, 100, 1200), "a jittered click was not half a double");

    /* A move while the button is up is nothing. */
    memset(&d, 0, sizeof(d));
    CHECK(!EditorPointerDrag_Move(&d, 5, 5, &dx, &dy), "a move with no press moved");
}

static void
test_the_preview_camera_follows_the_convention(void)
{
    struct EditorPreviewCamera camera;

    printf("TEST: the Preview camera: clamped pitch, a pan that is reset with the pose\n");
    EditorPreviewCamera_Reset(&camera);
    (void)EditorPreviewCamera_TakeFit(&camera, 200, 0, 100);
    (void)EditorPreviewCamera_TakeRender(&camera);

    /* A long middle-drag down: held short of straight down, not over it. */
    for( int i = 0; i < 100; i++ )
        EditorPreviewCamera_Orbit(&camera, 6, 0);
    CHECK(camera.pitch == EDITOR_POINTER_PITCH_LIMIT, "the pitch went over the top (%d)", camera.pitch);
    for( int i = 0; i < 300; i++ )
        EditorPreviewCamera_Orbit(&camera, -6, 0);
    CHECK(camera.pitch == 2048 - EDITOR_POINTER_PITCH_LIMIT, "the pitch went under the bottom (%d)", camera.pitch);

    /* Shift+middle-drag: the pan, clamped, and a re-render that keeps it. */
    (void)EditorPreviewCamera_TakeRender(&camera);
    EditorPreviewCamera_Pan(&camera, 30, -12);
    CHECK(camera.pan_x == 30 && camera.pan_y == -12, "the pan did not take (%d, %d)", camera.pan_x, camera.pan_y);
    CHECK(EditorPreviewCamera_TakeRender(&camera), "the pan did not ask for a render");
    CHECK(!camera.fit_pending, "the pan asked to be re-framed");
    EditorPreviewCamera_Pan(&camera, 100000, -100000);
    CHECK(camera.pan_x == EDITOR_PREVIEW_PAN_MAX && camera.pan_y == -EDITOR_PREVIEW_PAN_MAX,
        "the pan left the picture (%d, %d)", camera.pan_x, camera.pan_y);
    (void)EditorPreviewCamera_TakeRender(&camera);
    EditorPreviewCamera_Pan(&camera, 1, 0);
    CHECK(!EditorPreviewCamera_TakeRender(&camera), "a pan held at the edge rendered again");

    /* Reset view / a double middle-click / a new pick: pose, pan and fit. */
    EditorPreviewCamera_Invalidate(&camera, false);
    CHECK(camera.pan_x == 0 && camera.pan_y == 0, "the reset kept the pan");
    CHECK(camera.pitch == EDITOR_PREVIEW_DEFAULT_PITCH && camera.yaw == EDITOR_PREVIEW_DEFAULT_YAW,
        "the reset kept the angle");
    CHECK(camera.fit_pending, "the reset did not re-frame");

    /* The wheel's ratio through ZoomBy: a notch closer is closer, and back. */
    (void)EditorPreviewCamera_TakeFit(&camera, 200, 0, 100);
    {
        int const was = camera.zoom;
        EditorPreviewCamera_ZoomBy(&camera, EditorPointer_WheelZoomQ16(1.0));
        CHECK(camera.zoom < was, "a notch away did not come closer (%d -> %d)", was, camera.zoom);
        EditorPreviewCamera_ZoomBy(&camera, EditorPointer_WheelZoomQ16(-1.0));
        CHECK(camera.zoom >= was - 2 && camera.zoom <= was + 2, "a notch back did not return (%d -> %d)", was,
            camera.zoom);
        for( int i = 0; i < 200; i++ )
            EditorPreviewCamera_ZoomBy(&camera, EditorPointer_WheelZoomQ16(1.0));
        CHECK(camera.zoom == EDITOR_PREVIEW_ZOOM_MIN, "the wheel zoomed past the near clamp (%d)", camera.zoom);
        for( int i = 0; i < 200; i++ )
            EditorPreviewCamera_ZoomBy(&camera, EditorPointer_WheelZoomQ16(-1.0));
        CHECK(camera.zoom == EDITOR_PREVIEW_ZOOM_MAX, "the wheel zoomed past the far clamp (%d)", camera.zoom);
    }
}

int
main(void)
{
    test_the_wheel_and_the_trackpad_are_told_apart();
    test_the_zoom_step_is_smooth_and_symmetric();
    test_the_pitch_stops_short_of_the_poles();
    test_a_drag_is_not_half_a_double_click();
    test_the_preview_camera_follows_the_convention();

    if( g_failures )
    {
        printf("editor_pointer_test: %d of %d check(s) failed\n", g_failures, g_checks);
        return 1;
    }
    printf("editor_pointer_test: all %d checks passed\n", g_checks);
    return 0;
}
