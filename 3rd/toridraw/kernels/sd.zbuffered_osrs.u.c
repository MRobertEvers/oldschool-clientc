#ifndef TORIDRAW_KERNELS_SD_ZBUFFERED_OSRS_U_C
#define TORIDRAW_KERNELS_SD_ZBUFFERED_OSRS_U_C

/*
 * The rev-241 client's depth-buffered raster, one kernel object per pass.
 *
 * ONE vtable, two objects. The face callbacks are the same in both passes;
 * what differs is which faces the walk lets through, which is the pass the
 * object carries as its user_data. The walk is its own (toridraw_zbuf_osrs_walk,
 * impl/raster/walk/walk.zbuf_osrs.u.c): the client's face orders are not the
 * stock walk's, and it reads the rev-241 projection's scratch.
 *
 * Both need the frame-wide depth buffer (ToriDraw_SceneZBufferBeginPass), and
 * the ZBUF_OSRS scratch group the zbuf_osrs projection fills.
 */

#include "impl/raster/walk/walk.zbuf_osrs.u.c"

static const struct ToriDraw_RasterKernelSDVTable g_zbuffered_osrs_vtable = {
    .draw = {
        [TORIDRAW_RASTER_FACE_SD_GOURAUD] = toridraw_zbuf_osrs_gouraud,
        [TORIDRAW_RASTER_FACE_SD_FLAT] = toridraw_zbuf_osrs_flat,
        [TORIDRAW_RASTER_FACE_SD_TEXTURED] = toridraw_zbuf_osrs_textured,
        [TORIDRAW_RASTER_FACE_SD_TEXTURED_FLAT] = toridraw_zbuf_osrs_textured_flat,
    },
};

static struct ToriDraw_ZbufOsrsPassSpec g_zbuffered_osrs_opaque_pass = {
    .pass = TORIDRAW_ZBUF_OSRS_PASS_OPAQUE,
};

static struct ToriDraw_ZbufOsrsPassSpec g_zbuffered_osrs_translucent_pass = {
    .pass = TORIDRAW_ZBUF_OSRS_PASS_TRANSLUCENT,
};

static struct ToriDraw_RasterKernelSD g_zbuffered_osrs_opaque_kernel = {
    .name = "zbuffered_osrs_opaque",
    .draw_model = toridraw_zbuf_osrs_walk,
    .vtable = &g_zbuffered_osrs_vtable,
    .user_data = &g_zbuffered_osrs_opaque_pass,
    .flags = TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_ZBUFFER |
             TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_ZBUF_OSRS_SCRATCH,
};

static struct ToriDraw_RasterKernelSD g_zbuffered_osrs_translucent_kernel = {
    .name = "zbuffered_osrs_translucent",
    .draw_model = toridraw_zbuf_osrs_walk,
    .vtable = &g_zbuffered_osrs_vtable,
    .user_data = &g_zbuffered_osrs_translucent_pass,
    .flags = TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_ZBUFFER |
             TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_ZBUF_OSRS_SCRATCH,
};

#endif /* TORIDRAW_KERNELS_SD_ZBUFFERED_OSRS_U_C */
