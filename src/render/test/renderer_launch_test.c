/*
 * The launch's renderer: flag, saved pick, the lane's default, and the
 * fallback chain a failed start walks.
 *
 * Each wrong answer is a launch that draws with the wrong renderer: a fresh
 * Android install on Soft3D (the default not applied), a flagged run moved by
 * a saved pick (the owner's 2026-09-16 rule broken), a desktop, Windows or
 * browser launch not on its lane's depth renderer (owner, 2026-12-13), a
 * headless run that asks for a GPU context it cannot present, or a phone with
 * no ES 3 that ends on Soft3D when ES 2 would have started.
 *
 * Run: make -C src test-renderer-launch
 */

#include "render/renderer_launch.h"

#include <stdio.h>
#include <string.h>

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
    ask.headless = false;
    ask.low_memory = false;
    return ask;
}

static void
test_android_default_is_the_depth_renderer(void)
{
    struct ToriRS_RendererLaunchAsk ask = android(-1, 0, 1);
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_FLAG;

    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "ES3 device: ES3 z-buffer");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "and it is the default, not a pick");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "Default names it");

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
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_GLES3_DEPTH,
        "Default still names the z-buffer under a saved pick");

    ask = android(-1, TORIRS_RENDERER_KIND_GLES3 + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3, "a saved ES3 painter");
    /* Saved ES3 on a device that says it has no ES3: the pick is still tried
     * (the fallback chain catches it), it is the player's. */
    ask = android(-1, TORIRS_RENDERER_KIND_GLES3 + 1, 0);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3, "saved ES3, no ES3 reported");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_SAVED, "tried as the pick");

    /* A value past the last kind (a newer build's renderer): the default. */
    ask = android(-1, TORIRS_RENDERER_KIND_COUNT + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "unknown pick: the default");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "as the default");
    /* A pick this build did not build (WebGL2 in an Android store). */
    ask = android(-1, TORIRS_RENDERER_KIND_WEBGL2 + 1, 1);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "unbuilt pick: the default");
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

/* What PLATFORM=win64 and PLATFORM=win32 build: Soft3D and D3D9's four. */
static unsigned const WINDOWS_BUILT = BIT(SOFTWARE) | BIT(SOFTWARE_DEPTH) | BIT(SOFTWARE_RSZBUF) | BIT(D3D9) |
                                      BIT(D3D9_DEPTH) | BIT(D3D9_OS235SAILING) | BIT(D3D9_OS241TFA);

static struct ToriRS_RendererLaunchAsk
lane_ask(enum ToriRS_RendererLane lane, unsigned built)
{
    struct ToriRS_RendererLaunchAsk ask;

    ask.lane = lane;
    ask.flag_kind = -1;
    ask.saved_pick = 0;
    ask.built = built;
    /* Moves between presents live: no saved pick is a launch kind. */
    ask.launchable = 0;
    ask.gles3_offered = true;
    ask.headless = false;
    ask.low_memory = false;
    return ask;
}

static void
test_other_lanes_default_to_their_depth_renderer(void)
{
    struct ToriRS_RendererLaunchAsk ask;
    enum ToriRS_RendererLaunchFrom from = TORIRS_RENDERER_LAUNCH_FROM_FLAG;

    ask = lane_ask(TORIRS_RENDERER_LANE_DESKTOP, DESKTOP_BUILT);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
        "desktop: OpenGL 3 z-buffer");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "desktop: the default");
    ask.saved_pick = TORIRS_RENDERER_KIND_SOFTWARE + 1;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
        "desktop: a saved Soft3D pick is switched to live, not launched");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_OPENGL3_DEPTH,
        "desktop Default: OpenGL 3 z-buffer");

    ask = lane_ask(TORIRS_RENDERER_LANE_WEB, WEB_BUILT);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_WEBGL2_DEPTH, "web: WebGL 2 z-buffer");
    ask.flag_kind = TORIRS_RENDERER_KIND_WEBGL2;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_WEBGL2, "web: the page's flag");
    ask.flag_kind = TORIRS_RENDERER_KIND_SOFTWARE;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE,
        "web: the page's --soft3d after a failure");

    ask = lane_ask(TORIRS_RENDERER_LANE_WINDOWS, WINDOWS_BUILT);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_D3D9_DEPTH,
        "Windows 10/11: Direct3D 9 z-buffer");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_DEFAULT, "Windows: the default");
    ask.flag_kind = TORIRS_RENDERER_KIND_SOFTWARE;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "Windows: --soft3d wins");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_FLAG, "as the flag");

    ask = lane_ask(TORIRS_RENDERER_LANE_WINDOWS_XP, WINDOWS_BUILT);
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "Windows XP: Soft3D");

    /* A lane whose build lacks its depth renderer keeps Soft3D. */
    ask = lane_ask(TORIRS_RENDERER_LANE_DESKTOP, BIT(SOFTWARE) | BIT(OPENGL3));
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE,
        "desktop without the depth kind: Soft3D");
}

