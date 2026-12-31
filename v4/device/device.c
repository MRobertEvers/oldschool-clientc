#include "device/device.h"

#include "cmd/cmdbus.h"
#include "input/torirs_input_cmd.h"

#include <assert.h>
#include <string.h>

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
Device_BeginFrame(
    struct Device* d,
    uint64_t now_ms)
{
    assert(d);
    d->now_ms = now_ms;
    if( d->blocked_pointer.active )
    {
        d->input->curr.mouse_x = d->blocked_pointer.x;
        d->input->curr.mouse_y = d->blocked_pointer.y;
    }
    d->blocked_pointer.active = false;
    if( d->ignore_held_buttons && (LibToriRS_Input_IsMouseHeld(d->input, TORIRSM_LEFT) ||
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
Device_EndFrame(struct Device* d)
{
    struct LibToriRS_Input const* const in = d->input;

    LibToriRS_Input_End(d->input);
    if( in->key_event_count > 0 || in->curr.mouse_button_down[TORIRSM_LEFT] ||
        in->curr.mouse_button_down[TORIRSM_RIGHT] || in->curr.mouse_x != in->prev.mouse_x ||
        in->curr.mouse_y != in->prev.mouse_y )
        (void)FrameClockIdle_Note(&d->idle_clock, 1, d->now_ms, 0);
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

void
Device_BlockPointer(struct Device* d)
{
    struct LibToriRS_Input* const in = d->input;
    struct LibToriRS_Input_State const now = in->curr;

    assert(d);
    assert(!d->blocked_pointer.active);
    d->blocked_pointer.active = true;
    d->blocked_pointer.x = now.mouse_x;
    d->blocked_pointer.y = now.mouse_y;
    in->curr = (struct LibToriRS_Input_State){ .time = now.time, .mouse_x = -1, .mouse_y = -1 };
    memcpy(in->curr.key_down, now.key_down, sizeof(now.key_down));
    memcpy(in->curr.key_up, now.key_up, sizeof(now.key_up));
    /* Not in the frames to come either: its release will be hidden too. */
    memset(in->mouse_button_held, 0, sizeof(in->mouse_button_held));
    memset(in->drag_active, 0, sizeof(in->drag_active));
    memset(in->is_click, 0, sizeof(in->is_click));
    memset(in->is_double_click, 0, sizeof(in->is_double_click));
    memset(in->is_dragging, 0, sizeof(in->is_dragging));
    memset(in->drag_start, 0, sizeof(in->drag_start));
    memset(in->drag_end, 0, sizeof(in->drag_end));
    in->gesture_count = 0;
}

void
Device_BlockKeys(struct Device* d)
{
    assert(d);
    LibToriRS_Input_ClearKeys(d->input);
}
