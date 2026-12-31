#ifndef TORIDRAW_FRAME_KERNEL_H
#define TORIDRAW_FRAME_KERNEL_H

/*
 * The frame slot of a kernel table: how a whole list of models becomes a picture.
 *
 * Projection, sort and raster each handle one model. A frame kernel is handed the
 * list, in the world painter's order, and decides what to do with it: draw the
 * models one after another, or use what the order says about the whole picture.
 *
 *   per_model  one model after another, each over the last. Every table's default.
 *   reverse    nearest first; a pixel is written once and what is hidden is skipped
 *   bands      reverse on several cores: triangles are shared out by screen band
 *   sheets     reverse on several cores: a core draws a model on a sheet of its own,
 *              and bands of the screen put the sheets together
 *
 * The last three draw the pixels of the `branching` raster kernel's C, one for one.
 * KERNELS.md has the design; bench/globalraster the timings.
 */

#include "graphics/pixel_format.h"
#include "toridraw_types.h"

#include <stdint.h>

struct ToriDraw_HDMaterials;
struct ToriDraw_Kernel;

/** The three that track coverage write 32-bit pixels and address bits by byte. */
#if TORIPIXEL_IS_XRGB8888 && defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define TORIDRAW_FRAME_COVERAGE 1
#else
#define TORIDRAW_FRAME_COVERAGE 0
#endif

#define TORIDRAW_FRAME_WORKERS_MAX 32

/**
 * Cores lent to a frame kernel. The library makes no threads: whoever owns some
 * fills this in.
 */
struct ToriDraw_FrameWorkers
{
    /** 1 to TORIDRAW_FRAME_WORKERS_MAX, the calling thread among them. */
    int count;
    /**
     * Call `work(argument, i)`, each i below `count` at most once and at the same time,
     * 0 on this thread; return once every call that began has returned. A thread that
     * has not begun by the time this thread's call is back may be left out, and should
     * be: the work is shared out as it goes and waits for nobody who never came, so a
     * thread the system is slow to wake costs its help and not the frame.
     */
    void (*run)(void* pool, void (*work)(void* argument, int worker), void* argument);
    /** Let another thread have this core. Called while waiting. */
    void (*yield)(void* pool);
    void* pool;
};

/** One core: the caller's own thread. */
const struct ToriDraw_FrameWorkers*
ToriDraw_FrameWorkersGetCaller(void);

struct ToriDraw_FrameModel
{
    struct ToriDraw_ModelHandle handle;
    struct ToriDraw_Position position;
};

struct ToriDraw_Frame
{
    /** Farthest first. A nearer model draws over a farther one. */
    const struct ToriDraw_FrameModel* models;
    int model_count;
    /** Textures, and the calling thread's scratch. */
    struct ToriDraw_Scene* scene;
    struct ToriDraw_ViewPort* view_port;
    struct ToriDraw_Camera* camera;
    toripixel_t* pixels;
    /** For a table with an HD raster; NULL draws its textured faces as solid ones. */
    const struct ToriDraw_HDMaterials* hd_materials;
};

/**
 * What frame kernels keep between frames: coverage, triangle lists, sheets, and a
 * scratch view of the scene per extra core. One serves every kernel; each builds
 * what it needs on its first frame. One frame at a time.
 */
struct ToriDraw_FrameState;

/** `workers` is copied; its pool must outlive the state. */
struct ToriDraw_FrameState*
ToriDraw_FrameStateNew(const struct ToriDraw_FrameWorkers* workers);

void
ToriDraw_FrameStateFree(struct ToriDraw_FrameState* state);

enum ToriDraw_FrameKernelFlags
{
    TORIDRAW_FRAME_KERNEL_FLAG_NONE = 0,
    /** Needs every model of the picture in one call. Without it a caller may pass
     *  models as they come, one at a time if it likes. */
    TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME = 1u << 0,
    /** Uses every worker. Without it the calling thread does all the work. */
    TORIDRAW_FRAME_KERNEL_FLAG_MANY_WORKERS = 1u << 1,
    /** Fills triangles itself, as the `branching` raster kernel would. A table that
     *  names another raster would get a picture that raster does not draw, so the
     *  validator refuses it. */
    TORIDRAW_FRAME_KERNEL_FLAG_DRAWS_BRANCHING = 1u << 2,
};

typedef void (*ToriDraw_FrameKernelDrawFn)(
    struct ToriDraw_FrameState* state,
    const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame);

struct ToriDraw_FrameKernel
{
    const char* name;
    ToriDraw_FrameKernelDrawFn draw;
    uint32_t flags;
};

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetPerModel(void);

#if TORIDRAW_FRAME_COVERAGE
const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetReverse(void);

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetBands(void);

const struct ToriDraw_FrameKernel*
ToriDraw_FrameKernelGetSheets(void);
#endif

/** Draw a frame through the table's frame kernel. */
void
ToriDraw_RenderFrame(
    struct ToriDraw_FrameState* state,
    const struct ToriDraw_Frame* frame,
    const struct ToriDraw_Kernel* table);

#endif