static void
test_headless_runs_keep_soft3d(void)
{
    struct ToriRS_RendererLaunchAsk ask;

    ask = lane_ask(TORIRS_RENDERER_LANE_DESKTOP, DESKTOP_BUILT);
    ask.headless = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "headless desktop: Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_SOFTWARE, "and Default says so");
    ask = lane_ask(TORIRS_RENDERER_LANE_WINDOWS, WINDOWS_BUILT);
    ask.headless = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "headless Windows: Soft3D");
    ask.flag_kind = TORIRS_RENDERER_KIND_D3D9_DEPTH;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_D3D9_DEPTH,
        "headless with a flag: the flag");
    /* Android has no headless driver: its default does not move. */
    ask = android(-1, 0, 1);
    ask.headless = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "Android: ES3 z-buffer");
}

static void
test_every_kind_has_its_flag(void)
{
    TEST_ASSERT(strcmp(ToriRS_RendererKindFlag(TORIRS_RENDERER_KIND_SOFTWARE), "--soft3d") == 0, "--soft3d");
    TEST_ASSERT(strcmp(ToriRS_RendererKindFlag(TORIRS_RENDERER_KIND_D3D9_DEPTH), "--d3d9-zbuffer") == 0,
        "--d3d9-zbuffer");
    TEST_ASSERT(strcmp(ToriRS_RendererKindFlag(TORIRS_RENDERER_KIND_OPENGL3_DEPTH), "--opengl3-zbuffer") == 0,
        "--opengl3-zbuffer");
    TEST_ASSERT(strcmp(ToriRS_RendererKindFlag(TORIRS_RENDERER_KIND_WEBGL2_DEPTH), "--webgl2-zbuffer") == 0,
        "--webgl2-zbuffer");
    /* The table asserts on a missing one; this walks every kind through it. */
    for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
        TEST_ASSERT(strncmp(ToriRS_RendererKindFlag((enum ToriRS_RendererKind)kind), "--", 2) == 0,
            "every kind names a flag");
}

/* The App fills the world overlay only for a renderer that says it draws
 * it: the three platform defaults and the web's start-up fallback; every
 * other kind gets the 2D overlay. */
static void
test_world_overlay_is_the_depth_defaults(void)
{
    int drawn = 0;
    TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_D3D9_DEPTH), "D3D9 z-buffer draws it");
    TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_OPENGL3_DEPTH), "OpenGL 3 z-buffer draws it");
    TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_WEBGL2_DEPTH), "WebGL 2 z-buffer draws it");
    TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_WEBGL1_DEPTH),
        "WebGL 1 z-buffer (the web's start-up fallback) draws it");
    TEST_ASSERT(!ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_GLES3_DEPTH), "Android's ES 3 does not");
    TEST_ASSERT(!ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_SOFTWARE_DEPTH), "Soft3D z-buffer does not");
    TEST_ASSERT(!ToriRS_RendererKindDrawsWorldOverlay(TORIRS_RENDERER_KIND_D3D9), "a painter does not");
    TEST_ASSERT(!ToriRS_RendererKindTestsDepth(TORIRS_RENDERER_KIND_OPENGL3), "OpenGL 3 is a painter");
    TEST_ASSERT(!ToriRS_RendererKindTestsDepth(TORIRS_RENDERER_KIND_SOFTWARE), "Soft3D is a painter");
    TEST_ASSERT(ToriRS_RendererKindTestsDepth(TORIRS_RENDERER_KIND_OPENGL3_DEPTH), "its z-buffer kind is not");
    TEST_ASSERT(ToriRS_RendererKindTestsDepth(TORIRS_RENDERER_KIND_OPENGL3_OS241TFA), "nor an OSRS one");
    for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
        drawn += ToriRS_RendererKindDrawsWorldOverlay((enum ToriRS_RendererKind)kind) ? 1 : 0;
    TEST_ASSERT(drawn == 4, "no other kind draws it");
    /* Each lane's default draws it, so the editor looks the same on all three. */
    {
        struct ToriRS_RendererLaunchAsk ask = lane_ask(TORIRS_RENDERER_LANE_WEB, WEB_BUILT);
        TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(ToriRS_RendererLaunchDefault(&ask)),
            "the web's default draws it");
        ask = lane_ask(TORIRS_RENDERER_LANE_DESKTOP, DESKTOP_BUILT);
        TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(ToriRS_RendererLaunchDefault(&ask)),
            "macOS / Linux's default draws it");
        ask = lane_ask(TORIRS_RENDERER_LANE_WINDOWS, WINDOWS_BUILT);
        TEST_ASSERT(ToriRS_RendererKindDrawsWorldOverlay(ToriRS_RendererLaunchDefault(&ask)),
            "Windows' default draws it");
    }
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
    /* A browser that refuses WebGL 2 often still gives WebGL 1. */
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL2, WEB_BUILT) == TORIRS_RENDERER_KIND_WEBGL1,
        "WebGL2 -> WebGL1");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL2_DEPTH, WEB_BUILT) ==
                    TORIRS_RENDERER_KIND_WEBGL1_DEPTH,
        "WebGL2 z-buffer -> WebGL1 z-buffer");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL2_OS241TFA, WEB_BUILT) ==
                    TORIRS_RENDERER_KIND_WEBGL1,
        "WebGL2 Post-TFA -> the WebGL1 painter");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL1_DEPTH, WEB_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "WebGL1 z-buffer -> Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_WEBGL2_DEPTH, BIT(SOFTWARE) | BIT(WEBGL2_DEPTH)) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "WebGL2 z-buffer with no WebGL1 built -> Soft3D");
    /* Each other lane's default falls back to the default before it. */
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_OPENGL3_DEPTH, DESKTOP_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "OpenGL 3 z-buffer -> Soft3D");
    TEST_ASSERT(ToriRS_RendererLaunchFallback(TORIRS_RENDERER_KIND_D3D9_DEPTH, WINDOWS_BUILT) ==
                    TORIRS_RENDERER_KIND_SOFTWARE,
        "Direct3D 9 z-buffer -> Soft3D");
}

