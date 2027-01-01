#ifndef SRC_PLATFORM_PLATFORM_WINDOW_H
#define SRC_PLATFORM_PLATFORM_WINDOW_H

#include <stdbool.h>
#include <stdint.h>

struct PlatformWindow;
struct ToriRS_CmdBus;
struct ClientScaleSettings;

/* The GL window handle, opaque and windowing-library-free.
 * @see platform/platform_gl_context.h. */
#include "platform/platform_gl_context.h"
/* ToriRS_TouchOverlayFn, for the gesture seam below. The touch header is
 * policy and two integers deep -- it pulls in nothing. */
#include "input/torirs_touch.h"
#include "platform/platform_credential_form.h"

struct PlatformWindow*
PlatformWindow_New(void);

bool
PlatformWindow_Init(
    struct PlatformWindow* platform,
    int width,
    int height,
    char const* title);

/** Create an SDL OpenGL window (no CPU pixel buffer / SDL_Renderer).
 *  macOS: GL 3.2 core + forward-compatible; elsewhere: GL 3.3 core. */
bool
PlatformWindow_InitForOpenGL3(
    struct PlatformWindow* platform,
    int width,
    int height,
    char const* title);

/**
 * The window a GL context is made on, as the neutral handle the renderers take.
 *
 * On the SDL lanes this IS the SDL_Window; on Android it is a token the EGL
 * backend resolves for itself. Either way nothing above platform/ dereferences
 * it -- it is passed straight to ToriPlatformSDL2_Renderer_GL3_Init and from there only back into
 * platform_gl_context.h.
 */
ToriPlatform_GLWindow*
PlatformWindow_GLWindow(struct PlatformWindow* platform);

/** Return the platform's native window handle without exposing OS headers.
 *  The SDL-free Win32 backend returns its HWND as a void pointer. */
void*
PlatformWindow_NativeWindowHandle(struct PlatformWindow* platform);

/* ---- the auxiliary window -------------------------------------------------
 *
 * ONE extra window, optional, and never a render target: it exists for chrome a
 * user may want beside the game rather than on top of it -- the plugin window,
 * today. The game's own window is untouched, which is what keeps the D3D9
 * contract ("consumes the existing HWND; must not create a second window",
 * docs/platform_quirks.md WINDOWS-HOST-001) true: nothing here ever hosts a
 * renderer.
 *
 * A backend that cannot provide one says so by returning false from Open, and
 * the caller falls back to drawing the same chrome in the game canvas. That is
 * the whole reason this is a small, refusable API rather than a general
 * multi-window layer: exactly one caller wants it, and every platform is
 * allowed to decline.
 *
 * Input from it arrives on the SAME command bus as the game's, tagged with the
 * aux window so the drain can tell them apart. Sharing the bus is deliberate:
 * record/replay, and the headless input simulator, then cover the second window
 * with no machinery of their own.
 */

/**
 * A frame of the aux window's input, in ITS coordinates.
 *
 * The platform's own POD rather than the chrome executor's, because platform/
 * sits below ui/ and must not include it -- the same reason the plugin
 * contract restates key codes instead of including the input header. The
 * executor copies across, and the two are three ints and a string apart.
 */
struct PlatformWindow_AuxInput
{
    /*
     * The pointer in the SURFACE's pixels, not in SDL's points.
     *
     * The chrome that reads this laid its panels out in the surface, at a scale
     * the display's density chose, so that is the only space these can be in.
     * The conversion happens in the pump, where the window's two sizes are
     * known. @see aux_point_to_pixel.
     */
    int mouse_x;
    int mouse_y;
    int mouse_down;
    int mouse_up;
    int wheel;
    /** Printable bytes typed this frame, NUL-terminated. */
    char text[32];
    /** SDL scancode-derived editing key, or 0. @see PlatformWindow_AuxEditKey. */
    int edit_key;
    int resized;
    /** The new surface size, in PIXELS -- the drawable, not the points SDL's
     *  own resize event carries. Feed it straight to PlatformWindow_AuxResize. */
    int width;
    int height;
};

/**
 * Editing keys the aux window reports, spelled here so ui/ and platform/ can
 * agree without either including the other. Values match enum ToriRSChromeKey,
 * which a _Static_assert in the executor pins.
 */
enum PlatformWindow_AuxEditKey
{
    PLATFORM_AUX_KEY_NONE = 0,
    PLATFORM_AUX_KEY_BACKSPACE,
    PLATFORM_AUX_KEY_DELETE,
    PLATFORM_AUX_KEY_LEFT,
    PLATFORM_AUX_KEY_RIGHT,
    PLATFORM_AUX_KEY_HOME,
    PLATFORM_AUX_KEY_END,
    PLATFORM_AUX_KEY_ENTER,
    PLATFORM_AUX_KEY_ESCAPE,
    /* Appended, and appended in ui/'s order: the two enums are pinned value
     * for value, so inserting either of these beside LEFT/RIGHT -- where they
     * belong by meaning -- would renumber every key after it on both sides. */
    PLATFORM_AUX_KEY_UP,
    PLATFORM_AUX_KEY_DOWN
};

/**
 * Take the aux window's accumulated gesture. @return true when there was one.
 *
 * Coalesced by the pump rather than queued: a settings form cares where the
 * pointer ended up and whether a button went down, not about the path it took.
 * Draining clears the EDGES (press, release, wheel, typed text) but keeps the
 * position, because a pointer that stopped moving is still where it was.
 */
bool
PlatformWindow_AuxTakeInput(struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out);

