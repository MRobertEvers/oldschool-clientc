/*
 * The launch's renderer: flag, saved pick, the lane's default, and the
 * fallback chain a failed start walks.
 *
 * Each wrong answer is a launch that draws with the wrong renderer: a fresh
 * Android install on Soft3D (the default not applied), a flagged run moved by
 * a saved pick (the owner's 2026-09-16 rule broken), a desktop launch that
 * changed default, or a phone with no ES 3 that ends on Soft3D when ES 2
 * would have started.
 *
 * Run: make -C src test-renderer-launch
 */

#include "render/renderer_launch.h"

#include <stdio.h>

static int g_failures = 0;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define BIT(k) TORIRS_RENDERER_KIND_BIT(TORIRS_RENDERER_KIND_##k)

/* What the Android lane builds: Soft3D's three, both ES families. */
static unsigned const ANDROID_BUILT = BIT(SOFTWARE) | BIT(SOFTWARE_DEPTH) | BIT(SOFTWARE_RSZBUF) | BIT(GLES2) |
                                      BIT(GLES2_DEPTH) | BIT(GLES3) | BIT(GLES3_DEPTH) | BIT(GLES3_OS235SAILING) |
                                      BIT(GLES3_OS241TFA);
/* The macOS lane: Soft3D and desktop GL. */
static unsigned const DESKTOP_BUILT = BIT(SOFTWARE) | BIT(SOFTWARE_DEPTH) | BIT(SOFTWARE_RSZBUF) | BIT(OPENGL3) |
                                      BIT(OPENGL3_DEPTH) | BIT(OPENGL3_OS235SAILING) | BIT(OPENGL3_OS241TFA);
static unsigned const WEB_BUILT = BIT(SOFTWARE) | BIT(SOFTWARE_DEPTH) | BIT(SOFTWARE_RSZBUF) | BIT(WEBGL1) |
                                  BIT(WEBGL1_DEPTH) | BIT(WEBGL2) | BIT(WEBGL2_DEPTH) | BIT(WEBGL2_OS235SAILING) |
                                  BIT(WEBGL2_OS241TFA);

static struct ToriRS_RendererLaunchAsk
android(int flag_kind, int saved_pick, int gles3)
{
    struct ToriRS_RendererLaunchAsk ask;

    ask.lane = TORIRS_RENDERER_LANE_ANDROID;
    ask.flag_kind = flag_kind;
    ask.saved_pick = saved_pick;
    ask.built = ANDROID_BUILT;
    /* Android makes its window for any present (PlatformWindow_PresentOnRestart). */
    ask.launchable = ANDROID_BUILT;
    ask.gles3_offered = gles3 != 0;
    return ask;
}

static void
test_android_default_is_the_gpu_painter(void)
{
    struct ToriRS_RendererLaunchAsk ask = android(-1, 0, 1);
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_FLAG;

    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3, "ES3 device: the ES3 painter");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "and it is the default, not a pick");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_GLES3, "Default names the ES3 painter");

    ask = android(-1, 0, 0);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES2, "no ES3: the ES2 painter");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "still the default");

    /* A build without ES3 never names it, whatever the device says. */
    ask = android(-1, 0, 1);
    ask.built &= ~(BIT(GLES3) | BIT(GLES3_DEPTH) | BIT(GLES3_OS235SAILING) | BIT(GLES3_OS241TFA));
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_GLES2, "no ES3 built: ES2");
    /* Nor without either GL family. */
    ask.built = BIT(SOFTWARE);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "no GL built: Soft3D");
}

static void
test_android_saved_pick_wins_over_the_default(void)
{
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_DEFAULT;
    struct ToriRS_RendererLaunchAsk ask = android(-1, TORIRS_RENDERER_KIND_SOFTWARE + 1, 1);

    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "a saved Software wins");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_SAVED, "as the pick");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_GLES3,
        "Default still names the painter under a saved pick");

    ask = android(-1, TORIRS_RENDERER_KIND_GLES3_DEPTH + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "a saved ES3 depth");
    /* Saved ES3 on a device that says it has no ES3: the pick is still tried
     * (the fallback chain catches it), it is the player's. */
    ask = android(-1, TORIRS_RENDERER_KIND_GLES3 + 1, 0);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3, "saved ES3, no ES3 reported");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_SAVED, "tried as the pick");

    /* A value past the last kind (a newer build's renderer): the default. */
    ask = android(-1, TORIRS_RENDERER_KIND_COUNT + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3, "unknown pick: the default");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "as the default");
    /* A pick this build did not build (WebGL2 in an Android store). */
    ask = android(-1, TORIRS_RENDERER_KIND_WEBGL2 + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_GLES3, "unbuilt pick: the default");
}

static void
test_flag_always_wins(void)
{
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_DEFAULT;
    struct ToriRS_RendererLaunchAsk ask = android(TORIRS_RENDERER_KIND_SOFTWARE, TORIRS_RENDERER_KIND_GLES3 + 1, 1);

    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "--soft3d over a saved ES3");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_FLAG, "as the flag");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_SOFTWARE, "Default is the flag's");

    ask = android(TORIRS_RENDERER_KIND_GLES2, 0, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_GLES2, "--gles2 on an ES3 device");
}

static void
test_other_lanes_keep_soft3d(void)
{
    struct ToriRS_RendererLaunchAsk ask;
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_FLAG;

    ask.lane = TORIRS_RENDERER_LANE_DESKTOP;
    ask.flag_kind = -1;
    ask.saved_pick = 0;
    ask.built = DESKTOP_BUILT;
    /* Moves between presents live: no saved pick is a launch kind. */
    ask.launchable = 0;
    ask.gles3_offered = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "desktop: Soft3D");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "desktop: the default");
    ask.saved_pick = TORIRS_RENDERER_KIND_OPENGL3 + 1;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE,
        "desktop: a saved GL pick is switched to live, not launched");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_SOFTWARE, "desktop Default: Soft3D");

    ask.lane = TORIRS_RENDERER_LANE_WEB;
    ask.saved_pick = 0;
    ask.built = WEB_BUILT;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "web: Soft3D");
    ask.flag_kind = TORIRS_RENDERER_KIND_WEBGL2;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_WEBGL2, "web: the page's flag");
}

static void
test_fallback_chain_es3_es2_soft3d(void)
{
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES3, ANDROID_BUILT) == TORIRS_RENDERER_KIND_GLES2,
        "ES3 -> ES2");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES3_DEPTH, ANDROID_BUILT) ==
                    TORIRS_RENDERER_KIND_GLES2_DEPTH,
        "ES3 depth -> ES2 depth");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES3_OS241TFA, ANDROID_BUILT) ==
                    TORIRS_RENDERER_KIND_GLES2,
        "ES3 Post-TFA -> the ES2 painter");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES2, ANDROID_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "ES2 -> Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES2_DEPTH, ANDROID_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "ES2 depth -> Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_GLES3, BIT(SOFTWARE) | BIT(GLES3)) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "ES3 with no ES2 built -> Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_OPENGL3, DESKTOP_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "desktop GL -> Soft3D, as before");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL2, WEB_BUILT) == TORIRS_RENDERER_KIND_SOFTWARE,
        "WebGL2 -> Soft3D, as before");
}

int
main(void)
{
    test_android_default_is_the_gpu_painter();
    test_android_saved_pick_wins_over_the_default();
    test_flag_always_wins();
    test_other_lanes_keep_soft3d();
    test_fallback_chain_es3_es2_soft3d();
    if( g_failures )
    {
        printf("renderer_launch_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("renderer_launch_test: PASS\n");
    return 0;
}
