#ifndef TORIDRAW_KERNELS_TABLE_SOFTWARE_ZBUFFERED_OSRS_U_C
#define TORIDRAW_KERNELS_TABLE_SOFTWARE_ZBUFFERED_OSRS_U_C

/*
 * The rev-241 client's `::zbuf 1` renderer, as two tables: draw the scene's
 * models through the opaque table, then the same models in the same order
 * through the translucent one, inside one frame-wide depth pass.
 *
 * Stage 1 is the rev-241 projection, not the default: the raster reads its
 * scratch. Stage 2 does not run (neither raster sets NEEDS_FACE_SORTING; the
 * walk orders faces itself), but the slot is filled with a real sort, as every
 * prebaked table's is.
 */

static struct ToriDraw_Kernel g_kernel_software_zbuffered_osrs_opaque = {
    .name = "software-zbuffered_osrs-opaque",
    .raster = &g_zbuffered_osrs_opaque_kernel,    .frame = &g_frame_per_model,
};

static struct ToriDraw_Kernel g_kernel_software_zbuffered_osrs_translucent = {
    .name = "software-zbuffered_osrs-translucent",
    .raster = &g_zbuffered_osrs_translucent_kernel,    .frame = &g_frame_per_model,
};

static const struct ToriDraw_Kernel*
toridraw_kernel_table_publish_zbuffered_osrs(struct ToriDraw_Kernel* table)
{
    table->projection = ToriDraw_ProjectionKernelGetZbufOsrs();
    table->face_sort = ToriDraw_FaceCullSortKernelGetDefault();
    return table;
}

const struct ToriDraw_Kernel*
ToriDraw_KernelGetSoftwareZBufferedOsrsOpaque(void)
{
    return toridraw_kernel_table_publish_zbuffered_osrs(&g_kernel_software_zbuffered_osrs_opaque);
}

const struct ToriDraw_Kernel*
ToriDraw_KernelGetSoftwareZBufferedOsrsTranslucent(void)
{
    return toridraw_kernel_table_publish_zbuffered_osrs(&g_kernel_software_zbuffered_osrs_translucent);
}

#endif /* TORIDRAW_KERNELS_TABLE_SOFTWARE_ZBUFFERED_OSRS_U_C */
