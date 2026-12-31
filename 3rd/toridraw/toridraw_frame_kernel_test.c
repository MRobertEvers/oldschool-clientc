/*
 * The frame slot: every table has one, and every frame kernel draws one picture.
 *
 * Random frames -- all eight kinds of face, faces across the near plane, models with
 * a depth buffer of their own, odd clip rectangles in a larger buffer -- go through
 * `per-model` over the C raster and through `reverse`, `bands` and `sheets` on one to
 * five workers. They must agree to the pixel, and leave everything outside the clip
 * rectangle alone.
 *
 *   frame_kernel_test [frames] [seed]
 */

#include "toridraw.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <pthread.h>
#include <sched.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            failures++;                                                                            \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fputc('\n', stderr);                                                                   \
        }                                                                                          \
    } while( 0 )

/* ---- Random ------------------------------------------------------------ */

static uint32_t g_random = 1;

static uint32_t
rnd(void)
{
    g_random ^= g_random << 13;
    g_random ^= g_random >> 17;
    g_random ^= g_random << 5;
    return g_random;
}

static int
rnd_range(int low, int high)
{
    return low + (int)(rnd() % (uint32_t)(high - low + 1));
}

static bool
rnd_one_in(int n)
{
    return rnd_range(1, n) == 1;
}

/* ---- Workers ----------------------------------------------------------- */

#define POOL_MAX 5

struct Pool;
struct PoolSeat
{
    struct Pool* pool;
    int index;
};

/** Threads that wait for work between frames. */
struct Pool
{
    int count;
    struct PoolSeat seats[POOL_MAX];
    pthread_t threads[POOL_MAX];
    pthread_mutex_t lock;
    pthread_cond_t start, finish;
    /** Rounds begun, whether this one takes threads in, those in it, and how many
     *  seats may join it at all. */
    int round, open, inside, seated;
    bool quit;
    void (*work)(void*, int);
    void* argument;
};

static void*
pool_thread(void* argument)
{
    struct PoolSeat const* const seat = argument;
    struct Pool* const pool = seat->pool;
    int seen = 0;
    pthread_mutex_lock(&pool->lock);
    for( ;; )
    {
        while( !(pool->open && pool->round != seen && seat->index < pool->seated) && !pool->quit )
            pthread_cond_wait(&pool->start, &pool->lock);
        if( pool->quit )
            break;
        seen = pool->round;
        pool->inside++;
        pthread_mutex_unlock(&pool->lock);
        pool->work(pool->argument, seat->index);
        pthread_mutex_lock(&pool->lock);
        if( --pool->inside == 0 )
            pthread_cond_signal(&pool->finish);
    }
    pthread_mutex_unlock(&pool->lock);
    return NULL;
}

static void
pool_run_seated(struct Pool* pool, int seated, void (*work)(void*, int), void* argument)
{
    pthread_mutex_lock(&pool->lock);
    pool->work = work;
    pool->argument = argument;
    pool->seated = seated;
    pool->round++;
    pool->open = 1;
    pthread_cond_broadcast(&pool->start);
    pthread_mutex_unlock(&pool->lock);
    work(argument, 0);
    pthread_mutex_lock(&pool->lock);
    pool->open = 0;
    while( pool->inside > 0 )
        pthread_cond_wait(&pool->finish, &pool->lock);
    pthread_mutex_unlock(&pool->lock);
}

static void
pool_run(void* self, void (*work)(void*, int), void* argument)
{
    pool_run_seated(self, ((struct Pool*)self)->count, work, argument);
}

/** A pool some of whose threads never come. */
static void
pool_run_some(void* self, void (*work)(void*, int), void* argument)
{
    struct Pool* const pool = self;
    pool_run_seated(pool, 1 + pool->round % pool->count, work, argument);
}

static void
pool_yield(void* self)
{
    (void)self;
    sched_yield();
}

static void
pool_open(struct Pool* pool, int count)
{
    memset(pool, 0, sizeof(*pool));
    pool->count = count;
    pthread_mutex_init(&pool->lock, NULL);
    pthread_cond_init(&pool->start, NULL);
    pthread_cond_init(&pool->finish, NULL);
    for( int i = 1; i < count; i++ )
    {
        int failed;
        pool->seats[i] = (struct PoolSeat){ pool, i };
        failed = pthread_create(&pool->threads[i], NULL, pool_thread, &pool->seats[i]);
        assert(!failed);
    }
}

