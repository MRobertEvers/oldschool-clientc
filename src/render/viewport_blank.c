#include "render/viewport_blank.h"

#include <assert.h>

bool
ViewportBlank_Owed(
    struct ViewportBlank const* blank,
    struct ViewportBlankFrame const* frame)
{
    assert(blank);
    assert(frame);
    return frame->viewport && frame->world && frame->ends &&
           !(blank->kept && blank->kept_of == frame->world_id);
}

static enum ToriRS_WorldHoldOp
viewport_blank_drop(struct ViewportBlank* blank)
{
    if( !blank->kept )
        return TORIRS_WORLD_HOLD_NONE;
    blank->kept = false;
    return TORIRS_WORLD_HOLD_DROP;
}

static enum ToriRS_WorldHoldOp
viewport_blank_op(
    struct ViewportBlank* blank,
    struct ViewportBlankFrame const* frame)
{
    /* No viewport: a later login is not shown a picture of the world left. */
    if( !frame->viewport )
        return viewport_blank_drop(blank);
    if( !frame->world )
    {
        if( blank->kept && frame->blanked && frame->now_us - blank->since_us < VIEWPORT_BLANK_HOLD_MAX_US )
            return TORIRS_WORLD_HOLD_DRAW;
        return viewport_blank_drop(blank);
    }
    if( ViewportBlank_Owed(blank, frame) )
    {
        blank->kept = true;
        blank->kept_of = frame->world_id;
        return TORIRS_WORLD_HOLD_KEEP;
    }
    return frame->ends ? TORIRS_WORLD_HOLD_NONE : viewport_blank_drop(blank);
}

enum ToriRS_WorldHoldOp
ViewportBlank_Step(
    struct ViewportBlank* blank,
    struct ViewportBlankFrame const* frame)
{
    assert(blank);
    assert(frame);
    if( frame->blanked && !blank->blanked )
        blank->since_us = frame->now_us;
    blank->blanked = frame->blanked;
    blank->op = viewport_blank_op(blank, frame);
    return blank->op;
}

bool
ViewportBlank_Held(struct ViewportBlank const* blank)
{
    assert(blank);
    return blank->op == TORIRS_WORLD_HOLD_DRAW;
}

bool
ViewportBlank_BoxDue(
    struct ViewportBlank const* blank,
    uint64_t now_us)
{
    assert(blank);
    return blank->blanked && now_us - blank->since_us >= VIEWPORT_BLANK_BOX_AFTER_US;
}
