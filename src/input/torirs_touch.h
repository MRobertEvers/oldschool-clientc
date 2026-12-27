#ifndef TORIRS_TOUCH_H
#define TORIRS_TOUCH_H

#include "input/torirs_gesture.h"

#include <stdint.h>

struct ToriRS_CmdBus;

/*
 * Fingers, turned into the input this client already understands.
 *
 * ## Why the policy lives here and not in the backends
 *
 * Two things deliver touches -- SDL2 (macOS, Linux and the web) and the Win32
 * window (Windows) -- and they agree about nothing except that a finger has an
 * id, a position and three things it can be doing. Everything that MATTERS is
 * the part after that: how long a press has to be held before it is a
 * right-click, how far it may wander first and still count as a tap, whether
 * two fingers are a zoom or a camera turn. Put that in each backend and it is
 * written twice, drifts once, and then a long press means one thing on a phone
 * and another in a browser.
 *
 * So the backends do the one job they cannot share -- getting a finger's
 * position into CANVAS pixels, which is a different calculation for a letterbox
 * blit than for a stretched DIB -- and hand it here. What comes out the far end
 * is mouse and key commands on the ordinary bus, which is why none of the
 * client above this knows a touch happened at all, and why a touch session is
 * recordable and replayable exactly like a mouse one.
 *
 * ## What the gestures are
 *
 *   tap          press and release inside the slop, before the hold time:
 *                a left click where the finger was.
 *   long press   held inside the slop past the hold time: a RIGHT click, which
 *                is the minimenu. It fires while the finger is still down --
 *                that is what makes it feel like a press rather than a delay --
 *                and from then on the finger is CHOOSING: its travel is the
 *                pointer sliding over the rows (never a drag, whatever the
 *                distance), and the release is a LEFT click where the finger
 *                lifted. Lift on a row and that row runs; lift where the menu
 *                opened, which is its title bar, and nothing happens, so a
 *                press that was only a press still costs nothing.
 *   drag         moved beyond the slop: a button-held drag from where the
 *                finger LANDED, and never a click. Which button is the policy
 *                -- middle on the 3D world (the camera), left everywhere else
 *                (windows, scrollbars, inventory slots) -- @see
 *                ToriRS_Touch::drag_button, and @see
 *                ToriRS_TouchSetOverlayTest for what "on the world" means when
 *                a window is drawn over it. The one thing it must not do is
 *                walk the player somewhere, which is why the click is withheld
 *                rather than merely delayed.
 *   pinch        two fingers, distance changing: the wheel, which is the zoom.
 *   two-finger   two fingers moving together: arrow keys, which is the camera.
 *                Held down while the pan continues and released with the
 *                fingers, so a long swing turns as far as it is swung.
 *
 * ## Gesture frames instead (ToriRS_TouchSetGestureFrames)
 *
 * The last two are notches and keys because that is all the game's camera
 * reads. The editor wants the continuous values, so under the opt-in flag two
 * or more fingers are TORIRS_CMD_GESTURE_* frames instead (input/
 * torirs_gesture.h): their centroid's travel a PAN (fingers = how many are
 * down, so three fingers are a pan of three), their spread a PINCH, the turn
 * of the first two a TWIST -- each beginning once its own motion passes its
 * start threshold, measured once a tick (ToriRS_TouchTick), ended when a
 * finger lifts or lands. No wheel notch and no arrow key is synthesised for
 * them. Tap, long press and the one-finger drag are unchanged either way.
 */

/** Fingers tracked at once. Two gestures need two; the rest are followed so
 *  that lifting one of three does not look like the start of a new tap. */
#define TORIRS_TOUCH_MAX 8

/** Held this long inside the slop and it is a right click. */
#define TORIRS_TOUCH_HOLD_MS 400

/** A tap may wander this far, in CANVAS pixels, and still be a tap. Generous
 *  because a finger is not a mouse: the contact patch rolls as it lifts. */
#define TORIRS_TOUCH_SLOP 12

/**
 * How far a finger that landed on the 3D WORLD may wander, in canvas pixels,
 * before it turns the camera instead of tapping. Wider than TORIRS_TOUCH_SLOP,
 * which still governs a drag that starts on an interface.
 *
 * Measured, not guessed. The owner's iPad (2026-11-16, web black box session
 * 1c70e56f, `telemetry_report.py --touch`) dropped 6 of 28 one-finger touches,
 * and every one was the same gesture: a quick tap, 26-64 ms on the glass, that
 * slid 12-25 canvas px -- in five of the six the slide arrived with the lift,
 * the contact rolling as the finger came off. At the 12 px slop each became a
 * camera drag: the MIDDLE button went down, the camera turned by a pixel, no
 * click was sent, and the player tapped again. The same session's deliberate
 * camera drags travelled 121-175 px over ~400 ms, so 32 sits well clear of
 * both. (The web canvas is ~1.07 canvas px per CSS point on that iPad, so this
 * is ~30 pt: not a density bug, a finger.)
 *
 * The interface keeps 12 because a drag there still clicks: the LEFT button
 * goes down where the finger landed and comes up where it lifted, which a
 * button takes as a press -- an item drag, a scrollbar or a window move wants
 * to start promptly. On the world nothing like that rescues the tap.
 */