static void
pool_close(struct Pool* pool)
{
    pthread_mutex_lock(&pool->lock);
    pool->quit = true;
    pthread_cond_broadcast(&pool->start);
    pthread_mutex_unlock(&pool->lock);
    for( int i = 1; i < pool->count; i++ )
        pthread_join(pool->threads[i], NULL);
    pthread_mutex_destroy(&pool->lock);
    pthread_cond_destroy(&pool->start);
    pthread_cond_destroy(&pool->finish);
}

/* ---- Models ------------------------------------------------------------ */

#define TEXTURES 4
#define MODELS 60
#define MODEL_VERTICES 60
#define MODEL_FACES 90

struct TestModel
{
    struct ToriDraw_Model model;
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t x[MODEL_VERTICES];
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t y[MODEL_VERTICES];
    _Alignas(TORIDRAW_VERTEX_ARRAY_ALIGN) vertexint_t z[MODEL_VERTICES];
    faceint_t a[MODEL_FACES], b[MODEL_FACES], c[MODEL_FACES];
    hsl16_t colour_a[MODEL_FACES], colour_b[MODEL_FACES], colour_c[MODEL_FACES];
    alphaint_t alpha[MODEL_FACES];
    faceint_t texture[MODEL_FACES], coordinate[MODEL_FACES];
    faceint_t p[2], m[2], n[2];
    uint8_t render_type[2];
};

static void
textures_add(struct ToriDraw_Scene* scene)
{
    for( int i = 0; i < TEXTURES; i++ )
    {
        int const width = i & 1 ? 128 : 64;
        struct ToriDraw_Texture* const texture = calloc(1, sizeof(*texture));
        assert(texture);
        texture->width = texture->height = width;
        texture->opaque = i < 2;
        texture->texels = malloc((size_t)(width * width) * sizeof(int));
        assert(texture->texels);
        for( int k = 0; k < width * width; k++ )
        {
            int const u = k % width, v = k / width;
            /* Holes in the keyed ones, in clumps as leaves have them. */
            bool const hole = i >= 2 && ((u >> 3) + (v >> 2)) % 3 == 0;
            texture->texels[k] = hole ? 0 : (u * 2 + 1) << 16 | (v * 2) << 8 | ((u ^ v) & 0xFF);
        }
        ToriDraw_SceneSetTexture(scene, i, texture);
    }
}

static hsl16_t
random_colour(int hue)
{
    return (hsl16_t)(hue << 7 | rnd_range(2, 126));
}

