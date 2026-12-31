#ifndef TORIDRAW_KERNELS_FRAME_BANDS_U_C
#define TORIDRAW_KERNELS_FRAME_BANDS_U_C

/* Nearest first on every worker; triangles shared out by screen band. See impl/frame/frame.bands.u.c. */

static const struct ToriDraw_FrameKernel g_frame_bands = {
    .name = "bands",
    .draw = frame_draw_bands,
    .flags = TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME | TORIDRAW_FRAME_KERNEL_FLAG_DRAWS_BRANCHING |
             TORIDRAW_FRAME_KERNEL_FLAG_MANY_WORKERS,
};

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetBands(void)
{
    return &g_frame_bands;
}

#endif /* TORIDRAW_KERNELS_FRAME_BANDS_U_C */
