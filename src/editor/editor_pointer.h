#ifndef SRC_EDITOR_EDITOR_POINTER_H
#define SRC_EDITOR_EDITOR_POINTER_H

/*
 * The editor's one pointer convention, as small pure functions every view
 * that has a canvas uses, so the World, the Minimap, the world map and the
 * model wells answer the same hand the same way (owner, 2026-12-13: "MMB
 * should scroll and you should have sensible touchpad controls ... the model
 * previewer, that needs to allow mmb rotate view"):
 *
 *   middle-drag            move the view: pan a 2D view, orbit a 3D model
 *                          (Shift+middle-drag pans a 3D one); held until the
 *                          release wherever the pointer goes, never a click
 *   double middle-click    frame the view again (the view's Reset)
 *   wheel                  zoom, toward what is under the pointer
 *   Ctrl+wheel, pinch      zoom (a Windows precision touchpad and a browser
 *                          send their pinch as Ctrl+wheel, a Mac as magnify)
 *   two-finger scroll      pan a 2D view, orbit a 3D model -- only when the
 *                          platform says the deltas came from a trackpad; a
 *                          wheel it cannot tell from one stays a zoom
 *
 * Header-only and free of the chrome and the App, so the chrome's wheel
 * routing, the App's middle button and the tests share one answer.
 */

#include <math.h>

/** How a frame's wheel-shaped input reads under the convention. */
enum EditorPointerWheelKind
{
    /** Nothing this frame. */
    EDITOR_POINTER_WHEEL_NONE = 0,
    /** A zoom by EditorPointer_WheelZoomQ16 of the notches (a mouse wheel,
     *  with or without Ctrl, or a trackpad's Ctrl+scroll -- the Windows
     *  precision touchpad's pinch). */
    EDITOR_POINTER_WHEEL_ZOOM,
    /** A pinch the platform measured (a Mac's magnify, a browser's): zoom by
     *  its ratio. */
    EDITOR_POINTER_WHEEL_PINCH,
    /** A trackpad's two-finger scroll: move the view (pan / orbit) by the
     *  exact deltas. */
    EDITOR_POINTER_WHEEL_MOVE,
};

/** What the platform layer reports for one frame (LibToriRS_Input's curr). */
struct EditorPointerWheelInput
{
    /** Integer notches, positive away from the user. */
    int wheel;
    /** The exact scroll, surface px, +dy scroll up, +dx scroll right. */
    float scroll_dx;
    float scroll_dy;
    /** The platform's word that a trackpad sent the exact scroll (SDL: the
     *  deltas are fractions of a notch; the web: pixel deltas that are not
     *  whole 120ths; a Mac: AppKit's precise deltas). */
    int trackpad;
    /** Ctrl (Command on a Mac) held. */
    int ctrl;
    /** A measured pinch ratio this frame, 0 for none. */
    float pinch_scale;
};

/**
 * The convention's reading of one frame, in the order that keeps a motion
 * from being applied twice: a measured pinch first, then Ctrl (a zoom
 * whatever the device), then a trackpad's scroll (a move), then a plain
 * wheel (a zoom). A trackpad's scroll ALSO rounds out to integer notches on
 * some platforms; those are the scroll's, not a second zoom.
 *
 * A mouse wheel is never a move: a platform that cannot tell the two apart
 * reports `trackpad` 0 and the wheel zooms.
 */
static inline enum EditorPointerWheelKind
EditorPointer_WheelKind(struct EditorPointerWheelInput const* in)
{
    int const scrolled = in->scroll_dx != 0.0f || in->scroll_dy != 0.0f;

    if( in->pinch_scale > 0.0f )
        return EDITOR_POINTER_WHEEL_PINCH;
    if( in->ctrl && (in->wheel != 0 || in->scroll_dy != 0.0f) )
        return EDITOR_POINTER_WHEEL_ZOOM;
    if( in->trackpad && scrolled )
        return EDITOR_POINTER_WHEEL_MOVE;
    if( in->wheel != 0 )
        return EDITOR_POINTER_WHEEL_ZOOM;
    return EDITOR_POINTER_WHEEL_NONE;
}

/** One wheel notch's zoom: 15% closer a notch away from the user. Small
 *  enough that a spun wheel reads as a glide rather than as jumps. */
#define EDITOR_POINTER_WHEEL_ZOOM_STEP 1.15

/**
 * The notches a zoom frame is worth, positive away from the user (closer):
 * the exact deltas when a trackpad sent them (a fraction of a notch is a
 * fraction of the step), the integer wheel otherwise. `px_per_notch` 0 when
 * the platform sent no exact deltas.
 */
static inline double
EditorPointer_ZoomNotches(
    struct EditorPointerWheelInput const* in,
    int px_per_notch)
{
    if( in->trackpad && px_per_notch > 0 && in->scroll_dy != 0.0f )
        return (double)in->scroll_dy / (double)px_per_notch;
    return (double)in->wheel;
}

/**
 * The ratio a zoom of `notches` is, q16 (> 65536 closer), the convention's
 * VIEW_ZOOM value: EDITOR_POINTER_WHEEL_ZOOM_STEP ^ notches, at least 1 and
 * inside an int.
 */