static void
model_make(struct TestModel* t)
{
    /* Mostly things the size of a tile or two, some the size of a leaf. */
    int const size = rnd_one_in(3) ? rnd_range(4, 30) : rnd_range(40, 260);
    int const textured = rnd_range(0, 2), translucent = rnd_range(0, 3);
    /* Steps between heights: with few of them, corners share a row. */
    int const step = rnd_one_in(2) ? 1 : size;
    memset(t, 0, sizeof(*t));
    t->model.vertex_count = rnd_range(3, MODEL_VERTICES);
    t->model.face_count = rnd_range(1, MODEL_FACES);
    t->model.vertices_x = t->x;
    t->model.vertices_y = t->y;
    t->model.vertices_z = t->z;
    t->model.face_indices_a = t->a;
    t->model.face_indices_b = t->b;
    t->model.face_indices_c = t->c;
    t->model.face_colors_a = t->colour_a;
    t->model.face_colors_b = t->colour_b;
    t->model.face_colors_c = t->colour_c;
    t->model.face_alphas = translucent == 0 ? t->alpha : NULL;
    for( int i = 0; i < t->model.vertex_count; i++ )
    {
        t->x[i] = (vertexint_t)rnd_range(-size, size);
        t->y[i] = (vertexint_t)(rnd_range(-size, size) / step * step);
        t->z[i] = (vertexint_t)rnd_range(-size, size);
    }
    if( textured )
    {
        t->model.face_textures = t->texture;
        t->model.face_texture_coords = t->coordinate;
        t->model.textured_face_count = 2;
        t->model.textured_p_coordinate = t->p;
        t->model.textured_m_coordinate = t->m;
        t->model.textured_n_coordinate = t->n;
        t->model.texture_render_types = rnd_one_in(4) ? t->render_type : NULL;
        for( int i = 0; i < 2; i++ )
        {
            t->p[i] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
            t->m[i] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
            t->n[i] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
            t->render_type[i] = (uint8_t)(rnd_one_in(3) ? 1 : 0);
        }
        if( rnd_one_in(3) )
            t->model.flags |= TORIDRAW_MODEL_FLAG_AFFINE_TEXTURES;
    }
    if( rnd_one_in(12) )
        t->model.flags |= TORIDRAW_MODEL_FLAG_ZBUFFER;
    for( int f = 0; f < t->model.face_count; f++ )
    {
        int const hue = rnd_range(0, 511);
        t->a[f] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
        t->b[f] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
        t->c[f] = (faceint_t)rnd_range(0, t->model.vertex_count - 1);
        t->texture[f] = -1;
        t->coordinate[f] = (faceint_t)rnd_range(-1, 1);
        t->alpha[f] = (alphaint_t)(rnd_one_in(3) ? 0 : rnd_range(1, 255));
        if( textured && rnd_one_in(2) )
        {
            /* One id nobody loaded. */
            t->texture[f] = (faceint_t)(rnd_one_in(20) ? 50 : rnd_range(0, TEXTURES - 1));
            t->colour_a[f] = (hsl16_t)rnd_range(0, 127);
            t->colour_b[f] = (hsl16_t)rnd_range(0, 127);
            t->colour_c[f] = (hsl16_t)rnd_range(0, 127);
        }
        else
        {
            t->colour_a[f] = random_colour(hue);
            t->colour_b[f] = random_colour(hue);
            t->colour_c[f] = random_colour(hue);
        }
        if( rnd_one_in(3) )
            t->colour_c[f] = TORIDRAWHSL16_FLAT;
        else if( rnd_one_in(20) )
            t->colour_c[f] = TORIDRAWHSL16_HIDDEN;
    }
    ToriDraw_ModelSetBoundsCylinder(&t->model);
}

/** A solid upright wall seen from both sides: what hides things. */
static void
wall_make(struct TestModel* t)
{
    int const half = rnd_range(60, 500), high = rnd_range(100, 700);
    memset(t, 0, sizeof(*t));
    model_make(t);
    t->model.vertex_count = 4;
    t->model.face_count = 4;
    t->model.face_alphas = NULL;
    t->model.face_textures = NULL;
    t->model.face_texture_coords = NULL;
    t->model.texture_render_types = NULL;
    t->model.textured_face_count = 0;
    t->model.flags = 0;
    for( int i = 0; i < 4; i++ )
    {
        static const int corner[4][2] = { { -1, 0 }, { 1, 0 }, { 1, 1 }, { -1, 1 } };
        t->x[i] = (vertexint_t)(corner[i][0] * half);
        t->y[i] = (vertexint_t)(-corner[i][1] * high);
        t->z[i] = 0;
    }
    for( int f = 0; f < 4; f++ )
    {
        static const int face[4][3] = { { 0, 1, 2 }, { 0, 2, 3 }, { 2, 1, 0 }, { 3, 2, 0 } };
        t->a[f] = (faceint_t)face[f][0];
        t->b[f] = (faceint_t)face[f][1];
        t->c[f] = (faceint_t)face[f][2];
        t->colour_a[f] = random_colour(f * 60);
        t->colour_b[f] = random_colour(f * 60);
        t->colour_c[f] = random_colour(f * 60);
    }
    ToriDraw_ModelSetBoundsCylinder(&t->model);
}

static void
model_random(struct TestModel* t)
{
    if( rnd_one_in(5) )
        wall_make(t);
    else
        model_make(t);
}

/* ---- Frames ------------------------------------------------------------ */

#define FRAME_MODELS 300
#define BUFFER_STRIDE 700
#define BUFFER_ROWS 440
/** Before the first pixel and after the last. */
#define GUARD 1024
#define BUFFER_PIXELS (BUFFER_STRIDE * BUFFER_ROWS)

