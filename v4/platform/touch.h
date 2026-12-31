#ifndef V4_PLATFORM_TOUCH_H
#define V4_PLATFORM_TOUCH_H

/*
 * Fingers, before they are on the bus. What a tap, a long press, a drag and two fingers are is v3's
 * (src/input/torirs_touch.h), and the window of a phone has that in it already. It has to be told
 * where the world is, and what lies over it: there a drag turns the camera, elsewhere it moves what
 * is under it.
 *
 * A window without a glass can be played with fingers all the same: with --mobile its mouse is one
 * finger; and with --fingers FILE those of the file are the only ones, and what the window or a
 * played session has of a hand is left out. A line of it:
 *
 *     MS FINGER down|move|up|cancel X Y        since the first picture of the game, in the window
 */
#include "input/torirs_touch.h"

#include <stdbool.h>
#include <stdint.h>

struct PlatformWindow;
struct ToriRS_CmdBus;
struct Touch;

/* NULL: `path` does not open; it has said so. `path` NULL: there are no made-up ones. */
struct Touch*
Touch_New(
    struct PlatformWindow* window,
    bool mouse_is_finger,
    char const* path);
void
Touch_Free(struct Touch* t); /* NULL is fine */
void
Touch_SetHitTest(
    struct Touch* t,
    ToriRS_TouchOverlayFn is_on_interface,
    void* user);
/* In the canvas; w 0: no world is seen. */
void
Touch_SetWorld(
    struct Touch* t,
    int x,
    int y,
    int w,
    int h);
/* Where whoever reads the hands is to put what he read: `bus` itself, if they are no fingers. */
struct ToriRS_CmdBus*
Touch_InputBus(
    struct Touch* t,
    struct ToriRS_CmdBus* bus);
/* And then this, once a frame. */
void
Touch_PushInput(
    struct Touch* t,
    struct ToriRS_CmdBus* bus,
    uint64_t now_ms,
    bool loading); /* there is no picture of the game yet */

#endif