/**
 * Open the aux window at `width` x `height` POINTS.
 *
 * Points, because the size asked for is a physical one -- how big the window
 * should be on a desk. Its SURFACE comes up at the drawable, which on a
 * HighDPI display is a multiple of that; ask PlatformWindow_AuxWidth/Height for
 * the size anything drawing into it must use.
 *
 * @return false when this backend has none.
 */
bool
PlatformWindow_AuxOpen(struct PlatformWindow* platform, int width, int height, char const* title);

/** Close it. Safe when it was never opened. */
void
PlatformWindow_AuxClose(struct PlatformWindow* platform);

/** Is it up? */
bool
PlatformWindow_AuxIsOpen(struct PlatformWindow const* platform);

/** Its ARGB staging buffer, or NULL when closed. Width * height ints. */
int*
PlatformWindow_AuxPixels(struct PlatformWindow* platform);

/** The SURFACE's size, in pixels -- the space its contents are laid out and
 *  rasterised in, and the space every gesture above is reported in. Not the
 *  window's size in points, which on a HighDPI display is smaller. */
int
PlatformWindow_AuxWidth(struct PlatformWindow const* platform);
int
PlatformWindow_AuxHeight(struct PlatformWindow const* platform);

/** Resize the aux surface, in PIXELS. @return false when it could not be
 *  resized. */
bool
PlatformWindow_AuxResize(struct PlatformWindow* platform, int width, int height);

/** Push the staging buffer to the aux window. */
void
PlatformWindow_AuxPresent(struct PlatformWindow* platform);

/**
 * Did the user close the aux window since the last ask? Clears the flag.
 *
 * A latch rather than an event, because the one thing a caller does with it is
 * take its own chrome down -- and a close that arrived on a frame nobody asked
 * would otherwise be lost, leaving a window the OS has destroyed still being
 * drawn into.
 */
bool
PlatformWindow_AuxTakeCloseRequest(struct PlatformWindow* platform);

/* ---- plugin chrome attached to the main application window --------------
 *
 * The production plugin shell prefers these over PlatformWindow_Aux*. There
 * is still exactly one top-level application window: opening reserves a pane
 * at its trailing edge and, where the window manager accepts it, grows the
 * client area so the game presentation keeps its previous size. A platform
 * that cannot compose an attached region returns false; the host then uses
 * its exclusive in-window browser fallback, never an in-game overlay.
 *
 * Growth is a courtesy, not a contract. The window is never resized while
 * it is maximised or fullscreen (a programmatic resize would un-maximise it),
 * nor widened past the edge of the display it sits on (the page would hang
 * off the screen) -- though a frame that would overhang by less than the
 * room on its left slides left by exactly that much and grows. Otherwise
 * the pane opens inside the current frame and the game area gives up the
 * width; when that would take the game area below its floor the window first
 * takes what room the display still has. It never hangs off the display: the
 * rail has the button that closes the page. Close gives back exactly what was
 * grown and never moves the window, so a pane that never grew the window
 * never shrinks it either.
 *
 * Sizes and input are in the attached pane's DRAWABLE pixels. `width` passed
 * to Open is in window points, matching AuxOpen and making it a physical desk
 * size on HighDPI displays.
 */

/** Expand the selected page beside the permanent rail. `width` is the page
 * width in window points; the backend adds its fixed rail allocation. Calling
 * this again while open updates that page width without replacing the browser. */
bool
PlatformWindow_ChromeOpen(
    struct PlatformWindow* platform, int width, int height, char const* title);

/** Materialise only the permanent trailing rail. Valid before any page
 * executor begins; grows the one main window exactly once. */
bool PlatformWindow_ChromeRailOpen(
    struct PlatformWindow* platform, int width, char const* title);

/**
 * Take the rail away, or give it back, without touching an open page.
 *
 * A hidden rail takes no points: a
 * RailOpen while hidden only remembers its width, a page opens at its own
 * width alone, and Close leaves nothing behind. Hiding a rail that grew the
 * window gives that growth back; hiding it beside an open page gives its
 * points to the game area instead, so the window does not move. Showing it
 * again re-opens a rail that was asked for.
 */
void PlatformWindow_ChromeSetRailHidden(struct PlatformWindow* platform, bool hidden);

/** What PlatformWindow_ChromeSetRailHidden last set. */
bool PlatformWindow_ChromeRailHidden(struct PlatformWindow const* platform);

/** Resize only the attached page portion, preserving the fixed rail and the
 * game width. Used when a newly selected plugin has another preferred width. */
bool PlatformWindow_ChromeSetPageWidth(
    struct PlatformWindow* platform, int page_width);

/** Collapse the page while retaining the small in-window rail and remembered
 * launcher. Reopening expands the same surface; final PlatformWindow_Free
 * removes the rail with the application window. */
void
PlatformWindow_ChromeClose(struct PlatformWindow* platform);

bool
PlatformWindow_ChromeIsOpen(struct PlatformWindow const* platform);

int*
PlatformWindow_ChromePixels(struct PlatformWindow* platform);

int
PlatformWindow_ChromeWidth(struct PlatformWindow const* platform);

int
PlatformWindow_ChromeHeight(struct PlatformWindow const* platform);

/** Drawable width occupied by the far-right rail, and by the page left of it. */
int PlatformWindow_ChromeRailWidth(struct PlatformWindow const* platform);
int PlatformWindow_ChromePageWidth(struct PlatformWindow const* platform);

bool
PlatformWindow_ChromeResize(struct PlatformWindow* platform, int width, int height);

