#ifndef TORIDRAW_KERNELS_FRAME_REVERSE_U_C
#define TORIDRAW_KERNELS_FRAME_REVERSE_U_C

/* Nearest first on one core; each pixel written once. See impl/frame/frame.reverse.u.c. */

static const struct ToriDraw_FrameKernel g_frame_reverse = {
    .name = "reverse",
    .draw = frame_draw_reverse,
    .flags = TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME | TORIDRAW_FRAME_KERNEL_FLAG_DRAWS_BRANCHING,
};

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetReverse(void)
{
    return &g_frame_reverse;
}

#endif /* TORIDRAW_KERNELS_FRAME_REVERSE_U_C */
