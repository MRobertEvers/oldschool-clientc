#ifndef SRC_PLATFORM_PLATFORM_ANDROID_H
#define SRC_PLATFORM_PLATFORM_ANDROID_H

/*
 * The seam between the Android app's Java side and the client's frame loop.
 *
 * Three files make up this lane and they are deliberately kept apart:
 *
 *   platform_android_jni.c   the JNI surface. Owns the render thread, receives
 *                            the Surface and the MotionEvents, and knows what a
 *                            jobject is. Draws nothing.
 *   platform_android.c       the PlatformWindow interface (platform_window.h) over
 *                            ANativeWindow. Owns the ARGB canvas, the
 *                            letterbox and the blit. Knows no Java.
 *   platform_android_gl.c    the EGL context, behind the platform_gl_context.h
 *                            seam the GLES2 renderer calls.
 *
 * This header is the only thing the first two share, and everything on it
 * crosses a THREAD boundary: the JNI half runs on Android's main (UI) thread
 * and the frame loop runs on the thread the JNI half started. Every function
 * here is safe to call from the UI thread while a frame is in flight; the
 * implementations take one mutex and hold it only long enough to move a value.
 *
 * Why a second thread at all, when Android would happily call back into a
 * Choreographer callback: main.c's loop is `while( MainFrame_Step(host) )`, a
 * blocking loop that owns the stack it runs on, and the desktop lanes are the
 * ones that must keep working. The web lane already had to invert this (it
 * hands the loop to requestAnimationFrame and never returns), and doing that
 * twice would put two different loop shapes in one file. A thread lets Android
 * run the loop the same way every native lane does.
 */

#include <stdbool.h>
#include <stdint.h>

/*
 * The version of the contract between this library and the APK's Java side:
 * every `native` method ClientActivity declares, and every Java method this
 * library calls back by name (openUrl, showPluginTab, bootFailed,
 * showSoftKeyboard, restartClient).
 *
 * The production app does not carry this library. It downloads the current
 * one from the server (the "game pack", android/README.md) and loads it, so a
 * library built today runs inside an APK installed weeks ago. That only works
 * while both sides agree on the contract above, and nothing checks it for free:
 * a missing native method is an UnsatisfiedLinkError at its first call, not at
 * load. So the number is published beside the pack (latest.json "jni_abi"),
 * the app refuses a pack whose number differs from its own
 * (GamePack.JNI_ABI), and asks the person to install the new APK instead.
 *
 * BUMP IT, here and in GamePack.java, whenever that contract changes. Every
 * other change to the client ships as a game pack with no new APK.
 */
#define TORIRS_ANDROID_JNI_ABI 2

struct ANativeWindow;

/* ---- UI thread -> platform ------------------------------------------------
 *
 * The Surface's whole life. `Set` is called for both the first surfaceCreated
 * and every surfaceChanged after it, because the two are the same fact to a
 * renderer: here is a window, this big. A destroyed surface is NULL, and the
 * frame loop must survive it -- Android takes the surface away whenever the
 * activity stops, and gives a different one back on resume.
 */
void
PlatformAndroid_SetWindow(struct ANativeWindow* window, int width, int height);

/**
 * Block until there is a surface, or until the app is being torn down.
 *
 * PlatformWindow_Init needs a size before it can allocate the canvas, and on
 * Android nothing knows one until the SurfaceView has been laid out. So the
 * frame thread waits here exactly once, at boot, rather than every lane above
 * learning that a window can be absent.
 *
 * @return 1 when a window arrived, 0 when the app quit while waiting.
 */
int
PlatformAndroid_AwaitWindow(void);

/** The current surface, or NULL while the activity is stopped. Borrowed and
 *  good for an identity test or a NULL test only: the next SetWindow can come
 *  from the UI thread at any moment, so nothing may be done WITH the pointer.
 *  @see PlatformAndroid_AcquireWindow. */
struct ANativeWindow*
PlatformAndroid_Window(void);

/** The current surface with a reference the caller owns, or NULL while the
 *  activity is stopped. For any use of the window itself (a lock and post, an
 *  EGL surface made from it): the UI thread may replace or drop the surface at
 *  any moment, and only a reference taken under the lock keeps the window
 *  alive across that. The caller releases it (ANativeWindow_release). */
struct ANativeWindow*
PlatformAndroid_AcquireWindow(void);

/** The surface's size in real device pixels. Zero when there is no surface. */
void
PlatformAndroid_WindowSize(int* out_width, int* out_height);

/** Display density, as drawable pixels per 160dpi point, rounded and clamped
 *  to 1..4. What PlatformWindow_PixelDensity answers, and what the chrome picks
 *  its baked font size from. */
void
PlatformAndroid_SetDensity(int density);

