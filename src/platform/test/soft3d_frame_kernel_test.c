/*
 * Soft3D's painter's world through each frame kernel (SetWorldKernel).
 *
 * One command stream, drawn model by model as it arrives and through the kernels that
 * keep the world until the pass ends, must leave one picture and one list of picks:
 *
 *   - models in the painter's order, a skybox behind them, some of them translucent;
 *   - a tile mark between two of them, which lies on the first and under the second;
 *   - a model that is picked and never drawn, and one that is hidden and still picked;
 *   - a second pass in the same frame, a scaled frame, and an empty pass.
 *
 * And a renderer told who draws with it (SetWorkers) picks the kernel for them.
 */
#include "platform/platform_renderer_soft3d.h"
#include "render/torirs_render.h"
#include "toridraw.h"
#include "toridraw_model.h"
#include "toridraw_raster_kernel.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CANVAS_W 320
#define CANVAS_H 240
#define MODELS 40

static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fputc('\n', stderr);                                                                   \
            failures++;                                                                            \
        }                                                                                          \
    } while( 0 )

/** A square facing the camera: two triangles, seen from both sides. */
struct Card
{
    struct ToriDraw_Model model;
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t x[4];
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t y[4];
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t z[4];
    faceint_t a[4], b[4], c[4];
    hsl16_t colour_a[4], colour_b[4], colour_c[4];
    alphaint_t alpha[4];
};

static struct Card g_cards[MODELS];

static void
card_make(struct Card* card, int half, int hue, int alpha)
{
    static const int corner[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } };
    static const int face[4][3] = { { 0, 1, 2 }, { 0, 2, 3 }, { 2, 1, 0 }, { 3, 2, 0 } };

    memset(card, 0, sizeof(*card));
    card->model.vertex_count = 4;
    card->model.face_count = 4;
    card->model.vertices_x = card->x;
    card->model.vertices_y = card->y;
    card->model.vertices_z = card->z;
    card->model.face_indices_a = card->a;
    card->model.face_indices_b = card->b;
    card->model.face_indices_c = card->c;
    card->model.face_colors_a = card->colour_a;
    card->model.face_colors_b = card->colour_b;
    card->model.face_colors_c = card->colour_c;
    card->model.face_alphas = alpha ? card->alpha : NULL;
    for( int i = 0; i < 4; i++ )
    {
        card->x[i] = (vertexint_t)(corner[i][0] * half);
        card->y[i] = (vertexint_t)(corner[i][1] * half);
        card->a[i] = (faceint_t)face[i][0];
        card->b[i] = (faceint_t)face[i][1];
        card->c[i] = (faceint_t)face[i][2];
        card->colour_a[i] = (hsl16_t)(hue << 7 | 30);
        card->colour_b[i] = (hsl16_t)(hue << 7 | 70);
        card->colour_c[i] = (hsl16_t)(hue << 7 | 110);
        card->alpha[i] = (alphaint_t)alpha;
    }
    ToriDraw_ModelSetBoundsCylinder(&card->model);
}

static struct ToriDraw_ModelHandle
card_handle(int i)
{
    struct ToriDraw_ModelHandle handle;

    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = &g_cards[i].model;
    return handle;
}

static void
execute(struct ToriPlatform_Renderer_Soft3D* soft, enum ToriRS_RenderCommandKind kind)
{
    struct ToriRS_RenderCommand cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = kind;
    ToriPlatform_Renderer_Soft3D_Execute(soft, &cmd);
}

static void
begin_world(struct ToriPlatform_Renderer_Soft3D* soft, int skybox)
{
    struct ToriRS_RenderCommand cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = TORIRSRC_BEGIN_3D;
    cmd.u.begin_3d.view_port.width = 280;
    cmd.u.begin_3d.view_port.height = 200;
    cmd.u.begin_3d.view_port.x_center = 20 + 140;
    cmd.u.begin_3d.view_port.y_center = 10 + 100;
    cmd.u.begin_3d.view_port.clip_left = 20;
    cmd.u.begin_3d.view_port.clip_top = 10;
    cmd.u.begin_3d.view_port.clip_right = 300;
    cmd.u.begin_3d.view_port.clip_bottom = 210;
    cmd.u.begin_3d.camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    cmd.u.begin_3d.camera.projection_scale = 512;
    cmd.u.begin_3d.camera.near_plane_z = 50;
    if( skybox )
        cmd.u.begin_3d.skybox = card_handle(MODELS - 1);
    ToriPlatform_Renderer_Soft3D_Execute(soft, &cmd);
}