void
PlatformWindow_ChromePresent(struct PlatformWindow* platform);

/** Was the retained pane texture changed since the last take? Clears the
 * dirty latch. GPU hosts use this to upload only changed pixels while still
 * compositing the retained texture every frame. */
bool
PlatformWindow_ChromeTakeDirty(struct PlatformWindow* platform);

/** Non-consuming dirty probe used to schedule a GL frame for rail-only hover
 * or metadata changes. */
bool PlatformWindow_ChromeIsDirty(struct PlatformWindow const* platform);

bool
PlatformWindow_ChromeTakeInput(
    struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out);

/* ---- local plugin-browser bundle transport -----------------------------
 *
 * Implemented by hosts which present plugin chrome through one embedded
 * browser control. The semantic executor is deliberately platform-neutral:
 * WebView2, MSHTML and WKWebView consume the same copied JSON and
 * relative bitmap URLs.
 */
bool PlatformWindow_PluginBrowserEnsure(struct PlatformWindow* platform);
bool PlatformWindow_PluginBrowserReady(struct PlatformWindow const* platform);
bool PlatformWindow_PluginBrowserFailed(struct PlatformWindow const* platform);
bool PlatformWindow_PluginBrowserSend(
    struct PlatformWindow* platform, char const* json);
/** Consume a send accepted into an asynchronous backend queue but lost later. */
bool PlatformWindow_PluginBrowserTakeSendFailure(struct PlatformWindow* platform);
int PlatformWindow_PluginBrowserPoll(
    struct PlatformWindow* platform, char* out_json, int capacity);
bool PlatformWindow_PluginBrowserBitmapUrl(
    struct PlatformWindow* platform,
    char const* cache_key,
    uint32_t revision,
    uint32_t const* argb,
    int width,
    int height,
    char* out_url,
    int capacity);

/*
 * The page's pop-out window.
 *
 * The rail stays beside the game; the PAGE can move into a top-level window of
 * its own. The host opens a second document of the same bundle there
 * (modern.html#page, which draws no rail) and, while it is open, delivers every
 * envelope PluginBrowserSend is given to BOTH documents: each knows from
 * `page.popout` which of them holds the page. Their messages come back on the
 * one PluginBrowserPoll queue, the page view's stamped `"view":"page"`.
 *
 * The user closing that window is reported on the same queue, as the protocol
 * message a dock button would have sent: {"protocol":1,"type":"page.popout",
 * "popout":false}. The executor answers it with PopOut(false), which is what
 * actually takes the window down.
 */

/** Can this host open the pop-out window at all? XP's MSHTML cannot. */
bool PlatformWindow_PluginBrowserCanPopOut(struct PlatformWindow const* platform);

/** Open the pop-out window (or, while it is open, retitle it) with `out`;
 *  take it down without. @return false when it could not be opened. */
bool PlatformWindow_PluginBrowserPopOut(
    struct PlatformWindow* platform, bool out, char const* title);

/** Raw rail-local pointer/wheel input, available collapsed and expanded. It is
 * a separate queue so rail events can reach neither page hit-testing nor the
 * game's command bus. */
bool PlatformWindow_ChromeTakeRailInput(
    struct PlatformWindow* platform, struct PlatformWindow_AuxInput* out);

/* ---- borderless windows, dragged by what is drawn in them -----------------
 *
 * Taking the OS frame off a window takes four things with it: the title bar
 * that moved it, the border that resized it, the buttons that minimised and
 * closed it, and the double-click that zoomed it. A window that hides its frame
 * has to answer for all of them, and the one this API covers is the first two:
 * the WM is told, per point, whether that pixel moves the window or resizes it
 * from an edge.
 *
 * Answering is a callback rather than a rectangle handed over once, because the
 * chrome that provides the handle is laid out every frame and moves whenever
 * the window is resized or a panel rebuilt. Answering is a callback into
 * PUBLISHED GEOMETRY rather than into a live model, because of when it runs:
 * SDL asks while it is deciding what a mouse press even is, from inside the
 * event pump, so the provider must be a cheap point test against a snapshot and
 * must not walk anything the frame thread mutates.
 *
 * The cost of a draggable region is that it SWALLOWS the press that begins the
 * drag -- the application is never told about a mouse-down there. Whatever
 * draws the handle therefore has to exclude every control inside it, or those
 * controls silently stop being clickable.
 */

/**
 * Does this point drag the window? Asked in the window's own CONTENT
 * coordinates -- canvas pixels for the game window (the letterbox is already
 * undone).
 *
 * @return non-zero to move the window, zero to let the press through.
 */
typedef int (*PlatformWindow_DragHandleFn)(void* user, int x, int y);

/**
 * Where the game window may be grabbed. NULL clears it, which is a legitimate
 * state: a borderless window whose chrome has no handle this frame is dragged
 * from nowhere but its resize edges.
 */
void
PlatformWindow_SetDragHandleProvider(
    struct PlatformWindow* platform, PlatformWindow_DragHandleFn fn, void* user);

/** The same, for the aux window. Survives the window itself being closed and
 *  reopened, so a caller sets it once. */
void
PlatformWindow_AuxSetDragHandleProvider(
    struct PlatformWindow* platform, PlatformWindow_DragHandleFn fn, void* user);

/**
 * Take the OS frame off the game window, or give it back.
 * @return true when the window ended up in the state asked for.
 *
 * REFUSES to go borderless on a video driver with no hit test, and says so on
 * stderr. Every way a user has of moving or resizing a window goes through
 * either the frame or the hit test; a driver with neither leaves a window
 * pinned where it opened, at the size it opened, for the rest of the session --
 * which is a worse answer than the frame it was asked to hide.
 */