/* Low memory mode: a Soft3D renderer on every lane, whatever the flag, the pick or
 * the default asks for; and with the mode off the same ask is as it was. */
static void
test_low_memory_draws_in_software(void)
{
    enum ToriRS_RendererLaunchFrom from;
    struct ToriRS_RendererLaunchAsk ask = android(-1, TORIRS_RENDERER_KIND_GLES3_DEPTH + 1, 1);

    ask.low_memory = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "a GPU pick is passed over");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_LOW_MEMORY, "and the launch says why");
    TEST_ASSERT(ToriRS_RendererLaunchDefault(&ask) == TORIRS_RENDERER_KIND_SOFTWARE, "Default is Soft3D too");
    ask.low_memory = false;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_GLES3_DEPTH, "with it off the pick is back");

    ask = android(-1, TORIRS_RENDERER_KIND_SOFTWARE_DEPTH + 1, 1);
    ask.low_memory = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE_DEPTH, "a Soft3D pick stays");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_SAVED, "as the pick");

    ask = android(TORIRS_RENDERER_KIND_GLES2, 0, 1);
    ask.low_memory = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE, "a GPU flag is passed over");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_LOW_MEMORY, "and it is not the flag's");
    ask.flag_kind = TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, &from) == TORIRS_RENDERER_KIND_SOFTWARE_RSZBUF, "a Soft3D flag stays");
    TEST_ASSERT(from == TORIRS_RENDERER_LAUNCH_FROM_FLAG, "as the flag");

    ask = android(-1, 0, 1);
    ask.built = WEB_BUILT;
    ask.launchable = WEB_BUILT;
    ask.lane = TORIRS_RENDERER_LANE_WEB;
    ask.low_memory = true;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "the browser");
    ask.built = DESKTOP_BUILT;
    ask.launchable = DESKTOP_BUILT;
    ask.lane = TORIRS_RENDERER_LANE_DESKTOP;
    TEST_ASSERT(ToriRS_RendererLaunchPick(&ask, NULL) == TORIRS_RENDERER_KIND_SOFTWARE, "the desktop");
    for( int kind = 0; kind < TORIRS_RENDERER_KIND_COUNT; kind++ )
    {
        TEST_ASSERT(ToriRS_RendererKindAllowed((enum ToriRS_RendererKind)kind, false), "every kind may draw");
        TEST_ASSERT(ToriRS_RendererKindAllowed((enum ToriRS_RendererKind)kind, true) ==
                        ToriRS_RendererKindIsSoftware((enum ToriRS_RendererKind)kind),
            "in low memory mode the Soft3D ones");
    }
}

int
main(void)
{
    test_android_default_is_the_depth_renderer();
    test_android_saved_pick_wins_over_the_default();
    test_flag_always_wins();
    test_other_lanes_default_to_their_depth_renderer();
    test_headless_runs_keep_soft3d();
    test_every_kind_has_its_flag();
    test_fallback_chain_es3_es2_soft3d();
    test_world_overlay_is_the_depth_defaults();
    test_low_memory_draws_in_software();
    if( g_failures )
    {
        printf("renderer_launch_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("renderer_launch_test: PASS\n");
    return 0;
}
