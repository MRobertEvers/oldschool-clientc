#ifndef TORIBENCH_LANE_H
#define TORIBENCH_LANE_H

/*
 * One LANE is the whole library compiled for one instruction set.
 *
 * ToriDraw picks its ISA with the preprocessor, so two lanes are two compiles
 * of toridraw_unity.c. tb_lane.c is that compile plus the direct-replay table:
 * most kernels are `static inline`, and only a translation unit that includes
 * them can call them. A lane exports ONE symbol, tb_lane_get, so any number of
 * lanes load into one process and are timed side by side.
 */

#include "toridraw.h"
#include "toridraw_model.h"
#include "toridraw_raster_kernel.h"
#include "toridraw_render_hd.h"
#include "toridraw_scene.h"

#include "graphics/raster/texture/texmap_common.h"

#include <stdbool.h>
#include <stdint.h>

#define TB_LANE_ABI 2

/** One recorded triangle: everything any kernel in the library takes. */
struct TbTriangle
{
    int x[3];
    int y[3];
    /** Packed HSL16 per corner, for the solid kernels. */
    int hsl[3];
    /** 0xRRGGBB per corner, for the gouraudrgb kernels. */
    int rgb[3];
    /** 0..127 light per corner, for the textured kernels. */
    int light[3];
    /** Camera-space P, M, N of the texture frame. */
    int frame_x[3];
    int frame_y[3];
    int frame_z[3];
    int camera_z[3];
    /** Depth keys: the library's own, and the client's (zbuf_osrs). */
    float key[3];
    float client_key[3];
    /** Model-space corners and frame, for the mapped (HD) kernels. */
    int model[3][3];
    struct ToriDraw_TexPlaneFrame plane;
    /** The same picture three ways: solid, holes at RGB 0, alpha in the top byte. */
    const int* texels_opaque;
    const int* texels_keyed;
    const int* texels_alpha;
    int texture_width;
};

struct TbReplayTarget
{
    toripixel_t* pixels;
    float* depth;
    int stride;
    int width;
    int height;
    int camera_cot16;
    int projection_scale;
    /** Source coverage the translucent kernels blend with. */
    int opacity;
    /** One mapping each for cylinder, cube and sphere (render types 1..3). */
    struct ToriDraw_TexMapping mapping[4];
};

typedef void (*TbReplayFn)(
    const struct TbReplayTarget* target,
    const struct TbTriangle* triangles,
    int count);

enum TbCorpus
{
    /** Untextured faces, flat and gouraud alike. */
    TB_CORPUS_SOLID,
    TB_CORPUS_TEXTURED,
};

/** How a depth buffer must be prepared before a replay. */
enum TbDepth
{
    TB_DEPTH_NONE,
    /** Cleared to the library's farthest key. */
    TB_DEPTH_TORIDRAW,
    /** Cleared to 0, the client's farthest key. */
    TB_DEPTH_CLIENT,
};

struct TbLeaf
{
    /** Kernels with one job compete; they are given identical triangles. */
    const char* job;
    const char* name;
    /** Path under 3rd/toridraw, which is what check-bench-coverage counts. */
    const char* file;
    enum TbCorpus corpus;
    enum TbDepth depth;
    /** False: no kernel table reaches it, so only replay can time it. */
    bool reachable;
    TbReplayFn replay;
    /** For a kernel made here: the library kernel it must draw exactly like. */
    const char* same_as;
};

struct TbLaneApi
{
    int abi;
    const char* name;

    void (*init)(void);
    struct ToriDraw_Scene* (*scene_new)(uint32_t, enum ToriDraw_ScratchBufferSize);
    void (*scene_free)(struct ToriDraw_Scene*);
    void (*set_texture)(struct ToriDraw_Scene*, int, struct ToriDraw_Texture*);
    void (*prepare_camera)(struct ToriDraw_Scene*, const struct ToriDraw_Camera*);
    bool (*ensure_scratch)(struct ToriDraw_Scene*, const struct ToriDraw_Kernel*);
    enum ToriDraw_KernelFit (*validate)(
        const struct ToriDraw_Kernel*, const struct ToriDraw_Scene*, const char**);
    bool (*zbuffer_resize)(struct ToriDraw_Scene*, int, int);
    void (*zbuffer_begin)(struct ToriDraw_Scene*, const struct ToriDraw_Camera*, int, int);
    void (*zbuffer_end)(struct ToriDraw_Scene*);