bool
PlatformWindow_SetBorderless(struct PlatformWindow* platform, bool borderless);

/** The same, for the aux window. Call it after PlatformWindow_AuxOpen: the wish
 *  is not remembered across the window it applies to. */
bool
PlatformWindow_AuxSetBorderless(struct PlatformWindow* platform, bool borderless);

/* ---- a title bar of the client's own ------------------------------------- */

/** What a point of it is. NONE moves the window, and a double click there
 *  maximises it. */
enum PlatformTitlePart
{
    PLATFORM_TITLE_NONE = 0,
    PLATFORM_TITLE_MINIMISE,
    PLATFORM_TITLE_MAXIMISE,
    PLATFORM_TITLE_CLOSE
};

/** All that decides how it looks. Sizes in drawable pixels. */
struct PlatformTitleBarState
{
    int width;
    int height;
    /** Pixels of a thousand dp. */
    int dp_milli;
    bool maximised;
    bool focused;
    /** enum PlatformTitlePart. */
    int hovered;
    int pressed;
};

struct PlatformTitleBar
{
    int height_dp;
    /** Its colour, for a system that draws some of it itself. */
    uint32_t argb;
    /** @return enum PlatformTitlePart. Asked from inside the event pump. */
    int (*part_at)(struct PlatformTitleBarState const* state, int x, int y);
    /** width * height pixels. */
    void (*paint)(struct PlatformTitleBarState const* state, uint32_t* argb);
    /** Give the system's own bar the colour. Where there is one (macOS),
     *  nothing of the above is asked. */
    void (*style_native)(void* native_window, uint32_t argb);
};

/**
 * The game window's bar is this one from now on, in place of the system's.
 * Call it before the window is made. The game area keeps the size it is asked
 * to have; the window is higher by the bar.
 *
 * The system's stays where it cannot be replaced: a Windows before 10, a video
 * driver without a hit test, a phone, a page.
 */
void
PlatformWindow_SetTitleBar(struct PlatformWindow* platform, struct PlatformTitleBar const* bar);

/** Rows of the window above the game area, in drawable pixels; 0 while the bar
 *  is the system's. */
int
PlatformWindow_TitleBarHeight(struct PlatformWindow* platform);

/**
 * SDL only: the drawn bar as it is to be now, for a renderer that presents the
 * window itself. `*out_serial` changes with the pixels.
 * @return NULL while there is none; sizes are 0 then.
 */
uint32_t const*
PlatformWindow_TitleBarPixels(
    struct PlatformWindow* platform, int* out_w, int* out_h, unsigned* out_serial);

/** Is the frame currently off? */
bool
PlatformWindow_IsBorderless(struct PlatformWindow const* platform);

bool
PlatformWindow_AuxIsBorderless(struct PlatformWindow const* platform);

void
PlatformWindow_Free(struct PlatformWindow* platform);

int*
PlatformWindow_Pixels(struct PlatformWindow* platform);

int
PlatformWindow_Width(struct PlatformWindow* platform);

int
PlatformWindow_Height(struct PlatformWindow* platform);

/**
 * Drawable pixels per window point: 1 on an ordinary display, 2 on a Retina or
 * 200%-scaled one.
 *
 * The framebuffer is already sized in drawable pixels, so nothing multiplies
 * by this to draw. It exists for the chrome, which has to pick which BAKED
 * font size to lay itself out with -- a UI authored for 1x pixels, drawn into
 * a 2x framebuffer, is half the physical size it should be, and the fix is a
 * bigger authored font rather than a stretch.
 */
int
PlatformWindow_PixelDensity(struct PlatformWindow* platform);

/**
 * Drawable pixels per window point, as an unrounded percent: 100 on an
 * ordinary display, 200 on a Retina one, 150 on a 150% desktop scale.
 *
 * PixelDensity rounds to a whole baked chrome size; client scaling needs the
 * real ratio, because it divides the window by it. Re-read every call, for the
 * reason PixelDensity is. 100 wherever the backend has one coordinate space.
 */
int
PlatformWindow_DisplayDensityPercent(struct PlatformWindow* platform);

/**
 * The display's device pixel ratio as the CHROME should read it, in percent:
 * DisplayDensityPercent, and where that is 100 because the backend has one
 * coordinate space, the display's own scale when the platform states one
 * worth trusting (Windows' per-monitor DPI under SDL). What the chrome's Auto
 * scale snaps (main.c main_dynamic_chrome_scale, ui/torirs_chrome_scale_q.h).
 * Never read by the game's own scaling, whose coordinate space it is not.
 */
int
PlatformWindow_ChromeDensityPercent(struct PlatformWindow* platform);

/**
 * Ask the next window for a device-pixel (HighDPI) drawable.
 *
 * Must be called BEFORE PlatformWindow_Init / _InitForOpenGL3: the flag becomes
 * SDL_WINDOW_ALLOW_HIGHDPI at creation and SDL has no way to add it after.
 * `[ui:boot] hidpi=` is what drives it; TORIRS_HIDPI overrides either way.
 */
void
PlatformWindow_SetWantHighDPI(bool want);

bool
PlatformWindow_QuitRequested(struct PlatformWindow* platform);

void
PlatformWindow_SetTitle(
    struct PlatformWindow* platform,
    char const* title);