static void
frame_make(
    struct TestModel* models, struct ToriDraw_FrameModel* list, struct ToriDraw_Frame* frame,
    struct ToriDraw_ViewPort* view, struct ToriDraw_Camera* camera)
{
    /* The whole buffer's width at times: only then does one core's row end where
     * another's begins. */
    int const width = rnd_one_in(5)   ? BUFFER_STRIDE
                      : rnd_one_in(5) ? rnd_range(1, 40)
                                      : rnd_range(100, 620);
    int const height = rnd_one_in(6) ? rnd_range(1, 40) : rnd_range(60, 400);
    /* A third at each side of the buffer, where the next row is a write away. */
    int const side = rnd_range(0, 2), room = BUFFER_STRIDE - width;
    int const left = side == 0 ? 0 : side == 1 ? room : rnd_range(0, room);
    int const top = rnd_one_in(3) ? 0 : rnd_range(0, BUFFER_ROWS - height);
    bool const parallel = rnd_one_in(8);
    for( int i = 0; i < MODELS; i++ )
        if( rnd_one_in(4) )
            model_random(&models[i]);
    memset(view, 0, sizeof(*view));
    view->width = width;
    view->height = height;
    view->stride = BUFFER_STRIDE;
    view->clip_left = left;
    view->clip_top = top;
    view->clip_right = left + width;
    view->clip_bottom = top + height;
    view->x_center = left + width / 2;
    view->y_center = top + height / 2;
    memset(camera, 0, sizeof(*camera));
    camera->projection_mode =
        parallel ? TORIDRAW_PROJECTION_MODE_PARALLEL : TORIDRAW_PROJECTION_MODE_SCALE;
    camera->projection_scale = rnd_range(200, 900);
    camera->parallel_zoom16 = rnd_range(8000, 60000);
    camera->near_plane_z = 50;
    camera->pitch = rnd_one_in(4) ? 0 : rnd_range(0, 400);
    camera->yaw = rnd_range(0, 2047);
    camera->roll = rnd_one_in(10) ? rnd_range(0, 2047) : 0;
    frame->models = list;
    frame->model_count = rnd_one_in(20) ? 0 : rnd_range(1, FRAME_MODELS);
    frame->view_port = view;
    frame->camera = camera;
    for( int i = 0; i < frame->model_count; i++ )
    {
        /* Around the camera, some of them round it: those cross the near plane. */
        int const reach = rnd_one_in(5) ? 250 : 2500;
        memset(&list[i], 0, sizeof(list[i]));
        list[i].handle.kind = TORIDRAWMK_MODEL;
        list[i].handle.u.model.model = &models[rnd_range(0, MODELS - 1)].model;
        list[i].position.x = rnd_range(-reach, reach);
        list[i].position.y = rnd_range(-reach / 4, reach / 2);
        list[i].position.z = rnd_range(-reach, reach);
        list[i].position.yaw = rnd_range(0, 2047);
        if( rnd_one_in(8) )
            list[i].position.pitch = rnd_range(0, 2047);
        if( rnd_one_in(8) )
            list[i].position.roll = rnd_range(0, 2047);
    }
}

/** Not a colour the kernels write: outside the clip rectangle it must survive. */
static toripixel_t
background(int i)
{
    return (toripixel_t)(0xFF000000u | (uint32_t)(i * 2654435761u >> 8));
}

static int
compare(const toripixel_t* want, const toripixel_t* got, int* first)
{
    int different = 0;
    for( int i = -GUARD; i < BUFFER_PIXELS + GUARD; i++ )
        if( want[i] != got[i] )
        {
            if( !different )
                *first = i;
            different++;
        }
    return different;
}