static inline int
EditorPointer_WheelZoomQ16(double notches)
{
    double q = pow(EDITOR_POINTER_WHEEL_ZOOM_STEP, notches) * 65536.0 + 0.5;
    if( q < 1.0 )
        q = 1.0;
    if( q > 2147483000.0 )
        q = 2147483000.0;
    return (int)q;
}

/**
 * The pitch a 3D view may be turned to, signed, in the 2048-a-turn units the
 * renderer uses: a little short of straight down and straight up, so a model
 * is never turned over its own top and drawn upside down.
 */
#define EDITOR_POINTER_PITCH_LIMIT 480

/** `pitch` (0..2047, wrapping) moved by `step` and kept inside
 *  +-EDITOR_POINTER_PITCH_LIMIT, as 0..2047 again. */
static inline int
EditorPointer_PitchStep(
    int pitch,
    int step)
{
    int signed_pitch = pitch & 2047;

    if( signed_pitch >= 1024 )
        signed_pitch -= 2048;
    signed_pitch += step;
    if( signed_pitch > EDITOR_POINTER_PITCH_LIMIT )
        signed_pitch = EDITOR_POINTER_PITCH_LIMIT;
    if( signed_pitch < -EDITOR_POINTER_PITCH_LIMIT )
        signed_pitch = -EDITOR_POINTER_PITCH_LIMIT;
    return signed_pitch & 2047;
}

/** Two presses this close in time and space are a double click. */
#define EDITOR_POINTER_DOUBLE_MS 400
#define EDITOR_POINTER_DOUBLE_SLOP_PX 6
/** A press that travels further than this before its release was a drag,
 *  and never half of a double click. */
#define EDITOR_POINTER_DRAG_SLOP_PX 4

/**
 * One button's drag over a view, as a state machine the caller feeds with
 * the button's edges and the pointer: press, moves, release. A press that
 * travelled became a drag (`dragged`); a press that did not, followed by
 * another inside EDITOR_POINTER_DOUBLE_MS and _SLOP_PX, is a double click.
 */
struct EditorPointerDrag
{
    /** The button is down and the drag belongs to the view it began on. */
    int active;
    /** It moved past EDITOR_POINTER_DRAG_SLOP_PX since the press. */
    int dragged;
    /** This press was the second of a double click: its release starts
     *  nothing (a third quick click is not a second double). */
    int doubled;
    int press_x;
    int press_y;
    int last_x;
    int last_y;
    /** The last press that ended as a click (not a drag), for the double. */
    int click_valid;
    unsigned click_ms;
    int click_x;
    int click_y;
};

/** The button went down at (x, y), at `now_ms`. Returns 1 when this press
 *  is the second of a double click (the first's record is then spent). */
static inline int
EditorPointerDrag_Press(
    struct EditorPointerDrag* d,
    int x,
    int y,
    unsigned now_ms)
{
    int const near_x = x - d->click_x <= EDITOR_POINTER_DOUBLE_SLOP_PX && d->click_x - x <= EDITOR_POINTER_DOUBLE_SLOP_PX;
    int const near_y = y - d->click_y <= EDITOR_POINTER_DOUBLE_SLOP_PX && d->click_y - y <= EDITOR_POINTER_DOUBLE_SLOP_PX;
    int const twice = d->click_valid && near_x && near_y && now_ms - d->click_ms <= EDITOR_POINTER_DOUBLE_MS;

    d->active = 1;
    d->dragged = 0;
    d->press_x = d->last_x = x;
    d->press_y = d->last_y = y;
    d->doubled = twice;
    d->click_valid = 0;
    return twice;
}

/** The pointer is at (x, y) while the button is held: the travel since the
 *  last move in `out_dx`, `out_dy`. Returns 1 when it moved. */
static inline int
EditorPointerDrag_Move(
    struct EditorPointerDrag* d,
    int x,
    int y,
    int* out_dx,
    int* out_dy)
{
    *out_dx = 0;
    *out_dy = 0;
    if( !d->active || (x == d->last_x && y == d->last_y) )
        return 0;
    *out_dx = x - d->last_x;
    *out_dy = y - d->last_y;
    d->last_x = x;
    d->last_y = y;
    if( x - d->press_x > EDITOR_POINTER_DRAG_SLOP_PX || d->press_x - x > EDITOR_POINTER_DRAG_SLOP_PX
        || y - d->press_y > EDITOR_POINTER_DRAG_SLOP_PX || d->press_y - y > EDITOR_POINTER_DRAG_SLOP_PX )
        d->dragged = 1;
    return 1;
}

/** The button came up at `now_ms`. A press that never travelled is kept as
 *  the first half of a double click. */
static inline void
EditorPointerDrag_Release(
    struct EditorPointerDrag* d,
    unsigned now_ms)
{
    if( d->active && !d->dragged && !d->doubled )
    {
        d->click_valid = 1;
        d->click_ms = now_ms;
        d->click_x = d->press_x;
        d->click_y = d->press_y;
    }
    else
        d->click_valid = 0;
    d->active = 0;
    d->dragged = 0;
    d->doubled = 0;
}

#endif /* SRC_EDITOR_EDITOR_POINTER_H */
