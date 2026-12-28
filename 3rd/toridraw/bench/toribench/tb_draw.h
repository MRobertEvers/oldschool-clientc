#ifndef TORIBENCH_DRAW_H
#define TORIBENCH_DRAW_H

/*
 * A VIEW is a scene from one camera, ready to draw: what is visible, in each
 * order a renderer may want it. A PIPELINE is a whole kernel table and the way
 * its passes are driven. A RUN is one pipeline on one lane with scratch memory
 * of its own.
 */

#include "tb_lane.h"
#include "tb_scene.h"
#include "tb_textures.h"
#include "tb_world.h"

#define TB_WIDTH 765
#define TB_HEIGHT 503
#define TB_BACKGROUND 0x8FB0D4

struct TbDraw
{
    struct ToriDraw_ModelHandle handle;
    /** The same model flagged to resolve itself per pixel, or the same handle. */
    struct ToriDraw_ModelHandle depth_handle;
    struct ToriDraw_Position position;
    struct ToriDraw_ViewPort viewport;
};

enum TbOrder
{
    /** World painter order: far to near. */
    TB_ORDER_PAINTER,
    /** Whatever order the visible list comes in. */
    TB_ORDER_VISIBLE,
    TB_ORDER_NEAR_FIRST,
    TB_ORDER_COUNT,
};

struct TbView
{
    const struct TbScene* scene;
    struct ToriDraw_Camera camera;
    int width;
    int height;
    struct TbDraw* draws[TB_ORDER_COUNT];
    int draw_count;
    /** Models with translucent faces, far to near. */
    struct TbDraw* translucent;
    int translucent_count;
    struct ToriDraw_Model* depth_twins;
    int depth_twin_count;
};

static inline int
tb_view_background(const struct TbView* view)
{
    return view->scene->background ? view->scene->background : TB_BACKGROUND;
}

struct TbView*
tb_view_new(
    const struct TbScene* scene,
    struct TbWorld* world,
    int camera,
    int width,
    int height);

void
tb_view_free(struct TbView* view);

/* ---- Pipelines --------------------------------------------------------- */

enum TbPipelineKind
{
    TB_PIPELINE_SD,
    /** On a full-size scene, whose dense bucket sort is a kernel of its own. */
    TB_PIPELINE_SD_FULL_SCENE,
    /** Painter order, with tagged models depth-testing their own faces. */
    TB_PIPELINE_SD_MIXED,
    TB_PIPELINE_DEPTH_ONE_PASS,
    TB_PIPELINE_DEPTH_TWO_PASS,
    /** The game client's own depth method, `::zbuf`. */
    TB_PIPELINE_CLIENT_DEPTH,
    TB_PIPELINE_HD,
    TB_PIPELINE_HD_DEPTH,
    /** Stages 1 and 2 only: what a GPU renderer runs. */
    TB_PIPELINE_NO_RASTER,
};

struct TbPipeline
{
    const char* name;
    /** Pipelines in one group see the world the same way, and compete. */
    const char* group;
    enum TbPipelineKind kind;
    enum TbOrder order;
    /** Files under 3rd/toridraw/kernels this times, for the coverage check. */
    const char* kernels;
    void (*assemble)(
        const struct TbLaneApi* lane,
        struct ToriDraw_Kernel* table);
};

extern const struct TbPipeline g_tb_pipelines[];
extern const int g_tb_pipeline_count;

bool
tb_pipeline_suits(
    const struct TbPipeline* pipeline,
    const struct TbScene* scene);

/** Where the arrays of a renderer's scratch are put. */
enum TbLayout
{
    /** Wherever malloc puts them: what the library does today. */
    TB_LAYOUT_MALLOC,
    /** Every array starts at the same offset from a 64 KB boundary. */
    TB_LAYOUT_ALIGNED,
    /** Every array starts 832 bytes further into its page than the last. */
    TB_LAYOUT_STAGGERED,
    /** The smallest scratch that holds the scene's largest model. */
    TB_LAYOUT_SNUG,
    /** The smallest scratch, staggered, in one block. */
    TB_LAYOUT_ONE_BLOCK,
    TB_LAYOUT_COUNT,
};

struct TbRun
{
    const struct TbLaneApi* lane;
    const struct TbPipeline* pipeline;
    const struct TbTextures* textures;
    struct ToriDraw_Kernel table;
    struct ToriDraw_Kernel translucent_table;
    struct ToriDraw_Scene* scratch;
    struct ToriDraw_Texture registered[TB_TEXTURE_COUNT];
    int width;
    int height;
    /** Held only to move the scratch about in memory. */
    void* padding;
    enum TbLayout layout;
};

void
tb_run_init(
    struct TbRun* run,
    const struct TbLaneApi* lane,
    const struct TbPipeline* pipeline,
    const struct TbTextures* textures,
    int width,
    int height);

/** (Re)allocate the scratch at a new place. Call before the first draw. */
void
tb_run_place(
    struct TbRun* run,
    const struct TbView* view,
    uint32_t random);

void
tb_run_free(struct TbRun* run);

/** The pieces of a frame, in order. Only `draws` may be split. */
void
tb_run_begin(
    struct TbRun* run,
    const struct TbView* view);

void
tb_run_draws(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels,
    int from,
    int to);

void
tb_run_translucent(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels);

void
tb_run_end(struct TbRun* run);

/** The whole of it, over a cleared picture. */
void
tb_run_frame(
    struct TbRun* run,
    const struct TbView* view,
    toripixel_t* pixels);

/** Stage 1, and optionally stage 2, for a stretch of the painter's list. */
void
tb_run_stages(
    struct TbRun* run,
    const struct TbView* view,
    bool sort,
    int from,
    int to);

/* ---- Recording --------------------------------------------------------- */

struct TbRecording
{
    struct TbTriangle* triangles;
    int count;
    int capacity;
    /** Pixels the triangles cover, so costs can be given per pixel. */
    double pixels;
    struct TbReplayTarget target;
};

/** Record the triangles of one corpus a view draws, at most `limit` of them. */
struct TbRecording*
tb_record(
    const struct TbLaneApi* lane,
    const struct TbTextures* textures,
    const struct TbView* view,
    enum TbCorpus corpus,
    int limit);

void
tb_recording_free(struct TbRecording* recording);

/** Pixels its triangles cover, counting every overlap. */
double
tb_recording_pixels(const struct TbRecording* recording);

/* ---- Comparing pictures ------------------------------------------------ */

struct TbDifference
{
    double percent_any;
    /** Pixels where some channel moved by more than 24 of 255. */
    double percent_large;
};

struct TbDifference
tb_compare(
    const toripixel_t* a,
    const toripixel_t* b,
    int count);

#endif
