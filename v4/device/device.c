#include "device/device.h"

#include "cmd/cmdbus.h"
#include "input/torirs_input_cmd.h"

#include <assert.h>

void
Device_Init(struct Device* d)
{
    assert(d);
    *d = (struct Device){ .input = LibToriRS_Input_New() };
    assert(d->input);
    /* Nowhere, until it moves: at 0,0 something of the interface may be. */
    d->input->curr.mouse_x = d->input->prev.mouse_x = -1;
    d->input->curr.mouse_y = d->input->prev.mouse_y = -1;
}

void
Device_Free(struct Device* d)
{
    assert(d);
    LibToriRS_Input_Free(d->input);
    d->input = NULL;
}

void
Device_Begin(
    struct Device* d,
    uint64_t now_ms)
{
    assert(d);
    d->now_ms = now_ms;
    if( d->ignored && (LibToriRS_Input_IsMouseHeld(d->input, TORIRSM_LEFT) ||
                       LibToriRS_Input_IsMouseHeld(d->input, TORIRSM_MIDDLE) ||
                       LibToriRS_Input_IsMouseHeld(d->input, TORIRSM_RIGHT)) )
        LibToriRS_Input_Continue(d->input, now_ms);
    else
        LibToriRS_Input_Begin(d->input, now_ms);
}

bool
Device_HandleCommand(
    struct Device* d,
    struct ToriRS_CmdHeader const* header,
    uint8_t const* payload)
{
    assert(d);
    return ToriRS_Input_ApplyCmd(d->input, header, payload) != 0;
}

void
Device_End(struct Device* d)
{
    struct LibToriRS_Input const* const in = d->input;

    LibToriRS_Input_End(d->input);
    if( in->key_event_count > 0 || in->curr.mouse_button_down[TORIRSM_LEFT] ||
        in->curr.mouse_button_down[TORIRSM_RIGHT] || in->curr.mouse_x != in->prev.mouse_x ||
        in->curr.mouse_y != in->prev.mouse_y )
        (void)FrameClockIdle_Note(&d->idle, 1, d->now_ms, 0);
}

bool
Device_IsKeyHeld(
    struct Device const* d,
    enum LibToriRS_KeyCode key)
{
    assert(d);
    return LibToriRS_Input_IsKeyHeld(d->input, key) != 0;
}

bool
Device_HasPointer(struct Device const* d)
{
    assert(d);
    return !d->input->mouse_pointer_absent && d->input->curr.mouse_x >= 0 &&
           d->input->curr.mouse_y >= 0;
}
