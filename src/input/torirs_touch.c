#include "telemetry/telemetry.h"
#include "input/torirs_touch.h"

#include "cmd/cmdbus.h"
#include "input/torirs_input.h"
#include "log/torirs_log.h"
#include "platform/platform_web_telemetry.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Not M_PI: that is POSIX, not C, and a strict -std build has no such name. */
#define TOUCH_PI 3.14159265358979323846

static struct ToriRS_TouchFinger*
touch_find(struct ToriRS_Touch* touch, int64_t id)
{
    assert(touch);
    for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
        if( touch->finger[i].live && touch->finger[i].id == id )
            return &touch->finger[i];
    return NULL;
}

static struct ToriRS_TouchFinger*
touch_free_slot(struct ToriRS_Touch* touch)
{
    assert(touch);
    for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
        if( !touch->finger[i].live )
            return &touch->finger[i];
    return NULL;
}

static int
touch_far(struct ToriRS_TouchFinger const* finger, int slop)
{
    int dx;
    int dy;

    assert(finger);
    dx = finger->x - finger->start_x;
    dy = finger->y - finger->start_y;
    return (dx * dx) + (dy * dy) > slop * slop;
}

/** Distance between the two live fingers, and their midpoint. -1 when there
 *  are not two. */
static int
touch_spread(struct ToriRS_Touch const* touch, int* out_mid_x, int* out_mid_y)
{
    struct ToriRS_TouchFinger const* first = NULL;
    struct ToriRS_TouchFinger const* second = NULL;
    long dx;
    long dy;
    long square;
    int root = 0;

    assert(touch);
    for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
    {
        if( !touch->finger[i].live )
            continue;
        if( !first )
            first = &touch->finger[i];
        else if( !second )
            second = &touch->finger[i];
    }
    if( !first || !second )
        return -1;

    if( out_mid_x )
        *out_mid_x = (first->x + second->x) / 2;
    if( out_mid_y )
        *out_mid_y = (first->y + second->y) / 2;

    dx = first->x - second->x;
    dy = first->y - second->y;
    square = (dx * dx) + (dy * dy);
    /* Integer square root by walking: no libm on this path, and the answer is
     * only ever compared against a threshold. */
    while( (long)(root + 1) * (root + 1) <= square )
        root++;
    return root;
}

static void
touch_click(struct ToriRS_CmdBus* bus, int button, int x, int y)
{
    assert(bus);
    /* The move first, and it is not decoration: the client tracks hover from
     * pointer motion, so a button arriving somewhere the pointer has never
     * been is a click on whatever was under the LAST place it was. */
    CmdBus_PushMouseMove(bus, (int16_t)x, (int16_t)y);
    CmdBus_PushMouseButton(
        bus, TORIRS_CMD_INPUT_MOUSE_DOWN, (uint8_t)button, (int16_t)x, (int16_t)y);
    CmdBus_PushMouseButton(
        bus, TORIRS_CMD_INPUT_MOUSE_UP, (uint8_t)button, (int16_t)x, (int16_t)y);
}

static void
touch_release_pan(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus)
{
    assert(touch);
    assert(bus);
    if( !touch->pan_key )
        return;
    CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_UP, touch->pan_key);
    touch->pan_key = 0;
}

/** Hold the arrow this pan is asking for, releasing whichever was held. */
static void
touch_hold_pan(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus, uint8_t key)
{
    assert(touch);
    assert(bus);
    if( touch->pan_key == key )
        return;
    touch_release_pan(touch, bus);
    if( !key )
        return;
    touch->pan_key = key;
    CmdBus_PushKey(bus, TORIRS_CMD_INPUT_KEY_DOWN, key);
}

void
ToriRS_TouchSetViewport(struct ToriRS_Touch* touch, int x, int y, int w, int h)
{
    assert(touch);
    touch->view_x = x;
    touch->view_y = y;
    touch->view_w = w;
    touch->view_h = h;
}

