#ifndef TORIDRAW_IMPL_FRAME_REVERSE_U_C
#define TORIDRAW_IMPL_FRAME_REVERSE_U_C

/*
 * The painter's order walked from its near end, on one core.
 *
 * The world painter's order is total: every triangle has one place in it. Drawn from
 * the near end, the first triangle to reach a pixel is the one that shows there, so
 * each pixel is written once, and a model, a triangle or a span that finds only
 * covered pixels is skipped. What blends is set aside and put on at the end, farthest
 * first, over the finished opaque picture.
 */

#include "impl/frame/frame.state.u.c"

static void
frame_draw_reverse(
    struct ToriDraw_FrameState* state, const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame)
{
    struct FrameTarget* const screen = &state->screen;
    struct FrameHand hand;
    if( !frame_screen_begin(state, frame) )
        return;
    frame_scene_ready(state, frame, table);
    frame_hand_begin(&hand, state, 0, frame, table);
    hand.walk.target = screen;
    for( int i = frame->model_count - 1; i >= 0; i-- )
    {
        int box[4];
        frame_box_reset(screen);
        switch( frame_hand_model(&hand, screen, &frame->models[i], box) )
        {
        case FRAME_MODEL_DRAWN:
            frame_coverage_refresh(screen);
            break;
        case FRAME_MODEL_DEFER:
            frame_defer(screen, &frame->models[i], box[0], box[1], box[2], box[3]);
            break;
        case FRAME_MODEL_HIDDEN:
            break;
        }
    }
    frame_target_finish(&hand, screen);
}

#endif