#define TORIRS_TOUCH_CAMERA_SLOP 32

/**
 * Pinch distance must change by this much, in CANVAS pixels, before it is a
 * zoom rather than two fingers resting unevenly.
 *
 * 16 and not 48. The threshold is doing two jobs -- rejecting a tremor, and
 * setting the gearing, because it is also the distance between notches -- and
 * at 48 the second one swamped the first: a pinch across half the screen was
 * seven notches, so the zoom arrived in visible steps and a small adjustment
 * arrived not at all. 16 is still well past the noise of two resting fingers
 * and gives three times the travel, which is what makes it feel continuous.
 */
#define TORIRS_TOUCH_PINCH_STEP 16

/** A two-finger pan must travel this far before it turns the camera. */
#define TORIRS_TOUCH_PAN_STEP 40

/**
 * "Is this canvas point covered by something drawn OVER the world?"
 *
 * @return non-zero when a window owns the point, so a drag beginning there is
 * that window's and not the camera's.
 */
typedef int (*ToriRS_TouchOverlayFn)(void* user, int x, int y);

enum ToriRS_TouchPhase
{
    TORIRS_TOUCH_BEGAN,
    TORIRS_TOUCH_MOVED,
    TORIRS_TOUCH_ENDED,
    /** The system took the finger (Android's ACTION_CANCEL, a browser's
     *  touchcancel: an edge swipe, the bars, a back gesture). It ends like
     *  ENDED but is never a click: no tap, no lift-click after a long press,
     *  and a drag's button is let go where the finger LANDED, so a widget
     *  that took the press gets it back where it gave it. */
    TORIRS_TOUCH_CANCELLED
};

struct ToriRS_TouchFinger
{
    /** Set while a finger is in this slot. */
    int live;
    /** The backend's own id, any value: WebKit's identifiers are large, and
     *  emscripten hands them over as an int, so an iPhone's are as often
     *  negative as not. The id says which finger, never whether there is
     *  one -- that is `live`. */
    int64_t id;
    int start_x;
    int start_y;
    int x;
    int y;
    uint64_t began_ms;
    /** Wandered beyond the slop, so it can never become a tap or a hold. */
    int dragging;
    /** The long press already fired for this finger, so it is choosing from
     *  the menu it opened: moves are the pointer, the release is the click. */
    int held;
    /*
     * For the web black box's `touch` event only (ToriPlatformWeb_Telemetry):
     * the furthest this finger got from where it landed, squared, in canvas
     * pixels; how long after landing it crossed the slop (-1 while it has
     * not); and how many fingers were down when it landed. They decide
     * nothing -- they say, after a tap that did nothing, which gesture the
     * policy took it for and by how far.
     */
    int travel2_max;
    int crossed_ms;
    int began_count;
};

struct ToriRS_Touch
{
    struct ToriRS_TouchFinger finger[TORIRS_TOUCH_MAX];
    int count;
    /*
     * The world viewport, in CANVAS pixels, or w/h <= 0 when the caller has not
     * said. A one-finger drag that STARTED inside it turns the camera instead
     * of moving the pointer -- @see ToriRS_TouchSetViewport.
     */
    int view_x;
    int view_y;
    int view_w;
    int view_h;
    /**
     * The mouse button a one-finger drag is currently holding, or 0.
     *
     * TORIRSM_MIDDLE when the finger came down on the 3D world -- that is the
     * camera gesture. TORIRSM_LEFT everywhere else, because off the world a
     * drag is somebody moving a window, throwing a scrollbar or dragging an
     * inventory slot, and every one of those is a press-move-release the
     * client already implements for a mouse. Holding NOTHING, which is what
     * this used to do, makes all three impossible by touch: the widget under
     * the finger never sees a button go down, so there is nothing to drag.
     */
    uint8_t drag_button;
    /** Pinch/pan baselines, taken when the second finger lands. */
    int pinch_distance;
    int pan_x;
    int pan_y;
    /** The arrow key a two-finger pan is currently holding, or 0. */
    uint8_t pan_key;
    /** A gesture that is no longer a candidate for anything: set when a second
     *  finger joins, so lifting them does not emit two stray taps. */
    int multi;
    /**
     * Frames still to wait before telling the client the pointer is gone.
     *
     * A finger that lifts takes the pointer with it -- there is no cursor left
     * hovering where it was -- but the client cannot be told so in the same
     * frame as the tap. The click is dispatched against the PREVIOUS frame's
     * world pick (the pickset and hover tile app_world_pick_finish latched),
     * and clearing hover on the frame that carries the click would take the
     * "Walk here" row and the target out from under it. So the leave is
     * counted down and sent from ToriRS_TouchTick a frame later, which also
     * makes it independent of whether a host ticks before or after it pumps
     * its events.
     */
    int leave_countdown;
    /** The overlay test and its user pointer, or NULL. @see
     *  ToriRS_TouchSetOverlayTest. */
    ToriRS_TouchOverlayFn overlay;
    void* overlay_user;