static void
draw(struct ToriPlatform_Renderer_Soft3D* soft, int card, int x, int z, int pick_only)
{
    struct ToriRS_RenderCommand cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = TORIRSRC_DRAW_MODEL;
    cmd.u.model.model = card_handle(card);
    cmd.u.model.position.x = x;
    cmd.u.model.position.z = z;
    cmd.u.model.element_id = card;
    cmd.u.model.pickable = true;
    cmd.u.model.pick_only = pick_only != 0;
    ToriPlatform_Renderer_Soft3D_Execute(soft, &cmd);
}

/** A mark over the middle of the view. */
static void
mark(struct ToriPlatform_Renderer_Soft3D* soft, int argb)
{
    static const int points[4][2] = { { 90, 60 }, { 230, 60 }, { 230, 160 }, { 90, 160 } };
    struct ToriRS_RenderCommand cmd;

    memset(&cmd, 0, sizeof(cmd));
    cmd.kind = TORIRSRC_POLYGON_BEGIN;
    cmd.u.polygon_begin.argb = argb;
    cmd.u.polygon_begin.trans = 60;
    ToriPlatform_Renderer_Soft3D_Execute(soft, &cmd);
    for( int i = 0; i < 4; i++ )
    {
        memset(&cmd, 0, sizeof(cmd));
        cmd.kind = TORIRSRC_POLYGON_POINT;
        cmd.u.polygon_point.x = points[i][0];
        cmd.u.polygon_point.y = points[i][1];
        ToriPlatform_Renderer_Soft3D_Execute(soft, &cmd);
    }
    execute(soft, TORIRSRC_POLYGON_END);
}

static void
frame(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriDraw_Scene* scene,
    const struct ToriDraw_Kernel* kernel,
    int* pixels,
    int scale,
    int with_mark)
{
    int const width = CANVAS_W * scale, height = CANVAS_H * scale;

    for( int i = 0; i < width * height; i++ )
        pixels[i] = (int)TORIRS_SOFT3D_BG;
    ToriPlatform_Renderer_Soft3D_Init(soft, scene, pixels, width, height);
    ToriPlatform_Renderer_Soft3D_SetLayout(soft, CANVAS_W, CANVAS_H);
    /* NULL: whichever the renderer chose for its workers. */
    if( kernel )
        ToriPlatform_Renderer_Soft3D_SetWorldKernel(soft, kernel);
    ToriPlatform_Renderer_Soft3D_SetPick(soft, 160, 110);
    begin_world(soft, 1);
    for( int i = 0; i < MODELS - 4; i++ )
    {
        draw(soft, i, (i * 53) % 300 - 150, 1400 - i * 25, 0);
        if( with_mark && i == MODELS - 8 )
            mark(soft, 0x00FF40);
    }
    /* Under the pointer and never drawn; then a wall in front of everything. */
    draw(soft, MODELS - 4, 0, 500, 1);
    draw(soft, MODELS - 3, -120, 420, 0);
    execute(soft, TORIRSRC_END_3D);
    /* A second world over the first, and one with nothing in it. */
    begin_world(soft, 0);
    draw(soft, MODELS - 2, 60, 700, 0);
    execute(soft, TORIRSRC_END_3D);
    begin_world(soft, 0);
    execute(soft, TORIRSRC_END_3D);
}

/* Real threads, one per call: slow, and all the renderer needs to know of a pool. */
struct Helper
{
    pthread_t thread;
    void (*work)(void* argument, int worker);
    void* argument;
    int worker;
};

static int g_helped;

static void*
helper_main(void* pointer)
{
    struct Helper const* const helper = pointer;

    helper->work(helper->argument, helper->worker);
    return NULL;
}

static void
pool_run(void* pool, void (*work)(void* argument, int worker), void* argument)
{
    int const count = *(int const*)pool;
    struct Helper helpers[TORIDRAW_FRAME_WORKERS_MAX];

    g_helped++;
    for( int i = 1; i < count; i++ )
    {
        helpers[i] = (struct Helper){ .work = work, .argument = argument, .worker = i };
        if( pthread_create(&helpers[i].thread, NULL, helper_main, &helpers[i]) != 0 )
            abort();
    }
    work(argument, 0);
    for( int i = 1; i < count; i++ )
        pthread_join(helpers[i].thread, NULL);
}

static void
pool_yield(void* pool)
{
    (void)pool;
}

