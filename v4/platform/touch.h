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

/* `path`: a script of simulated touches, NULL for none. NULL: it cannot be read, and that was
 * logged. */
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
/* Where the world is on the canvas; `w` 0: it is not visible. */
void
Touch_SetWorldView(
    struct Touch* t,
    int x,
    int y,
    int w,
    int h);
/* The bus that takes the window's input: the game's, or one whose mouse is turned into touches
 * first. */
struct ToriRS_CmdBus*
Touch_GetInputBus(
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