static void
test_pictures(struct ToriDraw_Scene* scene, const char* scene_name, int frames)
{
    static const int worker_counts[] = { 1, 2, 3, 5 };
    enum
    {
        COUNTS = sizeof(worker_counts) / sizeof(worker_counts[0])
    };
    const struct ToriDraw_Kernel* const tables[] = {
        ToriDraw_KernelGetSoftwareReverse(),
        ToriDraw_KernelGetSoftwareBands(),
        ToriDraw_KernelGetSoftwareSheets(),
    };
    struct TestModel* const models = aligned_alloc(16, MODELS * sizeof(*models));
    struct ToriDraw_FrameModel* const list = malloc(FRAME_MODELS * sizeof(*list));
    toripixel_t* const want_block = malloc((BUFFER_PIXELS + 2 * GUARD) * sizeof(toripixel_t));
    toripixel_t* const got_block = malloc((BUFFER_PIXELS + 2 * GUARD) * sizeof(toripixel_t));
    toripixel_t* const want = want_block + GUARD;
    toripixel_t* const got = got_block + GUARD;
    struct ToriDraw_Kernel reference = *ToriDraw_KernelGetSoftwarePainter();
    struct ToriDraw_FrameState* const plain =
        ToriDraw_FrameStateNew(ToriDraw_FrameWorkersGetCaller());
    static struct Pool pools[COUNTS];
    struct ToriDraw_FrameState* states[COUNTS];
    long drawn = 0;
    assert(models);
    assert(list);
    assert(want_block);
    assert(got_block);
    /* The C kernels: the assembly rounds some edges differently. */
    reference.raster = ToriDraw_RasterKernelSDGetBranchingPerFace();
    CHECK(reference.frame == ToriDraw_FrameKernelGetPerModel(), "the painter's default frame kernel");
    for( int i = 0; i < MODELS; i++ )
        model_random(&models[i]);

    for( int c = 0; c < COUNTS; c++ )
    {
        struct ToriDraw_FrameWorkers workers = {
            .count = worker_counts[c],
            .run = c == COUNTS - 1 ? pool_run_some : pool_run,
            .yield = pool_yield,
            .pool = &pools[c],
        };
        pool_open(&pools[c], worker_counts[c]);
        states[c] = ToriDraw_FrameStateNew(&workers);
    }
    for( int f = 0; f < frames; f++ )
    {
        struct ToriDraw_Frame frame = { .scene = scene, .pixels = want };
        struct ToriDraw_ViewPort view;
        struct ToriDraw_Camera camera;
        uint32_t const seed = g_random;
        frame_make(models, list, &frame, &view, &camera);
        for( int i = -GUARD; i < BUFFER_PIXELS + GUARD; i++ )
            want[i] = background(i);
        ToriDraw_RenderFrame(plain, &frame, &reference);
        for( int i = 0; i < BUFFER_PIXELS; i++ )
            drawn += want[i] != background(i);
        for( int k = 0; k < 3; k++ )
            for( int c = 0; c < COUNTS; c++ )
            {
                int different, first = 0;
                if( k == 0 && c > 0 )
                    continue;
                for( int i = -GUARD; i < BUFFER_PIXELS + GUARD; i++ )
                    got[i] = background(i);
                frame.pixels = got;
                ToriDraw_RenderFrame(states[c], &frame, tables[k]);
                different = compare(want, got, &first);
                CHECK(
                    different == 0,
                    "%s, %s, %d workers, frame %d (seed %u): %d pixels differ, first at %d,%d of "
                    "clip %d,%d-%d,%d: %08x, not %08x",
                    scene_name, tables[k]->name, worker_counts[c], f, seed, different,
                    first % BUFFER_STRIDE, first / BUFFER_STRIDE, view.clip_left, view.clip_top,
                    view.clip_right, view.clip_bottom, (unsigned)got[first],
                    (unsigned)want[first]);
                if( failures > 10 )
                    exit(1);
            }
    }
    CHECK(drawn > frames * 1000L, "%s: the frames are all but empty", scene_name);
    printf("  ok   %s: %d frames, %ld pixels a frame\n", scene_name, frames, drawn / frames);
    for( int c = 0; c < COUNTS; c++ )
    {
        ToriDraw_FrameStateFree(states[c]);
        pool_close(&pools[c]);
    }
    ToriDraw_FrameStateFree(plain);
    ToriDraw_FrameStateFree(NULL);
    free(models);
    free(list);
    free(want_block);
    free(got_block);
}

/* ---- The slot ---------------------------------------------------------- */

