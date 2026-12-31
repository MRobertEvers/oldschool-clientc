#ifndef V4_DEVICE_H
#define V4_DEVICE_H

/*
 * What the player's hands do: which keys and buttons are down now, where the pointer is, and what
 * of that changed in this frame (v3's LibToriRS_Input, whose fields are read directly). Plain data:
 * who wants to know looks.
 *
 *     Device_BeginFrame(d, now_ms)
 *     Device_HandleCommand for each record of the bus
 *     Device_EndFrame(d)
 */
#include "input/torirs_input.h"
#include "perf/frame_clock.h"

#include <stdbool.h>
#include <stdint.h>

struct ToriRS_CmdHeader;

struct Device
{
    struct LibToriRS_Input* input;
    uint64_t now_ms;
    struct FrameClockIdle idle_clock; /* since when no hand was at it */
    bool ignore_held_buttons;         /* the last frame's: nobody was there yet to take it */
    struct
    {
        bool active;
        int x; /* where it really is */
        int y;
    } blocked_pointer; /* in this frame */
};

void
Device_Init(struct Device* d);
void
Device_Free(struct Device* d);
/* Starts a frame of input. Presses and releases of the last frame are over; a button that is
 * still down is ignored until it is released, if nobody could have handled its press
 * (`ignore_held_buttons`). */
void
Device_BeginFrame(
    struct Device* d,
    uint64_t now_ms);
/* Applies one command of the bus to keyboard, mouse or touch. False: the command is not an input
 * command. */
bool
Device_HandleCommand(
    struct Device* d,
    struct ToriRS_CmdHeader const* header,
    uint8_t const* payload);

/* Ends the frame's input after its last command, and restarts the idle clock if the player did
 * something. */
void
Device_EndFrame(struct Device* d);

bool
Device_IsKeyHeld(
    struct Device const* d,
    enum LibToriRS_KeyCode key);
/* A window over the game has the pointer in this frame: for everybody who asks later in it, the
 * pointer is nowhere and no button was pressed or released. */
void
Device_BlockPointer(struct Device* d);

/* A window over the game has the keyboard in this frame: for everybody who asks later in it, no
 * key was typed and none is down. */
void
Device_BlockKeys(struct Device* d);
/* False when a finger was lifted or the mouse has left the window. */
bool
Device_HasPointer(struct Device const* d);

#endif
