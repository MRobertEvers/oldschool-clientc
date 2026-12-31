#ifndef TORIDRAW_KERNELS_FRAME_SHEETS_U_C
#define TORIDRAW_KERNELS_FRAME_SHEETS_U_C

/* Nearest first on every worker; a model is drawn on a sheet, then sheets are put
 * together by screen band. Translucent models go the way `bands` sends them. See impl/frame/frame.bands.u.c. */

static const struct ToriDraw_FrameKernel g_frame_sheets = {
    .name = "sheets",
    .draw = frame_draw_sheets,
    .flags = TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME | TORIDRAW_FRAME_KERNEL_FLAG_DRAWS_BRANCHING |
             TORIDRAW_FRAME_KERNEL_FLAG_MANY_WORKERS,
};

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetSheets(void)
{
    return &g_frame_sheets;
}

#endif /* TORIDRAW_KERNELS_FRAME_SHEETS_U_C */