/** Activity lifecycle, independent of whether Android currently owns a game
 * Surface. Audio and networking must not infer lifecycle from
 * PlatformAndroid_Window(), because the activity also loses its surface while
 * stopped and receives a new one on resume. */
void
PlatformAndroid_SetForeground(int foreground);

int
PlatformAndroid_IsForeground(void);

/**
 * How many SURFACE rows the soft keyboard covers at the bottom; 0 = away.
 *
 * Reported by ClientActivity's inset listener on the UI thread. Latest-value
 * state rather than a queued event -- an inset is a level, and coalescing is
 * what is wanted: only the value at the drain matters, exactly like the
 * surface size. The drain (PlatformWindow_PollCommands) maps it through the
 * letterbox into canvas rows and pushes TORIRS_CMD_KEYBOARD_INSET when the
 * canvas answer changes, for the reason touch coordinates are mapped at the
 * drain and not at the post: the letterbox is the frame thread's and moves
 * under the UI thread.
 */
void
PlatformAndroid_SetKeyboardInset(int bottom_px);

/** The latest reported keyboard coverage, in surface rows. */
int
PlatformAndroid_KeyboardInset(void);

/**
 * The plugin edge tab was tapped (UI thread). Coalesced into one
 * TORIRS_CMD_PLUGIN_CHROME_TOGGLE at the frame thread's next drain: two taps
 * between drains are two toggles, so the count is kept, not a flag.
 */
void
PlatformAndroid_PostPluginChromeToggle(void);

/**
 * What the device reports about its power and its network link.
 *
 * `battery_percent` is 0..100, `battery_charging` nonzero while it is on
 * mains, and `network_kind` is one of TORIRS_CMD_NETWORK_*. Reported by
 * ClientActivity from a battery broadcast and a ConnectivityManager callback,
 * both on the UI thread, so it is latest-value state like the keyboard inset:
 * the drain pushes TORIRS_CMD_DEVICE_STATUS when any of the three changes, and
 * the CS2 host answers MOBILE_BATTERYLEVEL and friends from it.
 */
void
PlatformAndroid_SetDeviceStatus(
    int battery_percent,
    int battery_charging,
    int network_kind);

/** The latest reported device status. Every out parameter is required. */
void
PlatformAndroid_DeviceStatus(
    int* battery_percent,
    int* battery_charging,
    int* network_kind);

/**
 * The device's memory, in bytes, as the system reports it (the kernel's
 * MemTotal, through sysconf: what ActivityManager.MemoryInfo.totalMem says);
 * 0 when it does not say. Read by the world job to decide whether a phone may
 * hold a staged scene beside the drawn one (app_world_stage_device_cap,
 * trspk_bake_device_world_cap_bytes).
 */
uint64_t
PlatformAndroid_DeviceMemoryBytes(void);

/**
 * Ask the frame loop to stop, from onDestroy.
 *
 * A request, not a kill: the loop finishes the frame it is in, App_Shutdown
 * runs, and the thread exits. Android gives an activity a moment to go away,
 * and the alternative -- letting the process die with the cache mid-write --
 * is what corrupts a save.
 */
void
PlatformAndroid_RequestQuit(void);

/** Has a quit been requested? Read by the frame loop through
 *  PlatformWindow_QuitRequested. */
int
PlatformAndroid_QuitRequested(void);

/**
 * Clear the quit latch and drop any stale input, so a NEW run can start.
 *
 * This exists because the process OUTLIVES the client. Android destroys and
 * recreates an activity for reasons that have nothing to do with the app
 * wanting to stop -- and the shared state in this file is process-global, not
 * per-activity. Without this, the quit latch set by the first onDestroy is
 * still set when the next onCreate starts the frame loop, and main() returns
 * before drawing a single frame: a client that runs once and then, for the
 * life of the process, boots to a black screen.
 *
 * Called by nativeStart, which is the one place that knows a new run is
 * beginning. The queued input goes with it for the same reason -- a finger that
 * went down in the previous run must not arrive as a click in this one.
 */
void
PlatformAndroid_ResetForStart(void);

/**
 * The client cannot boot, for a reason the person holding the phone can fix.
 *
 * DOES NOT RETURN: it ends the frame thread, and only the frame thread.
 *
 * This exists because `exit()` is the wrong verb on this platform. A desktop
 * client that refuses to boot prints why and exits, and the person who typed
 * the command reads the line. Here exit() takes the whole PROCESS down -- the
 * activity vanishes to the launcher, which is indistinguishable from a crash,
 * and the one sentence explaining it is in logcat where nobody holding the
 * phone will ever see it.
 *
 * So the message goes to the boot menu instead (`ClientActivity.bootFailed`,
 * which shows it and cancels the countdown so the same profile is not booted
 * again on a loop), and the process is left alive for the next run.
 *
 * @param message one sentence, already logged by the caller, addressed to a
 *                user and not to a developer -- it is shown on screen.
 */
