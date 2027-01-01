#include "telemetry/telemetry.h"
#include "platform/platform_window.h"
#include "mem/torirs_mem.h"
#include "platform/client_scale.h"
#include "platform/platform_pointer_map.h"
#include "platform/platform_sdl2_input.h"

#include "cmd/cmdbus.h"
#include "input/torirs_gesture.h"
#include "input/torirs_input.h"
#include "input/torirs_touch.h"
#include "platform/platform_app_icon.h"
#include "ui/torirs_chrome_metrics.h"

#if defined(__APPLE__)
#include "platform/platform_macos_gesture.h"
#include "platform/platform_macos_webview.h"
#include <SDL_syswm.h>
#endif

#include <SDL.h>
#if defined(TORIRS_PLATFORM_WEB)
#include <emscripten.h>
#endif

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/**
 * One borderless window's state, and what SDL's hit test is handed as its
 * userdata.
 *
 * Per WINDOW rather than per platform, because the two windows differ in the
 * one thing the trampoline has to know: the game window letterboxes a fixed
 * canvas into itself and the aux window's surface IS the window, so a point
 * has to be mapped for one and not the other. A single callback with a flag
 * beats two near-identical ones -- the resize bands, the ordering and the
 * refusal are the same on both, and the only thing that would diverge is the
 * bug where one of the copies got fixed.
 */
struct SdlHitState
{
    struct PlatformWindow* platform;
    PlatformWindow_DragHandleFn fn;
    void* user;
    /** Skip the letterbox: this window's content is its own size. */
    int is_aux;
    /** The frame is off AND the hit test is installed. Both, or neither: the
     *  callback is what makes a frameless window movable. */
    int borderless;
};

/**
 * How far in from a borderless window's edge still resizes it, in window
 * points.
 *
 * Deliberately not scaled by the display density. This is a pointer target,
 * and a pointer target is a physical distance -- window points already are one
 * on every backend SDL reports them from, and multiplying by the density would
 * make the grab band twice as deep on a Retina display than on the panel
 * beside it.
 */
#define SDL_BORDERLESS_RESIZE 6
#define SDL_TITLE_DOUBLE_CLICK_MS 400
/** The collapsed RuneLite-like rail retained after the pane closes -- the
 *  FALLBACK width, used only before an executor has opened the rail at its
 *  own; see sdl_chrome_rail_points. */
#define SDL_CHROME_RAIL_POINTS 48

struct PlatformWindow
{
    SDL_Window* window;
    SDL_Renderer* renderer;
    SDL_Texture* texture;
    int* pixels;
    /* The render buffer: what `pixels` holds and the texture is. */
    int width;
    int height;
    /* The interface's size: pointer coordinates and placement. 0 until set,
     * and then the buffer's. @see PlatformWindow_SetLayoutSize. */
    int layout_w;
    int layout_h;
    bool quit;
    /* Escape is OSRS key 13 and the UI needs it (cancel dialog, close
     * interface), so it no longer quits by default. TORIRS_ESC_QUIT=1 restores
     * the old behaviour for headless and dev runs. */
    bool esc_quits;
    bool use_opengl;
    /* Made as a GL window, so a GL context may be put on it later -- even if
     * SDL's Metal renderer has since recreated it without the flag. */
    bool gl_capable;
    /* Resizable mode: the backbuffer IS the window, so a window resize reallocs
     * pixels/texture and the client relayouts at the new size. Fixed mode keeps
     * a 765x503 backbuffer and letterboxes it into whatever the window is — the
     * fixed gameframe is 765x503 by definition, so scaling is the correct answer
     * there and reflowing is not. Default false: the boot size is the fixed
     * canvas until something (the window-mode op, or TORIRS_SIM_RESIZE) says
     * otherwise. */
    bool canvas_follows_window;
    /* The window size resizable mode was last in, remembered across a trip
     * through fixed mode — entering fixed snaps the window down to the fixed
     * frame, which would otherwise destroy the size the user chose. 0 = never
     * been resizable-and-larger, so there is nothing to go back to. */
    int resizable_w;
    int resizable_h;
    /** @see PlatformWindow_SetClientScaling. */
    struct ClientScaleSettings client_scale;
#if defined(TORIRS_PLATFORM_WEB)
    bool web_client_scaling_told;
    /** The safe area last pushed (TORIRS_CMD_SAFE_AREA). @see web_push_safe_area. */
    struct ToriRS_CmdSafeArea web_safe_area;
    /** Canvas rows the browser's soft keyboard covers, as last pushed
     *  (web_push_keyboard_inset). */
    int web_keyboard_inset;
    /** The device status last pushed (TORIRS_CMD_DEVICE_STATUS), packed as
     *  web_device_status_packed returns it. @see web_push_device_status. */
    int web_device_status;
    /** Fingers that came down in the bottom safe-area band: the phone's own
     *  home-indicator swipe, never the game's. @see sdl_web_system_edge_finger. */
    SDL_FingerID web_edge_fingers[8];
    int web_edge_finger_count;
#endif

    /*
     * The auxiliary window: one extra, optional, never a render target.
     *
     * Its own renderer and texture rather than a second viewport on the game's,
     * because they are separate OS windows with separate swap chains -- and its
     * own pixel buffer, because whoever draws into it draws a different picture
     * at a different size. Nothing here is touched when it is closed, which is
     * the state it is in for almost every run.
     */
    SDL_Window* aux_window;
    SDL_Renderer* aux_renderer;
    SDL_Texture* aux_texture;
    int* aux_pixels;
    /*
     * The SURFACE, in PIXELS -- what the chrome lays out and rasterises into.
     *
     * Pixels, not points, and that is the whole of what this window used to get
     * wrong. The chrome picks its baked font size from the display's density
     * (App_SetChromeScale off PlatformWindow_PixelDensity), so on a 2x display it
     * lays out 36px rows and a 208px label column. Sized in POINTS this surface
     * gave a 2x chrome half the room it was laid out for: labels ran under
     * their fields, the fields were clipped against the scrollbar, and half of
     * a plugin's settings page fell past the bottom edge -- where widgets get a
     * zero box and stop being hit-testable at all. Then SDL stretched the
     * half-resolution result over the drawable, so it was soft as well.
     */
    int aux_width;
    int aux_height;
    /* The same window in POINTS, which is the space SDL reports mouse events
     * and window sizes in. The two differ by the display's density, and every
     * point that crosses into surface space is scaled by the ratio of these
     * to the pair above. @see aux_point_to_pixel. */
    int aux_point_w;
    int aux_point_h;
    /* SDL's id for aux_window, so the event pump can tell which window an
     * event came from without comparing pointers on every event. */
    uint32_t aux_window_id;
    /* Latched by the pump, drained by AuxTakeCloseRequest -- see the header. */
    bool aux_close_requested;
    /* This frame's aux gesture, coalesced by the pump. */
    struct PlatformWindow_AuxInput aux_input;
    bool aux_have_input;

    /* The one plugin-chrome pane attached inside `window`. Unlike aux_* this
     * owns no SDL_Window or renderer: the main renderer composites its texture
     * beside the game texture, so opening it creates no second toplevel. */
    SDL_Texture* chrome_texture;
    int* chrome_pixels;
    int chrome_width;  /* drawable pixels */
    int chrome_height;
    int chrome_point_w;
    /* The rail's points, as the executor that opened it asked (each executor
     * has its own number). The constant above is only the fallback. */
    int chrome_rail_point_w;
    /* Points the window was widened by FOR THE RAIL; hiding it gives this
     * back. 0 when the rail was carved out of the game area. */
    int chrome_rail_grow_w;
    /* Points the window was widened by FOR THE PAGE, 0..page width. Close
     * gives back exactly this. A page carved out of the game area instead --
     * the frame belonged to the window manager, or the display had no room
     * to the right -- has nothing to give back. See sdl_window_growth_fits. */
    int chrome_page_grow_w;
    /* The pane's allocation changed without the window changing size, so no
     * SIZE_CHANGED will arrive to relayout the canvas: PollCommands pushes the
     * game area itself. */
    bool chrome_relayout_pending;
    bool chrome_open;
    bool chrome_rail_visible;
    /* The rail takes no points at all: see PlatformWindow_ChromeSetRailHidden. */
    bool chrome_rail_hidden;
    bool chrome_focused;
    bool chrome_pointer_down;
    bool chrome_rail_focused;
    bool chrome_rail_pointer_down;
    bool chrome_rail_hovered;
    bool chrome_dirty;
    struct PlatformWindow_AuxInput chrome_input;
    bool chrome_have_input;
    struct PlatformWindow_AuxInput chrome_rail_input;
    bool chrome_rail_have_input;

    /* Last title handed to SDL, so a per-frame caller does not repeat itself.
     * See PlatformWindow_SetTitle. Sized to hold main.c's readout whole: a title
     * that overflows would compare equal on its tail and stop updating. */
    char title[256];
    /* PlatformWindow_SetCursor: the shape last set, and the pan cursor once
     * made (SDL's SIZEALL: NSCursor closedHand on macOS, CSS "move" in the
     * browser). The arrow is SDL_GetDefaultCursor, which SDL owns. */
    enum PlatformCursor cursor;
    SDL_Cursor* cursor_pan;
    /* Drawable pixels per window point, from SDL: 1 on an ordinary display, 2
     * on a Retina/200% one. The framebuffer is sized in DRAWABLE pixels, so
     * this is not a scale anything multiplies by at draw time -- it is what the
     * chrome reads to choose which baked font size to lay out with. */
    int pixel_density;

    /* Borderless state, one per window. @see struct SdlHitState. */
    struct SdlHitState hit_main;

    /* The client's own title bar (PlatformWindow_SetTitleBar). `wanted` from
     * then on; `drawn` while it stands in the window in place of the system's,
     * which on macOS it never does. */
    struct PlatformTitleBar title_bar;
    bool title_wanted;
    bool title_drawn;
    /* What the pixels show; the serial changes with them. */
    struct PlatformTitleBarState title_state;
    uint32_t* title_pixels;
    unsigned title_serial;
    SDL_Texture* title_texture;
    unsigned title_texture_serial;
    /* enum PlatformTitlePart. */
    int title_hovered;
    int title_pressed;
    /* The last press that the window manager took from the bar: a second one
     * soon after is a double click. */
    bool title_press_taken;
    Uint32 title_press_ms;
    struct SdlHitState hit_aux;

    /* Fingers. @see ToriRS_Touch, which holds the whole gesture policy so that
     * this backend and the Win32 one cannot drift apart about it. */
    struct ToriRS_Touch touch;

    /* SDL_MULTIGESTURE's pinch: the spread of the device's first two fingers
     * at the previous gesture event (normalised device units), 0 when there
     * is no gesture in progress, so the next one only measures. */
    float gesture_spread;
    SDL_TouchID gesture_touch;
    /* ...and its centroid then (normalised device units), for the PAN. */
    float gesture_mid_x;
    float gesture_mid_y;

    /* The gesture frames' phases (input/torirs_gesture.h), one stream per
     * source so one source's quiet does not end another's gesture: the wheel
     * (a trackpad's two-finger scroll, ctrl+wheel), SDL_MULTIGESTURE from a
     * touchpad SDL sees as one, and what arrives outside SDL's queue (AppKit's
     * magnify and precise scroll, the page's pinch and Safari's
     * gesturechange). A touchSCREEN's are the touch policy's own. */
    struct ToriRS_GestureStream wheel_gesture;
    struct ToriRS_GestureStream multi_gesture;
    struct ToriRS_GestureStream native_gesture;

    /* PlatformWindow_RequestCapture: where the next software present writes
     * the frame it shows ("" none asked). Cleared when it is written. */
    char capture_path[1024];
};

/*
 * Drawable size of the window, in real pixels.
 *
 * SDL reports window geometry in points and the drawable in pixels, and on a
 * HighDPI display those differ by the density factor. Everything this platform
 * hands the client is a PIXEL count -- the framebuffer it rasterises into, the
 * viewport GL draws to -- so this is the size that matters, and asking
 * SDL_GetWindowSize for it is the bug that makes a Retina window render at a
 * quarter of its resolution and then stretch.
 */
/*
 * TORIRS_SIM_PIXEL_DENSITY=2: a HEADLESS window that claims a drawable this
 * many times its points, the way a Retina window does. Honoured only under
 * SDL_VIDEODRIVER=dummy, which has no HighDPI of its own and nothing anybody
 * looks at: the present clips into the real 1x target, and everything that
 * reads the drawable -- the canvas, the density, the present's placement and
 * MapMouse -- sees the 2x numbers a Retina Mac hands it. It is what lets a
 * headless run press a button through the SDL path at the density the
 * watched client runs at (raid seam25, watched_client_mouse_mapping).
 */
static int
sdl_sim_pixel_density(void)
{
    static int density = 0;
    char const* env;
    char const* driver;

    if( density > 0 )
        return density;
    driver = SDL_GetCurrentVideoDriver();
    if( !driver )
        return 1;
    density = 1;
    env = getenv("TORIRS_SIM_PIXEL_DENSITY");
    if( env && env[0] && strcmp(driver, "dummy") == 0 )
    {
        density = atoi(env);
        if( density < 1 )
            density = 1;
        if( density > 4 )
            density = 4;
        fprintf(stderr, "sim_pixel_density: headless drawable is %dx the window points\n", density);
    }
    return density;
}

static void
sdl_drawable_size(
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h)
{
    int w = 0;
    int h = 0;

    assert(platform);
    assert(platform->window);
    if( platform->use_opengl )
        SDL_GL_GetDrawableSize(platform->window, &w, &h);
    else if( platform->renderer )
        SDL_GetRendererOutputSize(platform->renderer, &w, &h);
    else
        SDL_GetWindowSize(platform->window, &w, &h);
    if( w <= 0 || h <= 0 )
        SDL_GetWindowSize(platform->window, &w, &h);
    if( sdl_sim_pixel_density() > 1 )
    {
        SDL_GetWindowSize(platform->window, &w, &h);
        w *= sdl_sim_pixel_density();
        h *= sdl_sim_pixel_density();
    }
    if( out_w )
        *out_w = w;
    if( out_h )
        *out_h = h;
}

/*
 * Refresh the cached drawable-pixels-per-point ratio.
 *
 * Rounded to an integer, because it selects a BAKED chrome size and there is
 * no such thing as a 1.5x baked font here (see TORIRS_CHROME_SCALE_MAX). A 1.5x
 * display therefore lands on 2x chrome in a 1.5x-pixel framebuffer, which is
 * chrome slightly larger than nominal drawn at native resolution -- the
 * failure this whole path exists to avoid is the other one, chrome drawn at
 * one size and stretched to another.
 */
static void
sdl_refresh_pixel_density(struct PlatformWindow* platform)
{
    int window_w = 0;
    int window_h = 0;
    int drawable_w = 0;
    int drawable_h = 0;

    assert(platform);
    SDL_GetWindowSize(platform->window, &window_w, &window_h);
    sdl_drawable_size(platform, &drawable_w, &drawable_h);
    platform->pixel_density = 1;
    if( window_w > 0 && drawable_w > 0 )
        platform->pixel_density = (drawable_w + window_w / 2) / window_w;
    if( platform->pixel_density < 1 )
        platform->pixel_density = 1;
}

/*
 * Whether to ask for a HighDPI drawable at all. ON by default; nothing has to
 * ask for it.
 *
 * There is nothing to decide in the common case, which is why this is not a
 * question the boot is made to answer. On a 1x display SDL_WINDOW_ALLOW_HIGHDPI
 * is a no-op -- the drawable already equals the window points -- so the flag
 * costs those machines nothing. On a 2x display the alternative is not "fewer
 * pixels", it is the window server magnifying the finished frame, chrome and
 * world alike. That is the ONE failure the baked chrome sizes exist to avoid,
 * arriving from underneath them where no amount of chrome work can reach it,
 * so defaulting it off buys a blurry frame rather than a cheap one.
 *
 * The other half of a HighDPI client -- a CANVAS that follows the drawable
 * rather than the window points -- is wired: SetCanvasFollowsWindow and the
 * SIZE_CHANGED branch both push sdl_drawable_size(), and MapMouse derives its
 * letterbox from the canvas against window points, so clicks land where they
 * are drawn.
 *
 * The web lane is the exception and defaults OFF. There the density is
 * devicePixelRatio, which is 3 on a phone rather than 2 on a desk, and the
 * renderer is a software rasteriser in wasm -- nine times the pixels is not a
 * sharper frame, it is no frame. That one is a real trade, so the web boot has
 * to opt in.
 *
 * On the web `[ui:boot] hidpi=` overrides the default per boot. Everywhere
 * else it no longer reaches here: the drawable is always requested, so the
 * density is detectable, and the manifest key picks what HighDPI "automatic"
 * means instead (main.c, App_SetHighDpiAuto). TORIRS_HIDPI overrides both:
 * =0 gives up the drawable on a machine that cannot afford it, =1 turns it on
 * for a lane whose default is off.
 */
#if defined(TORIRS_PLATFORM_WEB)
static bool g_want_highdpi = false;
#else
static bool g_want_highdpi = true;
#endif

void
PlatformWindow_SetWantHighDPI(bool want)
{
    g_want_highdpi = want;
}

static bool
sdl_want_highdpi(void)
{
    char const* env = getenv("TORIRS_HIDPI");
    if( env && env[0] )
        return env[0] != '0';
    return g_want_highdpi;
}

/*
 * TORIRS_WINDOW_HIDDEN=1: a real window that is never shown and never takes
 * focus. For a headless run that needs what SDL_VIDEODRIVER=dummy cannot give
 * -- a GL context -- on a machine someone is using: a shown test window takes
 * their clicks, and an activated app takes their keyboard.
 */
static bool
sdl_window_hidden(void);
static void
sdl_title_apply(struct PlatformWindow* platform);
static int
sdl_title_points(struct PlatformWindow const* platform);
static int
sdl_title_pixels(struct PlatformWindow* platform);
static int
sdl_title_part_at(struct PlatformWindow* platform, int point_x, int point_y);

static bool
sdl_window_hidden(void)
{
    char const* env = getenv("TORIRS_WINDOW_HIDDEN");
    return env && env[0] && env[0] != '0';
}

static Uint32
sdl_window_visibility(void)
{
    return sdl_window_hidden() ? SDL_WINDOW_HIDDEN : SDL_WINDOW_SHOWN;
}

static SDL_ScaleMode
sdl_output_filter(enum ClientScaleFilter filter)
{
    if( filter == CLIENT_SCALE_FILTER_NEAREST )
        return SDL_ScaleModeNearest;
    if( filter == CLIENT_SCALE_FILTER_LINEAR )
        return SDL_ScaleModeLinear;
    return SDL_ScaleModeBest;
}

static enum LibToriRS_KeyCode
sdl_keycode_to_torirs(SDL_Keycode key_code)
{
    switch( key_code )
    {
    case SDLK_a:
        return TORIRSK_A;
    case SDLK_b:
        return TORIRSK_B;
    case SDLK_c:
        return TORIRSK_C;
    case SDLK_d:
        return TORIRSK_D;
    case SDLK_e:
        return TORIRSK_E;
    case SDLK_f:
        return TORIRSK_F;
    case SDLK_g:
        return TORIRSK_G;
    case SDLK_h:
        return TORIRSK_H;
    case SDLK_i:
        return TORIRSK_I;
    case SDLK_j:
        return TORIRSK_J;
    case SDLK_k:
        return TORIRSK_K;
    case SDLK_l:
        return TORIRSK_L;
    case SDLK_m:
        return TORIRSK_M;
    case SDLK_n:
        return TORIRSK_N;
    case SDLK_o:
        return TORIRSK_O;
    case SDLK_p:
        return TORIRSK_P;
    case SDLK_q:
        return TORIRSK_Q;
    case SDLK_r:
        return TORIRSK_R;
    case SDLK_s:
        return TORIRSK_S;
    case SDLK_t:
        return TORIRSK_T;
    case SDLK_u:
        return TORIRSK_U;
    case SDLK_v:
        return TORIRSK_V;
    case SDLK_w:
        return TORIRSK_W;
    case SDLK_x:
        return TORIRSK_X;
    case SDLK_y:
        return TORIRSK_Y;
    case SDLK_z:
        return TORIRSK_Z;
    case SDLK_0:
        return TORIRSK_0;
    case SDLK_1:
        return TORIRSK_1;
    case SDLK_2:
        return TORIRSK_2;
    case SDLK_3:
        return TORIRSK_3;
    case SDLK_4:
        return TORIRSK_4;
    case SDLK_5:
        return TORIRSK_5;
    case SDLK_6:
        return TORIRSK_6;
    case SDLK_7:
        return TORIRSK_7;
    case SDLK_8:
        return TORIRSK_8;
    case SDLK_9:
        return TORIRSK_9;
    case SDLK_ESCAPE:
        return TORIRSK_ESCAPE;
    case SDLK_RETURN:
        return TORIRSK_RETURN;
    case SDLK_BACKSPACE:
        return TORIRSK_BACKSPACE;
    case SDLK_INSERT:
        return TORIRSK_INSERT;
    case SDLK_DELETE:
        return TORIRSK_DELETE;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return TORIRSK_SHIFT;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
#if defined(__APPLE__) && !defined(__EMSCRIPTEN__)
    /* Command is Ctrl on Apple: every chord the editor documents as Ctrl+S is
     * Cmd+S on a Mac, and the platform says so here rather than every table
     * learning a fourth modifier. Only this array; the OSRS side below keeps
     * Command unmapped, as the reference client does. */
    case SDLK_LGUI:
    case SDLK_RGUI:
#endif
        return TORIRSK_CTRL;
    case SDLK_LALT:
    case SDLK_RALT:
        return TORIRSK_ALT;
    case SDLK_TAB:
        return TORIRSK_TAB;
    case SDLK_SPACE:
        return TORIRSK_SPACE;
    case SDLK_LEFT:
        return TORIRSK_LEFT;
    case SDLK_RIGHT:
        return TORIRSK_RIGHT;
    case SDLK_UP:
        return TORIRSK_UP;
    case SDLK_DOWN:
        return TORIRSK_DOWN;
    case SDLK_PAGEUP:
        return TORIRSK_PAGE_UP;
    case SDLK_PAGEDOWN:
        return TORIRSK_PAGE_DOWN;
    case SDLK_HOME:
        return TORIRSK_HOME;
    case SDLK_END:
        return TORIRSK_END;
    case SDLK_COMMA:
        return TORIRSK_COMMA;
    case SDLK_PERIOD:
        return TORIRSK_PERIOD;
    case SDLK_MINUS:
        return TORIRSK_MINUS;
    case SDLK_EQUALS:
        return TORIRSK_EQUALS;
    case SDLK_LEFTBRACKET:
        return TORIRSK_LBRACKET;
    case SDLK_RIGHTBRACKET:
        return TORIRSK_RBRACKET;
    case SDLK_SEMICOLON:
        return TORIRSK_SEMICOLON;
    case SDLK_QUOTE:
        return TORIRSK_APOSTROPHE;
    case SDLK_BACKQUOTE:
        return TORIRSK_GRAVE;
    case SDLK_SLASH:
        return TORIRSK_SLASH;
    case SDLK_BACKSLASH:
        return TORIRSK_BACKSLASH;
    case SDLK_F1:
        return TORIRSK_F1;
    case SDLK_F2:
        return TORIRSK_F2;
    case SDLK_F3:
        return TORIRSK_F3;
    case SDLK_F4:
        return TORIRSK_F4;
    case SDLK_F5:
        return TORIRSK_F5;
    case SDLK_F6:
        return TORIRSK_F6;
    case SDLK_F7:
        return TORIRSK_F7;
    case SDLK_F8:
        return TORIRSK_F8;
    case SDLK_F9:
        return TORIRSK_F9;
    case SDLK_F10:
        return TORIRSK_F10;
    case SDLK_F11:
        return TORIRSK_F11;
    case SDLK_F12:
        return TORIRSK_F12;
    default:
        return TORIRSK_UNKNOWN;
    }
}

/*
 * SDL keysym -> Java KeyEvent.VK_* / DOM keyCode, for the OSRS key table.
 *
 * Deliberately separate from sdl_keycode_to_torirs: that one feeds the
 * platform-neutral edge/held arrays (enum LibToriRS_KeyCode, which since
 * 2026-10-31 covers every key the map editor binds: punctuation, Home/End,
 * Alt, F1..F12), while this one feeds the cache's own keymap -- the OSRS
 * codes CS2 and revconfig hotkeys speak, which OSRS_KEY_MAP defines and which
 * include keys the enum never names (the numpad). Command on Apple is Ctrl in
 * the enum only; here it stays unmapped.
 */
static int
sdl_keycode_to_vk(SDL_Keycode key_code)
{
    if( key_code >= SDLK_a && key_code <= SDLK_z )
        return 65 + (key_code - SDLK_a); /* VK_A .. VK_Z */
    if( key_code >= SDLK_0 && key_code <= SDLK_9 )
        return 48 + (key_code - SDLK_0); /* VK_0 .. VK_9 */
    if( key_code >= SDLK_F1 && key_code <= SDLK_F12 )
        return 112 + (key_code - SDLK_F1); /* VK_F1 .. VK_F12 */

    switch( key_code )
    {
    case SDLK_BACKSPACE:
        return TORIRS_VK_BACKSPACE;
    case SDLK_TAB:
        return TORIRS_VK_TAB;
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        return TORIRS_VK_ENTER;
    case SDLK_LSHIFT:
    case SDLK_RSHIFT:
        return TORIRS_VK_SHIFT;
    case SDLK_LCTRL:
    case SDLK_RCTRL:
        return TORIRS_VK_CTRL;
    case SDLK_LALT:
    case SDLK_RALT:
        return TORIRS_VK_ALT;
    case SDLK_ESCAPE:
        return TORIRS_VK_ESCAPE;
    case SDLK_SPACE:
        return TORIRS_VK_SPACE;
    case SDLK_PAGEUP:
        return 33;
    case SDLK_PAGEDOWN:
        return 34;
    case SDLK_END:
        return 35;
    case SDLK_HOME:
        return 36;
    case SDLK_LEFT:
        return 37;
    case SDLK_UP:
        return 38;
    case SDLK_RIGHT:
        return 39;
    case SDLK_DOWN:
        return 40;
    case SDLK_KP_0:
        return 96;
    case SDLK_KP_1:
        return 97;
    case SDLK_KP_2:
        return 98;
    case SDLK_KP_3:
        return 99;
    case SDLK_KP_4:
        return 100;
    case SDLK_KP_5:
        return 101;
    case SDLK_KP_6:
        return 102;
    case SDLK_KP_7:
        return 103;
    case SDLK_KP_8:
        return 104;
    case SDLK_KP_9:
        return 105;
    case SDLK_KP_MULTIPLY:
        return 106;
    case SDLK_KP_PLUS:
        return 107;
    case SDLK_KP_MINUS:
        return 109;
    case SDLK_KP_PERIOD:
        return 110;
    case SDLK_KP_DIVIDE:
        return 111;
    case SDLK_DELETE:
        return TORIRS_VK_DELETE;
    default:
        return -1;
    }
}

/* First codepoint of a UTF-8 SDL_TEXTINPUT payload, or -1. */
static int
utf8_first_codepoint(char const* text)
{
    unsigned char const* bytes = (unsigned char const*)text;
    if( !bytes || !bytes[0] )
        return -1;
    if( bytes[0] < 0x80 )
        return bytes[0];
    if( (bytes[0] & 0xE0) == 0xC0 && (bytes[1] & 0xC0) == 0x80 )
        return ((bytes[0] & 0x1F) << 6) | (bytes[1] & 0x3F);
    if( (bytes[0] & 0xF0) == 0xE0 && (bytes[1] & 0xC0) == 0x80 && (bytes[2] & 0xC0) == 0x80 )
        return ((bytes[0] & 0x0F) << 12) | ((bytes[1] & 0x3F) << 6) | (bytes[2] & 0x3F);
    return -1;
}

static enum LibToriRS_MouseButton
sdl_mouse_button_to_torirs(int mouse_button)
{
    switch( mouse_button )
    {
    case SDL_BUTTON_LEFT:
        return TORIRSM_LEFT;
    case SDL_BUTTON_MIDDLE:
        return TORIRSM_MIDDLE;
    case SDL_BUTTON_RIGHT:
        return TORIRSM_RIGHT;
    default:
        return TORIRSM_UNKNOWN;
    }
}