void
ToriRS_TouchSetOverlayTest(struct ToriRS_Touch* touch, ToriRS_TouchOverlayFn fn, void* user)
{
    assert(touch);
    /* fn NULL is "nothing covers the world", the state this started in, so it
     * is a value rather than a contract violation. */
    touch->overlay = fn;
    touch->overlay_user = user;
}

/** Did this finger come down on the 3D world? Tested against the finger's
 *  START, not its current position: a camera drag that wanders onto the
 *  interface is still the same drag. */
static int
touch_started_in_view(struct ToriRS_Touch const* touch, struct ToriRS_TouchFinger const* finger)
{
    if( touch->view_w <= 0 || touch->view_h <= 0 )
        return 0;
    if( finger->start_x < touch->view_x || finger->start_x >= touch->view_x + touch->view_w ||
        finger->start_y < touch->view_y || finger->start_y >= touch->view_y + touch->view_h )
        return 0;
    /* Inside the box is not yet "on the world": a window drawn over the
     * viewport owns what lands on it, and a drag there is that window's rather
     * than the camera's. @see ToriRS_TouchSetOverlayTest. */
    if( touch->overlay && touch->overlay(touch->overlay_user, finger->start_x, finger->start_y) )
        return 0;
    return 1;
}

/** Let go of whichever button a one-finger drag is holding, if any. */
static void
touch_release_drag(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus, int x, int y)
{
    if( !touch->drag_button )
        return;
    CmdBus_PushMouseButton(
        bus, TORIRS_CMD_INPUT_MOUSE_UP, touch->drag_button, (int16_t)x, (int16_t)y);
    touch->drag_button = 0;
}

/*
 * One line in the web black box per finger that lifts: what the policy took
 * it for. A tap that did nothing on a tablet is either a tap the policy never
 * saw as one (`out` drag/hold/multi, and `travel` against `slop` says by how
 * far) or a click that landed on nothing (the `ui_click` and `menu_use`
 * events after it). Nothing anywhere but the web: the call compiles away.
 *
 *   out      tap | drag | hold | multi
 *   btn      the button a drag held: camera (MIDDLE) | widget (LEFT) | none
 *   ms       finger down to finger up, by this layer's clock (a stalled
 *            frame delays both edges, so this is not the finger's own time)
 *   travel   furthest from the landing point, canvas pixels
 *   slop     the slop this finger was held to: TORIRS_TOUCH_CAMERA_SLOP on
 *            the world, TORIRS_TOUCH_SLOP elsewhere
 *   end      lift point's distance from the landing point, canvas pixels
 *   cross_ms when the slop was crossed, -1 never
 *   fingers  fingers already down when this one landed
 */
static int
touch_isqrt(int square)
{
    int root = 0;
    while( (root + 1) * (root + 1) <= square )
        root++;
    return root;
}

static void
touch_report_end(
    struct ToriRS_Touch const* touch,
    struct ToriRS_TouchFinger const* finger,
    int canvas_x,
    int canvas_y,
    uint64_t now_ms)
{
    char const* out = "tap";
    char const* btn = "none";
    int dx;
    int dy;

    assert(touch);
    assert(finger);
    dx = canvas_x - finger->start_x;
    dy = canvas_y - finger->start_y;
    if( touch->multi )
        out = "multi";
    else if( finger->dragging )
        out = "drag";
    else if( finger->held )
        out = "hold";
    if( touch->drag_button == TORIRSM_MIDDLE )
        btn = "camera";
    else if( touch->drag_button == TORIRSM_LEFT )
        btn = "widget";
    TORI_TELEM_EVENT(WEB_EVENTS, 
        "touch",
        "{\"out\":\"%s\",\"btn\":\"%s\",\"ms\":%d,\"travel\":%d,\"end\":%d,\"slop\":%d,"
        "\"cross_ms\":%d,\"fingers\":%d,\"x\":%d,\"y\":%d}",
        out,
        btn,
        (int)(now_ms - finger->began_ms),
        touch_isqrt(finger->travel2_max),
        touch_isqrt((dx * dx) + (dy * dy)),
        touch_started_in_view(touch, finger) ? TORIRS_TOUCH_CAMERA_SLOP : TORIRS_TOUCH_SLOP,
        finger->crossed_ms,
        finger->began_count,
        finger->start_x,
        finger->start_y);
}

