#ifndef V4_DEVICE_H
#define V4_DEVICE_H

/*
 * What the player's hands do: which keys and buttons are down now, where the pointer is, and what
 * of that changed in this frame (v3's LibToriRS_Input, whose fields are read directly). Plain data:
 * who wants to know looks.
 *
 *     Device_Begin(d, now_ms)
 *     Device_HandleCommand for each record of the bus
 *     Device_End(d)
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
    struct FrameClockIdle idle; /* since when no hand was at it */
    bool ignored;               /* the last frame's: nobody was there yet to take it */
    struct
    {
        bool is;
        int x; /* where it really is */
        int y;
    } hidden_pointer; /* in this frame */
};

void
Device_Init(struct Device* d);
void
Device_Free(struct Device* d);
/* What was done on a screen that is gone is over. But a button that is still down was not let go
 * yet: whoever is there by then gets its press too, or the release would be a click on nothing. */
void
Device_Begin(
    struct Device* d,
    uint64_t now_ms);
/* False: it is not of the hands. */
bool
Device_HandleCommand(
    struct Device* d,
    struct ToriRS_CmdHeader const* header,
    uint8_t const* payload);
void
Device_End(struct Device* d);

bool
Device_IsKeyHeld(
    struct Device const* d,
    enum LibToriRS_KeyCode key);
/* A window that lies over the game has them in this frame: for all who ask from now on the pointer
 * is nowhere, and no button was pressed or let go; no key was typed, and none is down. */
void
Device_HidePointer(struct Device* d);
void
Device_HideKeys(struct Device* d);
/* A finger that has left the glass is nowhere, and so is a mouse that has left the window. */
bool
Device_HasPointer(struct Device const* d);

#endif