struct PlatformWindow*
PlatformWindow_New(void)
{
    struct PlatformWindow* platform =
        ToriMem_Calloc(ToriMem_Process(), 1, sizeof(struct PlatformWindow));
    platform->client_scale.fit = CLIENT_SCALE_FIT_KEEP_ASPECT;
    platform->client_scale.max_pixel_height = 0;
    platform->client_scale.output_filter = CLIENT_SCALE_FILTER_NEAREST;
    /* A zeroed finger table would read as eight fingers all holding id 0. */
    ToriRS_TouchReset(&platform->touch);
    /* ...and a zeroed stream as a pinch already scaled to nothing. */
    ToriRS_GestureStreamReset(&platform->wheel_gesture);
    ToriRS_GestureStreamReset(&platform->multi_gesture);
    ToriRS_GestureStreamReset(&platform->native_gesture);
    return platform;
}

/* The window icon, from the RGBA that tools/make_app_icons.py embedded.
 *
 * Embedded rather than loaded from res/icons: a desktop run started from any
 * working directory still gets an icon, with no path to resolve and no file to
 * ship beside the binary.
 *
 * SDL copies the pixels into the window, so the surface is freed immediately.
 * The const cast is safe for the same reason -- SDL only reads it. */
static void
sdl_set_window_icon(SDL_Window* window)
{
    assert(window);

    /* The generated array is R,G,B,A in memory order. The masks below are
     * over the native-endian 32-bit word, so they swap with the byte order. */
#if SDL_BYTEORDER == SDL_BIG_ENDIAN
    Uint32 const rmask = 0xFF000000u, gmask = 0x00FF0000u;
    Uint32 const bmask = 0x0000FF00u, amask = 0x000000FFu;
#else
    Uint32 const rmask = 0x000000FFu, gmask = 0x0000FF00u;
    Uint32 const bmask = 0x00FF0000u, amask = 0xFF000000u;
#endif

    SDL_Surface* icon = SDL_CreateRGBSurfaceFrom(
        (void*)platform_app_icon_rgba,
        platform_app_icon_width,
        platform_app_icon_height,
        32,
        platform_app_icon_width * 4,
        rmask,
        gmask,
        bmask,
        amask);
    assert(icon);

    SDL_SetWindowIcon(window, icon);
    SDL_FreeSurface(icon);
}

/*
 * The context the GL renderers are written against, asked for before SDL
 * makes one. Restated before every context rather than once at window
 * creation: a software present in between hands SDL's own renderer the
 * compatibility profile it needs (sdl_gl_software_attributes).
 */
static void
sdl_gl_context_attributes(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    /* WebGL1 is GLES 2.0. Asking for exactly that (and nothing above it) is
     * what keeps the renderer honest about the extension-free feature set it
     * was written against — a WebGL2 context would quietly accept more. */
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
#elif defined(__APPLE__)
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
#else
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
#endif
}

/*
 * The context SDL's own GL renderer insists on: compatibility 2.1. Asked for
 * before SDL_CreateRenderer on a GL-capable window, because that renderer
 * RECREATES the window -- a new native window under the same SDL_Window --
 * when the requested context is anything else, and a recreated window loses
 * what was attached to the old one.
 */
static void
sdl_gl_software_attributes(void)
{
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
}

/*
 * The window's pixel format: fixed when the window is created, so asked for
 * before any window that may ever carry a GL context -- the software window
 * included, since a live renderer switch puts a context on it later.
 */
static void
sdl_gl_surface_attributes(void)
{
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
#if defined(TORIRS_PLATFORM_WEB)
    /* In the browser these are decided HERE, not at context creation: SDL's
     * emscripten video chooses its EGL config when the window is made, and
     * emscripten's EGL turns each nonzero size into a WebGL context attribute
     * (depth, stencil, antialias). No renderer in this tree touches a stencil
     * buffer, so asking for one would only allocate a full-screen attachment
     * the browser then has to clear and carry every frame. Depth stays at 24:
     * the depth-buffered world pass needs it, and the request in
     * ToriPlatform_GLContext_Create arrives too late to add it on this host. */
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, 0);
    SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, 0);
#else
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
#endif
}