void
ToriRS_TouchReset(struct ToriRS_Touch* touch)
{
    assert(touch);
    memset(touch, 0, sizeof(*touch));
    touch->pinch_distance = -1;
    ToriRS_GestureStreamReset(&touch->gesture);
}

int
ToriRS_TouchGestureFrames(struct ToriRS_Touch const* touch)
{
    assert(touch);
    return touch->gesture_frames;
}

void
ToriRS_TouchSetGestureFrames(struct ToriRS_Touch* touch, int on)
{
    assert(touch);
    on = on ? 1 : 0;
    if( on == touch->gesture_frames )
        return;
    touch->gesture_frames = on;
    touch->gesture_have = 0;
    touch->gesture_moved = 0;
    /* Off: whatever is open ends on the next event or tick. On again before
     * that: the pending ENDs still go out first (the stream is left as it
     * is, so they know what to end), then the new gesture measures afresh. */
    if( !on )
        touch->gesture_end_pending = 1;
}

/* ---- gesture frames (ToriRS_TouchSetGestureFrames) ---------------------- */

/** The pair as a gesture reads it: the centroid of EVERY live finger (three
 *  fingers pan as three), and the spread and direction of the first two.
 *  The finger count; under two, nothing is measured. */
static int
touch_gesture_measure(
    struct ToriRS_Touch const* touch,
    double* out_cx,
    double* out_cy,
    double* out_spread,
    double* out_angle)
{
    struct ToriRS_TouchFinger const* first = NULL;
    struct ToriRS_TouchFinger const* second = NULL;
    double sum_x = 0.0;
    double sum_y = 0.0;
    int live = 0;
    double dx;
    double dy;

    for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
    {
        struct ToriRS_TouchFinger const* f = &touch->finger[i];
        if( !f->live )
            continue;
        if( !first )
            first = f;
        else if( !second )
            second = f;
        sum_x += f->x;
        sum_y += f->y;
        live++;
    }
    if( live < 2 )
        return live;
    *out_cx = sum_x / (double)live;
    *out_cy = sum_y / (double)live;
    /* From the second finger to the first, in canvas axes (y down), so an
     * increasing angle is a clockwise turn on screen. */
    dx = (double)(first->x - second->x);
    dy = (double)(first->y - second->y);
    *out_spread = sqrt(dx * dx + dy * dy);
    *out_angle = atan2(dy, dx);
    return live;
}

/** Measure the pair and, if it moved since the last measurement, step the
 *  gesture stream with the difference. The first measurement after a count
 *  change is only the baseline. `final`: the last step before the gestures
 *  end, which begins none (@see ToriRS_GestureStreamPairFinal). */
static void
touch_gesture_step(
    struct ToriRS_Touch* touch,
    struct ToriRS_CmdBus* bus,
    uint64_t now_ms,
    int final)
{
    double cx = 0.0;
    double cy = 0.0;
    double spread = 0.0;
    double angle = 0.0;
    int fingers;

    fingers = touch_gesture_measure(touch, &cx, &cy, &spread, &angle);
    if( fingers < 2 )
        return;
    if( touch->gesture_have && touch->gesture_moved )
    {
        double scale = 1.0;
        double turn = angle - touch->gesture_angle;

        /* A spread of zero (two fingers reported on one pixel) has no ratio;
         * the step is a pan only, and the next one measures from here. */
        if( spread > 0.0 && touch->gesture_spread > 0.0 )
            scale = spread / touch->gesture_spread;
        while( turn > TOUCH_PI )
            turn -= 2.0 * TOUCH_PI;
        while( turn < -TOUCH_PI )
            turn += 2.0 * TOUCH_PI;
        (final ? ToriRS_GestureStreamPairFinal : ToriRS_GestureStreamPair)(
            &touch->gesture,
            bus,
            (int)floor(cx + 0.5),
            (int)floor(cy + 0.5),
            cx - touch->gesture_cx,
            cy - touch->gesture_cy,
            scale,
            turn,
            fingers > 255 ? 255 : fingers,
            LIBTORIRS_GESTURE_FLAG_TOUCH,
            now_ms);
    }
    else if( touch->gesture_have )
        return;
    touch->gesture_have = 1;
    touch->gesture_moved = 0;
    touch->gesture_cx = cx;
    touch->gesture_cy = cy;
    touch->gesture_spread = spread;
    touch->gesture_angle = angle;
}