    int (*project)(
        struct ToriDraw_ModelHandle, struct ToriDraw_Scene*, struct ToriDraw_Position*,
        struct ToriDraw_ViewPort*, struct ToriDraw_Camera*, const struct ToriDraw_Kernel*);
    int (*sort)(struct ToriDraw_ModelHandle, struct ToriDraw_Scene*, const struct ToriDraw_Kernel*);
    int (*render)(
        struct ToriDraw_ModelHandle, struct ToriDraw_Scene*, struct ToriDraw_Position*,
        struct ToriDraw_ViewPort*, struct ToriDraw_Camera*, toripixel_t*,
        const struct ToriDraw_Kernel*);
    int (*render_hd)(
        struct ToriDraw_ModelHandle, struct ToriDraw_Scene*, struct ToriDraw_Position*,
        struct ToriDraw_ViewPort*, struct ToriDraw_Camera*, toripixel_t*,
        const struct ToriDraw_HDMaterials*, struct ToriDraw_HDRenderStats*,
        const struct ToriDraw_RasterKernelHD*);
    int (*render_hd_depth)(
        struct ToriDraw_ModelHandle, struct ToriDraw_Scene*, struct ToriDraw_Position*,
        struct ToriDraw_ViewPort*, struct ToriDraw_Camera*, toripixel_t*,
        const struct ToriDraw_HDMaterials*, struct ToriDraw_HDRenderStats*,
        const struct ToriDraw_RasterKernelHD*);

    /** The normalising walk, so a recorder can be an ordinary raster kernel. */
    ToriDraw_RasterKernelSDModelFn walk_per_face;
    void (*set_bounds)(struct ToriDraw_Model*);
    struct ToriDraw_ModelCold* (*cold_write)(struct ToriDraw_Model*);
    bool (*build_mappings)(
        struct ToriDraw_ModelHD*, const int32_t*, const int32_t*, const int32_t*, const int8_t*,
        const int8_t*, const int8_t*, const int8_t*, const int8_t*);
    int (*projection_cot16)(const struct ToriDraw_Camera*);
    float (*depth_key)(int camera_z);
    float (*client_depth_key)(int camera_z);
    const toripixel_t* palette;

    /* Stage objects, so the benchmark can assemble any table. */
    const struct ToriDraw_ProjectionKernel* projection_prepared;
    const struct ToriDraw_ProjectionKernel* projection_portable;
    const struct ToriDraw_FaceCullSortKernel* sort_bucket;
    const struct ToriDraw_FaceCullSortKernel* sort_bitonic_radix;
    const struct ToriDraw_RasterKernelSD* sd_branching;
    const struct ToriDraw_RasterKernelSD* sd_branching_perface;
    const struct ToriDraw_RasterKernelSD* sd_smooth_branching;
    const struct ToriDraw_RasterKernelSD* sd_segment;
    const struct ToriDraw_RasterKernelSD* sd_smooth_segment;
    const struct ToriDraw_RasterKernelSD* sd_compat_flat;
    const struct ToriDraw_RasterKernelSD* sd_zbuffered;
    const struct ToriDraw_RasterKernelSD* sd_smooth_zbuffered;
    const struct ToriDraw_RasterKernelHD* hd_branching;
    const struct ToriDraw_RasterKernelHD* hd_segment;
    const struct ToriDraw_RasterKernelHD* hd_zbuffered;
    const struct ToriDraw_Kernel* table_depth_opaque;
    const struct ToriDraw_Kernel* table_depth_translucent;
    const struct ToriDraw_Kernel* table_client_opaque;
    const struct ToriDraw_Kernel* table_client_translucent;
    const struct ToriDraw_Kernel* table_gpu;
    const struct ToriDraw_Kernel* table_sprite_baker;

    /* Whole frames. No pipeline here times these: bench/globalraster does. */
    const struct ToriDraw_FrameKernel* frame_per_model;
    const struct ToriDraw_FrameKernel* frame_reverse;
    const struct ToriDraw_FrameKernel* frame_bands;
    const struct ToriDraw_FrameKernel* frame_sheets;
    struct ToriDraw_FrameState* (*frame_state_new)(const struct ToriDraw_FrameWorkers*);
    void (*frame_state_free)(struct ToriDraw_FrameState*);
    void (*render_frame)(
        struct ToriDraw_FrameState*, const struct ToriDraw_Frame*, const struct ToriDraw_Kernel*);

    const struct TbLeaf* leaves;
    int leaf_count;

    /** The lane's own copy of ToriDraw_SetAllocator, and what it holds now. */
    void (*set_allocator)(const struct ToriDraw_Allocator*);
    const struct ToriDraw_Allocator* allocator;
};

const struct TbLaneApi*
tb_lane_get(void);

#endif