bool
PlatformWindow_Init(
    struct PlatformWindow* platform,
    int width,
    int height,
    char const* title)
{
    assert(platform);
    assert(width > 0 && height > 0);

    /*
     * SDL must not invent a mouse from a finger.
     *
     * By default it synthesises a full mouse press, move and release behind
     * every touch, so a client that handles BOTH sees each tap twice -- once as
     * the gesture layer decided, and once more as SDL guessed. That is not a
     * duplicate click so much as a contradictory one: a long press would come
     * through as a right click from here and a left click from SDL, and the
     * minimenu would open and be dismissed by its own gesture.
     *
     * Turned off before the video subsystem starts, because SDL reads it when
     * the touch device is opened.
     */
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");

    /*
     * The click that gives the window focus is a click.
     *
     * SDL drops it by default -- SDL_hints.h states it plainly: "By default
     * SDL will ignore mouse clicks that activate a window" -- which is the
     * AppKit convention for a document window, where the activating click
     * should only raise it. A game client is buttons all the way across, so
     * there the same rule is a dead click every single time the player comes
     * back from another window: the first press on the login button, on a
     * sidebar tab, on an inventory slot does nothing and has to be repeated.
     *
     * And it cannot be recovered anywhere downstream, because the client is
     * never told: the platform swallows the press AND its release, so the
     * input layer sees no button edge at all and the frame looks exactly like
     * one where nobody clicked.
     */
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    /* Read when the video subsystem registers the app, so before it. */
    if( sdl_window_hidden() )
        SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    if( SDL_Init(SDL_INIT_VIDEO) < 0 )
    {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    platform->esc_quits = getenv("TORIRS_ESC_QUIT") != NULL;

#if defined(TORIRS_HAVE_GL3) && !defined(TORIRS_PLATFORM_WEB)
    /*
     * A GL-capable window even though this one presents in software.
     *
     * SDL fixes whether a window can ever carry a GL context when it creates
     * it, so this is what lets Client Settings switch to OpenGL without closing
     * the window. SDL's GL renderer draws on such a window as it is, given the
     * compatibility context the attributes below ask for. SDL's Metal renderer
     * (macOS) recreates it as a Metal window instead, and sdl_make_gl_window
     * turns it back at the switch. A video driver with no GL at all
     * (SDL_VIDEODRIVER=dummy) refuses the flag; the window is then made
     * without it and PlatformWindow_PresentAvailable says OpenGL is not on
     * offer.
     */
    sdl_gl_surface_attributes();
    sdl_gl_software_attributes();
    platform->window = SDL_CreateWindow(
        title ? title : "torirs",
        SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED,
        width,
        height,
        SDL_WINDOW_OPENGL | sdl_window_visibility() | SDL_WINDOW_RESIZABLE |
            (sdl_want_highdpi() ? SDL_WINDOW_ALLOW_HIGHDPI : 0));
    platform->gl_capable = platform->window != NULL;
    if( !platform->window )
#endif
        platform->window = SDL_CreateWindow(
            title ? title : "torirs",
            SDL_WINDOWPOS_UNDEFINED,
            SDL_WINDOWPOS_UNDEFINED,
            width,
            height,
            sdl_window_visibility() | SDL_WINDOW_RESIZABLE |
                (sdl_want_highdpi() ? SDL_WINDOW_ALLOW_HIGHDPI : 0));
    if( !platform->window )
    {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }

    sdl_set_window_icon(platform->window);

    platform->renderer = SDL_CreateRenderer(platform->window, -1, SDL_RENDERER_ACCELERATED);
    /* Headless backends (SDL_VIDEODRIVER=dummy) have no accelerated driver;
     * fall back to whatever is available so record/replay smoke runs work. */
    if( !platform->renderer )
        platform->renderer = SDL_CreateRenderer(platform->window, -1, 0);
    if( !platform->renderer )
    {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(platform->window);
        platform->window = NULL;
        SDL_Quit();
        return false;
    }

    /* After the renderer: SDL's may have made another NSWindow. */
    sdl_title_apply(platform);

    /* From here on `width`/`height` are DRAWABLE pixels. On a HighDPI display
     * the window was asked for in points and SDL gave it a drawable twice that
     * on each axis; rasterising at the point size and letting the present
     * stretch it is exactly the blur this path exists to avoid. */
    sdl_drawable_size(platform, &width, &height);
    sdl_refresh_pixel_density(platform);

    platform->texture = SDL_CreateTexture(
        platform->renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        width,
        height);
    if( !platform->texture )
    {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(platform->renderer);
        platform->renderer = NULL;
        SDL_DestroyWindow(platform->window);
        platform->window = NULL;
        SDL_Quit();
        return false;
    }
    SDL_SetTextureScaleMode(
        platform->texture, sdl_output_filter(platform->client_scale.output_filter));

    size_t const pixel_count = (size_t)width * (size_t)height;
    platform->pixels = ToriMem_Calloc(ToriMem_Process(), pixel_count, sizeof(int));

    /* SDL_TEXTINPUT is how we get layout-resolved, shift-applied characters;
     * deriving them from keysyms would mean reimplementing shift tables per
     * keyboard layout. On by default on most desktop backends, but not
     * guaranteed. */
    SDL_StartTextInput();

    platform->width = width;
    platform->height = height;
    platform->quit = false;
    platform->use_opengl = false;
    return true;
}

bool
PlatformWindow_InitForOpenGL3(
    struct PlatformWindow* platform,
    int width,
    int height,
    char const* title)
{
    assert(platform);
    assert(width > 0 && height > 0);

    /*
     * SDL must not invent a mouse from a finger.
     *
     * By default it synthesises a full mouse press, move and release behind
     * every touch, so a client that handles BOTH sees each tap twice -- once as
     * the gesture layer decided, and once more as SDL guessed. That is not a
     * duplicate click so much as a contradictory one: a long press would come
     * through as a right click from here and a left click from SDL, and the
     * minimenu would open and be dismissed by its own gesture.
     *
     * Turned off before the video subsystem starts, because SDL reads it when
     * the touch device is opened.
     */
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");

    /*
     * The click that gives the window focus is a click.
     *
     * SDL drops it by default -- SDL_hints.h states it plainly: "By default
     * SDL will ignore mouse clicks that activate a window" -- which is the
     * AppKit convention for a document window, where the activating click
     * should only raise it. A game client is buttons all the way across, so
     * there the same rule is a dead click every single time the player comes
     * back from another window: the first press on the login button, on a
     * sidebar tab, on an inventory slot does nothing and has to be repeated.
     *
     * And it cannot be recovered anywhere downstream, because the client is
     * never told: the platform swallows the press AND its release, so the
     * input layer sees no button edge at all and the frame looks exactly like
     * one where nobody clicked.
     */
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    /* Read when the video subsystem registers the app, so before it. */
    if( sdl_window_hidden() )
        SDL_SetHint(SDL_HINT_MAC_BACKGROUND_APP, "1");
    if( SDL_Init(SDL_INIT_VIDEO) < 0 )
    {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    platform->esc_quits = getenv("TORIRS_ESC_QUIT") != NULL;

    sdl_gl_context_attributes();
    sdl_gl_surface_attributes();

    platform->window = SDL_CreateWindow(
        title ? title : "torirs",
        SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED,
        width,
        height,
        SDL_WINDOW_OPENGL | sdl_window_visibility() | SDL_WINDOW_RESIZABLE |
            (sdl_want_highdpi() ? SDL_WINDOW_ALLOW_HIGHDPI : 0));
    if( !platform->window )
    {
        fprintf(stderr, "SDL_CreateWindow (OpenGL) failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }

    sdl_set_window_icon(platform->window);

    sdl_title_apply(platform);

    /* No SDL_Renderer / streaming texture / CPU pixel buffer — GL draws directly. */
    platform->renderer = NULL;
    platform->texture = NULL;
    platform->pixels = NULL;

    SDL_StartTextInput();

    /* Drawable pixels, for the same reason the software path takes them: the
     * GL viewport is sized from platform->width, and a point-sized viewport on
     * a Retina window renders a quarter of the framebuffer and scales it up. */
    sdl_drawable_size(platform, &width, &height);
    sdl_refresh_pixel_density(platform);

    platform->width = width;
    platform->height = height;
    platform->quit = false;
    platform->use_opengl = true;
    platform->gl_capable = true;
    return true;
}

ToriPlatform_GLWindow*
PlatformWindow_GLWindow(struct PlatformWindow* platform)
{
    assert(platform);
    /* SDL_Window and ToriPlatform_GLWindow are the same object under two names; this
     * and platform_gl_context_sdl.c are the only places that say so. */
    return (ToriPlatform_GLWindow*)platform->window;
}

void*
PlatformWindow_NativeWindowHandle(struct PlatformWindow* platform)
{
    assert(platform);
#if defined(__APPLE__)
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if( platform->window && SDL_GetWindowWMInfo(platform->window, &info) )
        return (void*)info.info.cocoa.window;
    return NULL;
#else
    /* No native consumer is compiled on the remaining SDL lanes.  Returning
     * the opaque SDL handle is still a more useful identity than NULL and
     * preserves the interface's historical diagnostic use. */
    return (void*)platform->window;
#endif
}

void
PlatformWindow_Free(struct PlatformWindow* platform)
{
    if( !platform )
        return;
    PlatformWindow_ChromeClose(platform);
#if defined(__APPLE__)
    PlatformMacGesture_Uninstall();
    PlatformMacPluginBrowser_Destroy(platform);
#endif
    if( platform->chrome_texture )
    {
        SDL_DestroyTexture(platform->chrome_texture);
        platform->chrome_texture = NULL;
    }
    ToriMem_Free(ToriMem_Process(), platform->chrome_pixels);
    platform->chrome_pixels = NULL;
    platform->chrome_rail_visible = false;
    /* Before the main window's teardown, so the aux one never outlives the
     * SDL_Quit that follows. */
    PlatformWindow_AuxClose(platform);
    if( platform->cursor_pan )
    {
        SDL_SetCursor(SDL_GetDefaultCursor());
        SDL_FreeCursor(platform->cursor_pan);
        platform->cursor_pan = NULL;
    }
    ToriMem_Free(ToriMem_Process(), platform->pixels);
    platform->pixels = NULL;
    ToriMem_Free(ToriMem_Process(), platform->title_pixels);
    platform->title_pixels = NULL;
    if( platform->title_texture )
    {
        SDL_DestroyTexture(platform->title_texture);
        platform->title_texture = NULL;
    }
    if( platform->texture )
    {
        SDL_DestroyTexture(platform->texture);
        platform->texture = NULL;
    }
    if( platform->renderer )
    {
        SDL_DestroyRenderer(platform->renderer);
        platform->renderer = NULL;
    }
    if( platform->window )
    {
        /* Off before the window goes, as the aux teardown does: SDL holds the
         * callback and a pointer into `platform` on the window, and this is
         * the frame that is about to free `platform`. */
        SDL_SetWindowHitTest(platform->window, NULL, NULL);
        SDL_DestroyWindow(platform->window);
        platform->window = NULL;
    }
    SDL_Quit();
    ToriMem_Free(ToriMem_Process(), platform);
}

int*
PlatformWindow_Pixels(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->pixels;
}

/* ---- the auxiliary window ------------------------------------------------ */

/**
 * The aux window's drawable size, in pixels.
 *
 * The renderer's output size rather than SDL_GetWindowSize, for the reason
 * sdl_drawable_size gives for the game window: SDL reports window geometry in
 * points and the drawable in pixels, and on a HighDPI display those differ.
 */
static void
aux_drawable_size(struct PlatformWindow* platform, int* out_w, int* out_h)
{
    int w = 0;
    int h = 0;

    assert(platform);
    assert(platform->aux_window);
    if( platform->aux_renderer )
        SDL_GetRendererOutputSize(platform->aux_renderer, &w, &h);
    if( w <= 0 || h <= 0 )
        SDL_GetWindowSize(platform->aux_window, &w, &h);
    if( out_w )
        *out_w = w;
    if( out_h )
        *out_h = h;
}

/** Re-read the window's size in points, which is what every event arrives in. */
static void
aux_refresh_points(struct PlatformWindow* platform)
{
    int w = 0;
    int h = 0;

    assert(platform);
    assert(platform->aux_window);
    SDL_GetWindowSize(platform->aux_window, &w, &h);
    if( w > 0 && h > 0 )
    {
        platform->aux_point_w = w;
        platform->aux_point_h = h;
    }
}

/**
 * One event coordinate, from SDL's points into the surface's pixels.
 *
 * PlatformWindow_MapMouse's opposite number for this window: there is no
 * letterbox here -- the surface IS the window -- so the whole of the mapping is
 * the density. A window whose points have not been read yet (or a 1x display)
 * scales by one, which is the identity this used to assume everywhere.
 */
static void
aux_point_to_pixel(struct PlatformWindow const* platform, int x, int y, int* out_x, int* out_y)
{
    assert(platform);
    assert(out_x);
    assert(out_y);
    *out_x = platform->aux_point_w > 0 ? x * platform->aux_width / platform->aux_point_w : x;
    *out_y = platform->aux_point_h > 0 ? y * platform->aux_height / platform->aux_point_h : y;
}

/**
 * Notice a drawable that changed without a resize, and report it as one.
 *
 * A window dragged from a 2x display to a 1x one keeps its size in POINTS and
 * halves in PIXELS, and SDL does not have to send SIZE_CHANGED for that. The
 * surface would stay at the old resolution -- stretched, and with every click
 * scaled by a density the window no longer has. Watched rather than subscribed
 * to, for the reason PlatformWindow_PixelDensity re-reads instead of caching:
 * two SDL getters on a path that runs once a frame.
 */
static void
sdl_aux_sync_drawable(struct PlatformWindow* platform)
{
    int pixel_w = 0;
    int pixel_h = 0;

    assert(platform);
    if( !platform->aux_window )
        return;
    aux_drawable_size(platform, &pixel_w, &pixel_h);
    if( pixel_w <= 0 || pixel_h <= 0 )
        return;
    if( pixel_w == platform->aux_width && pixel_h == platform->aux_height )
        return;
    aux_refresh_points(platform);
    platform->aux_input.resized = 1;
    platform->aux_input.width = pixel_w;
    platform->aux_input.height = pixel_h;
    platform->aux_have_input = true;
}

/*
 * Route one event to the aux window, or report that it was not ours.
 *
 * The gesture is coalesced into aux_input rather than queued, so a frame that
 * saw twenty motion events costs one position. Coordinates are reported in
 * SDL's POINTS and handed on in the SURFACE's PIXELS -- the space the chrome
 * laid its panels out in. There is no letterbox to undo, because the aux
 * surface IS the window; the density is the whole of the mapping.
 */
static bool
sdl_aux_event(struct PlatformWindow* platform, SDL_Event const* event)
{
    uint32_t const id = platform->aux_window_id;

    switch( event->type )
    {
    case SDL_WINDOWEVENT:
        if( event->window.windowID != id )
            return false;
        if( event->window.event == SDL_WINDOWEVENT_CLOSE )
            platform->aux_close_requested = true;
        else if( event->window.event == SDL_WINDOWEVENT_SIZE_CHANGED )
        {
            /* data1/data2 are POINTS. What the caller resizes is the SURFACE,
             * so the size reported is the drawable -- the same conversion the
             * game window's SIZE_CHANGED does through sdl_drawable_size, and
             * the points are latched here because every later event is scaled
             * against them. */
            platform->aux_point_w = event->window.data1;
            platform->aux_point_h = event->window.data2;
            aux_drawable_size(platform, &platform->aux_input.width, &platform->aux_input.height);
            platform->aux_input.resized = 1;
            platform->aux_have_input = true;
        }
        return true;

    case SDL_MOUSEBUTTONDOWN:
        if( event->button.windowID != id )
            return false;
        aux_point_to_pixel(
            platform, event->button.x, event->button.y, &platform->aux_input.mouse_x,
            &platform->aux_input.mouse_y);
        if( event->button.button == SDL_BUTTON_LEFT )
            platform->aux_input.mouse_down = 1;
        platform->aux_have_input = true;
        return true;

    case SDL_MOUSEBUTTONUP:
        if( event->button.windowID != id )
            return false;
        aux_point_to_pixel(
            platform, event->button.x, event->button.y, &platform->aux_input.mouse_x,
            &platform->aux_input.mouse_y);
        if( event->button.button == SDL_BUTTON_LEFT )
            platform->aux_input.mouse_up = 1;
        platform->aux_have_input = true;
        return true;

    case SDL_MOUSEMOTION:
        if( event->motion.windowID != id )
            return false;
        aux_point_to_pixel(
            platform, event->motion.x, event->motion.y, &platform->aux_input.mouse_x,
            &platform->aux_input.mouse_y);
        platform->aux_have_input = true;
        return true;

    case SDL_MOUSEWHEEL:
        if( event->wheel.windowID != id )
            return false;
        platform->aux_input.wheel +=
            event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event->wheel.y : event->wheel.y;
        platform->aux_have_input = true;
        return true;

    case SDL_TEXTINPUT:
        if( event->text.windowID != id )
            return false;
        {
            size_t const have = strlen(platform->aux_input.text);
            size_t const room = sizeof(platform->aux_input.text) - have - 1;
            strncat(platform->aux_input.text, event->text.text, room);
        }
        platform->aux_have_input = true;
        return true;

    case SDL_KEYDOWN:
        if( event->key.windowID != id )
            return false;
        /* Only the EDITING keys: printable bytes arrive on TEXTINPUT above,
         * which is the one that has already applied the keyboard layout and
         * any dead keys. */
        switch( event->key.keysym.sym )
        {
        case SDLK_BACKSPACE:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_BACKSPACE;
            break;
        case SDLK_DELETE:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_DELETE;
            break;
        case SDLK_LEFT:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_LEFT;
            break;
        case SDLK_RIGHT:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_RIGHT;
            break;
        case SDLK_HOME:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_HOME;
            break;
        case SDLK_END:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_END;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_ENTER;
            break;
        case SDLK_ESCAPE:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_ESCAPE;
            break;
        /* Up and down a LINE, which only a multiline field has any of. Sent
         * unconditionally rather than gated on what has the focus: the window
         * does not know what the model's focused widget is, and the model
         * ignores the key on every other kind. */
        case SDLK_UP:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_UP;
            break;
        case SDLK_DOWN:
            platform->aux_input.edit_key = PLATFORM_AUX_KEY_DOWN;
            break;
        default:
            return true;
        }
        platform->aux_have_input = true;
        return true;

    case SDL_KEYUP:
        /* Swallowed, not forwarded: a key pressed in this window must not
         * release one the game thinks is held. */
        return event->key.windowID == id;

    default:
        return false;
    }
}

bool
PlatformWindow_AuxTakeInput(struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out)
{
    assert(platform);
    assert(out);
    if( !platform->aux_window || !platform->aux_have_input )
        return false;

    *out = platform->aux_input;
    /* Edges cleared, position kept: a press left in the buffer would be
     * delivered again every frame until the next one arrived, and a pointer
     * that stopped moving is still where it was. */
    platform->aux_input.mouse_down = 0;
    platform->aux_input.mouse_up = 0;
    platform->aux_input.wheel = 0;
    platform->aux_input.text[0] = '\0';
    platform->aux_input.edit_key = PLATFORM_AUX_KEY_NONE;
    platform->aux_input.resized = 0;
    platform->aux_have_input = false;
    return true;
}



/** Allocate (or reallocate) the aux surface and its texture at w x h. */
static bool
aux_make_surface(struct PlatformWindow* platform, int width, int height)
{
    int* pixels;
    SDL_Texture* texture;

    assert(platform);
    assert(platform->aux_renderer);
    if( width <= 0 || height <= 0 )
        return false;

    texture = SDL_CreateTexture(
        platform->aux_renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        width,
        height);
    if( !texture )
    {
        fprintf(stderr, "aux window: texture: %s\n", SDL_GetError());
        return false;
    }

    pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)width * (size_t)height, sizeof(*pixels));

    if( platform->aux_texture )
        SDL_DestroyTexture(platform->aux_texture);
    ToriMem_Free(ToriMem_Process(), platform->aux_pixels);
    platform->aux_texture = texture;
    platform->aux_pixels = pixels;
    platform->aux_width = width;
    platform->aux_height = height;
    return true;
}

bool
PlatformWindow_AuxOpen(struct PlatformWindow* platform, int width, int height, char const* title)
{
    assert(platform);

    if( platform->aux_window )
        return true;
    if( width <= 0 || height <= 0 )
        return false;

    /*
     * Placed by the window manager rather than beside the game deliberately:
     * on a multi-monitor desktop "next to the main window" is as likely to be
     * off-screen as not, and every platform already has a policy for where a
     * new window goes.
     */
    platform->aux_window = SDL_CreateWindow(
        title ? title : "Plugins",
        SDL_WINDOWPOS_UNDEFINED,
        SDL_WINDOWPOS_UNDEFINED,
        width,
        height,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if( !platform->aux_window )
    {
        fprintf(stderr, "aux window: %s\n", SDL_GetError());
        return false;
    }

    /* Software, and never accelerated: this window shows chrome the CPU
     * rasteriser already produced, and asking for a GPU context here would put
     * a second swap chain beside the game's for a panel of rectangles. */
    platform->aux_renderer = SDL_CreateRenderer(platform->aux_window, -1, SDL_RENDERER_SOFTWARE);
    if( !platform->aux_renderer )
    {
        fprintf(stderr, "aux window renderer: %s\n", SDL_GetError());
        SDL_DestroyWindow(platform->aux_window);
        platform->aux_window = NULL;
        return false;
    }

    /*
     * The window is asked for in POINTS -- it is a physical size on a desk --
     * and its surface is made at the DRAWABLE, which on a 2x display is twice
     * that. Both, because they are two different measurements of one window:
     * the chrome lays out in the surface's pixels at the scale the display's
     * density chose, and every event it is driven by arrives in points.
     */
    aux_refresh_points(platform);
    {
        int pixel_w = 0;
        int pixel_h = 0;

        aux_drawable_size(platform, &pixel_w, &pixel_h);
        if( !aux_make_surface(platform, pixel_w, pixel_h) )
        {
            SDL_DestroyRenderer(platform->aux_renderer);
            SDL_DestroyWindow(platform->aux_window);
            platform->aux_renderer = NULL;
            platform->aux_window = NULL;
            return false;
        }
    }

    platform->aux_window_id = SDL_GetWindowID(platform->aux_window);
    platform->aux_close_requested = false;
    /* A fresh window wears its frame until someone asks otherwise. The wish
     * belongs to the window, not to the platform: a caller that opened one
     * borderless and closed it must ask again for the next, so a frame is
     * never taken off a window nobody looked at. The PROVIDER above outlives
     * the window on purpose -- it is set once and answers for every window the
     * same chrome draws into. */
    platform->hit_aux.borderless = 0;
    return true;
}

void
PlatformWindow_AuxClose(struct PlatformWindow* platform)
{
    assert(platform);

    if( platform->aux_texture )
    {
        SDL_DestroyTexture(platform->aux_texture);
        platform->aux_texture = NULL;
    }
    if( platform->aux_renderer )
    {
        SDL_DestroyRenderer(platform->aux_renderer);
        platform->aux_renderer = NULL;
    }
    if( platform->aux_window )
    {
        /* Off before the window goes: SDL holds the callback and our userdata
         * on the window, and a hit test left installed on a window being
         * destroyed is a call into `hit_aux` from inside the teardown. */
        SDL_SetWindowHitTest(platform->aux_window, NULL, NULL);
        SDL_DestroyWindow(platform->aux_window);
        platform->aux_window = NULL;
    }
    platform->hit_aux.borderless = 0;
    ToriMem_Free(ToriMem_Process(), platform->aux_pixels);
    platform->aux_pixels = NULL;
    platform->aux_width = 0;
    platform->aux_height = 0;
    platform->aux_point_w = 0;
    platform->aux_point_h = 0;
    platform->aux_window_id = 0;
    platform->aux_close_requested = false;
}

bool
PlatformWindow_AuxIsOpen(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->aux_window != NULL;
}

int*
PlatformWindow_AuxPixels(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->aux_pixels;
}

int
PlatformWindow_AuxWidth(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->aux_width;
}

int
PlatformWindow_AuxHeight(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->aux_height;
}

bool
PlatformWindow_AuxResize(struct PlatformWindow* platform, int width, int height)
{
    assert(platform);
    if( !platform->aux_window )
        return false;
    if( width == platform->aux_width && height == platform->aux_height )
        return true;
    /* The window's points move with its pixels, and they are what the next
     * event is scaled against: a surface resized without them scales every
     * click by the ratio the window had before the drag. */
    aux_refresh_points(platform);
    return aux_make_surface(platform, width, height);
}

void
PlatformWindow_AuxPresent(struct PlatformWindow* platform)
{
    int* write = NULL;
    int pitch = 0;

    assert(platform);
    if( !platform->aux_window || !platform->aux_texture || !platform->aux_pixels )
        return;

    if( SDL_LockTexture(platform->aux_texture, NULL, (void**)&write, &pitch) < 0 )
    {
        fprintf(stderr, "aux window lock: %s\n", SDL_GetError());
        return;
    }
    /* Row by row rather than one memcpy: SDL's pitch is not required to equal
     * the row width, and assuming it does is the classic torn-diagonal bug. */
    {
        int const row_ints = pitch / (int)sizeof(int);
        for( int y = 0; y < platform->aux_height; y++ )
            memcpy(
                &write[y * row_ints],
                &platform->aux_pixels[y * platform->aux_width],
                (size_t)platform->aux_width * sizeof(int));
    }
    SDL_UnlockTexture(platform->aux_texture);

    SDL_RenderClear(platform->aux_renderer);
    SDL_RenderCopy(platform->aux_renderer, platform->aux_texture, NULL, NULL);
    SDL_RenderPresent(platform->aux_renderer);

}

bool
PlatformWindow_AuxTakeCloseRequest(struct PlatformWindow* platform)
{
    bool const asked = platform->aux_close_requested;
    assert(platform);
    platform->aux_close_requested = false;
    return asked;
}

/* ---- plugin chrome attached to the main window -------------------------- */

static bool
chrome_make_surface(struct PlatformWindow* platform, int width, int height)
{
    SDL_Texture* texture = NULL;
    int* pixels;

    assert(platform);
    if( width <= 0 || height <= 0 )
        return false;
#if defined(__APPLE__)
    /* WKWebView owns these pixels.  Keep only the allocation geometry used by
     * the game viewport and Cocoa subview; allocating an SDL texture behind
     * the opaque browser would retain and upload a second, invisible chrome. */
    platform->chrome_width = width;
    platform->chrome_height = height;
    platform->chrome_dirty = false;
    return true;
#endif
    if( width == platform->chrome_width && height == platform->chrome_height &&
        (platform->use_opengl || platform->chrome_texture) && platform->chrome_pixels )
        return true;

    if( !platform->use_opengl )
    {
        if( !platform->renderer )
            return false;
        texture = SDL_CreateTexture(
            platform->renderer,
            SDL_PIXELFORMAT_ARGB8888,
            SDL_TEXTUREACCESS_STREAMING,
            width,
            height);
        if( !texture )
        {
            fprintf(stderr, "attached chrome texture: %s\n", SDL_GetError());
            return false;
        }
        SDL_SetTextureScaleMode(texture, SDL_ScaleModeNearest);
    }
    pixels = ToriMem_Calloc(ToriMem_Process(), (size_t)width * (size_t)height, sizeof(*pixels));

    if( platform->chrome_texture )
        SDL_DestroyTexture(platform->chrome_texture);
    ToriMem_Free(ToriMem_Process(), platform->chrome_pixels);
    platform->chrome_texture = texture;
    platform->chrome_pixels = pixels;
    platform->chrome_width = width;
    platform->chrome_height = height;
    platform->chrome_dirty = true;
    return true;
}

static void
chrome_drawable_size(struct PlatformWindow* platform, int* out_w, int* out_h)
{
    int drawable_w = 0;
    int drawable_h = 0;
    int point_w = 0;
    int point_h = 0;
    int width = 0;

    assert(platform);
    sdl_drawable_size(platform, &drawable_w, &drawable_h);
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    (void)point_w;
    if( (platform->chrome_open || platform->chrome_rail_visible) && point_w > 0 &&
        drawable_w > 0 )
        width = platform->chrome_point_w * drawable_w / point_w;
    if( width < 0 )
        width = 0;
    if( width > drawable_w )
        width = drawable_w;
    if( out_w )
        *out_w = width;
    if( out_h )
        *out_h = drawable_h;
}

/* The rail's points: what RailOpen was asked for, or the fallback before
 * any rail was opened. Three executors, three numbers (the SDL surface
 * executor's 40, the browser's TORIRS_CHROME_M_RAIL_W); a constant here left
 * the pane wider than the rail after every Close. */
static int
sdl_chrome_rail_points(struct PlatformWindow const* platform)
{
    assert(platform);
    if( platform->chrome_rail_hidden )
        return 0;
    return platform->chrome_rail_point_w > 0 ? platform->chrome_rail_point_w
                                             : SDL_CHROME_RAIL_POINTS;
}

/* The chrome surface when nothing is left to draw into it: a hidden rail with
 * no page. The width is what the Cocoa browser view and the game viewport
 * read, so a stale one would keep a strip reserved for a rail that is gone. */
static void
chrome_release_surface(struct PlatformWindow* platform)
{
    assert(platform);
    if( platform->chrome_texture )
    {
        SDL_DestroyTexture(platform->chrome_texture);
        platform->chrome_texture = NULL;
    }
    ToriMem_Free(ToriMem_Process(), platform->chrome_pixels);
    platform->chrome_pixels = NULL;
    platform->chrome_width = 0;
    platform->chrome_height = 0;
    platform->chrome_dirty = false;
}

static int
chrome_rail_pixel_width(struct PlatformWindow const* platform)
{
    int rail;

    assert(platform);
    if( !platform->chrome_rail_visible || platform->chrome_width <= 0 ||
        platform->chrome_point_w <= 0 )
        return 0;
    rail = sdl_chrome_rail_points(platform) * platform->chrome_width /
           platform->chrome_point_w;
    if( rail < 1 )
        rail = 1;
    if( rail > platform->chrome_width )
        rail = platform->chrome_width;
    return rail;
}

/* Window points the pane occupies at the trailing edge; 0 with no pane. */
static int
sdl_chrome_pane_points(struct PlatformWindow const* platform)
{
    assert(platform);
    if( !platform->chrome_open && !platform->chrome_rail_visible )
        return 0;
    return platform->chrome_point_w > 0 ? platform->chrome_point_w : 0;
}

/* Window points the client's own title bar occupies at the top; 0 with none,
 * and on a full screen. */
static int
sdl_title_points(struct PlatformWindow const* platform)
{
    assert(platform);
    if( !platform->title_drawn || !platform->window ||
        (SDL_GetWindowFlags(platform->window) &
         (SDL_WINDOW_FULLSCREEN | SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0 )
        return 0;
    return platform->title_bar.height_dp;
}

static void
sdl_chrome_sync_drawable(struct PlatformWindow* platform)
{
    int w = 0;
    int h = 0;

    assert(platform);
    if( !platform->chrome_open && !platform->chrome_rail_visible )
        return;
    chrome_drawable_size(platform, &w, &h);
    if( w <= 0 || h <= 0 || (w == platform->chrome_width && h == platform->chrome_height) )
        return;
    if( !chrome_make_surface(platform, w, h) )
        return;
    platform->chrome_rail_input.resized = 1;
    platform->chrome_rail_input.width = chrome_rail_pixel_width(platform);
    platform->chrome_rail_input.height = h;
    platform->chrome_rail_have_input = true;
    if( platform->chrome_open )
    {
        platform->chrome_input.resized = 1;
        platform->chrome_input.width = w - chrome_rail_pixel_width(platform);
        platform->chrome_input.height = h;
        platform->chrome_have_input = true;
    }
}

/*
 * Whether the window manager owns the frame right now: maximised (which on
 * Cocoa is "zoomed", and SDL reports it as MAXIMIZED) or fullscreen. A
 * programmatic SDL_SetWindowSize on such a window does not fail -- it
 * un-maximises it, which is the frame jumping to a new size and place the
 * user never asked for. Nothing here changes the window's size while this is
 * true; the pane is carved out of the game area instead.
 */
#if defined(TORIRS_PLATFORM_WEB)
/*
 * Whether the page owns the canvas's size: its full-canvas and fullscreen
 * views (src/web/index.html fit()) size the element to the whole stage, and
 * SDL's resize handler follows that CSS box. A window size set from here would
 * only fight it -- the backbuffer would take the fixed frame's shape while the
 * element kept the stage's, and the browser would stretch one into the other.
 */
// clang-format off
EM_JS(int, web_page_sizes_canvas, (void), {
    return (globalThis.torirsPageSizesCanvas && globalThis.torirsPageSizesCanvas()) ? 1 : 0;
});
// clang-format on
#endif

static bool
sdl_window_frame_locked(struct PlatformWindow const* platform)
{
    Uint32 flags;

    assert(platform);
    if( !platform->window )
        return true;
#if defined(TORIRS_PLATFORM_WEB)
    /* The browser's equivalent of a maximised window: the frame is placed in
     * the canvas by the present (stretch mode, frame filter), not by resizing
     * the canvas to the frame. */
    if( web_page_sizes_canvas() )
        return true;
#endif
    flags = SDL_GetWindowFlags(platform->window);
    return (flags & (SDL_WINDOW_MAXIMIZED | SDL_WINDOW_FULLSCREEN |
                     SDL_WINDOW_FULLSCREEN_DESKTOP)) != 0;
}

/*
 * Whether widening the window by grow_w and heightening it by grow_h keeps
 * the whole frame inside its display's usable area -- in place, or after
 * moving it left by *out_shift_x points (0 when it fits where it is).
 *
 * SDL_SetWindowSize keeps the top-left corner, so growth goes right and down;
 * a window near the display's edge grown for a 360-point page hangs that page
 * off the screen (Cocoa lets a window overhang the right edge and shoves one
 * back from the bottom), which is the "jerk" this policy exists to avoid. A
 * frame that overhangs by less than the room on its LEFT slides left by
 * exactly that much instead, so the whole window stays on the desk; growth
 * downward is never traded for a move upward (the title bar is what a user
 * reaches for). Unknown bounds (a driver with no display geometry) fit: the
 * one thing this must never do is refuse a window a real desk has room for.
 */
static bool
sdl_window_growth_fits(
    struct PlatformWindow const* platform, int grow_w, int grow_h, int* out_shift_x)
{
    SDL_Rect usable;
    int display;
    int window_x = 0;
    int window_y = 0;
    int window_w = 0;
    int window_h = 0;
    int border_top = 0;
    int border_left = 0;
    int border_bottom = 0;
    int border_right = 0;
    int overflow_x;

    assert(platform);
    assert(out_shift_x);
    *out_shift_x = 0;
    if( grow_w <= 0 && grow_h <= 0 )
        return true;
    display = SDL_GetWindowDisplayIndex(platform->window);
    if( display < 0 || SDL_GetDisplayUsableBounds(display, &usable) != 0 ||
        usable.w <= 0 || usable.h <= 0 )
        return true;
    SDL_GetWindowPosition(platform->window, &window_x, &window_y);
    SDL_GetWindowSize(platform->window, &window_w, &window_h);
    /* Fails on drivers without decorations; the sizes are zeroed then. */
    (void)SDL_GetWindowBordersSize(
        platform->window, &border_top, &border_left, &border_bottom, &border_right);
    (void)border_top;
    if( grow_h > 0 &&
        window_y + window_h + grow_h + border_bottom > usable.y + usable.h )
        return false;
    if( grow_w <= 0 )
        return true;
    overflow_x = window_x + window_w + grow_w + border_right - (usable.x + usable.w);
    if( overflow_x <= 0 )
        return true;
    if( window_x - border_left - overflow_x < usable.x )
        return false;
    *out_shift_x = overflow_x;
    return true;
}

/*
 * The largest GAME AREA, in window points, the window's display can show:
 * its usable bounds less the window's decorations and less the plugin pane,
 * which is the platform's own allocation beside the game area.
 *
 * Every size this file asks the window for is capped by it, because none of
 * the sizes are the user's: the fixed-mode snap is the classic frame times
 * the interface scale, and at 300% on a laptop that is 2295x1509 points --
 * a window larger than the desk, with a MINIMUM size to match, so it cannot
 * even be dragged back. Capping it here is what client_scale.h rule 5 means
 * by "the platform caps it at the display": the frame is not cropped, the
 * present letterboxes it into what the display can hold.
 *
 * False when the display's geometry is unknown (a driver with no bounds, or
 * the web canvas, which the page sizes): no cap then, since the one thing
 * this must never do is refuse a window a real desk has room for.
 */
static bool
sdl_display_game_area_limit(
    struct PlatformWindow const* platform,
    int* out_width,
    int* out_height)
{
    assert(platform);
    assert(out_width);
    assert(out_height);
    *out_width = 0;
    *out_height = 0;
    if( !platform->window )
        return false;
#if defined(__EMSCRIPTEN__)
    return false;
#else
    {
        SDL_Rect usable = { 0, 0, 0, 0 };
        int const display = SDL_GetWindowDisplayIndex(platform->window);
        int border_top = 0;
        int border_left = 0;
        int border_bottom = 0;
        int border_right = 0;
        int limit_width;
        int limit_height;

        if( display < 0 || SDL_GetDisplayUsableBounds(display, &usable) != 0 ||
            usable.w <= 0 || usable.h <= 0 )
            return false;
        /* Fails on drivers without decorations; the sizes stay zero then. */
        (void)SDL_GetWindowBordersSize(
            platform->window, &border_top, &border_left, &border_bottom, &border_right);
        limit_width = usable.w - border_left - border_right - sdl_chrome_pane_points(platform);
        limit_height = usable.h - border_top - border_bottom - sdl_title_points(platform);
        if( limit_width < 1 || limit_height < 1 )
            return false;
        *out_width = limit_width;
        *out_height = limit_height;
        return true;
    }
#endif
}

/* `*width`x`*height` game-area points, capped at what the display can show. */
static void
sdl_cap_game_area_to_display(
    struct PlatformWindow const* platform,
    int* width,
    int* height)
{
    int limit_width = 0;
    int limit_height = 0;

    assert(platform);
    assert(width);
    assert(height);
    if( !sdl_display_game_area_limit(platform, &limit_width, &limit_height) )
        return;
    if( *width > limit_width )
        *width = limit_width;
    if( *height > limit_height )
        *height = limit_height;
}

/*
 * Size the window's GAME AREA to `width`x`height` points -- capped at the
 * display, and slid back inside it when the new size would hang off the
 * right or the bottom (SDL_SetWindowSize keeps the top-left corner). The
 * plugin pane keeps its own points beside it.
 *
 * The caller may not decide any of this: the sizes that arrive here are the
 * fixed frame times the interface scale, not a size the user dragged.
 */
static void
sdl_set_game_area_size(
    struct PlatformWindow* platform,
    int width,
    int height)
{
    SDL_Rect usable = { 0, 0, 0, 0 };
    int const pane_w = sdl_chrome_pane_points(platform);
    int const title_h = sdl_title_points(platform);
    int display;
    int window_x = 0;
    int window_y = 0;
    int border_top = 0;
    int border_left = 0;
    int border_bottom = 0;
    int border_right = 0;

    assert(platform);
    assert(platform->window);
    assert(width > 0);
    assert(height > 0);
    sdl_cap_game_area_to_display(platform, &width, &height);

    display = SDL_GetWindowDisplayIndex(platform->window);
    if( display >= 0 && SDL_GetDisplayUsableBounds(display, &usable) == 0 && usable.w > 0 &&
        usable.h > 0 )
    {
        /* Fails on drivers without decorations; the sizes stay zero then. */
        (void)SDL_GetWindowBordersSize(
            platform->window, &border_top, &border_left, &border_bottom, &border_right);
        SDL_GetWindowPosition(platform->window, &window_x, &window_y);
        {
            int const right = usable.x + usable.w - border_right;
            int const bottom = usable.y + usable.h - border_bottom;
            int const moved_x = window_x + width + pane_w > right ? right - width - pane_w
                                                                  : window_x;
            int const moved_y = window_y + height + title_h > bottom ? bottom - height - title_h
                                                                     : window_y;
            int const inside_x = moved_x < usable.x + border_left ? usable.x + border_left
                                                                  : moved_x;
            int const inside_y = moved_y < usable.y + border_top ? usable.y + border_top
                                                                 : moved_y;
            if( inside_x != window_x || inside_y != window_y )
                SDL_SetWindowPosition(platform->window, inside_x, inside_y);
        }
    }
    SDL_SetWindowSize(platform->window, width + pane_w, height + title_h);
}

/*
 * How many points the window can still widen on its display, over both its
 * edges, and how far it has to slide left for `grow_w` of them. Zero when it
 * is as wide as the display, or wider.
 */
static int
sdl_window_growth_room(
    struct PlatformWindow const* platform,
    int grow_w,
    int* out_shift_x)
{
    SDL_Rect usable = { 0, 0, 0, 0 };
    int const display = SDL_GetWindowDisplayIndex(platform->window);
    int window_x = 0;
    int window_y = 0;
    int window_w = 0;
    int window_h = 0;
    int border_top = 0;
    int border_left = 0;
    int border_bottom = 0;
    int border_right = 0;
    int room;
    int overflow_x;

    assert(out_shift_x);
    *out_shift_x = 0;
    if( display < 0 || SDL_GetDisplayUsableBounds(display, &usable) != 0 || usable.w <= 0 )
        return 0;
    SDL_GetWindowPosition(platform->window, &window_x, &window_y);
    SDL_GetWindowSize(platform->window, &window_w, &window_h);
    /* Fails on drivers without decorations; the sizes stay zero then. */
    (void)SDL_GetWindowBordersSize(
        platform->window, &border_top, &border_left, &border_bottom, &border_right);
    room = usable.w - border_left - border_right - window_w;
    if( room <= 0 )
        return 0;
    if( room > grow_w )
        room = grow_w;
    overflow_x = window_x + window_w + room + border_right - (usable.x + usable.w);
    *out_shift_x = overflow_x > 0 ? overflow_x : 0;
    return room;
}

/*
 * The decision for one growth of the pane. `*grow_w` x `*grow_h` is what the
 * pane asks for, and becomes what the window gets, after sliding it left by
 * *out_shift_x; the rest of the pane is carved out of the game area, which is
 * left `game_w_if_refused` points when the window gets nothing.
 *
 * All of it where the display has the room; nothing when the window manager
 * owns the frame, or when the game area can pay. A carve that would take the
 * game area below its floor (the window's minimum size) gets what room the
 * display still has, and the game pays the rest all the same: the floor is the
 * frame at the chosen interface scale, capped at the display, so at 200% and up
 * on a laptop every window stands at it. Growing past the display there took
 * the rail itself, with the button that closes the page, off the screen. What
 * the game area is short of, the layout lowers the scale for
 * (platform/client_scale.h rule 5), and the floor is stated anew for the pane
 * with the next frame (PlatformWindow_SetGameAreaFloor).
 */
static void
sdl_chrome_growth_decide(
    struct PlatformWindow const* platform,
    int* grow_w,
    int* grow_h,
    int game_w_if_refused,
    int* out_shift_x)
{
    int min_w = 0;
    int min_h = 0;

    assert(platform);
    assert(grow_w);
    assert(grow_h);
    assert(out_shift_x);
    *out_shift_x = 0;
    if( *grow_w <= 0 && *grow_h <= 0 )
        return;
    if( !sdl_window_frame_locked(platform) &&
        sdl_window_growth_fits(platform, *grow_w, *grow_h, out_shift_x) )
        return;
    *out_shift_x = 0;
    *grow_h = 0;
    SDL_GetWindowMinimumSize(platform->window, &min_w, &min_h);
    if( sdl_window_frame_locked(platform) || game_w_if_refused >= min_w )
        *grow_w = 0;
    else
        *grow_w = sdl_window_growth_room(platform, *grow_w, out_shift_x);
}

/* Apply a decided growth: the slide first, so the SIZE_CHANGED the resize
 * raises reads a frame that is already where it will stay. */
static void
sdl_window_grow(struct PlatformWindow* platform, int grow_w, int grow_h, int shift_x)
{
    int window_x = 0;
    int window_y = 0;
    int window_w = 0;
    int window_h = 0;

    assert(platform);
    SDL_GetWindowPosition(platform->window, &window_x, &window_y);
    SDL_GetWindowSize(platform->window, &window_w, &window_h);
    if( shift_x > 0 )
        SDL_SetWindowPosition(platform->window, window_x - shift_x, window_y);
    SDL_SetWindowSize(platform->window, window_w + grow_w, window_h + grow_h);
}

/* Under TORIRS_RESIZE_DEBUG, the decision the pane just made about the
 * window, with its reason: the one line that tells a "the window jumped" or
 * "the game shrank" report apart from a bug. Per open/close, not per frame. */
static void
sdl_chrome_report(
    struct PlatformWindow const* platform,
    char const* what,
    int asked_w,
    int window_delta_w,
    int shift_x)
{
    assert(platform);
    assert(what);
    if( !ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
        return;
    if( window_delta_w != 0 && shift_x > 0 )
        fprintf(stderr, "chrome pane: %s %d points -> window %+d, slid left %d to stay on the display\n",
            what, asked_w, window_delta_w, shift_x);
    else if( window_delta_w != 0 )
        fprintf(stderr, "chrome pane: %s %d points -> window %+d\n", what, asked_w, window_delta_w);
    else if( sdl_window_frame_locked(platform) )
        fprintf(stderr, "chrome pane: %s %d points -> window unchanged (maximised or fullscreen)\n",
            what, asked_w);
    else
        fprintf(stderr, "chrome pane: %s %d points -> window unchanged (no room on the display)\n",
            what, asked_w);
}

bool
PlatformWindow_ChromeRailOpen(
    struct PlatformWindow* platform, int width, char const* title)
{
    int point_w = 0;
    int point_h = 0;
    int pixel_w = 0;
    int pixel_h = 0;
    int grow_w = width;
    int grow_h = 0;
    int shift_x = 0;

    (void)title;
    assert(platform);
    if( platform->chrome_rail_visible )
        return true;
    if( !platform->window || width <= 0 )
        return false;
    /* Remembered, not shown: un-hiding opens it at the width it was asked. */
    if( platform->chrome_rail_hidden )
    {
        platform->chrome_rail_point_w = width;
        return true;
    }
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    if( point_w <= 0 || point_h <= 0 )
        return false;
    /* Close keeps the rail; only hiding it gives the growth back. */
    sdl_chrome_growth_decide(platform, &grow_w, &grow_h, point_w - width, &shift_x);
    platform->chrome_rail_point_w = width;
    platform->chrome_rail_grow_w = grow_w;
    platform->chrome_point_w = width;
    platform->chrome_page_grow_w = 0;
    platform->chrome_rail_visible = true;
    platform->chrome_open = false;
    platform->chrome_focused = false;
    platform->chrome_pointer_down = false;
    platform->chrome_rail_focused = false;
    platform->chrome_rail_pointer_down = false;
    platform->chrome_rail_hovered = false;
    memset(&platform->chrome_input, 0, sizeof(platform->chrome_input));
    memset(&platform->chrome_rail_input, 0, sizeof(platform->chrome_rail_input));
    platform->chrome_rail_input.mouse_x = -1;
    platform->chrome_rail_input.mouse_y = -1;
    if( grow_w > 0 )
        sdl_window_grow(platform, grow_w, 0, shift_x);
    chrome_drawable_size(platform, &pixel_w, &pixel_h);
    if( !chrome_make_surface(platform, pixel_w, pixel_h) )
    {
        platform->chrome_rail_visible = false;
        platform->chrome_point_w = 0;
        platform->chrome_rail_grow_w = 0;
        if( grow_w > 0 )
            SDL_SetWindowSize(platform->window, point_w, point_h);
        return false;
    }
    platform->chrome_relayout_pending = true;
    sdl_chrome_report(platform, "rail", width, grow_w, shift_x);
    return true;
}

bool
PlatformWindow_ChromeOpen(
    struct PlatformWindow* platform, int width, int height, char const* title)
{
    int point_w = 0;
    int point_h = 0;
    int pixel_w = 0;
    int pixel_h = 0;
    int old_chrome_w;
    int next_chrome_w;
    int had_rail;
    int shift_x = 0;

    (void)title; /* The pane shares the main window's title. */
    assert(platform);
    if( !platform->window || width <= 0 )
        return false;
    if( platform->chrome_open )
        return PlatformWindow_ChromeSetPageWidth(platform, width);

    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    (void)point_h;
    if( point_w <= 0 || point_h <= 0 )
        return false;
    had_rail = platform->chrome_rail_visible ? 1 : 0;
    old_chrome_w = had_rail ? platform->chrome_point_w : 0;
    next_chrome_w = width + sdl_chrome_rail_points(platform);
    {
        /* Attached-grow adds only the page width not already occupied by the
         * persistent collapsed rail -- and only where the frame is the user's
         * and the display has the room; otherwise the page opens inside the
         * current frame and the game area gives up the width. Both axes are
         * decided together: a window that may not widen does not heighten. */
        int grow_w = next_chrome_w > old_chrome_w ? next_chrome_w - old_chrome_w : 0;
        int grow_h = height > point_h ? height - point_h : 0;

        sdl_chrome_growth_decide(platform, &grow_w, &grow_h, point_w - next_chrome_w, &shift_x);
        platform->chrome_point_w = next_chrome_w;
        platform->chrome_page_grow_w = had_rail ? grow_w : grow_w - sdl_chrome_rail_points(platform);
        if( platform->chrome_page_grow_w < 0 )
            platform->chrome_page_grow_w = 0;
        platform->chrome_open = true;
        platform->chrome_rail_visible = !platform->chrome_rail_hidden;
        platform->chrome_focused = false;
        platform->chrome_pointer_down = false;
        platform->chrome_rail_focused = false;
        platform->chrome_rail_pointer_down = false;
        platform->chrome_rail_hovered = false;
        memset(&platform->chrome_input, 0, sizeof(platform->chrome_input));
        platform->chrome_have_input = false;
        memset(&platform->chrome_rail_input, 0, sizeof(platform->chrome_rail_input));
        platform->chrome_rail_input.mouse_x = -1;
        platform->chrome_rail_input.mouse_y = -1;
        platform->chrome_rail_have_input = false;

        if( grow_w > 0 || grow_h > 0 )
            sdl_window_grow(platform, grow_w, grow_h, shift_x);
    }
    chrome_drawable_size(platform, &pixel_w, &pixel_h);
    if( !chrome_make_surface(platform, pixel_w, pixel_h) )
    {
        platform->chrome_open = false;
        platform->chrome_page_grow_w = 0;
        platform->chrome_point_w = old_chrome_w;
        platform->chrome_rail_visible = had_rail != 0;
        SDL_SetWindowSize(platform->window, point_w, point_h);
        return false;
    }
    platform->chrome_relayout_pending = true;
    sdl_chrome_report(platform, "page open", width, platform->chrome_page_grow_w, shift_x);
    return true;
}

bool
PlatformWindow_ChromeSetPageWidth(
    struct PlatformWindow* platform, int page_width)
{
    int point_w = 0;
    int point_h = 0;
    int pixel_w = 0;
    int pixel_h = 0;
    int const old_chrome_w = platform ? platform->chrome_point_w : 0;
    int const old_grow_w = platform ? platform->chrome_page_grow_w : 0;
    int next_chrome_w;
    int next_grow_w;
    int window_delta;
    int shift_x = 0;

    assert(platform);
    if( page_width <= 0 || page_width > 4096 )
        return false;
    next_chrome_w = page_width + sdl_chrome_rail_points(platform);
    if( !platform->chrome_open || !platform->window || next_chrome_w == old_chrome_w )
        return next_chrome_w == old_chrome_w && platform->chrome_open;
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    if( point_w <= 0 || point_h <= 0 )
        return false;

    /* Keep the game area where it is: the window follows the page width by
     * the same amount it followed it before, never widened past the page
     * itself and never widened where Open would not have been. A page that
     * was carved out of the game area stays carved out until it shrinks
     * below what was grown, which is the moment there is something to give
     * back. A frame the window manager took over meanwhile is left alone and
     * its growth forgotten -- Close will have nothing to give back either. */
    if( sdl_window_frame_locked(platform) )
        next_grow_w = 0;
    else
    {
        next_grow_w = old_grow_w + next_chrome_w - old_chrome_w;
        if( next_grow_w < 0 )
            next_grow_w = 0;
        if( next_grow_w > page_width )
            next_grow_w = page_width;
        if( next_grow_w > old_grow_w )
        {
            int more_w = next_grow_w - old_grow_w;
            int more_h = 0;

            sdl_chrome_growth_decide(platform, &more_w, &more_h, point_w - next_chrome_w, &shift_x);
            next_grow_w = old_grow_w + more_w;
        }
    }
    window_delta = sdl_window_frame_locked(platform) ? 0 : next_grow_w - old_grow_w;

    platform->chrome_point_w = next_chrome_w;
    platform->chrome_page_grow_w = next_grow_w;
    if( window_delta > 0 )
        sdl_window_grow(platform, window_delta, 0, shift_x);
    else if( window_delta < 0 )
        SDL_SetWindowSize(platform->window, point_w + window_delta, point_h);
    chrome_drawable_size(platform, &pixel_w, &pixel_h);
    if( !chrome_make_surface(platform, pixel_w, pixel_h) )
    {
        platform->chrome_point_w = old_chrome_w;
        platform->chrome_page_grow_w = old_grow_w;
        if( window_delta != 0 )
            SDL_SetWindowSize(platform->window, point_w, point_h);
        return false;
    }
    platform->chrome_relayout_pending = true;
    sdl_chrome_report(platform, "page width", page_width, window_delta, shift_x);
    platform->chrome_input.resized = 1;
    platform->chrome_input.width = PlatformWindow_ChromePageWidth(platform);
    platform->chrome_input.height = pixel_h;
    platform->chrome_have_input = true;
    platform->chrome_rail_input.resized = 1;
    platform->chrome_rail_input.width = PlatformWindow_ChromeRailWidth(platform);
    platform->chrome_rail_input.height = pixel_h;
    platform->chrome_rail_have_input = true;
    return true;
}

void
PlatformWindow_ChromeClose(struct PlatformWindow* platform)
{
    int point_w = 0;
    int point_h = 0;
    int min_w = 0;
    int min_h = 0;
    int give_back_w;
    int restore_w;

    assert(platform);
    if( !platform->chrome_open )
        return;
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    /* Give back exactly what Open/SetPageWidth grew, and nothing while the
     * window manager owns the frame (shrinking a maximised window un-maximises
     * it). The user may have narrowed the window meanwhile: never shrink it
     * below the canvas floor plus the rail that stays. */
    give_back_w = sdl_window_frame_locked(platform) ? 0 : platform->chrome_page_grow_w;
    restore_w = point_w - give_back_w;
    SDL_GetWindowMinimumSize(platform->window, &min_w, &min_h);
    if( min_w > 0 && restore_w < min_w + sdl_chrome_rail_points(platform) )
        restore_w = min_w + sdl_chrome_rail_points(platform);
    if( restore_w > point_w )
        restore_w = point_w;

    platform->chrome_open = false;
    platform->chrome_focused = false;
    platform->chrome_pointer_down = false;
    platform->chrome_rail_focused = false;
    platform->chrome_rail_pointer_down = false;
    platform->chrome_rail_hovered = false;
    platform->chrome_have_input = false;
    platform->chrome_rail_have_input = false;
    platform->chrome_dirty = false;
    platform->chrome_rail_visible = !platform->chrome_rail_hidden;
    platform->chrome_point_w = sdl_chrome_rail_points(platform);
    platform->chrome_page_grow_w = 0;
    sdl_chrome_report(platform, "page close, giving back", give_back_w, restore_w - point_w, 0);
    if( restore_w != point_w && platform->window )
        SDL_SetWindowSize(platform->window, restore_w, point_h);
    if( platform->chrome_rail_hidden )
        chrome_release_surface(platform);
    else
    {
        int rail_w = 0;
        int rail_h = 0;
        chrome_drawable_size(platform, &rail_w, &rail_h);
        (void)chrome_make_surface(platform, rail_w, rail_h);
    }
    platform->chrome_relayout_pending = true;
}

bool
PlatformWindow_ChromeRailHidden(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->chrome_rail_hidden;
}

void
PlatformWindow_ChromeSetRailHidden(struct PlatformWindow* platform, bool hidden)
{
    int point_w = 0;
    int point_h = 0;
    int pixel_w = 0;
    int pixel_h = 0;
    int rail_w;

    assert(platform);
    if( platform->chrome_rail_hidden == hidden )
        return;
    rail_w = platform->chrome_rail_point_w > 0 ? platform->chrome_rail_point_w
                                               : SDL_CHROME_RAIL_POINTS;
    platform->chrome_rail_hidden = hidden;
    if( !platform->window )
        return;
    platform->chrome_rail_focused = false;
    platform->chrome_rail_pointer_down = false;
    platform->chrome_rail_hovered = false;
    memset(&platform->chrome_rail_input, 0, sizeof(platform->chrome_rail_input));
    platform->chrome_rail_input.mouse_x = -1;
    platform->chrome_rail_input.mouse_y = -1;
    platform->chrome_rail_have_input = false;

    if( platform->chrome_open )
    {
        /* A page is up: the window keeps its size and the game area takes the
         * rail's points (or gives them back). Moving the navigation into the
         * game is no reason to move the window. */
        platform->chrome_point_w += hidden ? -rail_w : rail_w;
        platform->chrome_rail_visible = !hidden;
        chrome_drawable_size(platform, &pixel_w, &pixel_h);
        (void)chrome_make_surface(platform, pixel_w, pixel_h);
        platform->chrome_input.resized = 1;
        platform->chrome_input.width = PlatformWindow_ChromePageWidth(platform);
        platform->chrome_input.height = pixel_h;
        platform->chrome_have_input = true;
        platform->chrome_relayout_pending = true;
        sdl_chrome_report(platform, hidden ? "rail hidden beside page" : "rail shown beside page",
            rail_w, 0, 0);
        return;
    }

    if( hidden )
    {
        if( !platform->chrome_rail_visible )
            return;
        /* Give back exactly what the rail grew, never while the window manager
         * owns the frame; a carved rail simply returns its points to the game. */
        SDL_GetWindowSize(platform->window, &point_w, &point_h);
        if( platform->chrome_rail_grow_w > 0 && !sdl_window_frame_locked(platform) &&
            point_w - platform->chrome_rail_grow_w > 0 )
            SDL_SetWindowSize(platform->window, point_w - platform->chrome_rail_grow_w, point_h);
        sdl_chrome_report(platform, "rail hidden, giving back", platform->chrome_rail_grow_w, 0, 0);
        platform->chrome_rail_visible = false;
        platform->chrome_point_w = 0;
        platform->chrome_rail_grow_w = 0;
        chrome_release_surface(platform);
        platform->chrome_relayout_pending = true;
        return;
    }

    /* Shown again with no page. Only a rail some presenter asked for comes
     * back: one that was never opened stays for its presenter to open. */
    if( platform->chrome_rail_point_w > 0 )
        (void)PlatformWindow_ChromeRailOpen(platform, platform->chrome_rail_point_w, "Plugins");
}

bool
PlatformWindow_ChromeIsOpen(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->chrome_open;
}

int*
PlatformWindow_ChromePixels(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->chrome_pixels;
}

int
PlatformWindow_ChromeWidth(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->chrome_width;
}

int
PlatformWindow_ChromeHeight(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->chrome_height;
}

int
PlatformWindow_ChromeRailWidth(struct PlatformWindow const* platform)
{
    return chrome_rail_pixel_width(platform);
}

int
PlatformWindow_ChromePageWidth(struct PlatformWindow const* platform)
{
    int width;

    assert(platform);
    width = platform->chrome_width - chrome_rail_pixel_width(platform);
    return width > 0 ? width : 0;
}

bool
PlatformWindow_ChromeResize(struct PlatformWindow* platform, int width, int height)
{
    assert(platform);
    return platform->chrome_open && chrome_make_surface(platform, width, height);
}

void
PlatformWindow_ChromePresent(struct PlatformWindow* platform)
{
    int* write = NULL;
    int pitch = 0;

    assert(platform);
    if( (!platform->chrome_open && !platform->chrome_rail_visible) ||
        !platform->chrome_pixels )
        return;
    if( platform->use_opengl )
    {
        platform->chrome_dirty = true;
        return;
    }
    if( !platform->chrome_texture )
        return;
    if( SDL_LockTexture(platform->chrome_texture, NULL, (void**)&write, &pitch) < 0 )
    {
        fprintf(stderr, "attached chrome lock: %s\n", SDL_GetError());
        return;
    }
    for( int y = 0; y < platform->chrome_height; y++ )
        memcpy(
            (unsigned char*)write + (size_t)y * (size_t)pitch,
            &platform->chrome_pixels[y * platform->chrome_width],
            (size_t)platform->chrome_width * sizeof(*platform->chrome_pixels));
    SDL_UnlockTexture(platform->chrome_texture);
    platform->chrome_dirty = true;
}

bool
PlatformWindow_ChromeTakeDirty(struct PlatformWindow* platform)
{
    bool dirty;

    assert(platform);
    dirty = platform->chrome_dirty;
    platform->chrome_dirty = false;
    return dirty;
}

bool
PlatformWindow_ChromeIsDirty(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->chrome_dirty;
}

bool
PlatformWindow_ChromeTakeInput(
    struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out)
{
    assert(platform);
    assert(out);
    if( !platform->chrome_open || !platform->chrome_have_input )
        return false;
    *out = platform->chrome_input;
    platform->chrome_input.mouse_down = 0;
    platform->chrome_input.mouse_up = 0;
    platform->chrome_input.wheel = 0;
    platform->chrome_input.text[0] = '\0';
    platform->chrome_input.edit_key = PLATFORM_AUX_KEY_NONE;
    platform->chrome_input.resized = 0;
    platform->chrome_have_input = false;
    return true;
}

bool
PlatformWindow_ChromeTakeRailInput(
    struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out)
{
    assert(platform);
    assert(out);
    if( !platform->chrome_rail_visible || !platform->chrome_rail_have_input )
        return false;
    *out = platform->chrome_rail_input;
    platform->chrome_rail_input.mouse_down = 0;
    platform->chrome_rail_input.mouse_up = 0;
    platform->chrome_rail_input.wheel = 0;
    platform->chrome_rail_input.text[0] = '\0';
    platform->chrome_rail_input.edit_key = PLATFORM_AUX_KEY_NONE;
    platform->chrome_rail_input.resized = 0;
    platform->chrome_rail_have_input = false;
    return true;
}

/* ---- borderless windows -------------------------------------------------- */

/*
 * What one point of a frameless window is, to the window manager.
 *
 * Called from inside SDL's event pump while it decides what a press is, so
 * everything here is a handful of comparisons and one call into a point test
 * over published rectangles. Nothing in this path may take a lock, allocate, or
 * read anything the frame thread writes.
 */
static SDL_HitTestResult SDLCALL
sdl_hit_test(SDL_Window* window, SDL_Point const* area, void* data)
{
    struct SdlHitState* st = data;
    int win_w = 0;
    int win_h = 0;
    int cx = 0;
    int cy = 0;

    /* Not asserts: SDL owns this call. A hit test still installed on a window
     * being torn down is SDL's business, and aborting inside the WM's own
     * press handling would be a crash with no frame of ours on the stack. */
    if( !st || !st->borderless )
        return SDL_HITTEST_NORMAL;
    assert(area);

    SDL_GetWindowSize(window, &win_w, &win_h);
    if( !st->is_aux )
        st->platform->title_press_taken = false;

    /*
     * The resize bands FIRST, and it has to be first.
     *
     * A frameless window has no border of its own to pull, and the chrome that
     * provides the drag handle runs right up to the top edge -- a tab strip
     * pinned under the title bar, in the case this was built for. Testing the
     * handle first takes that edge, and a window whose top edge drags instead
     * of resizing can never be made shorter from the top again.
     */
    if( win_w > 0 && win_h > 0 &&
        (SDL_GetWindowFlags(window) & (SDL_WINDOW_RESIZABLE | SDL_WINDOW_MAXIMIZED |
                                       SDL_WINDOW_FULLSCREEN)) == SDL_WINDOW_RESIZABLE )
    {
        int const left = area->x < SDL_BORDERLESS_RESIZE;
        int const right = area->x >= win_w - SDL_BORDERLESS_RESIZE;
        int const top = area->y < SDL_BORDERLESS_RESIZE;
        int const bottom = area->y >= win_h - SDL_BORDERLESS_RESIZE;

        /* Corners before edges: a corner point is in two bands at once, and
         * the diagonal is the one the user aimed at. */
        if( top && left )
            return SDL_HITTEST_RESIZE_TOPLEFT;
        if( top && right )
            return SDL_HITTEST_RESIZE_TOPRIGHT;
        if( bottom && left )
            return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        if( bottom && right )
            return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        if( top )
            return SDL_HITTEST_RESIZE_TOP;
        if( bottom )
            return SDL_HITTEST_RESIZE_BOTTOM;
        if( left )
            return SDL_HITTEST_RESIZE_LEFT;
        if( right )
            return SDL_HITTEST_RESIZE_RIGHT;
    }

    if( !st->is_aux && area->y < sdl_title_points(st->platform) )
    {
        if( sdl_title_part_at(st->platform, area->x, area->y) != PLATFORM_TITLE_NONE )
            return SDL_HITTEST_NORMAL;
        st->platform->title_press_taken = true;
        return SDL_HITTEST_DRAGGABLE;
    }

    if( !st->fn )
        return SDL_HITTEST_NORMAL;

    /*
     * Into the coordinates whatever drew the handle laid them out in.
     *
     * SDL reports the point in window POINTS. The aux window's surface is the
     * window, so its chrome is already in that space; the game window
     * letterboxes a fixed canvas into whatever the user dragged the frame to,
     * and a handle compared against raw window points there is out by the bars
     * and by the HighDPI factor at once.
     */
    if( st->is_aux )
    {
        /* Points into the surface's pixels: the handles were published by a
         * chrome that laid them out there, so a raw point compares a 2x
         * window's title bar against half of one.
         *
         * The null test is not an assert, for this path's own reason: SDL owns
         * the call, and a hit test still installed on a window being torn down
         * must answer rather than abort inside the WM's press handling. */
        cx = area->x;
        cy = area->y;
        if( st->platform )
            aux_point_to_pixel(st->platform, area->x, area->y, &cx, &cy);
    }
    else
    {
        /* MapMouse clamps into the canvas, so a point in a letterbox bar
         * arrives as the edge pixel beside it. Deliberately left that way: on
         * a frameless window the bars are bare background with nothing else to
         * do, and dragging one is the behaviour a user expects of them. */
        PlatformWindow_MapMouse(st->platform, area->x, area->y, &cx, &cy);
    }
    return st->fn(st->user, cx, cy) ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

/** Put one window into (or out of) the frameless state. @return true on the
 *  state asked for. */
static bool
sdl_set_borderless(
    struct PlatformWindow* platform,
    struct SdlHitState* st,
    SDL_Window* window,
    int is_aux,
    bool borderless)
{
    assert(platform);
    assert(st);

    assert(window);

    st->platform = platform;
    st->is_aux = is_aux;

    if( !borderless )
    {
        SDL_SetWindowHitTest(window, NULL, NULL);
        st->borderless = 0;
        SDL_SetWindowBordered(window, SDL_TRUE);
        return true;
    }

    if( st->borderless )
        return true;

    /*
     * The hit test goes on BEFORE the frame comes off, and a driver that has
     * no hit test keeps its frame.
     *
     * Every way a user has of moving or resizing a window runs through one of
     * the two. Taking the frame off a window the WM will not ask us about
     * leaves it pinned where it opened, at the size it opened, with no drawn
     * affordance able to help -- for the rest of the session. Refusing is the
     * better failure, and saying so is what stops it reading as a chrome bug.
     */
    if( SDL_SetWindowHitTest(window, sdl_hit_test, st) != 0 )
    {
        fprintf(
            stderr,
            "borderless: this video driver has no window hit test (%s); keeping the frame\n",
            SDL_GetError());
        return false;
    }
    st->borderless = 1;
    SDL_SetWindowBordered(window, SDL_FALSE);
    return true;
}

void
PlatformWindow_SetDragHandleProvider(
    struct PlatformWindow* platform, PlatformWindow_DragHandleFn fn, void* user)
{
    assert(platform);
    platform->hit_main.platform = platform;
    platform->hit_main.is_aux = 0;
    platform->hit_main.fn = fn;
    platform->hit_main.user = user;
}

void
PlatformWindow_AuxSetDragHandleProvider(
    struct PlatformWindow* platform, PlatformWindow_DragHandleFn fn, void* user)
{
    assert(platform);
    platform->hit_aux.platform = platform;
    platform->hit_aux.is_aux = 1;
    platform->hit_aux.fn = fn;
    platform->hit_aux.user = user;
}

bool
PlatformWindow_SetBorderless(struct PlatformWindow* platform, bool borderless)
{
    assert(platform);
    return sdl_set_borderless(platform, &platform->hit_main, platform->window, 0, borderless);
}

bool
PlatformWindow_AuxSetBorderless(struct PlatformWindow* platform, bool borderless)
{
    assert(platform);
    return sdl_set_borderless(platform, &platform->hit_aux, platform->aux_window, 1, borderless);
}

bool
PlatformWindow_IsBorderless(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->hit_main.borderless != 0;
}

bool
PlatformWindow_AuxIsBorderless(struct PlatformWindow const* platform)
{
    assert(platform);
    return platform->hit_aux.borderless != 0;
}

int
PlatformWindow_Width(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->width;
}

int
PlatformWindow_Height(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->height;
}

int
PlatformWindow_PixelDensity(struct PlatformWindow* platform)
{
    assert(platform);
    /* Re-read rather than answer from the cache. The value taken at window
     * creation is stale on macOS -- the drawable is not backed at its device
     * size until the window is shown, so a HighDPI boot read 1 there and the
     * chrome picked its 1x face for a 2x framebuffer. Two SDL getters, on a
     * path that runs once a frame at most. */
    if( platform->window )
        sdl_refresh_pixel_density(platform);
    return platform->pixel_density > 0 ? platform->pixel_density : 1;
}

int
PlatformWindow_DisplayDensityPercent(struct PlatformWindow* platform)
{
    int window_w = 0;
    int window_h = 0;
    int drawable_w = 0;

    assert(platform);
    if( !platform->window )
        return 100;
    SDL_GetWindowSize(platform->window, &window_w, &window_h);
    sdl_drawable_size(platform, &drawable_w, NULL);
    /* A minimised window reports no size; it is still on the display it was. */
    if( window_w <= 0 || drawable_w <= 0 )
        return platform->pixel_density > 0 ? platform->pixel_density * 100 : 100;
    return (drawable_w * 100 + window_w / 2) / window_w;
}

/*
 * The display's own scale where the drawable says nothing: Windows.
 *
 * Everywhere SDL backs a HighDPI window with a larger drawable (macOS, Wayland,
 * the web with hidpi on) the drawable-to-window ratio IS the display's device
 * pixel ratio, 1.5 included. A Windows process gets no such drawable: its
 * window is in pixels already, and the desktop's 125 % / 150 % lives only in
 * the monitor's DPI. SDL_GetDisplayDPI answers it there (GetDpiForMonitor, 96
 * per 100 %). Not on X11, where SDL derives the DPI from the monitor's
 * reported millimetres and a plain 24-inch panel comes back as 93 or 108 --
 * a chrome scale picked off that would be a guess.
 *
 * Percent, 100 when there is no answer.
 */
static int
sdl_display_dpi_percent(struct PlatformWindow* platform)
{
    char const* driver = SDL_GetCurrentVideoDriver();
    float hdpi = 0.0f;
    int display;

    if( !driver || strcmp(driver, "windows") != 0 )
        return 100;
    display = SDL_GetWindowDisplayIndex(platform->window);
    if( display < 0 || SDL_GetDisplayDPI(display, NULL, &hdpi, NULL) != 0 || hdpi <= 0.0f )
        return 100;
    return (int)(hdpi * 100.0f / 96.0f + 0.5f);
}

int
PlatformWindow_ChromeDensityPercent(struct PlatformWindow* platform)
{
    int ratio;

    assert(platform);
    ratio = PlatformWindow_DisplayDensityPercent(platform);
    /* No HighDPI drawable: the display's DPI, where the platform states one
     * worth trusting. Only the chrome reads it -- the game's own scaling keeps
     * DisplayDensityPercent's one coordinate space. */
    if( ratio == 100 && platform->window )
        ratio = sdl_display_dpi_percent(platform);
    return ratio;
}

bool
PlatformWindow_QuitRequested(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->quit;
}

/*
 * The window title, set only when it actually changed.
 *
 * The caller is a per-frame debug readout (main.c's update_window_title), so
 * this runs 120 times a second with the same string in it. On a desktop that
 * is a cheap strdup inside SDL; in the browser SDL_SetWindowTitle is
 * `document.title = ...`, which notifies the browser process every time and
 * measured 449.8 ms of main-thread time across a 23.5 s trace -- 4.8% of all
 * non-idle time, spent telling the page something it already said. Comparing
 * first costs a strcmp of a string that is already in cache.
 */
void
PlatformWindow_SetTitle(
    struct PlatformWindow* platform,
    char const* title)
{
    assert(platform);
    assert(platform->window);
    assert(title);
    if( strncmp(platform->title, title, sizeof(platform->title) - 1) == 0 )
        return;
    snprintf(platform->title, sizeof(platform->title), "%s", title);
    SDL_SetWindowTitle(platform->window, title);
}

static void
sdl_layout_size(struct PlatformWindow const* platform, int* out_w, int* out_h)
{
    assert(platform);
    assert(out_w);
    assert(out_h);
    *out_w = platform->layout_w > 0 ? platform->layout_w : platform->width;
    *out_h = platform->layout_h > 0 ? platform->layout_h : platform->height;
}

void
PlatformWindow_SetLayoutSize(
    struct PlatformWindow* platform,
    int width,
    int height)
{
    assert(platform);
    assert(width > 0);
    assert(height > 0);
    platform->layout_w = width;
    platform->layout_h = height;
}

bool
PlatformWindow_Resize(
    struct PlatformWindow* platform,
    int width,
    int height)
{
    SDL_Texture* texture;
    int* pixels;
    size_t pixel_count;

    assert(platform);
    if( width <= 0 || height <= 0 )
        return false;
    if( width == platform->width && height == platform->height )
        return false;
    /* GL mode has no CPU backbuffer to resize — the caller still updates the
     * renderer's viewport, which is the whole of a GL resize. */
    if( platform->use_opengl )
    {
        platform->width = width;
        platform->height = height;
        return true;
    }

    assert(platform->renderer);
    texture = SDL_CreateTexture(
        platform->renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        width,
        height);
    if( !texture )
    {
        fprintf(stderr, "SDL_CreateTexture (resize) failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_SetTextureScaleMode(
        texture, sdl_output_filter(platform->client_scale.output_filter));

    pixel_count = (size_t)width * (size_t)height;
    pixels = ToriMem_Calloc(ToriMem_Process(), pixel_count, sizeof(int));

    /* Swap only after both allocations succeeded: a failed resize must leave a
     * drawable window behind, not a NULL backbuffer. */
    if( platform->texture )
        SDL_DestroyTexture(platform->texture);
    ToriMem_Free(ToriMem_Process(), platform->pixels);
    platform->texture = texture;
    platform->pixels = pixels;
    platform->width = width;
    platform->height = height;
    return true;
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The page is told the frame filter, so the browser's own scaling of the
 * element (a canvas without HighDPI is magnified by devicePixelRatio) smooths
 * or keeps pixels the way the present does. Placement is not the page's: the
 * canvas is the whole stage in its scaled views, and the present fits the
 * frame into it by the stretch mode. EM_JS rather than EM_ASM: the latter is
 * rejected in -std=c* modes.
 */
EM_JS(void, web_client_scaling_changed, (int fit, int filter), {
    if (globalThis.torirsClientScaling)
        globalThis.torirsClientScaling(fit, filter);
});
#endif

void
PlatformWindow_SetClientScaling(
    struct PlatformWindow* platform,
    struct ClientScaleSettings const* settings)
{
    assert(platform);
    assert(settings);
    enum ClientScaleFilter const previous_filter = platform->client_scale.output_filter;
#if defined(TORIRS_PLATFORM_WEB)
    if( previous_filter != settings->output_filter || platform->client_scale.fit != settings->fit ||
        !platform->web_client_scaling_told )
    {
        web_client_scaling_changed((int)settings->fit, (int)settings->output_filter);
        platform->web_client_scaling_told = true;
    }
#endif
    platform->client_scale = *settings;
    if( platform->texture && previous_filter != settings->output_filter )
        SDL_SetTextureScaleMode(platform->texture, sdl_output_filter(settings->output_filter));
}

/*
 * The window's pointer geometry, read once: window points, drawable pixels,
 * the pane's points and the layout. The present's game area and MapMouse
 * both come from it, through platform_pointer_map.h, so the two cannot
 * disagree about where the frame is.
 */
static void
sdl_pointer_geometry(
    struct PlatformWindow* platform,
    struct PlatformPointerGeometry* out)
{
    assert(platform);
    assert(out);
    assert(platform->window);
    SDL_GetWindowSize(platform->window, &out->point_w, &out->point_h);
    sdl_drawable_size(platform, &out->drawable_w, &out->drawable_h);
    out->pane_point_w = sdl_chrome_pane_points(platform);
    out->top_point_h = sdl_title_points(platform);
    sdl_layout_size(platform, &out->layout_w, &out->layout_h);
}

/*
 * The game area in drawable pixels -- the drawable less the plugin pane --
 * and where the frame lands in it.
 *
 * Present and MapMouse both come through here, in the same unit. They used to
 * build their letterbox in different ones (pixels for the present, points for
 * the mouse, with the pane subtracted in each), so a rounding in one was a
 * click a pixel away from what was drawn.
 */
static void
sdl_game_area(
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h,
    int* out_pane_w)
{
    int area_w = 0;
    int area_h = 0;
    int pane_w = 0;

    struct PlatformPointerGeometry geometry;

    assert(platform);
    assert(out_w);
    assert(out_h);
    sdl_pointer_geometry(platform, &geometry);
    PlatformPointer_GameArea(&geometry, &area_w, &area_h);
    pane_w = PlatformPointer_PanePixels(&geometry);
    *out_w = area_w;
    *out_h = area_h;
    if( out_pane_w )
        *out_pane_w = pane_w;
}

/* The bar's height in drawable pixels. */
static int
sdl_title_pixels(struct PlatformWindow* platform)
{
    struct PlatformPointerGeometry geometry;

    sdl_pointer_geometry(platform, &geometry);
    return PlatformPointer_TopPixels(&geometry);
}

int
PlatformWindow_TitleBarHeight(struct PlatformWindow* platform)
{
    assert(platform);
    return platform->window ? sdl_title_pixels(platform) : 0;
}

/* The bar as it is to be now. */
static struct PlatformTitleBarState
sdl_title_state(struct PlatformWindow* platform)
{
    Uint32 const flags = SDL_GetWindowFlags(platform->window);
    struct PlatformPointerGeometry geometry;
    struct PlatformTitleBarState state;

    memset(&state, 0, sizeof(state)); /* it is compared as bytes */
    sdl_pointer_geometry(platform, &geometry);
    state.width = geometry.drawable_w;
    state.height = PlatformPointer_TopPixels(&geometry);
    state.dp_milli = geometry.point_w > 0
                         ? (int)(1000LL * geometry.drawable_w / geometry.point_w)
                         : 1000;
    state.maximised = (flags & SDL_WINDOW_MAXIMIZED) != 0;
    state.focused = (flags & SDL_WINDOW_INPUT_FOCUS) != 0;
    state.hovered = platform->title_hovered;
    state.pressed = platform->title_pressed;
    return state;
}

/* What a window point of the bar is. */
static int
sdl_title_part_at(struct PlatformWindow* platform, int point_x, int point_y)
{
    struct PlatformTitleBarState const state = sdl_title_state(platform);

    return platform->title_bar.part_at(
        &state, point_x * state.dp_milli / 1000, point_y * state.dp_milli / 1000);
}

uint32_t const*
PlatformWindow_TitleBarPixels(
    struct PlatformWindow* platform, int* out_w, int* out_h, unsigned* out_serial)
{
    struct PlatformTitleBarState state;

    assert(platform);
    assert(out_w);
    assert(out_h);
    assert(out_serial);
    *out_w = 0;
    *out_h = 0;
    *out_serial = platform->title_serial;
    if( sdl_title_points(platform) <= 0 )
        return NULL;
    state = sdl_title_state(platform);
    if( state.width <= 0 || state.height <= 0 )
        return NULL;
    if( memcmp(&state, &platform->title_state, sizeof(state)) != 0 )
    {
        if( state.width != platform->title_state.width ||
            state.height != platform->title_state.height )
        {
            ToriMem_Free(ToriMem_Process(), platform->title_pixels);
            platform->title_pixels = ToriMem_Calloc(
                ToriMem_Process(),
                (size_t)state.width * (size_t)state.height,
                sizeof(*platform->title_pixels));
        }
        platform->title_bar.paint(&state, platform->title_pixels);
        platform->title_state = state;
        platform->title_serial++;
    }
    *out_w = state.width;
    *out_h = state.height;
    *out_serial = platform->title_serial;
    return platform->title_pixels;
}

static void
sdl_title_toggle_maximised(struct PlatformWindow* platform)
{
    if( (SDL_GetWindowFlags(platform->window) & SDL_WINDOW_MAXIMIZED) != 0 )
        SDL_RestoreWindow(platform->window);
    else
        SDL_MaximizeWindow(platform->window);
}

static void
sdl_title_press(struct PlatformWindow* platform, int part)
{
    switch( part )
    {
    case PLATFORM_TITLE_MINIMISE:
        SDL_MinimizeWindow(platform->window);
        return;
    case PLATFORM_TITLE_MAXIMISE:
        sdl_title_toggle_maximised(platform);
        return;
    case PLATFORM_TITLE_CLOSE:
        platform->quit = true;
        return;
    default:
        return;
    }
}

/* True: the event was the bar's, and the game does not hear of it. A press that
 * began in the game stays the game's wherever the pointer goes. */
static bool
sdl_title_event(struct PlatformWindow* platform, SDL_Event const* event)
{
    int const title_h = sdl_title_points(platform);

    if( title_h <= 0 )
        return false;
    switch( event->type )
    {
    case SDL_MOUSEMOTION:
        platform->title_hovered = PLATFORM_TITLE_NONE;
        if( event->motion.state != 0 && !platform->title_pressed )
            return false;
        if( event->motion.y < title_h )
            platform->title_hovered =
                sdl_title_part_at(platform, event->motion.x, event->motion.y);
        return event->motion.y < title_h || platform->title_pressed;
    case SDL_MOUSEBUTTONDOWN:
        if( event->button.y >= title_h )
            return false;
        if( event->button.button == SDL_BUTTON_LEFT )
            platform->title_pressed =
                sdl_title_part_at(platform, event->button.x, event->button.y);
        return true;
    case SDL_MOUSEBUTTONUP:
    {
        int const pressed = platform->title_pressed;

        if( !pressed || event->button.button != SDL_BUTTON_LEFT )
            return false;
        platform->title_pressed = PLATFORM_TITLE_NONE;
        if( sdl_title_part_at(platform, event->button.x, event->button.y) == pressed )
        {
            /* Lit again by the next move: the window may go from under the
             * pointer. */
            platform->title_hovered = PLATFORM_TITLE_NONE;
            sdl_title_press(platform, pressed);
        }
        return true;
    }
    case SDL_WINDOWEVENT:
        if( event->window.event == SDL_WINDOWEVENT_LEAVE )
            platform->title_hovered = PLATFORM_TITLE_NONE;
        /* The window manager took a press, to move the window or to size it.
         * It tells nobody of a second one on a bar that is not its own. */
        else if( event->window.event == SDL_WINDOWEVENT_HIT_TEST && platform->title_press_taken )
        {
            Uint32 const now = SDL_GetTicks();

            platform->title_press_taken = false;
            if( platform->title_press_ms != 0 &&
                now - platform->title_press_ms < SDL_TITLE_DOUBLE_CLICK_MS )
            {
                platform->title_press_ms = 0;
                sdl_title_toggle_maximised(platform);
            }
            else
                platform->title_press_ms = now;
        }
        return false;
    default:
        return false;
    }
}

/* The wanted bar onto the window there is: after it is made, and after SDL has
 * put another NSWindow in its place. */
static void
sdl_title_apply(struct PlatformWindow* platform)
{
    int width = 0;
    int height = 0;

    assert(platform);
    assert(platform->window);
    if( !platform->title_wanted )
        return;
    if( platform->title_bar.style_native )
    {
        void* const native = PlatformWindow_NativeWindowHandle(platform);

        if( native )
            platform->title_bar.style_native(native, platform->title_bar.argb);
        return;
    }
    if( platform->title_drawn || !PlatformWindow_SetBorderless(platform, true) )
        return;
    platform->title_drawn = true;
    /* The size asked for was the game's. */
    SDL_GetWindowSize(platform->window, &width, &height);
    SDL_SetWindowSize(platform->window, width, height + sdl_title_points(platform));
}

void
PlatformWindow_SetTitleBar(struct PlatformWindow* platform, struct PlatformTitleBar const* bar)
{
    assert(platform);
    assert(bar);
    assert(bar->height_dp > 0);
    assert(bar->part_at);
    assert(bar->paint);
    assert(!platform->window);
#if !defined(TORIRS_PLATFORM_WEB)
    platform->title_bar = *bar;
    platform->title_wanted = true;
    /* Linux's bar on a Mac, to look at and to test. */
    if( getenv("TORIRS_TITLE_BAR_DRAWN") )
        platform->title_bar.style_native = NULL;
#endif
}

void
PlatformWindow_GameAreaPixels(
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h)
{
    assert(platform);
    assert(platform->window);
    sdl_game_area(platform, out_w, out_h, NULL);
}

void
PlatformWindow_OpenUrl(struct PlatformWindow* platform, char const* url)
{
    assert(platform);
    assert(url);
    (void)platform;
    if( SDL_OpenURL(url) != 0 )
        fprintf(stderr, "unable to open url %s: %s\n", url, SDL_GetError());
}

#if defined(TORIRS_PLATFORM_WEB)
/* The page's plugin chrome (web/torirs_chrome.js): the docked rail on a desk,
 * the corner tab on a phone. */
EM_JS(int, web_plugin_chrome_show, (int style), {
    if (typeof globalThis.torirsPluginChromeShow !== 'function')
        return 0;
    return globalThis.torirsPluginChromeShow(style) ? 1 : 0;
});
#endif

void
PlatformWindow_PluginChromeShow(struct PlatformWindow* platform, int style)
{
    assert(platform);
#if defined(TORIRS_PLATFORM_WEB)
    (void)platform;
    if( !web_plugin_chrome_show(style) )
        fprintf(stderr, "plugin chrome: the page has no torirsPluginChromeShow\n");
#elif defined(TORIRS_CHROME_EXEC_BROWSER_AVAILABLE)
    /* The WKWebView child beside the window is the sidebar on every style. */
    (void)style;
    if( !PlatformWindow_PluginBrowserEnsure(platform) )
        fprintf(stderr, "plugin chrome: the embedded browser did not start\n");
#else
    /* No browser: the strip at the window's trailing edge carries the rail,
     * drawn by the surface presenter (ui/torirs_chrome_surface_sdl.c) from
     * the client's rail snapshot. A desk on every style -- an SDL desktop has
     * the width for it. */
    (void)style;
    if( !PlatformWindow_ChromeRailOpen(platform, TORIRS_CHROME_M_RAIL_W, "Plugins") )
        fprintf(stderr, "plugin chrome: the rail strip could not open\n");
#endif
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The phone's swipe up from the bottom edge (iOS's home indicator, Android's
 * gesture bar) is the system's. A browser still hands the page the start of it
 * -- touchstart, a few moves -- and then a touchcancel, which SDL's emscripten
 * backend reports as an ordinary SDL_FINGERUP. The client saw a press, a drag
 * up the screen and a release: a camera turn, or a tap on whatever was under
 * the release, as the player swiped the app away.
 *
 * The band is the bottom safe-area inset the page measured
 * (env(safe-area-inset-bottom), web_push_safe_area): the mobile toplevel lays
 * its interface out of it (SAFEAREA_GET), so no game control lives there, and
 * it is 0 -- nothing ignored -- unless the canvas is drawn under the
 * indicator. A finger that comes DOWN in it is the system's for its whole
 * life: its moves and its release are dropped too, so the touch policy never
 * sees half a touch. Returns 1 when `f` is such a finger's event.
 */
static int
sdl_web_system_edge_finger(
    struct PlatformWindow* platform,
    SDL_TouchFingerEvent const* f)
{
    int const band = platform->web_safe_area.bottom;
    int const height = platform->web_safe_area.height;
    int i;

    for( i = 0; i < platform->web_edge_finger_count; i++ )
        if( platform->web_edge_fingers[i] == f->fingerId )
            break;
    if( i < platform->web_edge_finger_count )
    {
        if( f->type == SDL_FINGERUP )
            platform->web_edge_fingers[i] =
                platform->web_edge_fingers[--platform->web_edge_finger_count];
        return 1;
    }
    if( f->type != SDL_FINGERDOWN || band <= 0 || height <= 0 )
        return 0;
    if( f->y * (float)height < (float)(height - band) )
        return 0;
    /* Full (eight fingers at the edge at once): the game takes this one
     * whole rather than its release alone. */
    if( platform->web_edge_finger_count ==
        (int)(sizeof(platform->web_edge_fingers) / sizeof(platform->web_edge_fingers[0])) )
        return 0;
    platform->web_edge_fingers[platform->web_edge_finger_count++] = f->fingerId;
    return 1;
}

/*
 * A touch the browser took: touchcancel (an edge back-swipe, the pull that
 * shows the URL bar or leaves fullscreen, a system gesture). SDL's emscripten
 * backend ends it as an ordinary SDL_FINGERUP, which the touch policy took for
 * a lift -- a click on whatever was under it. The page notes each cancelled
 * identifier in the capture phase on the document, which runs before the
 * canvas listener SDL queues the FINGERUP from, so by the time the event is
 * drained here the note is there to read. A touchstart forgets its id, so a
 * reused identifier never inherits an old cancel. SDL's fingerId on the web is
 * the Touch's identifier.
 */
EM_JS(int, web_touch_was_cancelled, (int id), {
    let set = globalThis.torirsTouchCancelled;
    if (!set) {
        set = globalThis.torirsTouchCancelled = new Set();
        const note = (e) => { for (const t of e.changedTouches) set.add(t.identifier); };
        const forget = (e) => { for (const t of e.changedTouches) set.delete(t.identifier); };
        document.addEventListener('touchcancel', note, { capture: true, passive: true });
        document.addEventListener('touchstart', forget, { capture: true, passive: true });
        return 0;
    }
    if (!set.has(id))
        return 0;
    set.delete(id);
    return 1;
});

EM_JS(void, web_plugin_corner_yield, (int yield), {
    if (typeof globalThis.torirsPluginCornerYield === 'function')
        globalThis.torirsPluginCornerYield(yield !== 0);
});
#endif

void
PlatformWindow_PluginCornerYield(struct PlatformWindow* platform, int yield)
{
    assert(platform);
    assert(yield == 0 || yield == 1);
#if defined(TORIRS_PLATFORM_WEB)
    (void)platform;
    web_plugin_corner_yield(yield);
#else
    /* The desktop's rail and browser sidebar sit beside the game, not on it. */
    (void)platform;
#endif
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The soft keyboard of a phone's browser, which SDL's emscripten backend does
 * not have: SDL_StartTextInput there raises nothing. The page owns it
 * (index.html, torirsSoftKeyboard): a hidden text field it focuses, which is
 * what brings a phone's keyboard up, and whose input it puts on the command
 * bus (main.c torirs_web_text_input). The platform request Android answers
 * through JNI (PlatformAndroidJni_SetSoftKeyboard).
 */
EM_JS(int, web_mobile_device, (void), {
    const d = globalThis.torirsMobileDevice;
    if (!d || !d.mobile)
        return 0;
    return d.ios ? 2 : 1;
});

int
PlatformWeb_MobileDevice(void)
{
    return web_mobile_device();
}

/*
 * The phone's safe area, in drawable pixels of the canvas: what the page
 * measured of env(safe-area-inset-*) (index.html, torirsSafeArea, in CSS
 * pixels, and all 0 unless the canvas is drawn edge to edge under them),
 * scaled by the canvas's own drawable-to-CSS ratio. `side` is 0 left, 1 top,
 * 2 right, 3 bottom.
 */
EM_JS(int, web_safe_area_side, (int side), {
    const a = globalThis.torirsSafeArea;
    const c = Module.canvas;
    if (!a || !c)
        return 0;
    const box = c.getBoundingClientRect();
    if (!box.width || !box.height)
        return 0;
    const scale = (side & 1) ? c.height / box.height : c.width / box.width;
    return Math.round((a[side] || 0) * scale);
});

/* Pushed on change, like the keyboard's inset on Android: the notch moves only
 * when the phone turns over. */
static void
web_push_safe_area(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus)
{
    struct ToriRS_CmdSafeArea area;

    assert(platform);
    memset(&area, 0, sizeof(area));
    area.left = web_safe_area_side(0);
    area.top = web_safe_area_side(1);
    area.right = web_safe_area_side(2);
    area.bottom = web_safe_area_side(3);
    sdl_drawable_size(platform, &area.width, &area.height);
    if( memcmp(&area, &platform->web_safe_area, sizeof(area)) == 0 )
        return;
    platform->web_safe_area = area;
    if( bus )
        CmdBus_PushSafeArea(bus, &area);
}

/*
 * The soft keyboard over the page, as Android's IME inset is over the app.
 *
 * A phone's browser does not resize the page for its keyboard (Chrome 108+,
 * iOS): the VISUAL viewport shrinks and the canvas runs on under the keyboard,
 * so the login field, a search box or an amount prompt in the lower half was
 * typed into blind. The visual viewport's bottom, in the canvas's own window
 * points, is mapped through the present like a pointer: the rows below it are
 * the inset, pushed on change as TORIRS_CMD_KEYBOARD_INSET, and the client
 * lifts the field being typed into above it (App_KeyboardPanUpdate). A browser
 * that does resize the page (Chrome before 108) reports nothing here: its
 * canvas already ends at the keyboard.
 */
EM_JS(int, web_visible_bottom_points, (void), {
    const vv = globalThis.visualViewport;
    const c = Module.canvas;
    if (!vv || !c)
        return -1;
    /* Only while something is being typed into: with no keyboard the visual
     * viewport is still shorter than a 100vh canvas whenever the URL bar is
     * showing, and that is the browser's bar, not a keyboard. */
    const a = document.activeElement;
    if (!a || !(a.tagName === 'INPUT' || a.tagName === 'TEXTAREA'))
        return -1;
    const box = c.getBoundingClientRect();
    const covered = box.bottom - (vv.offsetTop + vv.height);
    /* A browser bar settling is a few points; a keyboard never is. */
    if (!box.height || covered < 40)
        return -1;
    return Math.round(vv.offsetTop + vv.height - box.top);
});

static void
web_push_keyboard_inset(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus)
{
    struct PlatformPointerGeometry geometry;
    int const visible = web_visible_bottom_points();
    int inset = 0;

    assert(platform);
    assert(bus);
    sdl_pointer_geometry(platform, &geometry);
    if( visible >= 0 && geometry.layout_h > 0 )
    {
        int x = 0;
        int y = 0;
        PlatformWindow_MapMouse(platform, 0, visible, &x, &y);
        inset = geometry.layout_h - y;
        if( inset < 0 )
            inset = 0;
    }
    if( inset == platform->web_keyboard_inset )
        return;
    platform->web_keyboard_inset = inset;
    CmdBus_PushKeyboardInset(bus, inset);
}

/*
 * The battery and the link, for the mobile toplevel's status icons
 * (MOBILE_BATTERYLEVEL, MOBILE_BATTERYCHARGING, MOBILE_WIFIAVAILABLE; the
 * icon script re-reads them every 250 cycles from its own onTimer).
 *
 * The browser does the watching: the first call installs listeners on the
 * Battery Status API (levelchange / chargingchange) and on the link (online /
 * offline, navigator.connection's change), and each one repacks a single
 * number. A frame reads that number and nothing else -- no promise, no
 * getBattery() -- and pushes only when it moved, as Android does.
 *
 * Packed as percent (bits 0..6) | charging (bit 7) | network kind (bits
 * 8..9). While getBattery() is on its way the page answers 100, charging,
 * wifi -- what the CS2 host starts from. A browser with no battery API at all
 * (Safari, Firefox) or one that refuses it answers percent 127, sent as -1:
 * the device cannot read its battery, and the mobile toplevel hides the
 * button rather than show a 100% that means nothing.
 */
// clang-format off
EM_JS(int, web_device_status_packed, (void), {
    var s = globalThis.__torirsDeviceStatus;
    if (s)
        return s.packed;
    s = { level: 100, charging: 1, net: 1, packed: 0 };
    globalThis.__torirsDeviceStatus = s;
    function pack() {
        s.packed = s.level | (s.charging << 7) | (s.net << 8);
    }
    function readNet() {
        var c = navigator.connection;
        var t = c ? c.type : undefined;
        if (navigator.onLine === false || t === 'none')
            s.net = 0;
        else if (t === 'cellular')
            s.net = 2;
        else
            s.net = 1;
        pack();
    }
    window.addEventListener('online', readNet);
    window.addEventListener('offline', readNet);
    if (navigator.connection && typeof navigator.connection.addEventListener === 'function')
        navigator.connection.addEventListener('change', readNet);
    readNet();
    function noBattery() {
        s.level = 127;
        s.charging = 0;
        pack();
    }
    if (typeof navigator.getBattery !== 'function') {
        noBattery();
    } else {
        navigator.getBattery().then(function (b) {
            function readBattery() {
                var lv = Math.round(Number(b.level) * 100);
                s.level = !(lv >= 0) ? 0 : (lv > 100 ? 100 : lv);
                s.charging = b.charging ? 1 : 0;
                pack();
            }
            b.addEventListener('levelchange', readBattery);
            b.addEventListener('chargingchange', readBattery);
            readBattery();
        }, noBattery);
    }
    return s.packed;
});
// clang-format on

/** The percent web_device_status_packed answers for "cannot read it". */
#define WEB_DEVICE_STATUS_NO_BATTERY 0x7f

static void
web_push_device_status(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus)
{
    int packed;

    assert(platform);
    assert(bus);
    packed = web_device_status_packed();
    if( packed == platform->web_device_status )
        return;
    platform->web_device_status = packed;
    CmdBus_PushDeviceStatus(
        bus,
        (packed & 0x7f) == WEB_DEVICE_STATUS_NO_BATTERY ? -1 : (packed & 0x7f),
        (packed >> 7) & 1,
        (packed >> 8) & 3);
}

EM_JS(int, web_soft_keyboard_page, (void), {
    return typeof globalThis.torirsSoftKeyboard === 'function' ? 1 : 0;
});
EM_JS(void, web_soft_keyboard, (int on), {
    if (typeof globalThis.torirsSoftKeyboard === 'function')
        globalThis.torirsSoftKeyboard(!!on);
});

#endif

void
PlatformWindow_SetTextInput(struct PlatformWindow* platform, int on)
{
    assert(platform);
    (void)platform;
#if defined(TORIRS_PLATFORM_WEB)
    web_soft_keyboard(on);
#endif
    /* Asked every time rather than tracked: SDL already tracks it, and a second
     * copy here could only disagree. Both calls are idempotent. */
    if( on )
    {
        SDL_StartTextInput();
        return;
    }
    /*
     * "Off" is a request to PUT A KEYBOARD AWAY, and only a backend that has
     * one to put away may act on it. On a desktop the same switch means
     * something else entirely -- whether SDL_TEXTINPUT events arrive at all --
     * so honouring the off silently killed every printable character in the
     * client from the moment the login form stopped being the focus: no chat
     * line, no bank search, no chrome field, on a machine whose keyboard never
     * went anywhere. It showed up worst at a cache revision, where the client
     * owns no chat focus and so never asks for text input again after login.
     *
     * SDL answers "is there a keyboard to put away" itself, which is the same
     * question every backend here is being asked -- Android and iOS say yes, a
     * desktop says no.
     */
    if( SDL_HasScreenKeyboardSupport() )
        SDL_StopTextInput();
}

#if defined(__EMSCRIPTEN__)
/* The page's half: src/web/torirs_credentials.js. Boxes in canvas CSS pixels,
 * which is what an SDL window point is on the browser. */
EM_JS(void, sdl_web_credential_form,
      (int showing, int connecting, int in_game, int ux, int uy, int uw, int uh, int px, int py,
       int pw, int ph, int backing_w, int backing_h, int focus, int password_len,
       char const* username),
{
    if( typeof Module.torirsCredentialForm !== 'function' )
        return;
    Module.torirsCredentialForm({
        showing: showing !== 0, connecting: connecting !== 0, inGame: in_game !== 0,
        fields: [ { x: ux, y: uy, w: uw, h: uh }, { x: px, y: py, w: pw, h: ph } ],
        backingW: backing_w, backingH: backing_h,
        focus: focus, passwordLen: password_len, username: UTF8ToString(username),
    });
});
#endif

void
PlatformWindow_SetCredentialForm(
    struct PlatformWindow* platform,
    struct PlatformCredentialForm const* form)
{
    assert(platform);
    assert(form);
#if defined(__EMSCRIPTEN__)
    {
        struct PlatformPointerGeometry geometry;
        struct ClientScalePresent present;
        int area_w = 0;
        int area_h = 0;
        int box[2][4] = { { 0 } };

        /*
         * Each field's line through the present, in the canvas's BACKING
         * pixels: the same scale, stretch and letterbox the frame is drawn
         * with (PlatformPointer_LayoutToWindow's arithmetic, edges rather than
         * centres). The page maps backing pixels to CSS pixels itself, from the
         * canvas's own size -- the one mapping only it knows.
         */
        sdl_pointer_geometry(platform, &geometry);
        PlatformPointer_GameArea(&geometry, &area_w, &area_h);
        if( geometry.layout_w > 0 && geometry.layout_h > 0 && area_w > 0 && area_h > 0 )
        {
            ClientScale_Present(&platform->client_scale, geometry.layout_w, geometry.layout_h,
                                area_w, area_h, &present);
            for( int i = 0; i < 2 && form->showing; i++ )
            {
                long long x0 = present.output.x +
                               (long long)form->x[i] * present.output.w / geometry.layout_w;
                long long y0 = present.output.y +
                               (long long)form->y[i] * present.output.h / geometry.layout_h;
                long long x1 = present.output.x + (long long)(form->x[i] + form->w[i]) *
                                                      present.output.w / geometry.layout_w;
                long long y1 = present.output.y + (long long)(form->y[i] + form->h[i]) *
                                                      present.output.h / geometry.layout_h;

                box[i][0] = (int)x0;
                box[i][1] = (int)y0;
                box[i][2] = (int)(x1 - x0);
                box[i][3] = (int)(y1 - y0);
            }
        }
        sdl_web_credential_form(form->showing, form->connecting, form->in_game, box[0][0],
                                box[0][1], box[0][2], box[0][3], box[1][0], box[1][1],
                                box[1][2], box[1][3], geometry.drawable_w, geometry.drawable_h,
                                form->focus, form->password_len, form->username);
    }
#endif
}

int
PlatformWindow_HasScreenKeyboard(struct PlatformWindow* platform)
{
    assert(platform);
    (void)platform;
    /* The same question the `off` arm above asks itself, answered out loud.
     * SDL knows it per backend -- Android and iOS yes, a desktop no. A phone's
     * browser is the page's to answer: SDL's emscripten backend says no there,
     * and the page has one (web_soft_keyboard). */
#if defined(TORIRS_PLATFORM_WEB)
    if( PlatformWeb_MobileDevice() && web_soft_keyboard_page() )
        return 1;
#endif
    return SDL_HasScreenKeyboardSupport() ? 1 : 0;
}

void
PlatformWindow_SetTouchViewport(struct PlatformWindow* p, int x, int y, int w, int h)
{
    assert(p);
    ToriRS_TouchSetViewport(&p->touch, x, y, w, h);
}

void
PlatformWindow_SetTouchOverlayTest(struct PlatformWindow* p, ToriRS_TouchOverlayFn fn, void* user)
{
    assert(p);
    ToriRS_TouchSetOverlayTest(&p->touch, fn, user);
}

void
PlatformWindow_SetTouchGestureFrames(struct PlatformWindow* p, int on)
{
    assert(p);
    ToriRS_TouchSetGestureFrames(&p->touch, on);
}

void
PlatformWindow_SetCursor(struct PlatformWindow* p, enum PlatformCursor cursor)
{
    assert(p);
    if( p->cursor == cursor )
        return;
    p->cursor = cursor;
    if( cursor == PLATFORM_CURSOR_PAN )
    {
        if( !p->cursor_pan )
            p->cursor_pan = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_SIZEALL);
        /* A backend with no system cursors (a headless video driver) has none
         * to make: the pointer keeps its arrow and nothing else changes. */
        if( p->cursor_pan )
            SDL_SetCursor(p->cursor_pan);
        return;
    }
    SDL_SetCursor(SDL_GetDefaultCursor());
}

void
PlatformWindow_SetCanvasFollowsWindow(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    bool follow,
    int min_w,
    int min_h)
{
    int window_w = 0;
    int window_h = 0;
    bool was_following;

    assert(platform);
    was_following = platform->canvas_follows_window;
    platform->canvas_follows_window = follow;
    if( !platform->window )
        return;

    /* Never larger than the display, on either axis, and BEFORE the minimum
     * is stated: a minimum the desk cannot hold is a window the user cannot
     * make smaller. The fixed-mode caller's floor is the classic frame times
     * the interface scale, which at 300% is 2295x1509 points.
     * @see sdl_display_game_area_limit. */
    if( min_w > 0 && min_h > 0 )
        sdl_cap_game_area_to_display(platform, &min_w, &min_h);

    /* The floor is a window constraint in both modes — see the header. SDL
     * rejects a non-positive minimum, so a caller that has no floor to state
     * gets no constraint rather than an assert inside SDL.
     *
     * Not in a browser, where the page sizes the canvas (as
     * PlatformWindow_SetGameAreaFloor already says): SDL clamps the size it
     * reports to the minimum, so a phone's 430-row page read as a 503-row
     * window and the client drew a 503-row canvas squeezed into 430. A small
     * page lowers the scale instead (ClientScale_LowerToFloor). */
#if !defined(__EMSCRIPTEN__)
    if( min_w > 0 && min_h > 0 )
        SDL_SetWindowMinimumSize(
            platform->window, min_w, min_h + sdl_title_points(platform));
#endif

    if( !follow )
    {
        /* Fixed mode is the floor-sized frame at 1:1. Snapping the window is
         * what makes "fixed" observable; the SIZE_CHANGED it raises is ignored
         * because the follow gate is already clear. Remember the size first:
         * the snap is the one window change the user did not ask for, so
         * coming back out of fixed has to be able to undo it. */
        SDL_GetWindowSize(platform->window, &window_w, &window_h);
        if( was_following && window_w > min_w &&
            window_h > min_h + sdl_title_points(platform) )
        {
            platform->resizable_w = window_w;
            platform->resizable_h = window_h;
        }
        /* The snap is the game area's size: the plugin pane beside it keeps
         * its own points, or the letterbox would scale the fixed frame down
         * by the pane's width. A maximised or fullscreen window is not
         * snapped at all -- SDL_SetWindowSize would un-maximise it -- and
         * letterboxes the fixed frame where it is. */
        if( min_w > 0 && min_h > 0 && !sdl_window_frame_locked(platform) )
            sdl_set_game_area_size(platform, min_w, min_h);
        return;
    }

    /* Back to resizable: restore the size fixed mode took away, so a round
     * trip through the Display dropdown is a no-op rather than a shrink. The
     * SIZE_CHANGED this raises is redundant with the push below (App_SetCanvasSize
     * no-ops on an unchanged size) but harmless. */
    if( !was_following && platform->resizable_w > 0 && platform->resizable_h > 0 )
    {
        if( !sdl_window_frame_locked(platform) )
            SDL_SetWindowSize(
                platform->window, platform->resizable_w, platform->resizable_h);
        platform->resizable_w = 0;
        platform->resizable_h = 0;
    }

    /* Drawable pixels, not window points: the canvas the client lays out at is
     * the buffer it rasterises into, and on a HighDPI window those differ by
     * the density. Pushing points here is what leaves a Retina window drawing
     * a quarter-resolution canvas that the present then stretches back up.
     * Less the plugin pane, which is the window's but not the canvas's. */
    sdl_refresh_pixel_density(platform);
    sdl_drawable_size(platform, &window_w, &window_h);
    if( platform->chrome_open || platform->chrome_rail_visible )
    {
        int pane_w = 0;
        chrome_drawable_size(platform, &pane_w, NULL);
        window_w -= pane_w;
    }
    window_h -= sdl_title_pixels(platform);
    if( bus && window_w > 0 && window_h > 0 )
        CmdBus_PushWindowResize(bus, window_w, window_h);
}

void
PlatformWindow_SetGameAreaFloor(
    struct PlatformWindow* platform,
    int min_w,
    int min_h)
{
    int have_w = 0;
    int have_h = 0;
    int const pane_w = sdl_chrome_pane_points(platform);
    int const title_h = sdl_title_points(platform);

    assert(platform);
    assert(min_w > 0);
    assert(min_h > 0);
    if( !platform->window )
        return;
#if defined(__EMSCRIPTEN__)
    /* The page sizes the canvas; a small one lowers the scale instead. */
    return;
#endif

    /* The same cap every size in this file gets: a floor the desk cannot hold
     * is a window that cannot be dragged smaller. @see
     * sdl_display_game_area_limit. */
    sdl_cap_game_area_to_display(platform, &min_w, &min_h);

    /* The minimum is the GAME AREA's, as PlatformWindow_SetCanvasFollowsWindow
     * states it: the pane's growth policy reads it back as that. */
    SDL_GetWindowMinimumSize(platform->window, &have_w, &have_h);
    if( have_w != min_w || have_h != min_h + title_h )
        SDL_SetWindowMinimumSize(platform->window, min_w, min_h + title_h);

    if( sdl_window_frame_locked(platform) )
        return;
    SDL_GetWindowSize(platform->window, &have_w, &have_h);
    have_w -= pane_w;
    have_h -= title_h;
    if( have_w >= min_w && have_h >= min_h )
        return;
    /* Grown right and down from the top-left corner, so a window near the
     * display's edge would hang off it: sdl_set_game_area_size slides it back
     * inside first. */
    sdl_set_game_area_size(
        platform, have_w > min_w ? have_w : min_w, have_h > min_h ? have_h : min_h);
}

void
PlatformWindow_SetWindowSize(
    struct PlatformWindow* platform,
    int width,
    int height)
{
    assert(platform);
    if( !platform->window || width <= 0 || height <= 0 )
        return;
    /* `width` is the game area: the plugin pane beside it is the platform's
     * own allocation, invisible to the caller, and keeps its points. Never
     * while the window manager owns the frame -- a programmatic resize
     * un-maximises it, which is the frame jumping to a size and place the
     * user never asked for. */
    if( sdl_window_frame_locked(platform) )
        return;
    /* NOT capped at the display: this one is a drag, and a headless layout
     * experiment drags to sizes the dummy driver's 1024x768 display does not
     * hold (docs/archive/2026-08/gameframe_layout_resize.md). The client's own policy sizes --
     * the fixed-mode snap, the resizable floor -- do not come through here;
     * they are capped where they arrive. @see PlatformWindow_SetGameAreaFloor,
     * PlatformWindow_SetCanvasFollowsWindow. */
    SDL_SetWindowSize(
        platform->window,
        width + sdl_chrome_pane_points(platform),
        height + sdl_title_points(platform));
}

bool
PlatformWindow_WindowBox(
    struct PlatformWindow* platform,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h)
{
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;

    assert(platform);
    assert(out_x);
    assert(out_y);
    assert(out_w);
    assert(out_h);
    if( !platform->window )
        return false;
    SDL_GetWindowPosition(platform->window, &x, &y);
    SDL_GetWindowSize(platform->window, &w, &h);
    w -= sdl_chrome_pane_points(platform);
    h -= sdl_title_points(platform);
    if( w <= 0 || h <= 0 )
        return false;
    *out_x = x;
    *out_y = y;
    *out_w = w;
    *out_h = h;
    return true;
}

void
PlatformWindow_SetWindowPosition(
    struct PlatformWindow* platform,
    int x,
    int y)
{
    assert(platform);
    if( !platform->window || sdl_window_frame_locked(platform) )
        return;
    SDL_SetWindowPosition(platform->window, x, y);
}

void
PlatformWindow_MapMouse(
    struct PlatformWindow* platform,
    int win_x,
    int win_y,
    int* out_x,
    int* out_y)
{
    struct PlatformPointerGeometry geometry;

    assert(platform);
    assert(out_x);
    assert(out_y);
    assert(platform->window);

    /* SDL delivers the pointer in window points and the frame is placed in
     * drawable pixels, so the point is converted once, and everything after
     * it is the present's own arithmetic (platform_pointer_map.h). A window
     * with no game area answers 0,0. */
    sdl_pointer_geometry(platform, &geometry);
    (void)PlatformPointer_WindowToLayout(
        &platform->client_scale, &geometry, win_x, win_y, out_x, out_y);
}

#if !defined(__APPLE__)
static void
chrome_region_point_to_pixel(
    struct PlatformWindow const* platform,
    int x,
    int y,
    int region_point_w,
    int region_pixel_w,
    int* out_x,
    int* out_y)
{
    int point_h = 0;

    assert(platform);
    assert(out_x);
    assert(out_y);
    SDL_GetWindowSize(platform->window, NULL, &point_h);
    *out_x = region_point_w > 0 ? x * region_pixel_w / region_point_w : x;
    *out_y = point_h > 0 ? y * platform->chrome_height / point_h : y;
    if( *out_x < 0 )
        *out_x = 0;
    if( *out_x >= region_pixel_w )
        *out_x = region_pixel_w > 0 ? region_pixel_w - 1 : 0;
    if( *out_y < 0 )
        *out_y = 0;
    if( *out_y >= platform->chrome_height )
        *out_y = platform->chrome_height > 0 ? platform->chrome_height - 1 : 0;
}

/* Route one event inside the main window's attached pane. Returning true is a
 * hard ownership boundary: the game command bus never sees that event. */
static bool
sdl_chrome_event(struct PlatformWindow* platform, SDL_Event const* event)
{
    uint32_t const main_id = SDL_GetWindowID(platform->window);
    int point_w = 0;
    int point_h = 0;
    int pane_x;
    int rail_x;
    int rail_point_w;
    int page_point_w;
    int rail_pixel_w;
    int page_pixel_w;
    int x;
    int y;

    if( !platform->chrome_open && !platform->chrome_rail_visible )
        return false;
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    (void)point_h;
    pane_x = point_w - platform->chrome_point_w;
    rail_point_w = platform->chrome_point_w < sdl_chrome_rail_points(platform)
                       ? platform->chrome_point_w
                       : sdl_chrome_rail_points(platform);
    page_point_w = platform->chrome_point_w - rail_point_w;
    rail_x = point_w - rail_point_w;
    rail_pixel_w = chrome_rail_pixel_width(platform);
    page_pixel_w = platform->chrome_width - rail_pixel_w;

    switch( event->type )
    {
    case SDL_MOUSEBUTTONDOWN:
        if( event->button.windowID != main_id )
            return false;
        if( event->button.x < pane_x )
        {
            if( event->button.button == SDL_BUTTON_LEFT )
            {
                platform->chrome_focused = false;
                platform->chrome_rail_focused = false;
            }
            return false;
        }
        if( event->button.x >= rail_x )
        {
            chrome_region_point_to_pixel(
                platform,
                event->button.x - rail_x,
                event->button.y,
                rail_point_w,
                rail_pixel_w,
                &x,
                &y);
            platform->chrome_rail_input.mouse_x = x;
            platform->chrome_rail_input.mouse_y = y;
            if( event->button.button == SDL_BUTTON_LEFT )
            {
                platform->chrome_rail_input.mouse_down = 1;
                platform->chrome_rail_pointer_down = true;
            }
            platform->chrome_rail_focused = true;
            platform->chrome_rail_hovered = true;
            platform->chrome_focused = false;
            platform->chrome_rail_have_input = true;
            return true;
        }
        if( !platform->chrome_open )
            return true;
        chrome_region_point_to_pixel(
            platform,
            event->button.x - pane_x,
            event->button.y,
            page_point_w,
            page_pixel_w,
            &x,
            &y);
        platform->chrome_input.mouse_x = x;
        platform->chrome_input.mouse_y = y;
        if( event->button.button == SDL_BUTTON_LEFT )
        {
            platform->chrome_input.mouse_down = 1;
            platform->chrome_pointer_down = true;
        }
        platform->chrome_focused = true;
        platform->chrome_rail_focused = false;
        platform->chrome_have_input = true;
        return true;

    case SDL_MOUSEBUTTONUP:
        if( event->button.windowID != main_id )
            return false;
        if( platform->chrome_rail_pointer_down || event->button.x >= rail_x )
        {
            chrome_region_point_to_pixel(
                platform,
                event->button.x - rail_x,
                event->button.y,
                rail_point_w,
                rail_pixel_w,
                &x,
                &y);
            platform->chrome_rail_input.mouse_x = x;
            platform->chrome_rail_input.mouse_y = y;
            if( event->button.button == SDL_BUTTON_LEFT )
            {
                platform->chrome_rail_input.mouse_up = 1;
                platform->chrome_rail_pointer_down = false;
            }
            platform->chrome_rail_focused = event->button.x >= rail_x;
            platform->chrome_rail_hovered = event->button.x >= rail_x;
            platform->chrome_rail_have_input = true;
            return true;
        }
        if( !platform->chrome_open ||
            (!platform->chrome_pointer_down && event->button.x < pane_x) )
            return event->button.x >= pane_x;
        chrome_region_point_to_pixel(
            platform,
            event->button.x - pane_x,
            event->button.y,
            page_point_w,
            page_pixel_w,
            &x,
            &y);
        platform->chrome_input.mouse_x = x;
        platform->chrome_input.mouse_y = y;
        if( event->button.button == SDL_BUTTON_LEFT )
        {
            platform->chrome_input.mouse_up = 1;
            platform->chrome_pointer_down = false;
        }
        platform->chrome_have_input = true;
        return true;

    case SDL_MOUSEMOTION:
        if( event->motion.windowID != main_id )
            return false;
        if( platform->chrome_rail_pointer_down || event->motion.x >= rail_x )
        {
            chrome_region_point_to_pixel(
                platform,
                event->motion.x - rail_x,
                event->motion.y,
                rail_point_w,
                rail_pixel_w,
                &x,
                &y);
            platform->chrome_rail_input.mouse_x = x;
            platform->chrome_rail_input.mouse_y = y;
            platform->chrome_rail_hovered = event->motion.x >= rail_x;
            platform->chrome_rail_have_input = true;
            return true;
        }
        if( platform->chrome_rail_hovered )
        {
            platform->chrome_rail_input.mouse_x = -1;
            platform->chrome_rail_input.mouse_y = -1;
            platform->chrome_rail_hovered = false;
            platform->chrome_rail_have_input = true;
        }
        if( !platform->chrome_open ||
            (!platform->chrome_pointer_down && event->motion.x < pane_x) )
            return false;
        chrome_region_point_to_pixel(
            platform,
            event->motion.x - pane_x,
            event->motion.y,
            page_point_w,
            page_pixel_w,
            &x,
            &y);
        platform->chrome_input.mouse_x = x;
        platform->chrome_input.mouse_y = y;
        platform->chrome_have_input = true;
        return true;

    case SDL_FINGERDOWN:
    case SDL_FINGERMOTION:
    case SDL_FINGERUP:
    {
        int const finger_x = (int)(event->tfinger.x * (float)point_w);
        int const finger_y = (int)(event->tfinger.y * (float)point_h);

        if( event->tfinger.windowID != main_id )
            return false;
        if( platform->chrome_rail_pointer_down || finger_x >= rail_x )
        {
            chrome_region_point_to_pixel(
                platform,
                finger_x - rail_x,
                finger_y,
                rail_point_w,
                rail_pixel_w,
                &x,
                &y);
            platform->chrome_rail_input.mouse_x = x;
            platform->chrome_rail_input.mouse_y = y;
            if( event->type == SDL_FINGERDOWN )
            {
                platform->chrome_rail_input.mouse_down = 1;
                platform->chrome_rail_pointer_down = true;
                platform->chrome_rail_focused = true;
                platform->chrome_focused = false;
            }
            else if( event->type == SDL_FINGERUP )
            {
                platform->chrome_rail_input.mouse_up = 1;
                platform->chrome_rail_pointer_down = false;
            }
            platform->chrome_rail_hovered = finger_x >= rail_x;
            platform->chrome_rail_have_input = true;
            return true;
        }
        if( !platform->chrome_open ||
            (!platform->chrome_pointer_down && finger_x < pane_x) )
            return false;
        chrome_region_point_to_pixel(
            platform,
            finger_x - pane_x,
            finger_y,
            page_point_w,
            page_pixel_w,
            &x,
            &y);
        platform->chrome_input.mouse_x = x;
        platform->chrome_input.mouse_y = y;
        if( event->type == SDL_FINGERDOWN )
        {
            platform->chrome_input.mouse_down = 1;
            platform->chrome_pointer_down = true;
            platform->chrome_focused = true;
            platform->chrome_rail_focused = false;
        }
        else if( event->type == SDL_FINGERUP )
        {
            platform->chrome_input.mouse_up = 1;
            platform->chrome_pointer_down = false;
        }
        platform->chrome_have_input = true;
        return true;
    }

    case SDL_MOUSEWHEEL:
        if( event->wheel.windowID != main_id )
            return false;
        if( platform->chrome_rail_focused )
        {
            platform->chrome_rail_input.wheel +=
                event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED
                    ? -event->wheel.y
                    : event->wheel.y;
            platform->chrome_rail_have_input = true;
            return true;
        }
        if( !platform->chrome_focused )
            return false;
        platform->chrome_input.wheel +=
            event->wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -event->wheel.y : event->wheel.y;
        platform->chrome_have_input = true;
        return true;

    case SDL_TEXTINPUT:
        if( event->text.windowID != main_id || !platform->chrome_focused )
            return false;
        {
            size_t const have = strlen(platform->chrome_input.text);
            size_t const room = sizeof(platform->chrome_input.text) - have - 1;
            strncat(platform->chrome_input.text, event->text.text, room);
        }
        platform->chrome_have_input = true;
        return true;

    case SDL_KEYUP:
        return event->key.windowID == main_id && platform->chrome_focused;

    case SDL_KEYDOWN:
        if( event->key.windowID != main_id || !platform->chrome_focused )
            return false;
        switch( event->key.keysym.sym )
        {
        case SDLK_BACKSPACE:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_BACKSPACE;
            break;
        case SDLK_DELETE:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_DELETE;
            break;
        case SDLK_LEFT:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_LEFT;
            break;
        case SDLK_RIGHT:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_RIGHT;
            break;
        case SDLK_HOME:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_HOME;
            break;
        case SDLK_END:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_END;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_ENTER;
            break;
        case SDLK_ESCAPE:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_ESCAPE;
            break;
        case SDLK_UP:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_UP;
            break;
        case SDLK_DOWN:
            platform->chrome_input.edit_key = PLATFORM_AUX_KEY_DOWN;
            break;
        default:
            return true;
        }
        platform->chrome_have_input = true;
        return true;

    default:
        return false;
    }
}
#endif

/*
 * TORIRS_SIM_SDL_CLICK_AT="frame,x,y[,right][;frame,x,y...]": a mouse click
 * pushed as REAL SDL events, in window POINTS, so it travels exactly the
 * translation a person's press does (the pane routing below, then
 * PlatformWindow_MapMouse). TORIRS_SIM_CLICK_AT (main.c) pushes layout
 * coordinates straight onto the command bus and so cannot see a mapping bug;
 * this one can. `frame` counts PollCommands calls, one per main-loop frame.
 * The cadence is TORIRS_SIM_CLICK_AT's: motion on the frame, press three
 * frames later (the hover pick set is built during render), release the frame
 * after. A step is the next entry, so presses are sequential.
 */
static void
sdl_sim_click_pump(struct PlatformWindow* platform)
{
    static char const* cursor = NULL;
    static int initialised = 0;
    static long polls = 0;
    static long pend_frame = -1;
    static long pend_x = 0;
    static long pend_y = 0;
    static long pend_right = 0;
    SDL_Event event;
    long step;

    assert(platform);
    if( !initialised )
    {
        initialised = 1;
        cursor = getenv("TORIRS_SIM_SDL_CLICK_AT");
    }
    polls++;
    if( pend_frame < 0 && cursor && *cursor )
    {
        char* end = NULL;
        pend_frame = strtol(cursor, &end, 0);
        if( end && *end == ',' )
        {
            pend_x = strtol(end + 1, &end, 0);
            pend_y = (end && *end == ',') ? strtol(end + 1, &end, 0) : 0;
            pend_right = 0;
            if( end && *end == ',' )
                pend_right = strtol(end + 1, &end, 0);
            cursor = (end && *end == ';') ? end + 1 : NULL;
        }
        else
        {
            cursor = NULL;
            pend_frame = -1;
        }
    }
    if( pend_frame < 0 || polls < pend_frame )
        return;
    step = polls - pend_frame;
    memset(&event, 0, sizeof(event));
    if( step == 0 )
    {
        event.type = SDL_MOUSEMOTION;
        event.motion.windowID = SDL_GetWindowID(platform->window);
        event.motion.x = (Sint32)pend_x;
        event.motion.y = (Sint32)pend_y;
        SDL_PushEvent(&event);
        fprintf(stderr, "sim_sdl_click_at: frame=%ld move %ld,%ld points right=%ld\n",
            pend_frame, pend_x, pend_y, pend_right);
    }
    else if( step == 3 || step == 4 )
    {
        event.type = step == 3 ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
        event.button.windowID = SDL_GetWindowID(platform->window);
        event.button.button = pend_right ? SDL_BUTTON_RIGHT : SDL_BUTTON_LEFT;
        event.button.state = step == 3 ? SDL_PRESSED : SDL_RELEASED;
        event.button.clicks = 1;
        event.button.x = (Sint32)pend_x;
        event.button.y = (Sint32)pend_y;
        SDL_PushEvent(&event);
        if( step == 4 )
        {
            int layout_x = 0;
            int layout_y = 0;
            PlatformWindow_MapMouse(platform, (int)pend_x, (int)pend_y, &layout_x, &layout_y);
            fprintf(stderr, "sim_sdl_click_at: released %ld,%ld points -> layout %d,%d\n",
                pend_x, pend_y, layout_x, layout_y);
            pend_frame = -1;
        }
    }
}

/* ---- trackpad gestures: pinch and the wheel's exact deltas ---------------------- */

/*
 * Window points one wheel notch is worth. SDL's precise deltas are notches
 * (Windows: WHEEL_DELTA / 120; a browser: CSS pixels / 100, the divisor
 * emscripten's SDL port uses); a two-finger scroll moves the content by about
 * this much per notch, which is what a document view would do with it.
 */
#if defined(TORIRS_PLATFORM_WEB)
#define SDL_SCROLL_POINTS_PER_NOTCH 100.0
#else
#define SDL_SCROLL_POINTS_PER_NOTCH 48.0
#endif

/** Canvas (layout) pixels per window point, from the pointer mapping itself so
 *  the density, the client scale and the letterbox all come with it. */
static double
sdl_layout_px_per_point(struct PlatformWindow* platform)
{
    int w = 0;
    int h = 0;
    int ax = 0;
    int ay = 0;
    int bx = 0;
    int by = 0;
    int d;
    double scale;

    assert(platform);
    SDL_GetWindowSize(platform->window, &w, &h);
    d = (w < h ? w : h) / 4;
    if( d < 1 )
        return 1.0;
    PlatformWindow_MapMouse(platform, w / 2 - d, h / 2 - d, &ax, &ay);
    PlatformWindow_MapMouse(platform, w / 2 + d, h / 2 + d, &bx, &by);
    scale = (double)(bx - ax) / (2.0 * (double)d);
    return scale > 0.0 ? scale : 1.0;
}

/** The pointer, mapped to the canvas: where a trackpad gesture is centred. */
static void
sdl_pointer_layout(struct PlatformWindow* platform, int* out_x, int* out_y)
{
    int wx = 0;
    int wy = 0;

    assert(platform);
    assert(out_x);
    assert(out_y);
    (void)SDL_GetMouseState(&wx, &wy);
    PlatformWindow_MapMouse(platform, wx, wy, out_x, out_y);
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The browser's pinch, which SDL's port never reports as one: Chrome and
 * Firefox send it as a wheel event with ctrlKey set (and no ctrl key ever
 * goes down), Safari as its own gesturestart/gesturechange with a cumulative
 * `scale`. One capture listener on the window takes both for the canvas, as a
 * running scale this side reads once a frame. The ctrl+wheel is left to reach
 * SDL as well (its listener cancels the page zoom); the pinch command says so
 * with `from_wheel`, and whoever takes the pinch drops that wheel.
 *
 * The same listener classifies every wheel: a mouse wheel arrives in lines or
 * pages, or in pixels that are whole multiples of 120 in the legacy
 * wheelDelta; anything else is a trackpad.
 *
 * Chrome's ctrl+wheel deltaY is -100 * ln(scale) for its pinch, so
 * exp(-deltaY / 100) gives the scale back exactly; Firefox's pixel deltas are
 * close to the same.
 */
// clang-format off
EM_JS(void, web_gesture_install, (void), {
    if (globalThis.__torirsGesture)
        return;
    var g = { scale: 1.0, pending: 0, wheel: 0, safari: 1.0, trackpad: 0,
              ctrl: 0, turn: 0.0, safariTurn: 0.0, ended: 0 };
    globalThis.__torirsGesture = g;
    function onCanvas(e) {
        var c = (typeof Module !== 'undefined' && Module['canvas']) ? Module['canvas'] : null;
        return c && e.target === c;
    }
    window.addEventListener('wheel', function (e) {
        if (!onCanvas(e))
            return;
        var legacy = e.wheelDeltaY !== undefined ? e.wheelDeltaY : 0;
        g.trackpad = (e.deltaMode === 0 && (legacy === 0 || (legacy % 120) !== 0 || e.deltaX !== 0)) ? 1 : 0;
        g.ctrl = e.ctrlKey ? 1 : 0;
        if (e.ctrlKey) {
            var dy = e.deltaY;
            if (e.deltaMode === 1)
                dy *= 33;
            else if (e.deltaMode === 2)
                dy *= 400;
            g.scale *= Math.exp(-dy / 100.0);
            g.pending = 1;
            g.wheel = 1;
        }
    }, { capture: true, passive: true });
    window.addEventListener('gesturestart', function (e) {
        if (!onCanvas(e))
            return;
        e.preventDefault();
        g.safari = 1.0;
        g.safariTurn = 0.0;
    }, { capture: true, passive: false });
    window.addEventListener('gesturechange', function (e) {
        if (!onCanvas(e))
            return;
        e.preventDefault();
        if (e.scale > 0 && g.safari > 0) {
            g.scale *= e.scale / g.safari;
            g.safari = e.scale;
            g.pending = 1;
        }
        /* Cumulative degrees, clockwise positive: the turn since the last
         * change, in radians, for the TWIST frame. */
        if (typeof e.rotation === 'number') {
            g.turn += (e.rotation - g.safariTurn) * Math.PI / 180.0;
            g.safariTurn = e.rotation;
        }
    }, { capture: true, passive: false });
    window.addEventListener('gestureend', function (e) {
        if (!onCanvas(e))
            return;
        e.preventDefault();
        g.ended = 1;
    }, { capture: true, passive: false });
});
EM_JS(double, web_gesture_take_pinch, (int* from_wheel), {
    var g = globalThis.__torirsGesture;
    if (!g || !g.pending)
        return 0.0;
    var s = g.scale;
    HEAP32[from_wheel >> 2] = g.wheel;
    g.scale = 1.0;
    g.pending = 0;
    g.wheel = 0;
    return s;
});
EM_JS(int, web_gesture_wheel_trackpad, (void), {
    var g = globalThis.__torirsGesture;
    return g ? g.trackpad : 0;
});
/* The last wheel had ctrlKey: a browser pinch (or a held ctrl), which the
 * listener's scale reports exactly, so the wheel is no pan. */
EM_JS(int, web_gesture_wheel_ctrl, (void), {
    var g = globalThis.__torirsGesture;
    return g ? g.ctrl : 0;
});
/* Safari's turn since the last take, radians, clockwise positive. */
EM_JS(double, web_gesture_take_twist, (void), {
    var g = globalThis.__torirsGesture;
    if (!g)
        return 0.0;
    var t = g.turn;
    g.turn = 0.0;
    return t;
});
/* A gestureend since the last take. */
EM_JS(int, web_gesture_take_ended, (void), {
    var g = globalThis.__torirsGesture;
    if (!g || !g.ended)
        return 0;
    g.ended = 0;
    return 1;
});
// clang-format on
#endif

/** Did a trackpad produce this wheel event? */
static int
sdl_wheel_trackpad(SDL_MouseWheelEvent const* wheel)
{
#if defined(TORIRS_PLATFORM_WEB)
    (void)wheel;
    return web_gesture_wheel_trackpad();
#else
    float const px = wheel->preciseX;
    float const py = wheel->preciseY;
    /* No device kind from SDL: a wheel's notches are whole (and its integer
     * fields carry them), a trackpad's deltas are fractions. */
    return px != floorf(px) || py != floorf(py) || (float)wheel->x != px || (float)wheel->y != py;
#endif
}

#if !defined(TORIRS_PLATFORM_WEB)
/** Is the zoom modifier down for a wheel: ctrl (and Cmd on a Mac, whose
 *  ctrl+scroll the system takes for its own zoom). The page has no such
 *  question: its ctrl+wheel is the browser's pinch, reported by the listener. */
static int
sdl_wheel_zoom_modifier(void)
{
#if defined(__APPLE__)
    return (SDL_GetModState() & (KMOD_CTRL | KMOD_GUI)) != 0;
#else
    return (SDL_GetModState() & KMOD_CTRL) != 0;
#endif
}
#endif

/* A ctrl+wheel's pinch per notch: the picker's own wheel step, so a mouse's
 * ctrl+wheel and a trackpad's ctrl+two-finger scroll zoom at the gearing the
 * plain wheel already has. */
#define SDL_WHEEL_PINCH_PER_NOTCH 1.25

/**
 * The gesture frame a wheel event is (input/torirs_gesture.h), beside the
 * integer wheel and the TORIRS_CMD_INPUT_SCROLL it always was, so flagged
 * LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY:
 *
 *   zoom modifier held   a PINCH of 1.25 a notch about the pointer, any device;
 *   a trackpad           a PAN with fingers = 2, the content's travel in canvas
 *                        pixels (+y down), the platform's direction kept;
 *   a mouse wheel        nothing: it stays the wheel it is.
 *
 * Notches in SDL's sign (+y away from the user, as the OS delivered it);
 * `flipped` the platform's natural-scrolling flag, which the pinch undoes the
 * way the integer wheel does, so a wheel pushed away zooms in either way.
 */
static void
sdl_push_wheel_gesture(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    double notch_x,
    double notch_y,
    double px_per_notch,
    int flipped,
    int trackpad,
    int zoom)
{
    uint64_t const now = (uint64_t)SDL_GetTicks();
    int lx = 0;
    int ly = 0;

    assert(platform);
    assert(bus);
    if( notch_x == 0.0 && notch_y == 0.0 )
        return;
    if( !zoom && !trackpad )
        return;
    sdl_pointer_layout(platform, &lx, &ly);
    if( zoom )
    {
        if( notch_y != 0.0 )
            ToriRS_GestureStreamPinch(
                &platform->wheel_gesture,
                bus,
                lx,
                ly,
                pow(SDL_WHEEL_PINCH_PER_NOTCH, flipped ? -notch_y : notch_y),
                LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY,
                now);
        return;
    }
    /* SDL's +x is "scroll right", which moves a document's content LEFT;
     * its +y "scroll up", which moves the content DOWN. */
    ToriRS_GestureStreamPan(
        &platform->wheel_gesture,
        bus,
        lx,
        ly,
        -notch_x * px_per_notch,
        notch_y * px_per_notch,
        2,
        LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY,
        now);
}

/**
 * The exact deltas of one SDL wheel event, as TORIRS_CMD_INPUT_SCROLL: canvas
 * pixels in SDL's sign (the platform's natural-scrolling setting kept), with
 * whether a trackpad produced it.
 */
static void
sdl_push_scroll(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    SDL_MouseWheelEvent const* wheel)
{
    double const px_per_point = sdl_layout_px_per_point(platform);
    double const px_per_notch = SDL_SCROLL_POINTS_PER_NOTCH * px_per_point;
    float const px = wheel->preciseX;
    float const py = wheel->preciseY;
    int trackpad;

    assert(platform);
    assert(bus);
    assert(wheel);
    if( px == 0.0f && py == 0.0f )
        return;
    trackpad = sdl_wheel_trackpad(wheel);
    CmdBus_PushScroll(
        bus,
        (double)px * px_per_notch,
        (double)py * px_per_notch,
        (int)(px_per_notch + 0.5) > 0 ? (int)(px_per_notch + 0.5) : 1,
        trackpad,
        wheel->direction == SDL_MOUSEWHEEL_FLIPPED);
}

void
PlatformSdl_PushWheel(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    SDL_MouseWheelEvent const* wheel)
{
    int wheel_y;

    assert(platform);
    assert(bus);
    assert(wheel);
    wheel_y = wheel->y;
    if( wheel->direction == SDL_MOUSEWHEEL_FLIPPED )
        wheel_y = -wheel_y;
    CmdBus_PushMouseWheel(bus, (int16_t)wheel_y);
    /* The exact deltas beside it. A Mac trackpad's come from AppKit itself
     * after the batch (points, flagged as a trackpad): SDL pumps Cocoa before
     * it queues, so the monitor has already seen this event, and its deltas
     * are not pushed twice. */
#if defined(__APPLE__)
    if( PlatformMacGesture_PreciseScrollPending() )
        return;
#endif
    sdl_push_scroll(platform, bus, wheel);

    /* And the gesture frame, from the precise deltas when the event has them
     * and the integer notches when it does not. On the web a ctrl wheel is
     * the browser's pinch, which the page listener reports exactly after the
     * batch (sdl_push_native_gestures): it is neither a pan nor a second,
     * coarser pinch here. */
    {
        double notch_x = wheel->preciseX;
        double notch_y = wheel->preciseY;
        int zoom;

        if( notch_x == 0.0 && notch_y == 0.0 )
        {
            notch_x = wheel->x;
            notch_y = wheel->y;
        }
#if defined(TORIRS_PLATFORM_WEB)
        if( web_gesture_wheel_ctrl() )
            return;
        zoom = 0;
#else
        zoom = sdl_wheel_zoom_modifier();
#endif
        sdl_push_wheel_gesture(
            platform,
            bus,
            notch_x,
            notch_y,
            SDL_SCROLL_POINTS_PER_NOTCH * sdl_layout_px_per_point(platform),
            wheel->direction == SDL_MOUSEWHEEL_FLIPPED,
            sdl_wheel_trackpad(wheel),
            zoom);
    }
}

/** Spread of the touch device's first two fingers, normalised units, and
 *  their midpoint; 0 when fewer than two are down. */
static float
sdl_touch_spread(SDL_TouchID touch, float* out_mid_x, float* out_mid_y)
{
    SDL_Finger* a;
    SDL_Finger* b;
    float dx;
    float dy;

    assert(out_mid_x);
    assert(out_mid_y);
    if( SDL_GetNumTouchFingers(touch) < 2 )
        return 0.0f;
    a = SDL_GetTouchFinger(touch, 0);
    b = SDL_GetTouchFinger(touch, 1);
    if( !a || !b )
        return 0.0f;
    dx = a->x - b->x;
    dy = a->y - b->y;
    *out_mid_x = (a->x + b->x) * 0.5f;
    *out_mid_y = (a->y + b->y) * 0.5f;
    return sqrtf(dx * dx + dy * dy);
}

/**
 * SDL_MULTIGESTURE as a pinch. Its own dDist is one finger's change of
 * distance from a centroid that moves with it, which is not a scale; the
 * scale is measured from the fingers themselves, spread now over spread at
 * the previous gesture event, so a 2x spread is a 2x pinch.
 *
 * The same fingers already reach ToriRS_TouchEvent, whose pinch turns into
 * wheel notches for the game camera; `from_wheel` says so, and a GRAPH well
 * that takes the pinch drops those notches.
 */
int
PlatformSdl_MultiGestureRoute(
    SDL_TouchDeviceType type,
    int touch_frames)
{
    if( type != SDL_TOUCH_DEVICE_DIRECT )
        return PLATFORM_SDL_MULTI_LEGACY_PINCH | PLATFORM_SDL_MULTI_FRAMES;
    return touch_frames ? 0 : PLATFORM_SDL_MULTI_LEGACY_PINCH;
}

void
PlatformSdl_PushMultiGesture(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    SDL_MultiGestureEvent const* gesture)
{
    float mid_x = 0.0f;
    float mid_y = 0.0f;
    float spread;
    int lx = 0;
    int ly = 0;
    int route;

    assert(platform);
    assert(bus);
    assert(gesture);
#if defined(__APPLE__)
    /* A Mac trackpad's pinch is NSEventTypeMagnify (platform_macos_gesture.m);
     * counting its fingers here too would zoom twice. */
    if( SDL_GetTouchDeviceType(gesture->touchId) == SDL_TOUCH_DEVICE_INDIRECT_RELATIVE )
        return;
#endif
    spread = sdl_touch_spread(gesture->touchId, &mid_x, &mid_y);
    if( spread <= 0.0f )
    {
        platform->gesture_spread = 0.0f;
        ToriRS_GestureStreamEndAll(&platform->multi_gesture, bus);
        return;
    }
    if( platform->gesture_spread <= 0.0f || platform->gesture_touch != gesture->touchId )
    {
        if( platform->gesture_touch != gesture->touchId )
            ToriRS_GestureStreamEndAll(&platform->multi_gesture, bus);
        platform->gesture_spread = spread;
        platform->gesture_touch = gesture->touchId;
        platform->gesture_mid_x = gesture->x;
        platform->gesture_mid_y = gesture->y;
        return;
    }
    if( SDL_GetTouchDeviceType(gesture->touchId) == SDL_TOUCH_DEVICE_DIRECT )
    {
        int window_w = 0;
        int window_h = 0;
        SDL_GetWindowSize(platform->window, &window_w, &window_h);
        PlatformWindow_MapMouse(
            platform, (int)(mid_x * (float)window_w), (int)(mid_y * (float)window_h), &lx, &ly);
    }
    else
        sdl_pointer_layout(platform, &lx, &ly);
    /* A touchSCREEN's pinch while the touch policy makes gesture frames is
     * its PINCH frame's alone (PlatformSdl_MultiGestureRoute): this legacy
     * pinch as well would reach a GRAPH through ToriRSChrome_WheelFrame and
     * the frame through ToriRSChrome_Gesture, zooming it twice a step. */
    route = PlatformSdl_MultiGestureRoute(
        SDL_GetTouchDeviceType(gesture->touchId), ToriRS_TouchGestureFrames(&platform->touch));
    if( route & PLATFORM_SDL_MULTI_LEGACY_PINCH )
        CmdBus_PushPinch(
            bus, (double)(spread / platform->gesture_spread), (int16_t)lx, (int16_t)ly, 1);

    /*
     * The gesture frames, for a touchPAD SDL reports as touches (an indirect
     * device: a Linux or Windows precision touchpad). A touchscreen's fingers
     * are the touch policy's to turn into frames (ToriRS_TouchSetGestureFrames),
     * and reporting them here as well would zoom twice.
     *
     * PINCH is the spread's ratio, as above (dDist is one finger's change of
     * distance from the centroid, not a ratio). TWIST is SDL's own dTheta,
     * measured in the same y-down device space as the canvas, so + is
     * clockwise. PAN is the centroid's travel, scaled from device units by the
     * window -- a touchpad has no position on the canvas, so the window is the
     * only size its travel can be given -- and it is left out while the wheel
     * is panning, since a touchpad that also scrolls is the same two fingers
     * reported twice.
     */
    if( route & PLATFORM_SDL_MULTI_FRAMES )
    {
        int window_w = 0;
        int window_h = 0;
        double dx = 0.0;
        double dy = 0.0;
        double const px_per_point = sdl_layout_px_per_point(platform);
        int fingers = gesture->numFingers;

        if( fingers < 2 )
            fingers = 2;
        if( fingers > 255 )
            fingers = 255;
        SDL_GetWindowSize(platform->window, &window_w, &window_h);
        if( !ToriRS_GestureStreamActive(&platform->wheel_gesture, LIBTORIRS_GESTURE_PAN) )
        {
            dx = (double)(gesture->x - platform->gesture_mid_x) * (double)window_w * px_per_point;
            dy = (double)(gesture->y - platform->gesture_mid_y) * (double)window_h * px_per_point;
        }
        ToriRS_GestureStreamPair(
            &platform->multi_gesture,
            bus,
            lx,
            ly,
            dx,
            dy,
            (double)(spread / platform->gesture_spread),
            (double)gesture->dTheta,
            fingers,
            LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY,
            (uint64_t)SDL_GetTicks());
    }
    platform->gesture_spread = spread;
    platform->gesture_mid_x = gesture->x;
    platform->gesture_mid_y = gesture->y;
}

/** After the batch: the gestures that arrive outside SDL's event stream. */
static void
sdl_push_native_gestures(struct PlatformWindow* platform, struct ToriRS_CmdBus* bus)
{
    double scale = 0.0;
    int lx = 0;
    int ly = 0;

    assert(platform);
    assert(bus);
#if defined(__APPLE__)
    {
        double dx = 0.0;
        double dy = 0.0;
        int flipped = 0;
        if( PlatformMacGesture_TakeScroll(&dx, &dy, &flipped) > 0 && (dx != 0.0 || dy != 0.0) )
        {
            double const px_per_point = sdl_layout_px_per_point(platform);
            double const px_per_notch = SDL_SCROLL_POINTS_PER_NOTCH * px_per_point;
            CmdBus_PushScroll(
                bus,
                dx * px_per_point,
                dy * px_per_point,
                (int)(px_per_notch + 0.5) > 0 ? (int)(px_per_notch + 0.5) : 1,
                1,
                flipped);
            /* AppKit's points, as notches: the same frame a trackpad's SDL
             * wheel event would have been. */
            sdl_push_wheel_gesture(
                platform,
                bus,
                dx / SDL_SCROLL_POINTS_PER_NOTCH,
                dy / SDL_SCROLL_POINTS_PER_NOTCH,
                px_per_notch,
                flipped,
                1,
                sdl_wheel_zoom_modifier());
        }
    }
    if( PlatformMacGesture_TakePinch(&scale) && scale > 0.0 && scale != 1.0 )
    {
        sdl_pointer_layout(platform, &lx, &ly);
        CmdBus_PushPinch(bus, scale, (int16_t)lx, (int16_t)ly, 0);
        ToriRS_GestureStreamPinch(
            &platform->native_gesture,
            bus,
            lx,
            ly,
            scale,
            LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY,
            (uint64_t)SDL_GetTicks());
    }
#elif defined(TORIRS_PLATFORM_WEB)
    {
        int from_wheel = 0;
        double turn;
        int ended;
        /* Fingers on the glass are the touch policy's: iOS Safari reports
         * the same pinch as gesturechange AND as touches, and the touches are
         * the ones that become frames (ToriRS_TouchSetGestureFrames). */
        int const touching = platform->touch.count > 0;
        uint64_t const now = (uint64_t)SDL_GetTicks();

        scale = web_gesture_take_pinch(&from_wheel);
        turn = web_gesture_take_twist();
        ended = web_gesture_take_ended();
        sdl_pointer_layout(platform, &lx, &ly);
        if( scale > 0.0 && scale != 1.0 )
        {
            CmdBus_PushPinch(bus, scale, (int16_t)lx, (int16_t)ly, from_wheel);
            /* The INPUT_PINCH above carries it too, whichever way it came. */
            if( !touching )
                ToriRS_GestureStreamPinch(
                    &platform->native_gesture,
                    bus,
                    lx,
                    ly,
                    scale,
                    LIBTORIRS_GESTURE_FLAG_ALSO_LEGACY,
                    now);
        }
        if( turn != 0.0 && !touching )
            ToriRS_GestureStreamTwist(&platform->native_gesture, bus, lx, ly, turn, 0, now);
        if( ended )
            ToriRS_GestureStreamEndAll(&platform->native_gesture, bus);
    }
#else
    (void)scale;
    (void)lx;
    (void)ly;
#endif
}

void
PlatformWindow_PollCommands(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus)
{
    SDL_Event event;
    int lx;
    int ly;
    enum LibToriRS_KeyCode key;
    enum LibToriRS_MouseButton button;
    /*
     * The reference emits BOTH a key-code event and a character event for a
     * printable keypress (KeyHandler.copy$keyPressed queues (code, char=0),
     * then copy$keyTyped queues (-1, char)). Scripts that match on event_key —
     * notably chatbox_keyinput_listener (57), which advances "Click here to
     * continue" on space = OSRS key 83 — need the code event; chat typing
     * inserts on the character event. SDL splits one keypress into KEYDOWN
     * then TEXTINPUT, so push the code event on KEYDOWN and the character
     * event on TEXTINPUT. Do not cancel one when the other arrives.
     */
    int pending_mods = 0;
    int pending_repeat = 0;
    /*
     * A window drag emits a SIZE_CHANGED per mouse-move, and each one would cost
     * a backbuffer realloc plus a whole-tree relayout plus every gameframe
     * onResize script. Coalesce them: remember the last size seen in this poll
     * batch and apply it once, after the loop. One apply per frame, which is the
     * rate the client can actually consume.
     */
    int pending_resize_w = -1;
    int pending_resize_h = -1;

    assert(platform);
    assert(bus);

    /* Before the events, so a density change that arrived without one is
     * reported on the same frame as anything else the window saw. */
    sdl_aux_sync_drawable(platform);
    sdl_chrome_sync_drawable(platform);
    sdl_sim_click_pump(platform);
#if defined(__APPLE__)
    PlatformMacGesture_Install(platform);
#elif defined(TORIRS_PLATFORM_WEB)
    web_gesture_install();
#endif

    while( SDL_PollEvent(&event) )
    {
        /*
         * The aux window's events first, and they never reach the game.
         *
         * Routed by SDL's window id rather than by "is the pointer over it",
         * because a drag that started in one window keeps delivering to that
         * window -- which is what makes a grip drag work when the cursor
         * leaves the frame, and what would make a click in the plugin window
         * also walk the player if this fell through.
         */
        if( platform->aux_window && sdl_aux_event(platform, &event) )
            continue;
        if( sdl_title_event(platform, &event) )
            continue;
#if !defined(__APPLE__)
        if( (platform->chrome_open || platform->chrome_rail_visible) &&
            sdl_chrome_event(platform, &event) )
            continue;
#endif

        switch( event.type )
        {
        case SDL_QUIT:
            platform->quit = true;
            break;
        case SDL_KEYDOWN:
        {
            int vk;
            int osrs;

            key = sdl_keycode_to_torirs(event.key.keysym.sym);
            if( platform->esc_quits && key == TORIRSK_ESCAPE )
                platform->quit = true;

            /* OS auto-repeat feeds the event queue -- that is what makes a held
             * backspace delete repeatedly, matching the reference, which does
             * not filter repeats. The key_down[] edge array stays a true edge. */
            if( !event.key.repeat )
                CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, (uint8_t)key);

            vk = sdl_keycode_to_vk(event.key.keysym.sym);
            osrs = LibToriRS_OsrsKeyFromVk(vk);
            if( osrs >= 0 )
            {
                CmdBus_PushOsrsKey(bus, osrs, 1, !event.key.repeat);
                /* Code event now; a following TEXTINPUT may add a character
                 * event. Reference KeyHandler queues both for printable keys. */
                CmdBus_PushKeyEvent(bus, osrs, 0, event.key.repeat ? 1 : 0);
                pending_mods = event.key.keysym.mod;
                pending_repeat = event.key.repeat ? 1 : 0;
            }
            break;
        }
        case SDL_TEXTINPUT:
        {
            int codepoint = utf8_first_codepoint(event.text.text);
            /* Reference guard: a character is only produced when no ctrl/alt/meta
             * modifier is active, so Ctrl+S stays a key-code event. */
            if( pending_mods & (KMOD_CTRL | KMOD_ALT | KMOD_GUI) )
                break;
            /* Clamped to latin-1: RS fonts have no glyphs beyond it. The
             * reference passes charCodeAt(0) unclamped, so this is a deliberate
             * divergence rather than an oversight. */
            if( codepoint >= 32 && codepoint <= 255 )
                CmdBus_PushKeyEvent(bus, -1, codepoint, pending_repeat);
            pending_mods = 0;
            break;
        }
        case SDL_KEYUP:
        {
            int osrs = LibToriRS_OsrsKeyFromVk(sdl_keycode_to_vk(event.key.keysym.sym));
            CmdBus_PushKey(
                bus, TORIRS_CMD_INPUT_KEY_UP, (uint8_t)sdl_keycode_to_torirs(event.key.keysym.sym));
            if( osrs >= 0 )
                CmdBus_PushOsrsKey(bus, osrs, 0, 0);
            break;
        }
        case SDL_WINDOWEVENT:
            /* Focus loss: the OS stops delivering key-ups, so anything held now
             * would latch forever. Reference InputManager.onFocusOut. */
            if( event.window.event == SDL_WINDOWEVENT_FOCUS_LOST )
            {
                pending_mods = 0;
                CmdBus_Push(bus, TORIRS_CMD_INPUT_CLEAR_KEYS, NULL, 0);
            }
            /* SIZE_CHANGED, not RESIZED: RESIZED fires only for user-driven
             * resizes, and a programmatic SDL_SetWindowSize (what the window-mode
             * op does) has to relayout too. */
            else if(
                event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED &&
                platform->canvas_follows_window )
            {
                /* data1/data2 are POINTS. The canvas is pixels, and the two
                 * differ by the density -- and the density itself can change
                 * here, which is what a window dragged between a Retina and an
                 * ordinary display looks like from in here. */
                sdl_refresh_pixel_density(platform);
                sdl_drawable_size(platform, &pending_resize_w, &pending_resize_h);
                if( platform->chrome_open || platform->chrome_rail_visible )
                {
                    int pane_w = 0;
                    chrome_drawable_size(platform, &pane_w, NULL);
                    pending_resize_w -= pane_w;
                }
                pending_resize_h -= sdl_title_pixels(platform);
            }
            break;
        case SDL_MOUSEBUTTONDOWN:
            PlatformWindow_MapMouse(platform, event.button.x, event.button.y, &lx, &ly);
            button = sdl_mouse_button_to_torirs(event.button.button);
            CmdBus_PushMouseButton(
                bus, TORIRS_CMD_INPUT_MOUSE_DOWN, (uint8_t)button, (int16_t)lx, (int16_t)ly);
            break;
        case SDL_MOUSEBUTTONUP:
            PlatformWindow_MapMouse(platform, event.button.x, event.button.y, &lx, &ly);
            button = sdl_mouse_button_to_torirs(event.button.button);
            CmdBus_PushMouseButton(
                bus, TORIRS_CMD_INPUT_MOUSE_UP, (uint8_t)button, (int16_t)lx, (int16_t)ly);
            break;
        case SDL_MOUSEMOTION:
            PlatformWindow_MapMouse(platform, event.motion.x, event.motion.y, &lx, &ly);
            CmdBus_PushMouseMove(bus, (int16_t)lx, (int16_t)ly);
            break;
        case SDL_FINGERDOWN:
        case SDL_FINGERMOTION:
        case SDL_FINGERUP:
        {
#if defined(TORIRS_PLATFORM_WEB)
            if( sdl_web_system_edge_finger(platform, &event.tfinger) )
                break;
#endif
            /*
             * SDL reports a finger NORMALISED to the window -- 0..1 on each
             * axis -- because a touch device need not share the window's
             * resolution or even its aspect. So it is scaled back up to window
             * pixels and then run through the same letterbox inverse a mouse
             * takes, which is what puts a finger and a cursor on the same
             * canvas pixel.
             */
            int window_w = 0;
            int window_h = 0;
            enum ToriRS_TouchPhase phase = TORIRS_TOUCH_MOVED;

            SDL_GetWindowSize(platform->window, &window_w, &window_h);
            PlatformWindow_MapMouse(
                platform,
                (int)(event.tfinger.x * (float)window_w),
                (int)(event.tfinger.y * (float)window_h),
                &lx,
                &ly);
            if( event.type == SDL_FINGERDOWN )
                phase = TORIRS_TOUCH_BEGAN;
            else if( event.type == SDL_FINGERUP )
                phase = TORIRS_TOUCH_ENDED;
#if defined(TORIRS_PLATFORM_WEB)
            /* The first call installs the page's listeners, so it is made on
             * every DOWN too. */
            if( event.type != SDL_FINGERMOTION &&
                web_touch_was_cancelled((int)event.tfinger.fingerId) &&
                event.type == SDL_FINGERUP )
            {
                phase = TORIRS_TOUCH_CANCELLED;
                if( ToriTelemetry_DebugEnv("TORIRS_TOUCH_DEBUG") )
                    fprintf(stderr, "touch: cancel finger %d\n", (int)event.tfinger.fingerId);
            }
#endif
            /* A finger came or went: the pinch's next gesture event measures
             * afresh rather than scaling against another pair's spread, and
             * the touchpad's gesture frames end (another count of fingers is
             * another gesture). */
            if( event.type != SDL_FINGERMOTION )
            {
                platform->gesture_spread = 0.0f;
                ToriRS_GestureStreamEndAll(&platform->multi_gesture, bus);
            }
            ToriRS_TouchEvent(
                &platform->touch, bus, phase, (int64_t)event.tfinger.fingerId, lx, ly,
                (uint64_t)SDL_GetTicks());
            break;
        }
        case SDL_MOUSEWHEEL:
            PlatformSdl_PushWheel(platform, bus, &event.wheel);
            break;
        case SDL_MULTIGESTURE:
            PlatformSdl_PushMultiGesture(platform, bus, &event.mgesture);
            break;
        default:
            break;
        }
    }
    sdl_push_native_gestures(platform, bus);
    /* The gesture streams that never say when they stop: a wheel, a
     * touchpad's multigesture, AppKit's magnify, a browser's ctrl+wheel. */
    {
        uint64_t const now = (uint64_t)SDL_GetTicks();
        ToriRS_GestureStreamIdle(&platform->wheel_gesture, bus, now, TORIRS_GESTURE_IDLE_END_MS);
        ToriRS_GestureStreamIdle(&platform->multi_gesture, bus, now, TORIRS_GESTURE_IDLE_END_MS);
        ToriRS_GestureStreamIdle(&platform->native_gesture, bus, now, TORIRS_GESTURE_IDLE_END_MS);
    }

    /* The coalesced resize. Pushed after the input above so a click that landed
     * at the old size is applied at the old size, exactly as it was seen.
     *
     * Only the command goes out here — the backbuffer is NOT resized to the
     * window. The client clamps the canvas (APP_CANVAS_MIN_*), so the canvas is
     * the authority on the backbuffer's size and the caller reconciles the two
     * after draining. Resizing to the raw window size here would put the
     * backbuffer below the canvas whenever the user drags past the floor, and
     * App_Render would write off the end of it. */
    /* A pane that opened, closed or changed width INSIDE the frame moved the
     * game area's edge without moving the window's, so no SIZE_CHANGED says
     * so. Same numbers a SIZE_CHANGED would have carried; when the window did
     * grow as well, this merely restates the event's answer. */
    if( platform->chrome_relayout_pending )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
            fprintf(
                stderr, "chrome pane: relayout pending, canvas follows window = %d\n",
                platform->canvas_follows_window ? 1 : 0);
        platform->chrome_relayout_pending = false;
        if( platform->canvas_follows_window )
        {
            int pane_w = 0;
            sdl_refresh_pixel_density(platform);
            sdl_drawable_size(platform, &pending_resize_w, &pending_resize_h);
            if( platform->chrome_open || platform->chrome_rail_visible )
                chrome_drawable_size(platform, &pane_w, NULL);
            pending_resize_w -= pane_w;
        }
    }
    if( pending_resize_w > 0 && pending_resize_h > 0 )
    {
        if( ToriTelemetry_DebugEnv("TORIRS_RESIZE_DEBUG") )
            fprintf(
                stderr, "chrome pane: push game area %dx%d\n",
                pending_resize_w, pending_resize_h);
        CmdBus_PushWindowResize(bus, pending_resize_w, pending_resize_h);
    }
    /* A finger held perfectly still generates no events at all, so the long
     * press has to be given a chance to become a right click from out here. */
    ToriRS_TouchTick(&platform->touch, bus, (uint64_t)SDL_GetTicks());
#if defined(TORIRS_PLATFORM_WEB)
    web_push_safe_area(platform, bus);
    web_push_keyboard_inset(platform, bus);
    web_push_device_status(platform, bus);
#endif
}

void
PlatformWindow_SetPresentDamage(
    struct PlatformWindow* platform,
    int x,
    int y,
    int w,
    int h)
{
    /* Accepted and ignored. This backend hands the buffer to a texture upload
     * and a GPU present, where a partial copy is a different mechanism
     * (SDL_UpdateTexture sub-rects) and the win is not the same one. Ignoring
     * it presents more than asked, which is always correct. */
    assert(platform);
    (void)platform;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}

void
PlatformWindow_SetPresentDamageRects(
    struct PlatformWindow* platform,
    int const (*rects)[4],
    int count)
{
    /* Accepted and ignored, for the same reason as the box above. */
    assert(platform);
    (void)platform;
    (void)rects;
    (void)count;
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The page's word that the canvas's WebGL context is lost (src/web/torirs_host.js,
 * the context-loss section). Browsers lose contexts routinely -- a GPU process
 * restart, a driver reset, a phone that backgrounds the tab, too many contexts
 * -- and give them back with webglcontextrestored. While it is lost the frame
 * has no surface: the world, the network and the UI run on, nothing is drawn,
 * and the scene's events are spent (platform/surface_plan.h). When the page
 * clears it, the first frame re-bakes the running renderer as itself on a fresh
 * canvas and replays the scene into it (MainRenderer_Rebake), the path Android
 * takes when its surface comes back. Only the page decides that a context which
 * never comes back is a renderer failure.
 */
static int s_web_gl_lost;
/* One frame with no surface, asked for: the next frame re-bakes the running
 * renderer (torirs_web_gpu_degrade). */
static int s_web_rebake_asked;
static int s_web_gpu_low_memory;

EMSCRIPTEN_KEEPALIVE void
torirs_web_gl_lost(int lost)
{
    s_web_gl_lost = lost ? 1 : 0;
}

/*
 * The GL refused a world buffer (the renderer's gpu_world_alloc ok:0) and the
 * context is not lost: the GPU is out of memory. The world is already a
 * buffer a zone (core/trspk_zone.h), so no smaller split would help; what a
 * renderer holds beyond the drawn window is the free list it keeps for the
 * next rebuild and the zones its GPU cap lets wait to be shown. So the renderer is re-made
 * as itself in low memory mode (PlatformWindow_WebGpuLowMemory: the smaller
 * free list and GPU cap, as the player's toggle gives), every buffer of the
 * old one given back first, and the scene replayed into it. 1: done; 0: it is
 * already in low memory mode, and the page counts the refusal as the
 * renderer's failure.
 */
EMSCRIPTEN_KEEPALIVE int
torirs_web_gpu_degrade(void)
{
    if( s_web_gpu_low_memory )
        return 0;
    s_web_gpu_low_memory = 1;
    s_web_rebake_asked = 1;
    fprintf(stderr, "renderer: the GL refused a world buffer; re-making the renderer in low memory mode "
            "(the smaller free list and GPU cap)\n");
    return 1;
}

bool
PlatformWindow_WebGpuLowMemory(void)
{
    return s_web_gpu_low_memory != 0;
}
#endif

bool
PlatformWindow_CanPresent(struct PlatformWindow const* platform)
{
    assert(platform);
    (void)platform;
#if defined(TORIRS_PLATFORM_WEB)
    /* A lost WebGL context is the browser's "no surface": nothing drawn into
     * it shows, and the GL objects the renderer holds are gone. */
    if( s_web_gl_lost )
        return false;
    /* Asked once per frame (main_frame.c frame_draw), so the asked-for frame
     * with no surface is this one; the next re-bakes. */
    if( s_web_rebake_asked )
    {
        s_web_rebake_asked = 0;
        return false;
    }
#endif
    /* A desktop window is always presentable from the client's side; a hidden
     * or minimised one is the compositor's to discard, and the swap is cheap. */
    return true;
}

/*
 * TORIRS_SWAP_DEBUG=1: how long a present blocks, averaged over 300 presents.
 * With vsync on, a healthy present settles near the display period; one that
 * returns in far less is not blocking and the compositor is dropping frames
 * -- which is what a layer-backed WebView inside this window did to the swap.
 * Same readout the Android EGL path prints, so the two lanes compare.
 */
/* Telemetry's draw_summary source (alias TORIRS_SWAP_DEBUG): 0 when off, so
 * the end below does nothing. */
static uint64_t
sdl_swap_debug_begin(void)
{
    return TORI_TELEM_ON(DRAW_SUMMARY) ? SDL_GetPerformanceCounter() : 0;
}

static void
sdl_swap_debug_end(uint64_t before)
{
    static uint64_t accumulated_us = 0;
    static uint64_t worst_us = 0;
    static uint64_t window_start_ms = 0;
    static int swaps = 0;
    uint64_t elapsed_us;

    if( !before )
        return;
    if( swaps == 0 )
        window_start_ms = SDL_GetTicks64();
    elapsed_us = (SDL_GetPerformanceCounter() - before) * 1000000ull /
                 SDL_GetPerformanceFrequency();
    accumulated_us += elapsed_us;
    if( elapsed_us > worst_us )
        worst_us = elapsed_us;
    if( ++swaps == 300 )
    {
        uint64_t const window_ms = SDL_GetTicks64() - window_start_ms;
        /* The window's wall time gives presents per second: the number to
         * hold against what a screen-capture counter sees reaching the
         * display. */
        TORI_TELEM_LINE(
            DRAW_SUMMARY,
            "swap: mean %.2f ms, worst %.2f ms over %d swaps in %llu ms (%.1f/s)\n",
            (double)accumulated_us / 1000.0 / swaps,
            (double)worst_us / 1000.0,
            swaps,
            (unsigned long long)window_ms,
            window_ms ? 300000.0 / (double)window_ms : 0.0);
        accumulated_us = 0;
        worst_us = 0;
        swaps = 0;
    }
}

static void
sdl_present_timed(struct PlatformWindow* platform)
{
    uint64_t const before = sdl_swap_debug_begin();
    SDL_RenderPresent(platform->renderer);
    sdl_swap_debug_end(before);
}

void
PlatformWindow_Present(struct PlatformWindow* platform)
{
    int* pix_write = NULL;
    int texture_pitch = 0;
    int texture_w;
    int window_w = 0;
    int window_h = 0;
    struct ClientScalePresent present;
    SDL_Rect dst;
    SDL_Rect chrome_dst;
    SDL_Rect title_dst = { 0, 0, 0, 0 };
    uint32_t const* title;
    unsigned title_serial = 0;
    int pane_w = 0;
    int layout_w = 0;
    int layout_h = 0;
    int y;

    assert(platform);
    assert(!platform->use_opengl);
    assert(platform->renderer);
    assert(platform->texture);
    assert(platform->pixels);
    assert(platform->window);

    if( SDL_LockTexture(platform->texture, NULL, (void**)&pix_write, &texture_pitch) < 0 )
    {
        fprintf(stderr, "SDL_LockTexture failed: %s\n", SDL_GetError());
        return;
    }

    texture_w = texture_pitch / (int)sizeof(int);
    for( y = 0; y < platform->height; y++ )
    {
        memcpy(
            &pix_write[y * texture_w],
            &platform->pixels[y * platform->width],
            (size_t)platform->width * sizeof(int));
    }
    SDL_UnlockTexture(platform->texture);

    /*
     * The renderer's OUTPUT size, not the window's.
     *
     * These are the same number until the window is HighDPI, and then they are
     * not: RenderCopy's destination rect is in the render target's own pixels,
     * while SDL_GetWindowSize answers in points. Sizing the placement from
     * points puts a full-size texture into a half-size rect in the top-left
     * corner and clears the rest to black -- which is what soft3d did the
     * moment `hidpi` was switched on.
     */
    sdl_game_area(platform, &window_w, &window_h, &pane_w);
    /* Placed with the LAYOUT's shape: the texture is the buffer the renderer
     * drew for exactly this rectangle, so it lands in it whole. */
    sdl_layout_size(platform, &layout_w, &layout_h);
    ClientScale_Present(&platform->client_scale, layout_w, layout_h, window_w, window_h, &present);
    { static int pw,ph,ox,oy,ow,oh,lw,lh,aw,ah; if(getenv("TORIRS_PROBE") && (pw!=present.render_w||ph!=present.render_h||ox!=present.output.x||oy!=present.output.y||ow!=present.output.w||oh!=present.output.h||lw!=layout_w||lh!=layout_h||aw!=window_w||ah!=window_h)){pw=present.render_w;ph=present.render_h;ox=present.output.x;oy=present.output.y;ow=present.output.w;oh=present.output.h;lw=layout_w;lh=layout_h;aw=window_w;ah=window_h; fprintf(stderr,"PROBE soft layout %dx%d area %dx%d -> render %dx%d output %d,%d %dx%d tex %dx%d\n",lw,lh,aw,ah,pw,ph,ox,oy,ow,oh,platform->width,platform->height);} }
    dst.x = present.output.x;
    title = PlatformWindow_TitleBarPixels(platform, &title_dst.w, &title_dst.h, &title_serial);
    dst.y = present.output.y + title_dst.h;
    dst.w = present.output.w;
    dst.h = present.output.h;

    /* When the letterbox fills the output, RenderCopy overwrites every pixel —
     * skip the clear (and the software-renderer SDL_FillRect4 it becomes under
     * the headless harness). */
    if( platform->chrome_open || platform->chrome_rail_visible || dst.x != 0 || dst.y != 0 ||
        dst.w != window_w || dst.h != window_h )
    {
        SDL_SetRenderDrawColor(platform->renderer, 0, 0, 0, 255);
        SDL_RenderClear(platform->renderer);
    }
    SDL_RenderCopy(platform->renderer, platform->texture, NULL, &dst);
    if( title )
    {
        if( platform->title_texture && platform->title_texture_serial != title_serial )
        {
            SDL_DestroyTexture(platform->title_texture);
            platform->title_texture = NULL;
        }
        if( !platform->title_texture )
        {
            platform->title_texture = SDL_CreateTexture(
                platform->renderer,
                SDL_PIXELFORMAT_ARGB8888,
                SDL_TEXTUREACCESS_STATIC,
                title_dst.w,
                title_dst.h);
            if( platform->title_texture )
                SDL_UpdateTexture(
                    platform->title_texture, NULL, title, title_dst.w * (int)sizeof(*title));
            else
                fprintf(stderr, "title bar texture: %s\n", SDL_GetError());
            platform->title_texture_serial = title_serial;
        }
        if( platform->title_texture )
            SDL_RenderCopy(platform->renderer, platform->title_texture, NULL, &title_dst);
    }
#if !defined(__APPLE__)
    if( (platform->chrome_open || platform->chrome_rail_visible) &&
        platform->chrome_texture && pane_w > 0 )
    {
        chrome_dst.x = window_w;
        chrome_dst.y = 0;
        chrome_dst.w = pane_w;
        chrome_dst.h = window_h;
        SDL_RenderCopy(platform->renderer, platform->chrome_texture, NULL, &chrome_dst);
    }
#else
    (void)chrome_dst;
#endif
    /* The PRESENTED frame to a BMP -- bars, placement and filter exactly as
     * the window shows them; TORIRS_EXIT_BMP cannot, it re-renders the canvas
     * before anything is placed. Two askers, one read-back:
     *
     *   PlatformWindow_RequestCapture(path)   this present, every time it is
     *                                         asked (the agent server's `shot`)
     *   TORIRS_PRESENT_BMP=path               once, after
     *                                         TORIRS_PRESENT_BMP_FRAME presents
     *                                         (default 60)
     *
     * A present both ask of writes both files. */
    {
        static long presents;
        static int written;
        char const* env_path = getenv("TORIRS_PRESENT_BMP");
        long const at = getenv("TORIRS_PRESENT_BMP_FRAME") ? atol(getenv("TORIRS_PRESENT_BMP_FRAME")) : 60;
        int const env_due = env_path && env_path[0] && !written && ++presents >= at;

        if( env_due || platform->capture_path[0] )
        {
            int out_w = 0;
            int out_h = 0;
            int* shot;
            void bmp_write_file(const char* filename, int* px, int w, int h);

            SDL_GetRendererOutputSize(platform->renderer, &out_w, &out_h);
            shot = ToriMem_Alloc(ToriMem_Process(), (size_t)out_w * (size_t)out_h * sizeof(int));
            if( SDL_RenderReadPixels(
                    platform->renderer, NULL, SDL_PIXELFORMAT_ARGB8888, shot, out_w * (int)sizeof(int)) == 0 )
            {
                if( env_due )
                {
                    bmp_write_file(env_path, shot, out_w, out_h);
                    fprintf(stderr, "present_bmp: wrote %s (%dx%d, frame at %d,%d %dx%d)\n", env_path, out_w,
                        out_h, dst.x, dst.y, dst.w, dst.h);
                }
                if( platform->capture_path[0] )
                    bmp_write_file(platform->capture_path, shot, out_w, out_h);
            }
            else
                fprintf(stderr, "present_bmp: SDL_RenderReadPixels failed: %s\n", SDL_GetError());
            ToriMem_Free(ToriMem_Process(), shot);
            if( env_due )
                written = 1;
            /* Served or failed, the request is spent: whoever asked sees no
             * file and asks again, rather than every later present retrying. */
            platform->capture_path[0] = '\0';
        }
    }
    sdl_present_timed(platform);
    /* Software already uploaded and composited the retained chrome texture in
     * this present. GL clears the same latch through ChromeTakeDirty. */
    platform->chrome_dirty = false;
}

/* The agent server's `shot` (docs/AGENT_API.md). The software present reads
 * the frame back from the SDL renderer just before it is shown
 * (PlatformWindow_Present, beside TORIRS_PRESENT_BMP), so this only leaves
 * the path for it. A GL window's frame is the GL renderer's and never passes
 * through that present: refused, rather than armed for a present that will
 * not come. */
bool
PlatformWindow_RequestCapture(struct PlatformWindow* platform, char const* path)
{
    assert(platform);
    assert(path);
    assert(path[0]);
    if( platform->use_opengl || !platform->renderer )
    {
        fprintf(stderr, "capture: this window presents through OpenGL, which the window cannot read back\n");
        return false;
    }
    if( strlen(path) >= sizeof(platform->capture_path) )
    {
        fprintf(stderr, "capture: the path is over %d bytes\n", (int)sizeof(platform->capture_path) - 1);
        return false;
    }
    snprintf(platform->capture_path, sizeof(platform->capture_path), "%s", path);
    return true;
}

void
PlatformWindow_PresentGL(struct PlatformWindow* platform)
{
    assert(platform);
    assert(platform->use_opengl);
    assert(platform->window);
    {
        uint64_t const before = sdl_swap_debug_begin();
        SDL_GL_SwapWindow(platform->window);
        sdl_swap_debug_end(before);
    }
}

/*
 * The software present's SDL renderer, streaming texture and pixel buffer, at
 * the buffer size the window already holds. Shared by the switch below; Init
 * builds the same three inline because it also has a window to fail on.
 */
static bool
sdl_software_present_create(struct PlatformWindow* platform)
{
    size_t pixel_count;

    assert(platform);
    assert(platform->window);
    assert(!platform->renderer);
    assert(!platform->texture);
    assert(!platform->pixels);
    assert(platform->width > 0);
    assert(platform->height > 0);

#if defined(TORIRS_HAVE_GL3) && !defined(TORIRS_PLATFORM_WEB)
    sdl_gl_software_attributes();
#endif
    platform->renderer = SDL_CreateRenderer(platform->window, -1, SDL_RENDERER_ACCELERATED);
    if( !platform->renderer )
        platform->renderer = SDL_CreateRenderer(platform->window, -1, 0);
    if( !platform->renderer )
    {
        fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return false;
    }
    platform->texture = SDL_CreateTexture(
        platform->renderer,
        SDL_PIXELFORMAT_ARGB8888,
        SDL_TEXTUREACCESS_STREAMING,
        platform->width,
        platform->height);
    if( !platform->texture )
    {
        fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
        SDL_DestroyRenderer(platform->renderer);
        platform->renderer = NULL;
        return false;
    }
    SDL_SetTextureScaleMode(
        platform->texture, sdl_output_filter(platform->client_scale.output_filter));
    pixel_count = (size_t)platform->width * (size_t)platform->height;
    platform->pixels = ToriMem_Calloc(ToriMem_Process(), pixel_count, sizeof(int));
    return true;
}

/*
 * Give the window back its GL flag.
 *
 * SDL's Metal renderer RECREATES a GL window as a Metal one, and SDL offers no
 * call to go back -- except its own GL renderer, which recreates the window as
 * a GL one for the same reason. So one is made and freed at once: the window
 * keeps its position, size and minimum size through it (SDL restates them),
 * though on macOS it may be a new NSWindow, which is why the plugin browser is
 * reattached after a switch.
 */
static bool
sdl_make_gl_window(struct PlatformWindow* platform)
{
    char previous_driver[64] = "";
    char const* hint;
    SDL_Renderer* renderer;

    assert(platform);
    assert(platform->window);
    assert(!platform->renderer);
    if( SDL_GetWindowFlags(platform->window) & SDL_WINDOW_OPENGL )
        return true;
    hint = SDL_GetHint(SDL_HINT_RENDER_DRIVER);
    if( hint )
        snprintf(previous_driver, sizeof(previous_driver), "%s", hint);
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "opengl");
    sdl_gl_software_attributes();
    renderer = SDL_CreateRenderer(platform->window, -1, 0);
    SDL_SetHint(SDL_HINT_RENDER_DRIVER, hint ? previous_driver : NULL);
    if( !renderer )
    {
        fprintf(stderr, "renderer switch: no GL window: %s\n", SDL_GetError());
        return false;
    }
    SDL_DestroyRenderer(renderer);
    return (SDL_GetWindowFlags(platform->window) & SDL_WINDOW_OPENGL) != 0;
}

static void
sdl_software_present_destroy(struct PlatformWindow* platform)
{
    assert(platform);
    if( platform->title_texture )
    {
        SDL_DestroyTexture(platform->title_texture);
        platform->title_texture = NULL;
    }
    /* The chrome pane's texture belongs to the renderer; its pixels do not,
     * and survive for the next present to upload. */
    if( platform->chrome_texture )
    {
        SDL_DestroyTexture(platform->chrome_texture);
        platform->chrome_texture = NULL;
    }
    if( platform->texture )
    {
        SDL_DestroyTexture(platform->texture);
        platform->texture = NULL;
    }
    if( platform->renderer )
    {
        SDL_DestroyRenderer(platform->renderer);
        platform->renderer = NULL;
    }
    ToriMem_Free(ToriMem_Process(), platform->pixels);
    platform->pixels = NULL;
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * Put a fresh <canvas> where the old one stood.
 *
 * Two browser rules make the old element unusable for the other present. A
 * canvas keeps the context it first handed out -- getContext with different
 * attributes returns that same context, so the GL renderer's depth buffer
 * could never be added to the one SDL's renderer made. And emscripten's
 * GL.deleteContext strips EVERY JS handler from its canvas, SDL's mouse and
 * keyboard handlers included, so a switch on the same element leaves a client
 * that draws and takes no input.
 *
 * The clone carries the id, classes, inline style and attribute handlers, so
 * the stylesheet and `#canvas` lookups see the same element they always did.
 * The page's own JS references are moved by the event.
 */
// clang-format off
EM_JS(void, web_canvas_replace, (void), {
    var previous = Module['canvas'];
    var fresh = previous.cloneNode(false);
    var focused = document.activeElement === previous;
    previous.parentNode.replaceChild(fresh, previous);
    Module['canvas'] = fresh;
    if (focused)
        fresh.focus();
    window.dispatchEvent(new CustomEvent('torirs-canvas-replaced',
        { detail: { canvas: fresh, previous: previous } }));
});

/* Does the canvas still carry SDL's input handlers? A GL renderer's context
 * delete strips them (GL.deleteContext -> JSEvents.removeAllHandlersOnTarget)
 * even when the renderer that follows presents the same way. */
EM_JS(int, web_canvas_listening, (void), {
    var canvas = Module['canvas'];
    return JSEvents.eventHandlers.some(function(handler) { return handler.target === canvas; }) ? 1 : 0;
});
// clang-format on

/*
 * Put the new window back at the size the old one had.
 *
 * SDL's emscripten video sizes a RESIZABLE window from the canvas's CSS box
 * when it is created, and that box includes the page's 1px border: every
 * switch otherwise grew the backbuffer by two pixels on each axis and the
 * frame was resampled into a canvas that no longer matched it.
 */
static void
sdl_web_restore_size(SDL_Window* window, int point_w, int point_h)
{
    int now_w = 0;
    int now_h = 0;

    assert(window);
    SDL_GetWindowSize(window, &now_w, &now_h);
    if( now_w != point_w || now_h != point_h )
        SDL_SetWindowSize(window, point_w, point_h);
}

/*
 * The browser's renderer switch: a new SDL window on a new canvas.
 *
 * The desktop keeps its window and changes how it presents; here the window is
 * what binds the canvas (SDL's emscripten video resolves `#canvas` and
 * registers its input handlers when the window is CREATED), so it is made
 * again after the element is replaced. The live present is already gone on
 * the way in: the GL renderer deleted its context before this, and the
 * software present is destroyed below.
 *
 * @return false when a GL window could not be made; the window then presents
 * in software, which always can.
 */
static bool
sdl_web_recreate_window(struct PlatformWindow* platform, bool want_gl)
{
    char title[256];
    Uint32 flags;
    int point_w = 0;
    int point_h = 0;

    assert(platform);
    assert(platform->window);
    sdl_software_present_destroy(platform);
    SDL_GetWindowSize(platform->window, &point_w, &point_h);
    flags = SDL_GetWindowFlags(platform->window) & (SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    snprintf(title, sizeof(title), "%s", SDL_GetWindowTitle(platform->window));
    SDL_DestroyWindow(platform->window);
    platform->window = NULL;
    platform->use_opengl = false;

    web_canvas_replace();

    if( want_gl )
    {
        sdl_gl_context_attributes();
        sdl_gl_surface_attributes();
        platform->window = SDL_CreateWindow(
            title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, point_w, point_h,
            flags | SDL_WINDOW_OPENGL | SDL_WINDOW_SHOWN);
        if( platform->window )
        {
            sdl_web_restore_size(platform->window, point_w, point_h);
            platform->use_opengl = true;
            sdl_drawable_size(platform, &platform->width, &platform->height);
            return true;
        }
        fprintf(stderr, "renderer switch: no WebGL window: %s\n", SDL_GetError());
    }

    platform->window = SDL_CreateWindow(
        title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED, point_w, point_h,
        flags | SDL_WINDOW_SHOWN);
    assert(platform->window);
    sdl_web_restore_size(platform->window, point_w, point_h);
    /* Pixels, as Init takes them: the present's buffer is sized from these. */
    SDL_GetWindowSizeInPixels(platform->window, &platform->width, &platform->height);
    {
        bool const software = sdl_software_present_create(platform);
        assert(software);
        (void)software;
    }
    /* Again: SDL's renderer on this backend is its GLES2 one, which recreates
     * the window with the GL flag and so measures the CSS box a second time. */
    sdl_web_restore_size(platform->window, point_w, point_h);
    return !want_gl;
}
#endif

bool
PlatformWindow_PresentAvailable(
    struct PlatformWindow const* platform,
    enum PlatformPresent present)
{
    assert(platform);
    assert(platform->window);
#if defined(TORIRS_PLATFORM_WEB)
    /* Either, by replacing the canvas (sdl_web_recreate_window). Whether this
     * browser has WebGL at all is learned by trying: a refused context fails
     * the switch and the renderer switch falls back. */
    (void)platform;
    return present != PLATFORM_PRESENT_NATIVE;
#else
    switch( present )
    {
    case PLATFORM_PRESENT_SOFTWARE:
        return true;
    case PLATFORM_PRESENT_GL:
        return platform->gl_capable;
    case PLATFORM_PRESENT_NATIVE:
        return false;
    }
    assert(0 && "unknown PlatformPresent");
    return false;
#endif
}

/* This window moves between presents live, or not at all: no host here starts
 * a client over (platform_window.h). */
bool
PlatformWindow_PresentOnRestart(
    struct PlatformWindow const* p,
    enum PlatformPresent present)
{
    assert(p);
    (void)p;
    (void)present;
    return false;
}

bool
PlatformWindow_RequestRestart(
    struct PlatformWindow* p,
    char const* const* args,
    int count)
{
    assert(p);
    assert(count >= 0);
    (void)p;
    (void)args;
    (void)count;
    return false;
}

bool
PlatformWindow_SetPresent(
    struct PlatformWindow* platform,
    enum PlatformPresent present)
{
    bool const want_gl = present == PLATFORM_PRESENT_GL;

    assert(platform);
    assert(platform->window);
    assert(present != PLATFORM_PRESENT_NATIVE);
#if defined(TORIRS_PLATFORM_WEB)
    /* The same present is only kept while its canvas still takes input: one
     * GL renderer replacing another must still move to a fresh canvas. */
    if( want_gl == platform->use_opengl && web_canvas_listening() )
        return true;
#else
    if( want_gl == platform->use_opengl )
        return true;
#endif
    if( !PlatformWindow_PresentAvailable(platform, present) )
        return false;

#if defined(TORIRS_PLATFORM_WEB)
    if( !sdl_web_recreate_window(platform, want_gl) )
        return false;
    sdl_refresh_pixel_density(platform);
    return true;
#endif
    if( want_gl )
    {
        sdl_software_present_destroy(platform);
        if( !sdl_make_gl_window(platform) )
        {
            bool const restored = sdl_software_present_create(platform);
            assert(restored);
            (void)restored;
            return false;
        }
        sdl_gl_context_attributes();
        platform->use_opengl = true;
    }
    else
    {
        /* The GL renderer has already deleted its context: GL and SDL's
         * renderer are never live on the window together. */
        platform->use_opengl = false;
        if( !sdl_software_present_create(platform) )
        {
            platform->use_opengl = true;
            return false;
        }
#if !defined(__APPLE__)
        /* A pane that was open under GL gets its texture back now rather than
         * at its next resize, or it would stay blank until one. Its pixels
         * are kept: the chrome does not redraw a page that has not changed. */
        if( platform->chrome_pixels && platform->chrome_width > 0 && platform->chrome_height > 0 )
        {
            platform->chrome_texture = SDL_CreateTexture(
                platform->renderer,
                SDL_PIXELFORMAT_ARGB8888,
                SDL_TEXTUREACCESS_STREAMING,
                platform->chrome_width,
                platform->chrome_height);
            if( platform->chrome_texture )
            {
                SDL_SetTextureScaleMode(platform->chrome_texture, SDL_ScaleModeNearest);
                PlatformWindow_ChromePresent(platform);
            }
            else
                fprintf(stderr, "attached chrome texture: %s\n", SDL_GetError());
        }
#endif
    }
    sdl_title_apply(platform);
    sdl_refresh_pixel_density(platform);
#if defined(__APPLE__)
    /* Belt and braces: if SDL did replace the native window, the plugin
     * browser's child window is still ordered on the old one. */
    PlatformMacPluginBrowser_Reattach(platform);
#endif
    return true;
}

uint64_t
PlatformWindow_Ticks64(void)
{
    return SDL_GetTicks64();
}

/*
 * On the web lane the microsecond clock is performance.now()
 * (emscripten_get_now), not SDL's performance counter.
 *
 * SDL's unix timer asks for CLOCK_MONOTONIC_RAW, which emscripten's
 * clock_gettime refuses (EINVAL: only the four WASI clocks exist), so SDL falls
 * back to gettimeofday -- Date.now(): whole milliseconds of WALL time, which
 * can step backwards. Every microsecond reading on this lane was a millisecond
 * one: the load queue's compute check read a 3-4 ms step as 4.00 ms and
 * aborted a strict boot (pf_web_run, 2026-11-19), and a background slice, a
 * slow-task time or the vsync-bounded slack could only be cut on a
 * millisecond. performance.now() is monotonic and 100 us or finer. The
 * origin moves (navigation start, where SDL's was the Unix epoch); nothing
 * compares this clock with another one.
 */
uint64_t
PlatformWindow_TicksUs(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    return (uint64_t)(emscripten_get_now() * 1000.0);
#else
    uint64_t const frequency = SDL_GetPerformanceFrequency();
    uint64_t const counter = SDL_GetPerformanceCounter();

    if( frequency == 0 )
        return SDL_GetTicks64() * 1000u;
    /* Split before multiplying: the counter is ticks since boot, and a direct
     * counter*1000000 overflows 64 bits after a few days of uptime on a
     * nanosecond-resolution clock even though the microsecond result fits. */
    return (counter / frequency) * 1000000u + (counter % frequency) * 1000000u / frequency;
#endif
}

#if defined(TORIRS_PLATFORM_WEB)
/*
 * The page's hidden time, kept in JS: a listener of its own (addEventListener
 * leaves main_web.c's emscripten handler in place), installed on the first
 * reading. Date.now() is wall time, so it keeps counting while a phone is
 * locked or the machine sleeps; a step of the system clock backwards adds
 * nothing.
 */
EM_JS(double, platform_web_hidden_total_ms, (void), {
    var s = Module.__torirsHidden;
    if( !s )
    {
        s = Module.__torirsHidden = { total : 0, since : document.hidden ? Date.now() : -1 };
        document.addEventListener('visibilitychange', function() {
            if( document.hidden )
            {
                if( s.since < 0 )
                    s.since = Date.now();
            }
            else if( s.since >= 0 )
            {
                var d = Date.now() - s.since;
                if( d > 0 )
                    s.total += d;
                s.since = -1;
            }
        });
    }
    return s.total;
});
#endif

uint64_t
PlatformWindow_AsleepMs(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    return (uint64_t)platform_web_hidden_total_ms();
#elif defined(__APPLE__)
    uint64_t const awake_or_asleep = clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW);
    uint64_t const awake = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);

    return awake_or_asleep > awake ? (awake_or_asleep - awake) / 1000000u : 0;
#elif defined(__linux__)
    struct timespec boot;
    struct timespec mono;
    int rc = clock_gettime(CLOCK_BOOTTIME, &boot);

    assert(rc == 0);
    rc = clock_gettime(CLOCK_MONOTONIC, &mono);
    assert(rc == 0);
    (void)rc;
    {
        uint64_t const boot_ms = (uint64_t)boot.tv_sec * 1000u + (uint64_t)(boot.tv_nsec / 1000000);
        uint64_t const mono_ms = (uint64_t)mono.tv_sec * 1000u + (uint64_t)(mono.tv_nsec / 1000000);
        return boot_ms > mono_ms ? boot_ms - mono_ms : 0;
    }
#else
    return 0;
#endif
}

uint64_t
PlatformWindow_ThreadCpuUs(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    /* One thread and no processor clock in the browser. */
    return PlatformWindow_TicksUs();
#else
    struct timespec ts;
    int const rc = clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);

    assert(rc == 0);
    (void)rc;
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)(ts.tv_nsec / 1000);
#endif
}

int
PlatformWindow_ThreadCpuIsWall(void)
{
#if defined(TORIRS_PLATFORM_WEB)
    return 1;
#else
    return 0;
#endif
}

void
PlatformWindow_SleepUntil(uint64_t deadline_ms)
{
    for( ;; )
    {
        uint64_t now = SDL_GetTicks64();
        uint64_t remaining;
        uint32_t delay;
        if( now >= deadline_ms )
            return;
        remaining = deadline_ms - now;
        delay = remaining > UINT32_MAX ? UINT32_MAX : (uint32_t)remaining;
        SDL_Delay(delay);
    }
}
