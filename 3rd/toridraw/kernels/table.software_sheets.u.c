#ifndef TORIDRAW_KERNELS_TABLE_SOFTWARE_SHEETS_U_C
#define TORIDRAW_KERNELS_TABLE_SOFTWARE_SHEETS_U_C

/*
 * The world painter's picture through the `sheets` frame kernel.
 *
 * The raster slot is the kernel whose pixels the frame kernel draws. It still draws
 * the models that have a depth buffer of their own, and anything a caller sends
 * through the stages one at a time.
 */

static struct ToriDraw_Kernel g_kernel_software_sheets = {
    .name = "software-sheets",
    .raster = &g_stock_branching_kernel,
    .frame = &g_frame_sheets,
};

const struct ToriDraw_Kernel*
ToriDraw_KernelGetSoftwareSheets(void)
{
    toridraw_kernel_table_publish(&g_kernel_software_sheets);
    return &g_kernel_software_sheets;
}

#endif /* TORIDRAW_KERNELS_TABLE_SOFTWARE_SHEETS_U_C */