/**
 * Resizable mode: make the logical framebuffer track the window instead of
 * letterboxing a fixed one into it. While set, every window size change emits
 * TORIRS_CMD_WINDOW_RESIZE so the client relayouts; while clear, the window
 * only scales what is already drawn. Turning it ON pushes one resize command
 * for the current window size, so the caller does not have to wait for the user
 * to drag something.
 *
 * `min_w`/`min_h` are the client's canvas floor. They become the window's
 * minimum size in BOTH modes, because a window smaller than the floor is the
 * one case the client cannot answer with layout — the canvas clamps and the
 * present scales it down. Below the floor, "resize" is not available at any
 * layer, so the window is not allowed there.
 *
 * Turning it OFF also snaps the window back to exactly `min_w x min_h`: fixed
 * mode *is* that frame, and leaving a larger window behind would present it
 * upscaled, which is the behaviour the mode switch exists to leave. The size it
 * snapped away from is remembered and restored when it is turned back ON, so
 * resizable -> fixed -> resizable returns the user to the window they had
 * instead of leaving them at the floor.
 *
 * This does NOT resize the backbuffer. The client clamps the canvas to a floor
 * it owns, so the canvas — not the window — is what the backbuffer must match;
 * the caller reconciles them with PlatformWindow_Resize after draining the bus.
 */
/**
 * Turn the on-screen keyboard on or off.
 *
 * SDL's text-input mode is the same switch on every backend that HAS a soft
 * keyboard: starting it raises the keyboard on Android, iOS and emscripten, and
 * stopping it puts it away. On a desktop backend it governs only whether
 * SDL_TEXTINPUT events arrive, and there is nothing to put away -- so an OFF is
 * the backend's to ignore, and it does. Honouring it there costs the client
 * every printable character it will ever be sent: the login form is the last
 * thing to want text input, so the first off after it lands is permanent.
 */
void
PlatformWindow_SetTextInput(struct PlatformWindow* platform, int on);

/**
 * The title's login form changed (platform_credential_form.h). The browser
 * lays a real form over the drawn fields so its password manager can fill and
 * save them; every other backend has none to show it to and ignores it.
 */
void
PlatformWindow_SetCredentialForm(
    struct PlatformWindow* platform,
    struct PlatformCredentialForm const* form);

/**
 * Open `url` in the system browser (clientscript openurl). A backend with no
 * browser to hand it to logs and does nothing, which is what the reference
 * client does when its launcher callback fails.
 */
void
PlatformWindow_OpenUrl(struct PlatformWindow* platform, char const* url);

/**
 * Open the platform's plugin chrome: the way into the plugins, which only the
 * platform provides (no plugin and no CS2 interface carries a plugin button).
 * The client asks once, at boot, through TORIRS_CMD_PLATFORM_PLUGIN_CHROME.
 *
 * `style` is enum ToriRS_PluginChromeStyle. SIDEBAR is a desk: a RuneLite-style
 * rail of plugin buttons beside the game, whose page opens beside it. EDGE_TAB
 * is a touch device: a small tab on the screen edge that reveals the plugin
 * buttons. Idempotent; a platform with no presenter yet logs and does nothing.
 */
void
PlatformWindow_PluginChromeShow(struct PlatformWindow* platform, int style);

/**
 * Whether the game wants the corner the EDGE_TAB sits in (`yield` 1) or gives
 * it back (0), through TORIRS_CMD_PLATFORM_CORNER_YIELD. The full-screen world
 * map's close button is in that corner. The web page hides its tab while the
 * game holds the corner; a platform whose tab is elsewhere, or that has none,
 * does nothing.
 */
void
PlatformWindow_PluginCornerYield(struct PlatformWindow* platform, int yield);

#if defined(TORIRS_CHROME_NATIVE_AVAILABLE)
#include "ui/torirs_chrome_protocol.h"

/** This platform's executor of the chrome protocol (docs/CHROME_PROTOCOL.md).
 *  The caller hands it to a link, which closes it. */
struct ToriRSChromeExecutor
PlatformWindow_ChromeExecutor(struct PlatformWindow* platform);
#if defined(TORIRS_PLATFORM_ANDROID)
/** Has the app this library was loaded by the Java half of that executor? */
int
PlatformAndroidChrome_AppHasSurfaces(struct PlatformWindow* platform);
#endif
#endif

#if defined(TORIRS_PLATFORM_WEB)
/**
 * What the page decided this device is (index.html, torirsMobileDevice): 0 a
 * desktop, 1 a phone or tablet, 2 one running iOS. In a browser this is the
 * answer the Android build has at compile time, and everything that build
 * keys on TORIRS_PLATFORM_ANDROID for being a touch device -- the client
 * identity, the revconfig `@mobile` sections, the finger camera -- asks here.
 * A page that does not say is a desktop.
 */
int
PlatformWeb_MobileDevice(void);
#endif

/**
 * Does this device have an ON-SCREEN keyboard -- one the client can raise, and
 * therefore one a person can be offered a switch for?
 *
 * The other half of PlatformWindow_SetTextInput, and the same question its
 * `off` arm already asks itself privately: SDL answers "is there a keyboard to
 * put away", Android's only keyboard is the soft one, and a desktop has none.
 * That answer decided whether an OFF was honoured and went no further, so
 * nothing above the platform seam could see it -- and a frame that wanted to
 * offer a KEY switch had no way to ask whether the keys existed. It does now.
 *
 * This is a fact about the DEVICE and not about input policy. `touch` (@see
 * DeviceCaps.touch_ui) is a policy the player and the login clienttype can both
 * move, and TORIRS_TOUCH_UI=1 turns it on over a desk; neither conjures a soft
 * keyboard. A chrome that asks the wrong one of the two offers a button that
 * cannot work.
 *
 * Constant for the life of the window, so a caller may read it once.
 *
 * @return 1 when the platform can raise and lower a soft keyboard, 0 otherwise.
 */