/** The finger count is about to change: what the pair did since the last tick
 *  goes out first, then every open gesture ends -- two fingers and three are
 *  different gestures, and one finger is none. */
static void
touch_gesture_close(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus, uint64_t now_ms)
{
    if( touch->count >= 2 )
        touch_gesture_step(touch, bus, now_ms, 1);
    ToriRS_GestureStreamEndAll(&touch->gesture, bus);
    touch->gesture_have = 0;
    touch->gesture_moved = 0;
}

/** The flag went off mid-gesture: end it now that there is a bus. */
static void
touch_gesture_flush_pending(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus)
{
    if( !touch->gesture_end_pending )
        return;
    touch->gesture_end_pending = 0;
    ToriRS_GestureStreamEndAll(&touch->gesture, bus);
}

/** The pinch and the pan, from whatever the two live fingers are doing. */
static void
touch_two_finger(struct ToriRS_Touch* touch, struct ToriRS_CmdBus* bus)
{
    int mid_x = 0;
    int mid_y = 0;
    int spread;

    assert(touch);
    assert(bus);

    spread = touch_spread(touch, &mid_x, &mid_y);
    if( spread < 0 )
        return;
    if( touch->pinch_distance < 0 )
    {
        touch->pinch_distance = spread;
        touch->pan_x = mid_x;
        touch->pan_y = mid_y;
        return;
    }

    /*
     * Pinch first, and only ONE of the two per pass.
     *
     * Two fingers moving apart also move their midpoint, so a pinch read as a
     * pan as well would zoom and swing the camera at once. Distance is the more
     * deliberate of the two, so it wins the pass.
     */
    if( abs(spread - touch->pinch_distance) >= TORIRS_TOUCH_PINCH_STEP )
    {
        /*
         * Fingers APART is zoom IN, which is a positive notch.
         *
         * app_world_camera_mouse subtracts the wheel from the eye height, so
         * positive lowers the eye and brings the world closer -- the same
         * direction a wheel pushed forward means everywhere else in the client.
         * Spelled out because it was backwards: pushing the fingers apart made
         * the world recede, which is the one thing a pinch cannot be allowed
         * to do -- every other application on the device agrees about this, and
         * the hand does not consult a manual.
         */
        CmdBus_PushMouseWheel(bus, spread > touch->pinch_distance ? (int16_t)1 : (int16_t)-1);
        touch->pinch_distance = spread;
        touch->pan_x = mid_x;
        touch->pan_y = mid_y;
        return;
    }

    {
        int const dx = mid_x - touch->pan_x;
        int const dy = mid_y - touch->pan_y;

        if( abs(dx) >= TORIRS_TOUCH_PAN_STEP && abs(dx) >= abs(dy) )
        {
            /* Dragged right turns the camera LEFT, the way a hand on a globe
             * moves the globe and not the eye. */
            touch_hold_pan(touch, bus, (uint8_t)(dx > 0 ? TORIRSK_LEFT : TORIRSK_RIGHT));
            touch->pan_x = mid_x;
            touch->pan_y = mid_y;
        }
        else if( abs(dy) >= TORIRS_TOUCH_PAN_STEP )
        {
            touch_hold_pan(touch, bus, (uint8_t)(dy > 0 ? TORIRSK_UP : TORIRSK_DOWN));
            touch->pan_x = mid_x;
            touch->pan_y = mid_y;
        }
    }
}

