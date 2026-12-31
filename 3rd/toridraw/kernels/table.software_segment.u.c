#ifndef TORIDRAW_KERNELS_TABLE_SOFTWARE_SEGMENT_U_C
#define TORIDRAW_KERNELS_TABLE_SOFTWARE_SEGMENT_U_C

/*
 * The segment rasteriser.
 *
 * A different rasteriser, not a mode of the branching one: it resolves the
 * trapezoid once per triangle instead of per row, and it has its own vtable.
 * That vtable has no whole-model door and must not grow one -- a presorted run
 * drawing segment faces would draw the branching family's pixels.
 *
 * Because the door is absent, ToriDraw_KernelScratchNeeds does not ask for the
 * presort stash for this table, so the sort does not pay seven stores per face
 * to fill a buffer this raster would never load.
 */

static struct ToriDraw_Kernel g_kernel_software_segment = {
    .name = "software-segment",
    .raster = &g_stock_segment_kernel,    .frame = &g_frame_per_model,
};

const struct ToriDraw_Kernel*
ToriDraw_KernelGetSoftwareSegment(void)
{
    toridraw_kernel_table_publish(&g_kernel_software_segment);
    return &g_kernel_software_segment;
}

#endif /* TORIDRAW_KERNELS_TABLE_SOFTWARE_SEGMENT_U_C */