int
PlatformWindow_HasScreenKeyboard(struct PlatformWindow* platform);

/**
 * Where the 3D world sits on the canvas, for the touch gesture policy.
 *
 * A one-finger drag that begins inside this box turns the camera instead of
 * dragging the pointer across the interface; outside it, a drag is still a
 * drag. The platform owns the finger state (@see input/torirs_touch.h) and the
 * client owns the layout, so this is the one fact that has to cross.
 *
 * Called every frame. `w`/`h` <= 0 means "no world on screen", which disables
 * the gesture rather than guessing -- the login screen and the world map both
 * want that.
 *
 * A no-op on a backend with no touch state; every backend implements it so
 * nothing above platform/ has to ask which host it is on.
 */
void
PlatformWindow_SetTouchViewport(
    struct PlatformWindow* platform, int x, int y, int w, int h);

/**
 * What is drawn OVER that viewport, so a drag beginning on it is not the camera.
 *
 * The client draws windows inside the world's rectangle -- the plugin panel, the
 * developer chrome -- and a drag that starts on one belongs to it. The platform
 * cannot know that, so the client hands down a predicate it can ask about the
 * point a finger landed on. @see input/torirs_touch.h.
 *
 * Set once; NULL is "nothing covers the world". A no-op on a backend with no
 * touch state, like the viewport above.
 */
void
PlatformWindow_SetTouchOverlayTest(
    struct PlatformWindow* platform, ToriRS_TouchOverlayFn fn, void* user);

/**
 * Whether two or more fingers on a touchscreen become gesture frames
 * (TORIRS_CMD_GESTURE_PAN / _PINCH / _TWIST) instead of the game's wheel
 * notches and arrow keys: ToriRS_TouchSetGestureFrames on this window's touch
 * state. Off by default, so the game is unchanged; the client turns it on
 * while the map editor owns the touch (App_EditorOwnsTouch). Compare-then-set,
 * so it is safe to call every frame. A no-op on a backend with no touch state.
 */
void
PlatformWindow_SetTouchGestureFrames(struct PlatformWindow* platform, int on);

/** The pointer's shape over the main window. */
enum PlatformCursor
{
    /** The system arrow. */
    PLATFORM_CURSOR_ARROW = 0,
    /** The system "move" cursor, for a camera pan (the map editor's grab,
     *  App_WantsPanCursor): four arrows on Windows, X11 and the web, the
     *  closed hand on macOS. */
    PLATFORM_CURSOR_PAN,
};

/**
 * Set the pointer's shape over the main window. Compare-then-set, so it is
 * safe to call every frame; the system cursor is made on first use. A no-op
 * on a backend with no pointer (Android).
 */
void
PlatformWindow_SetCursor(struct PlatformWindow* platform, enum PlatformCursor cursor);

/**
 * Whether the canvas tracks the window, with the game area's floor in points.
 *
 * `min_w`/`min_h` is the window's minimum size in both modes, and in FIXED
 * mode the size the window is snapped to as well -- the classic frame times
 * the interface scale, which the player picks and the display need not be
 * able to hold. Both are capped at the display's usable area: an uncapped
 * 300% fixed frame is a 2295x1509-point window with a minimum to match, so
 * it cannot be dragged back onto the desk either. What the cap leaves short
 * the present letterboxes (@see platform/client_scale.h rule 5).
 */
void
PlatformWindow_SetCanvasFollowsWindow(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus,
    bool follow,
    int min_w,
    int min_h);

/**
 * The smallest game area a resizable window may have, in window points: made
 * the window's minimum size, and the window grown to it when it is smaller.
 *
 * Capped at the display's usable area, so a floor larger than the screen
 * gives the largest window that fits rather than one hanging off it; the
 * caller's layout covers the difference (ClientScale_LowerToFloor). Never
 * resizes a maximised or fullscreen window. A backend with no window to size
 * (Android) ignores it.
 */
void
PlatformWindow_SetGameAreaFloor(
    struct PlatformWindow* platform,
    int min_w,
    int min_h);

/**
 * Resize the OS window, as if the user had dragged its corner.
 *
 * The distinction from PlatformWindow_Resize matters: this touches the window and
 * nothing else, so what happens next is decided by the follow gate exactly as it
 * would be for a real drag. It is the only way to exercise that gate headlessly
 * — pushing TORIRS_CMD_WINDOW_RESIZE straight onto the bus skips it.
 *
 * `width`/`height` is the GAME AREA in window points; the plugin pane keeps
 * its own points beside it. NOT capped at the display, because a simulated
 * drag is one: a headless layout experiment drags to sizes the dummy
 * driver's display does not hold. The client's own policy sizes -- the fixed
 * frame times the interface scale, the resizable floor -- never come through
 * here; they arrive at PlatformWindow_SetCanvasFollowsWindow and
 * PlatformWindow_SetGameAreaFloor, which do cap them.
 */
void
PlatformWindow_SetWindowSize(
    struct PlatformWindow* platform,
    int width,
    int height);

/**
 * The OS window's box in window points: where it sits on the desktop and the
 * GAME AREA's size (the plugin pane beside it excluded, as SetWindowSize
 * takes it). What the map editor writes to its layout file so the next run
 * opens the window where this one was. @return false where there is no
 * window to ask (Android, a window not yet created).
 */