void
ToriRS_TouchEvent(
    struct ToriRS_Touch* touch,
    struct ToriRS_CmdBus* bus,
    enum ToriRS_TouchPhase phase,
    int64_t id,
    int canvas_x,
    int canvas_y,
    uint64_t now_ms)
{
    struct ToriRS_TouchFinger* finger;

    assert(touch);
    assert(bus);
    touch_gesture_flush_pending(touch, bus);

    if( phase == TORIRS_TOUCH_BEGAN )
    {
        /* The pointer is back before the last one's departure was ever sent. */
        touch->leave_countdown = 0;
        /* Whatever this finger is about to synthesize -- a click, a drag, a
         * pair's frames -- is a finger's (TORIRS_CMD_INPUT_TOUCH_BEGAN): the
         * hint strip's touch words. */
        CmdBus_PushTouchBegan(bus);
        /* Before this finger is counted: the pair's motion so far belongs to
         * the gesture it ends. A finger the policy will not follow (a ninth,
         * or a repeated BEGAN of one already down) changes no count, but
         * closing on it costs one baseline and nothing else. */
        if( touch->gesture_frames )
            touch_gesture_close(touch, bus, now_ms);
        /*
         * A backend that begins an id it never ended is describing a driver,
         * not making a mistake -- a finger lost to a focus change never sends
         * its up. Reuse the slot rather than leaking it.
         */
        finger = touch_find(touch, id);
        if( !finger )
        {
            finger = touch_free_slot(touch);
            if( !finger )
                return; /* more fingers than we follow: ignore the extras */
            touch->count++;
        }
        finger->live = 1;
        finger->id = id;
        finger->start_x = canvas_x;
        finger->start_y = canvas_y;
        finger->x = canvas_x;
        finger->y = canvas_y;
        finger->began_ms = now_ms;
        finger->dragging = 0;
        finger->held = 0;
        finger->travel2_max = 0;
        finger->crossed_ms = -1;
        finger->began_count = touch->count;
        if( touch->count >= 2 )
        {
            /*
             * A second finger ends the first one's candidacy for a tap.
             *
             * Otherwise a pinch leaves two taps behind when the fingers come
             * up, and on a frame where the world fills the screen those are two
             * clicks into the scene -- the player walks off in the middle of a
             * zoom.
             */
            touch->multi = 1;
            touch->pinch_distance = -1;
            for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
                touch->finger[i].dragging = 1;
        }
        else
        {
            /* Hover follows the finger down, so the client knows what is under
             * it before anything is pressed. */
            CmdBus_PushMouseMove(bus, (int16_t)canvas_x, (int16_t)canvas_y);
        }
        return;
    }

    finger = touch_find(touch, id);
    if( !finger )
        return;

    finger->x = canvas_x;
    finger->y = canvas_y;
    {
        int const dx = canvas_x - finger->start_x;
        int const dy = canvas_y - finger->start_y;
        int const d2 = (dx * dx) + (dy * dy);
        if( d2 > finger->travel2_max )
            finger->travel2_max = d2;
    }

    if( phase == TORIRS_TOUCH_MOVED )
    {
        if( touch->count >= 2 )
        {
            /* A second finger turns this into a pinch/pan, so the one-finger
             * camera drag ends here rather than staying held through it. */
            touch_release_drag(touch, bus, canvas_x, canvas_y);
            /* Gesture frames are measured once a tick, not per event: note
             * the motion, and ToriRS_TouchTick reads it. */
            if( touch->gesture_frames )
                touch->gesture_moved = 1;
            else
                touch_two_finger(touch, bus);
            return;
        }
        /*
         * The long press already fired, so this finger is choosing from the
         * minimenu it opened. Its travel is the pointer sliding down the rows
         * -- the hover highlight follows it -- and never a drag: a button
         * going down here would land on the popup as a press, and a press is
         * how the popup selects. The release, below, is the click.
         */
        if( finger->held )
        {
            CmdBus_PushMouseMove(bus, (int16_t)canvas_x, (int16_t)canvas_y);
            return;
        }

        /* Past the interface's slop, and -- if the finger landed on the
         * world -- past the camera's wider one too: a quick tap on the world
         * slides 12-25 px as it lifts, and at 12 that tap was a camera drag
         * that clicked nothing (TORIRS_TOUCH_CAMERA_SLOP says how we know).
         * The world question is asked only once the small slop is crossed,
         * so a still finger never pays for the overlay test. */
        if( !finger->dragging && touch_far(finger, TORIRS_TOUCH_SLOP) &&
            (!touch_started_in_view(touch, finger) ||
             touch_far(finger, TORIRS_TOUCH_CAMERA_SLOP)) )
        {
            finger->dragging = 1;
            finger->crossed_ms = (int)(now_ms - finger->began_ms);
        }

        /*
         * A drag holds a button down, and WHICH button is the whole policy.
         *
         * On the 3D world it is the MIDDLE one, so the drag lands in
         * app_world_camera_mouse -- the same path the desktop turns the camera
         * with, and with the follow-cam split, the pitch clamps and the
         * screen-space sign convention already applied. Reimplementing the
         * rotation here would be a second copy of all three.
         *
         * Anywhere else it is the LEFT one. Off the world a drag is somebody
         * moving the plugin window by its title bar, throwing a scrollbar, or
         * dragging an inventory slot -- and all three are a press, some moves
         * and a release, which the client already implements for a mouse and
         * which no widget can begin without a button going down. This used to
         * send the moves alone: the pointer tracked the finger perfectly and
         * nothing could be dragged anywhere, because from the widget's side no
         * press had ever happened.
         *
         * Either way the button goes down only once the finger has passed the
         * slop, so a TAP is still a tap -- the walk-here click and the ordinary
         * widget press are the common gestures and must not be swallowed by a
         * drag that never moved.
         */
        if( finger->dragging )
        {
            if( !touch->drag_button )
            {
                touch->drag_button = touch_started_in_view(touch, finger)
                                         ? (uint8_t)TORIRSM_MIDDLE
                                         : (uint8_t)TORIRSM_LEFT;
                /* TORIRS_TOUCH_DEBUG=1: which gesture this drag became, and
                 * why. MIDDLE is the camera; LEFT is the widget under the
                 * finger. The overlay's answer is the whole decision. */
                {
                    static int dbg = -1;
                    if( dbg < 0 )
                        dbg = ToriTelemetry_DebugEnv("TORIRS_TOUCH_DEBUG") ? 1 : 0;
                    if( dbg )
                        TORIRS_REPORT(
                            "touch: drag from %d,%d button=%s view=%d,%d %dx%d overlay=%d\n",
                            finger->start_x, finger->start_y,
                            touch->drag_button == TORIRSM_MIDDLE ? "MIDDLE(camera)" : "LEFT(widget)",
                            touch->view_x, touch->view_y, touch->view_w, touch->view_h,
                            touch->overlay
                                ? touch->overlay(touch->overlay_user, finger->start_x, finger->start_y)
                                : -1);
                }
                /* From where the finger STARTED, so the first delta is the
                 * distance actually travelled rather than a jump -- and so a
                 * window is grabbed by the point the finger landed on rather
                 * than snapping to wherever the slop was crossed. */
                CmdBus_PushMouseMove(
                    bus, (int16_t)finger->start_x, (int16_t)finger->start_y);
                CmdBus_PushMouseButton(
                    bus,
                    TORIRS_CMD_INPUT_MOUSE_DOWN,
                    touch->drag_button,
                    (int16_t)finger->start_x,
                    (int16_t)finger->start_y);
            }
            CmdBus_PushMouseMove(bus, (int16_t)canvas_x, (int16_t)canvas_y);
            return;
        }

        /* Not a drag yet -- inside the slop, still a candidate for a tap or a
         * long press. The pointer follows the finger so the client knows what
         * is under it, and no button is held. */
        CmdBus_PushMouseMove(bus, (int16_t)canvas_x, (int16_t)canvas_y);
        return;
    }

    /* ENDED or CANCELLED */
    /* The lifting finger's last position is already in: its travel since
     * the tick goes out with the gesture it ends. */
    if( touch->gesture_frames && touch->count >= 2 )
    {
        touch->gesture_moved = 1;
        touch_gesture_close(touch, bus, now_ms);
    }
    /* Before the drag's button is let go: which button it held is part of
     * what the gesture was. */
    touch_report_end(touch, finger, canvas_x, canvas_y, now_ms);
    if( phase == TORIRS_TOUCH_CANCELLED )
    {
        touch_release_drag(touch, bus, finger->start_x, finger->start_y);
        /* Taken by the system: it chose nothing. */
        finger->dragging = 1;
    }
    else
        touch_release_drag(touch, bus, canvas_x, canvas_y);
    /*
     * A tap is a click, and so is the lift after a long press: the press
     * opened the minimenu under the finger, the finger slid to a row, and
     * lifting there is how the row is chosen -- one gesture, not a hold and
     * then a second tap. The popup selects on the press edge, so the click
     * goes where the finger LIFTED. A lift without any travel lands on the
     * popup's own title bar, which the popup swallows, so a long press that
     * was only a long press still runs nothing.
     */
    if( !touch->multi && !finger->dragging )
    {
        /* Where the click lands: a TAP clicks where the finger LANDED, the
         * lift after a long press where it LIFTED. A finger rolls as it
         * comes off the glass, up to the slop, and the slop is a quarter of
         * a 40-pixel stone: a tap that landed on one button registered on
         * its neighbour. The person aimed at the landing point. The long
         * press is the other way round by design (the row is chosen by
         * where the finger stops), and `held` says which gesture this was. */
        if( finger->held )
            touch_click(bus, TORIRSM_LEFT, canvas_x, canvas_y);
        else
            touch_click(bus, TORIRSM_LEFT, finger->start_x, finger->start_y);
    }

    finger->live = 0;
    if( touch->count > 0 )
        touch->count--;
    if( touch->count < 2 )
    {
        touch_release_pan(touch, bus);
        touch->pinch_distance = -1;
    }
    if( touch->count == 0 )
    {
        touch->multi = 0;
        /*
         * The pointer went up with the finger.
         *
         * A mouse leaves its cursor wherever it stopped, and everything the
         * client hangs off the hover position -- the tile under the pointer,
         * the mouseover text, the world pick -- is right to keep describing
         * that spot. A finger leaves nothing behind, so without this the last
         * tap becomes a cursor that never moves again: the tile indicator
         * highlights the tile that was tapped minutes ago, and the pick runs
         * every frame to re-answer a question nobody is asking.
         *
         * Counted down rather than sent here -- @see leave_countdown.
         */
        touch->leave_countdown = 2;
    }
}