    /** @see ToriRS_TouchSetGestureFrames. 0, the default, is the game's
     *  synthesis above. */
    int gesture_frames;
    /** The flag went off while a gesture was open: the next event or tick
     *  ends it, since turning it off has no bus to say so on. */
    int gesture_end_pending;
    struct ToriRS_GestureStream gesture;
    /** The pair as the last tick measured it, valid when `gesture_have`;
     *  cleared whenever the finger count changes, so the next tick takes a
     *  new baseline instead of reading the change as motion. */
    int gesture_have;
    /** A finger of the pair moved since that measurement. */
    int gesture_moved;
    double gesture_cx;
    double gesture_cy;
    double gesture_spread;
    double gesture_angle;
};

void
ToriRS_TouchReset(struct ToriRS_Touch* touch);

/**
 * Where the 3D world is on the canvas, so a drag that begins there can turn the
 * camera rather than drag the pointer across the interface.
 *
 * Set every frame by whatever knows the viewport's box; w/h <= 0 disables the
 * gesture, which is what a client with no world on screen wants.
 *
 * WHY THE CAMERA DRAG IS A MIDDLE-BUTTON DRAG
 *
 * The desktop already turns the camera by dragging with the middle button
 * (app_world_camera_mouse), including all the parts that are easy to get wrong:
 * the revision's `[camera] controls=` gate, the follow-cam split, and the
 * screen-space sign convention that keeps free and orbit cameras agreeing. A
 * finger drag therefore SYNTHESISES that gesture rather than reimplementing it,
 * so both inputs are the same code path and cannot drift.
 */
void
ToriRS_TouchSetViewport(struct ToriRS_Touch* touch, int x, int y, int w, int h);

/**
 * What is drawn OVER the world, so a drag that begins there is not the camera's.
 *
 * The viewport above is a RECTANGLE, and the client draws windows inside it: the
 * plugin panel, the developer chrome, a dropdown hanging out of one. A drag that
 * begins on one of those is somebody throwing its scrollbar or carrying it by
 * its title bar -- exactly the gesture the LEFT button exists for here -- but the
 * rectangle alone says "the world", so the drag was synthesised as a
 * middle-button camera turn instead. The camera then refuses it as well, because
 * every game-side gate already asks whether the chrome owns the pointer, and the
 * finger ends up driving nothing at all: the panel's scrollbar could be tapped
 * but never dragged.
 *
 * So the client hands the same question down. `fn` is asked about the point the
 * finger LANDED on, for the same reason the viewport test uses the start: a drag
 * that wanders off the window it grabbed is still that window's drag.
 *
 * NULL (the default) is "nothing is drawn over the world", which is what a host
 * with no such chrome wants and what the gesture did before this existed.
 */
void
ToriRS_TouchSetOverlayTest(
    struct ToriRS_Touch* touch, ToriRS_TouchOverlayFn fn, void* user);

/**
 * Two and more fingers as gesture frames (on != 0) instead of wheel notches
 * and arrow keys -- @see "Gesture frames instead" above.
 *
 * Off by default, and off it is the game exactly as it was. The editor turns
 * it on while its panel is open, through the platform that owns the touch
 * (each backend's PlatformWindow wraps its ToriRS_Touch; the consumers add the
 * PlatformWindow_SetTouchGestureFrames call beside
 * PlatformWindow_SetTouchOverlayTest -- docs/archive/2026-11/GESTURES.md). Turning it off in
 * the middle of a gesture ends that gesture on the next event or tick.
 */
void
ToriRS_TouchSetGestureFrames(struct ToriRS_Touch* touch, int on);

/** Is the touch policy making gesture frames of two fingers? A producer that
 *  also sees those fingers (SDL_MULTIGESTURE) leaves them to it. */
int
ToriRS_TouchGestureFrames(struct ToriRS_Touch const* touch);

/**
 * One finger event, in CANVAS pixels.
 *
 * `id` is the backend's, and only has to be stable from BEGAN to ENDED for one
 * finger; SDL's is a device-wide handle and Win32's is a per-contact word, and
 * neither is compared against anything but the ids already here.
 */
void
ToriRS_TouchEvent(
    struct ToriRS_Touch* touch,
    struct ToriRS_CmdBus* bus,
    enum ToriRS_TouchPhase phase,
    int64_t id,
    int canvas_x,
    int canvas_y,
    uint64_t now_ms);

/**
 * Give the hold timer a chance to fire.
 *
 * A long press has to become a right click while the finger is still STILL,
 * and a finger that is not moving generates no events -- so without this the
 * menu would only ever open on the next twitch. Call once a frame.
 *
 * Under ToriRS_TouchSetGestureFrames this is also where the pair is measured:
 * one PAN, PINCH and TWIST at most per tick, carrying the motion since the
 * last, so a 240 Hz touchscreen costs the bus no more than a 60 Hz one.
 */
void
ToriRS_TouchTick(
    struct ToriRS_Touch* touch,
    struct ToriRS_CmdBus* bus,
    uint64_t now_ms);

#endif