void
PlatformAndroid_BootFailed(char const* message);

/* ---- input ---------------------------------------------------------------
 *
 * Queued rather than translated on the spot: a MotionEvent arrives on the UI
 * thread, and the gesture policy that turns it into clicks (input/torirs_touch.c)
 * mutates state the frame thread owns. So the UI thread only ever appends a
 * record, and PlatformWindow_PollCommands drains the queue on the frame thread
 * where every other input source is already handled.
 *
 * Coordinates are in the SURFACE's pixels; the drain maps them into canvas
 * space, because the letterbox that decides that mapping is the platform's and
 * can change between the event and the drain.
 */
enum PlatformAndroid_TouchAction
{
    PLATFORM_ANDROID_TOUCH_DOWN = 0,
    PLATFORM_ANDROID_TOUCH_MOVE,
    PLATFORM_ANDROID_TOUCH_UP,
    /* ACTION_CANCEL, and a swipe in from the edge that brought the hidden
     * system bars in (ClientActivity decides that): the finger ends and is
     * never a click. An APK older than this sends UP for both; a game pack
     * older than this reads 3 as a MOVE and the finger is reused by the next
     * DOWN -- either way round no click, so the JNI ABI is unchanged. */
    PLATFORM_ANDROID_TOUCH_CANCEL
};

/** One finger, in surface pixels. `pointer_id` is Android's, and only has to be
 *  stable from DOWN to UP. Silently dropped when the queue is full -- a lost
 *  MOVE is a coarser drag, and blocking the UI thread to keep one would be a
 *  frozen app. */
void
PlatformAndroid_PostTouch(int action, int32_t pointer_id, int x, int y);

/**
 * One key, from a hardware key or the soft keyboard.
 *
 * `android_keycode` is android.view.KeyEvent's own KEYCODE_*, passed through
 * unmapped, and `unicode` is the character it produced (0 when it produced
 * none). The translation to this tree's two key spaces happens in
 * platform_android.c, for the reason input/torirs_keymap.h gives: the route is
 * keycode -> VK -> OSRS internal code, and the VK table is the one that gets
 * diffed against the reference client. Mapping on the Java side would put a
 * second, unreviewable copy of that table in a language nothing else here can
 * check.
 *
 * KeyEvent's constants are restated in the .c rather than included from
 * anywhere, the same way platform_win32gdi.c restates the WM_TOUCH structures:
 * they are stable public API integers, and there is no C header for them.
 */
void
PlatformAndroid_PostKey(int android_keycode, int down, int unicode);

/* ---- the other two files' entry points -----------------------------------
 *
 * Declared here rather than in headers of their own because each is a single
 * function that platform_android.c calls and nothing else in the tree does.
 */

/**
 * Swap the EGL backbuffer. @see platform_android_gl.c.
 *
 * PlatformWindow_PresentGL's whole body. Presenting is the platform's job on
 * every lane, so it is not part of the platform_gl_context.h seam, which
 * covers only making a context.
 */
void
PlatformAndroidGL_SwapBuffers(void);

/**
 * Is an EGL context up? @see platform_android_gl.c. False after a renderer
 * that failed to start deleted its own: the window may then be made a CPU
 * canvas (PlatformWindow_SetPresent), as no EGL surface holds the Surface.
 */
bool
PlatformAndroidGL_ContextLive(void);

/**
 * The OpenGL ES version the device reports before any context exists, as
 * Android encodes it (major << 16 | minor: 0x30000 is ES 3.0): the system
 * property ro.opengles.version, which is what the platform itself reads to
 * answer ConfigurationInfo.reqGlEsVersion. 0 when the device does not say.
 */
int
PlatformAndroid_GLESVersion(void);

/**
 * Raise or dismiss the soft keyboard. @see platform_android_jni.c.
 *
 * What PlatformWindow_SetTextInput means on a device whose only keyboard is
 * drawn. It has to go through JNI (InputMethodManager is Java-only), so the
 * implementation lives with the rest of the JNI, and this is the one call
 * platform_android.c makes into it.
 */
void
PlatformAndroidJni_SetSoftKeyboard(int on);

/** PlatformWindow_OpenUrl's implementation: the activity's openUrl. */
void
PlatformAndroidJni_OpenUrl(char const* url);

/** Ask the activity to stop the client and start it again on a new
 *  SurfaceView (ClientActivity.restartClient), `args` added to the next run's
 *  command line: how a renderer that presents the other way is reached.
 *  Posts and returns; 0 when there is no activity. */
int
PlatformAndroidJni_RequestRestart(
    char const* const* args,
    int count);

/** Show the activity's plugin edge tab, the phone's way into the plugins.
 *  @see TORIRS_CMD_PLATFORM_PLUGIN_CHROME. */
void
PlatformAndroidJni_ShowPluginTab(void);

#endif