void
ToriRS_TouchTick(
    struct ToriRS_Touch* touch,
    struct ToriRS_CmdBus* bus,
    uint64_t now_ms)
{
    assert(touch);
    assert(bus);
    touch_gesture_flush_pending(touch, bus);
    if( touch->gesture_frames && touch->count >= 2 )
        touch_gesture_step(touch, bus, now_ms, 0);

    /* The deferred "the finger left" from the last release, once no finger has
     * come back down in the meantime. */
    if( touch->leave_countdown > 0 && touch->count == 0 )
    {
        touch->leave_countdown--;
        if( touch->leave_countdown == 0 )
            CmdBus_PushMouseLeave(bus);
    }

    if( touch->count != 1 || touch->multi )
        return;
    for( int i = 0; i < TORIRS_TOUCH_MAX; i++ )
    {
        struct ToriRS_TouchFinger* finger = &touch->finger[i];

        if( !finger->live || finger->held || finger->dragging )
            continue;
        if( now_ms - finger->began_ms < TORIRS_TOUCH_HOLD_MS )
            continue;
        /* Fired while the finger is still down -- that is what makes a long
         * press feel like a press and not a slow tap. From here the finger is
         * choosing from the menu this opened; `held` is what turns its moves
         * into the pointer and its release into the click that picks a row. */
        finger->held = 1;
        touch_click(bus, TORIRSM_RIGHT, finger->x, finger->y);
    }
}