static void
test_slot(const struct ToriDraw_Scene* scene)
{
    const struct ToriDraw_Kernel* const plain[] = {
        ToriDraw_KernelGetStock(),
        ToriDraw_KernelGetSoftwarePainter(),
        ToriDraw_KernelGetSoftwareSegment(),
        ToriDraw_KernelGetSoftwareCompat(),
        ToriDraw_KernelGetSoftwareZBuffered(),
        ToriDraw_KernelGetSoftwareZBufferedOpaque(),
        ToriDraw_KernelGetSoftwareZBufferedTranslucent(),
        ToriDraw_KernelGetSoftwareZBufferedOsrsOpaque(),
        ToriDraw_KernelGetSoftwareZBufferedOsrsTranslucent(),
        ToriDraw_KernelGetGpu(),
        ToriDraw_KernelGetSpriteBaker(),
        ToriDraw_KernelGetHDPainter(),
        ToriDraw_KernelGetHDZBuffered(),
    };
    const struct ToriDraw_Kernel* const whole[] = {
        ToriDraw_KernelGetSoftwareReverse(),
        ToriDraw_KernelGetSoftwareBands(),
        ToriDraw_KernelGetSoftwareSheets(),
    };
    const char* why = NULL;
    for( size_t i = 0; i < sizeof(plain) / sizeof(plain[0]); i++ )
    {
        struct ToriDraw_Kernel hole = *plain[i];
        CHECK(plain[i]->frame == ToriDraw_FrameKernelGetPerModel(), "%s: not the default", plain[i]->name);
        CHECK(
            ToriDraw_KernelValidate(plain[i], scene, &why) != TORIDRAW_KERNEL_FIT_INCOMPATIBLE,
            "%s is refused: %s", plain[i]->name, why);
        hole.frame = NULL;
        CHECK(
            ToriDraw_KernelValidate(&hole, scene, &why) == TORIDRAW_KERNEL_FIT_INCOMPATIBLE,
            "%s is accepted without a frame kernel", plain[i]->name);
    }
    for( size_t i = 0; i < sizeof(whole) / sizeof(whole[0]); i++ )
    {
        struct ToriDraw_Kernel other = *whole[i];
        CHECK(
            whole[i]->frame->flags & TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME,
            "%s says it takes a frame in pieces", whole[i]->name);
        CHECK(
            ToriDraw_KernelValidate(whole[i], scene, &why) != TORIDRAW_KERNEL_FIT_INCOMPATIBLE,
            "%s is refused: %s", whole[i]->name, why);
        /* It would draw the branching raster's picture under another's name. */
        other.raster = ToriDraw_RasterKernelSDGetSegment();
        CHECK(
            ToriDraw_KernelValidate(&other, scene, &why) == TORIDRAW_KERNEL_FIT_INCOMPATIBLE,
            "%s is accepted over the segment raster", whole[i]->name);
    }
#if defined(__arm__)
    const struct ToriDraw_Kernel* const alone = ToriDraw_KernelGetStock();
#else
    const struct ToriDraw_Kernel* const alone = ToriDraw_KernelGetSoftwareReverse();
#endif
    CHECK(
        ToriDraw_KernelGetSoftwareForWorkers(1) == alone,
        "one worker is given %s", ToriDraw_KernelGetSoftwareForWorkers(1)->name);
    for( int workers = 2; workers <= TORIDRAW_FRAME_WORKERS_MAX; workers++ )
        CHECK(
            ToriDraw_KernelGetSoftwareForWorkers(workers) == ToriDraw_KernelGetSoftwareBands(),
            "%d workers are given %s", workers, ToriDraw_KernelGetSoftwareForWorkers(workers)->name);
    ToriDraw_RasterSetCompat(true);
    CHECK(
        ToriDraw_KernelGetSoftwareForWorkers(4) == ToriDraw_KernelGetSoftwareCompat(),
        "compatibility is given %s", ToriDraw_KernelGetSoftwareForWorkers(4)->name);
    ToriDraw_RasterSetCompat(false);
    printf("  ok   every table names a frame kernel, and none may leave it out\n");
}

int
main(int argc, char** argv)
{
    int const frames = argc > 1 ? atoi(argv[1]) : 300;
    struct ToriDraw_Scene* small;
    struct ToriDraw_Scene* full;
    g_random = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 20261228;

    ToriDraw_Init();
    small = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_MODEL_ZBUFFER, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    /* A full scene keeps no corners, and this one gives no model a depth buffer. */
    full = ToriDraw_SceneNew(TORIDRAW_SCENE_FULL, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(small);
    assert(full);
    textures_add(small);
    textures_add(full);
    test_slot(small);
    test_pictures(small, "small scene", frames);
    test_pictures(full, "full scene", frames / 4 + 1);
    ToriDraw_SceneFree(small);
    ToriDraw_SceneFree(full);
    printf(failures ? "%d FAILED\n" : "frame kernels: all agree\n", failures);
    return failures != 0;
}