bool
PlatformWindow_WindowBox(
    struct PlatformWindow* platform,
    int* out_x,
    int* out_y,
    int* out_w,
    int* out_h);

/**
 * Move the OS window to (x, y) desktop points, as if the user had dragged
 * its title there. Never while the window manager owns the frame
 * (maximised, fullscreen). A no-op where there is no desktop (Android).
 */
void
PlatformWindow_SetWindowPosition(
    struct PlatformWindow* platform,
    int x,
    int y);

/**
 * The interface's size: the space every pointer and touch coordinate is
 * reported in, and the shape the frame is placed with.
 *
 * Not the buffer. The buffer (PlatformWindow_Resize) is what the renderer
 * draws -- the world at full resolution, the interface scaled into it -- and
 * is larger than this whenever interface scaling is above 100%. Until it is
 * set, both answer the buffer's size.
 */
void
PlatformWindow_SetLayoutSize(
    struct PlatformWindow* platform,
    int width,
    int height);

/**
 * Resize the render buffer (pixels + streaming texture) in place. No-op
 * when the size is unchanged or the platform is in GL mode (GL draws straight
 * to the window and owns no CPU buffer). Returns true when the size changed.
 */
bool
PlatformWindow_Resize(
    struct PlatformWindow* platform,
    int width,
    int height);

/**
 * How the layout-sized frame is placed in the window and filtered on the way
 * there. @see platform/client_scale.h. Idempotent; called every frame.
 *
 * `output_filter` samples the frame onto its output rectangle: nearest,
 * linear, or the backend's best filter for bicubic.
 */
void
PlatformWindow_SetClientScaling(
    struct PlatformWindow* platform,
    struct ClientScaleSettings const* settings);

/**
 * The game area in OUTPUT pixels: the drawable, less the plugin pane. The
 * area ClientScale_Present places the frame in on this window.
 */
void
PlatformWindow_GameAreaPixels(
    struct PlatformWindow* platform,
    int* out_w,
    int* out_h);

/** Map window-pixel mouse coords into the placed logical framebuffer. */
void
PlatformWindow_MapMouse(
    struct PlatformWindow* platform,
    int win_x,
    int win_y,
    int* out_x,
    int* out_y);

/**
 * Poll SDL events into the command bus as TORIRS_CMD_INPUT_* commands (mouse
 * coords already mapped to logical space, so recordings are window-size
 * independent). Window-level events (quit, esc-quit) stay platform state.
 */
void
PlatformWindow_PollCommands(
    struct PlatformWindow* platform,
    struct ToriRS_CmdBus* bus);

/**
 * Restrict the NEXT Present to a sub-rectangle of the pixel buffer; the rest
 * of the window keeps what the last present put there. Applies once, and the
 * present clears it, so a caller that forgets to set it gets a full present
 * rather than a stale one.
 *
 * `w <= 0 || h <= 0` means "the whole buffer", which is what the backend
 * falls back to whenever it cannot honour a partial copy (a scaled window --
 * every destination pixel then depends on a source area that a damage box
 * does not bound, and a repair paint has no damage box at all).
 */
void
PlatformWindow_SetPresentDamage(
    struct PlatformWindow* platform,
    int x,
    int y,
    int w,
    int h);

/** Matches APP_DAMAGE_RECT_MAX. */
#define PLATFORM_PRESENT_DAMAGE_RECT_MAX 4

/**
 * Refine the box set by SetPresentDamage into separate rectangles, so the
 * present copies their area rather than their bounding box. Each must lie
 * inside the box; anything else is ignored and the box is presented, which is
 * always correct and only ever copies more.
 */
void
PlatformWindow_SetPresentDamageRects(
    struct PlatformWindow* platform,
    int const (*rects)[4],
    int count);

void
PlatformWindow_Present(struct PlatformWindow* platform);

/**
 * Ask for a picture of the PRESENTED frame -- the game area as the window
 * shows it: the frame placed, scaled, filtered and letterboxed -- written to
 * `path` as a 32-bit BMP. The agent server's `shot` verb (docs/AGENT_API.md);
 * TORIRS_EXIT_BMP and App_WriteBmp cannot give this, they re-render the
 * canvas before anything is placed.
 *
 * A REQUEST: the file exists by the end of the window's next present, and may
 * exist already when this returns (the Win32 window keeps its latest frame
 * and writes at once). One request is held at a time; a second before the
 * first was served replaces it. Re-armable for the life of the window.
 *
 * @return false, with the reason on stderr, when this window cannot capture
 * what it presents: an SDL window presenting through OpenGL (the frame is the
 * GL renderer's, read back by App_RequestScreenshot instead), or a window
 * with no client area. Android always answers false: its presenter keeps no
 * copy of the frame it wrote into the window.
 */
bool
PlatformWindow_RequestCapture(
    struct PlatformWindow* platform,
    char const* path);

/**
 * Is there somewhere to put a frame right now?
 *
 * False while the platform has no surface for the game -- Android takes the
 * Surface back while the activity is stopped or its view is being recreated.
 * The frame loop then keeps the world and the network ticking but skips the
 * draw: the picture would be rendered in full and thrown away. Desktop windows
 * always answer true; a hidden or minimised window there is the compositor's
 * business, and its present is cheap. In a browser: false while the canvas's
 * WebGL context is lost, and for the one frame a re-bake was asked for
 * (platform_sdl2.c torirs_web_gl_lost, torirs_web_gpu_degrade).
 */
bool
PlatformWindow_CanPresent(struct PlatformWindow const* platform);