int
main(void)
{
    struct ToriDraw_Scene* scene;
    struct ToriPlatform_Renderer_Soft3D* soft;
    struct ToriDraw_Kernel painter;
    int* want;
    int* got;

    ToriDraw_Init();
    scene = ToriDraw_SceneNew(TORIDRAW_SCENE_SMALL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(scene);
    want = malloc((size_t)(CANVAS_W * CANVAS_H * 4) * sizeof(*want));
    got = malloc((size_t)(CANVAS_W * CANVAS_H * 4) * sizeof(*got));
    assert(want);
    assert(got);
    for( int i = 0; i < MODELS - 1; i++ )
        card_make(&g_cards[i], 40 + (i * 29) % 90, (i * 37) % 500, i % 4 == 1 ? 120 : 0);
    card_make(&g_cards[MODELS - 3], 110, 200, 0);
    /* The skybox: all round the eye. */
    card_make(&g_cards[MODELS - 1], 4000, 90, 0);
    for( int i = 0; i < 4; i++ )
        g_cards[MODELS - 1].z[i] = 3000;
    ToriDraw_ModelSetBoundsCylinder(&g_cards[MODELS - 1].model);

    painter = *ToriDraw_KernelGetSoftwarePainter();
    painter.raster = ToriDraw_RasterKernelSDGetBranchingPerFace();
    soft = ToriPlatform_Renderer_Soft3D_New();
    for( int scale = 1; scale <= 2; scale++ )
        for( int with_mark = 0; with_mark < 2; with_mark++ )
        {
            const struct ToriDraw_Kernel* const kernels[] = {
                ToriDraw_KernelGetSoftwareReverse(),
                ToriDraw_KernelGetSoftwareBands(),
                ToriDraw_KernelGetSoftwareSheets(),
            };
            int const count = CANVAS_W * CANVAS_H * scale * scale;
            struct ToriRS_PickHits picks;
            int marked = 0;

            frame(soft, scene, &painter, want, scale, with_mark);
            picks = soft->pick_hits;
            CHECK(picks.count > 5, "only %d models under the pointer", picks.count);
            for( int k = 0; k < 3; k++ )
            {
                int different = 0;

                frame(soft, scene, kernels[k], got, scale, with_mark);
                for( int i = 0; i < count; i++ )
                    different += ((got[i] ^ want[i]) & 0xFFFFFF) != 0;
                CHECK(
                    different == 0, "%s, scale %d, %s: %d of %d pixels differ", kernels[k]->name,
                    scale, with_mark ? "a mark" : "no mark", different, count);
                CHECK(
                    soft->pick_hits.count == picks.count &&
                        memcmp(
                            soft->pick_hits.items, picks.items,
                            (size_t)picks.count * sizeof(picks.items[0])) == 0,
                    "%s, scale %d: %d picks, not %d, or not the same", kernels[k]->name, scale,
                    soft->pick_hits.count, picks.count);
            }
            /* The mark is in the picture at all, and not over everything. */
            frame(soft, scene, &painter, got, scale, 1);
            for( int i = 0; i < count; i++ )
                marked += got[i] != want[i];
            CHECK(
                with_mark ? marked == 0 : marked > 200 && marked < 140 * 100 * scale * scale,
                "the mark changes %d pixels", marked);
        }
    {
        /* Up, down and back up. 0: nobody has told it. */
        static struct
        {
            int workers;
            const char* frame;
        } machines[] = { { 0, "reverse" }, { 1, "reverse" }, { 2, "bands" }, { 16, "bands" },
                         { 1, "reverse" }, { 4, "bands" } };

        frame(soft, scene, &painter, want, 1, 1);
        ToriPlatform_Renderer_Soft3D_Free(soft);
        soft = ToriPlatform_Renderer_Soft3D_New();
        for( size_t m = 0; m < sizeof(machines) / sizeof(machines[0]); m++ )
        {
            int const count = machines[m].workers;
            struct ToriDraw_FrameWorkers const workers = { count, pool_run, pool_yield,
                                                           &machines[m].workers };
            int different = 0;

            if( count )
                ToriPlatform_Renderer_Soft3D_SetWorkers(soft, &workers);
            g_helped = 0;
            frame(soft, scene, NULL, got, 1, 1);
            for( int i = 0; i < CANVAS_W * CANVAS_H; i++ )
                different += ((got[i] ^ want[i]) & 0xFFFFFF) != 0;
            CHECK(
                strcmp(soft->kernel->frame->name, machines[m].frame) == 0, "%d workers draw through %s",
                count, soft->kernel->frame->name);
            CHECK((g_helped > 0) == (count > 1), "%d workers: the others were called %d times", count,
                g_helped);
            CHECK(different == 0, "%d workers: %d pixels differ", count, different);
        }
    }
    ToriPlatform_Renderer_Soft3D_Free(soft);
    ToriDraw_SceneFree(scene);
    free(want);
    free(got);
    printf(failures ? "soft3d_frame_kernel_test: %d FAILED\n" : "soft3d_frame_kernel_test: ok\n", failures);
    return failures != 0;
}