#if defined(TORIRS_PLATFORM_WEB)
/**
 * The GL refused a world buffer in this session and the page asked the GPU
 * renderer to carry on in less GPU memory (torirs_web_gpu_degrade): a GPU
 * renderer made from now on holds less beside what is drawn, as
 * TORIRS_LOW_MEMORY=1 has it, its pool capped at one scene.
 */
bool
PlatformWindow_WebGpuLowMemory(void);
#endif

/** Swap the GL backbuffer. Only valid while the window presents GL. */
void
PlatformWindow_PresentGL(struct PlatformWindow* platform);

/**
 * How the main window puts a frame on screen.
 *
 * SOFTWARE: a CPU pixel buffer, PlatformWindow_Pixels + PlatformWindow_Present.
 * GL: a context a GL renderer makes on PlatformWindow_GLWindow, swapped by
 * PlatformWindow_PresentGL. NATIVE: a GPU API that draws straight onto
 * PlatformWindow_NativeWindowHandle (Direct3D 9).
 */
enum PlatformPresent
{
    PLATFORM_PRESENT_SOFTWARE = 0,
    PLATFORM_PRESENT_GL,
    PLATFORM_PRESENT_NATIVE
};

/** Can this window be moved to `present` without being closed? */
bool
PlatformWindow_PresentAvailable(
    struct PlatformWindow const* platform,
    enum PlatformPresent present);

/**
 * Can this window's HOST start the client over in a new window that presents
 * `present` (PlatformWindow_RequestRestart), where it cannot move the live one?
 *
 * Android only: a Surface the CPU has drawn into can never become EGL's
 * (PlatformWindow_PresentAvailable says why), but the activity can make a new
 * SurfaceView, so the renderer the player picks is honoured by a restart. Every
 * other lane answers false: it moves the window live, or not at all.
 */
bool
PlatformWindow_PresentOnRestart(
    struct PlatformWindow const* platform,
    enum PlatformPresent present);

/**
 * Ask the host to stop this client and start it again in a new window, the
 * saved preferences carried over, with `args` (`count` of them, may be 0)
 * added to the next run's command line -- the session to reconnect to
 * (`--user`, `--resume`), so the restart is a reconnect and not a logout. The
 * frame loop keeps running until the host stops it; the caller asks once.
 * false where the host cannot (every lane but Android).
 */
bool
PlatformWindow_RequestRestart(
    struct PlatformWindow* platform,
    char const* const* args,
    int count);

/**
 * Move the window to `present`, keeping the window itself: its size, position,
 * input and attached chrome are untouched. The caller has already freed the
 * renderer that drew the old way, and starts the new one after this returns.
 *
 * @return false when the window cannot present that way (see
 * PlatformWindow_PresentAvailable), leaving it presenting as it was.
 */
bool
PlatformWindow_SetPresent(
    struct PlatformWindow* platform,
    enum PlatformPresent present);

uint64_t
PlatformWindow_Ticks64(void);

/**
 * The same monotonic clock at microsecond resolution.
 *
 * Millisecond ticks are what the 20 ms frame budget is paced against, but they
 * are too coarse to measure a frame *with*: a few-millisecond frame quantises
 * to a couple of integers, and the quantisation survives averaging.
 */
uint64_t
PlatformWindow_TicksUs(void);

/**
 * How long, in total since boot, this client has not been running because the
 * platform put it away: the machine asleep, or the page or app hidden. Never
 * goes backwards; only the difference of two readings means anything (the
 * first reading of a run is a baseline, not news).
 *
 * Per lane, each a measurement and not a guess from a frame's length:
 *   macos   CLOCK_MONOTONIC_RAW less CLOCK_UPTIME_RAW (the second stops while
 *           the machine sleeps);
 *   linux   CLOCK_BOOTTIME less CLOCK_MONOTONIC (the same pair);
 *   android that pair, plus the time the activity spent in the background
 *           (the system may freeze a backgrounded app without sleeping);
 *   windows GetTickCount64 less QueryUnbiasedInterruptTime, looked up at run
 *           time; 0 on XP, which has neither and is never put to sleep here;
 *   web     the time the page spent hidden (visibilitychange), which on a
 *           phone covers a locked screen and a switched-away app.
 * A process stopped by a debugger or a signal is not counted on any of them.
 *
 * The link watch (net/net_link_watch.h) reads it, through the game clock
 * (GameClock_AsleepTotalMs), to tell a session that came back from sleep.
 */
uint64_t
PlatformWindow_AsleepMs(void);

/**
 * The calling thread's processor time, in microseconds: what a piece of work
 * COST, as against how long it took. A step measured while other processes
 * load every core takes longer on the wall clock but costs the same here, so
 * a check that asks "did this step compute too much" reads this (the load
 * queue's compute check, TaskProf_SetCostClock).
 *
 * Per lane: CLOCK_THREAD_CPUTIME_ID on macOS, linux and android;
 * QueryThreadCycleTime scaled by the time-stamp counter's rate on windows;
 * the browser has one thread and no such clock, so there it is the
 * monotonic clock (performance.now()) and PlatformWindow_ThreadCpuIsWall()
 * answers 1. Only differences of two readings on one thread mean anything.
 */
uint64_t
PlatformWindow_ThreadCpuUs(void);

/** 1 when PlatformWindow_ThreadCpuUs is the wall clock on this lane. */
int
PlatformWindow_ThreadCpuIsWall(void);

/** Wait until an absolute PlatformWindow_Ticks64() deadline. */
void
PlatformWindow_SleepUntil(uint64_t deadline_ms);

#endif
