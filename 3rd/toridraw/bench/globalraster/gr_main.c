/*
 * globalraster: checks and times the frame kernels (toridraw_frame_kernel.h) on
 * toribench's scenes.
 */

#include "gr_pool.h"
#include "tb_draw.h"
#include "tb_timer.h"

#include <assert.h>
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__APPLE__)
#define SUFFIX ".dylib"
#else
#define SUFFIX ".so"
#endif

/* On arm64 the painter runs through assembly that rounds some edges differently from
 * the C the frame kernels repeat, so it is timed on one lane and checked on another. */
#if defined(__aarch64__)
#define FAST_LANE "neon-asm"
#define REFERENCE_LANE "neon"
#else
#define FAST_LANE "avx2"
#define REFERENCE_LANE "avx2"
#endif

static const char* const g_scenes[] = {
    "village", "forest",   "vista", "hall",      "marsh", "crowd", "lair",
    "falls",   "fortis",   "fortis2", "ardougne", "elven", "courtyard", "swamp",
};
#define SCENES ((int)(sizeof(g_scenes) / sizeof(g_scenes[0])))

/** --lane: time this one instead of FAST_LANE. */
static const char* g_lane;

#if defined(GR_STATIC_LANE)
const struct TbLaneApi*
tb_lane_get(void);

/** WebAssembly has no dlopen worth timing: one lane, linked in. */
static const struct TbLaneApi*
lane_open(const char* program, const char* name)
{
    const struct TbLaneApi* const lane = tb_lane_get();
    (void)program;
    (void)name;
    g_lane = lane->name;
    lane->init();
    return lane;
}
#else
static const struct TbLaneApi*
lane_open(const char* program, const char* name)
{
    char path[4096];
    const char* const slash = strrchr(program, '/');
    const struct TbLaneApi* (*get)(void);
    const struct TbLaneApi* lane;
    void* library;
    snprintf(
        path, sizeof(path), "%.*s/gr-%s" SUFFIX, slash ? (int)(slash - program) : 1,
        slash ? program : ".", name);
    library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if( !library )
    {
        fprintf(stderr, "globalraster: %s\n", dlerror());
        exit(1);
    }
    *(void**)&get = dlsym(library, "tb_lane_get");
    assert(get);
    lane = get();
    lane->init();
    return lane;
}
#endif

/* ---- Pictures ---------------------------------------------------------- */

/** Room to spare at both ends: vector writes may touch, not change, pixels outside
 *  the picture, and --check looks for changes. */
#define GUARD 4096
#define GUARD_COLOUR 0x5AFEC0DE

static toripixel_t*
picture_new(int count)
{
    toripixel_t* const p = malloc((size_t)(count + 2 * GUARD) * sizeof(*p));
    assert(p);
    for( int i = 0; i < count + 2 * GUARD; i++ )
        p[i] = GUARD_COLOUR;
    return p + GUARD;
}

static void
picture_free(toripixel_t* p)
{
    free(p - GUARD);
}

static void
picture_clear(toripixel_t* p, const struct TbView* view)
{
    for( int i = 0; i < view->width * view->height; i++ )
        p[i] = tb_view_background(view);
}

static bool
guards_hold(const toripixel_t* p, int count)
{
    for( int i = 1; i <= GUARD; i++ )
        if( p[-i] != GUARD_COLOUR || p[count + i - 1] != GUARD_COLOUR )
            return false;
    return true;
}

/* ---- One way to draw a frame ------------------------------------------- */

struct Contender
{
    const struct TbLaneApi* lane;
    struct ToriDraw_Kernel table;
    struct TbRun run;
    struct GrPool* pool;
    struct ToriDraw_FrameState* state;
};

static void
contender_open(
    struct Contender* c, const struct TbLaneApi* lane, const struct ToriDraw_RasterKernelSD* raster,
    const struct ToriDraw_FrameKernel* frame, int cores, const struct TbTextures* textures,
    const struct TbView* view)
{
    struct ToriDraw_FrameWorkers workers;
    const char* why = NULL;
    memset(c, 0, sizeof(*c));
    c->lane = lane;
    tb_run_init(&c->run, lane, &g_tb_pipelines[0], textures, view->width, view->height);
    tb_run_place(&c->run, view, 1);
    c->table = c->run.table;
    c->table.raster = raster;
    c->table.frame = frame;
    if( lane->validate(&c->table, c->run.scratch, &why) == TORIDRAW_KERNEL_FIT_INCOMPATIBLE )
    {
        fprintf(stderr, "globalraster: %s: %s\n", frame->name, why);
        abort();
    }
    c->pool = gr_pool_new(cores);
    workers = gr_pool_workers(c->pool);
    c->state = lane->frame_state_new(&workers);
}

static void
contender_close(struct Contender* c)
{
    c->lane->frame_state_free(c->state);
    gr_pool_free(c->pool);
    tb_run_free(&c->run);
}

/** A view's draws as the library takes them. */
struct List
{
    struct ToriDraw_FrameModel* models;
    int count;
    struct ToriDraw_ViewPort view_port;
    struct ToriDraw_Camera camera;
};

static struct List
list_new(const struct TbView* view, bool depth_tested)
{
    const struct TbDraw* const draws = view->draws[TB_ORDER_PAINTER];
    struct List l = { .count = view->draw_count, .camera = view->camera };
    assert(l.count > 0);
    l.models = malloc((size_t)l.count * sizeof(*l.models));
    assert(l.models);
    l.view_port = draws[0].viewport;
    for( int i = 0; i < l.count; i++ )
    {
        l.models[i].handle = depth_tested ? draws[i].depth_handle : draws[i].handle;
        l.models[i].position = draws[i].position;
    }
    return l;
}

static void
contender_draw(struct Contender* c, struct List* l, toripixel_t* pixels)
{
    struct ToriDraw_Frame const frame = {
        .models = l->models,
        .model_count = l->count,
        .scene = c->run.scratch,
        .view_port = &l->view_port,
        .camera = &l->camera,
        .pixels = pixels,
    };
    c->lane->prepare_camera(c->run.scratch, &l->camera);
    c->lane->render_frame(c->state, &frame, &c->table);
}

/* ---- Checking ---------------------------------------------------------- */

static int
report(const char* what, const toripixel_t* want, const toripixel_t* got, int count, double allowed)
{
    struct TbDifference const d = tb_compare(want, got, count);
    bool const ok = d.percent_any <= allowed && guards_hold(got, count);
    printf("    %-34s %8.4f%% differ  %s\n", what, d.percent_any, ok ? "ok" : "FAIL");
    return !ok;
}

/** Four more cameras than a scene has, at head height in the middle of things: these
 *  put faces across the near plane. */
#define STREET_CAMERAS 4

static int
street_camera(struct TbScene* scene, int turn)
{
    struct TbCamera* const c = &scene->cameras[0];
    c->tile_x = scene->tiles / 2 + turn - 2;
    c->tile_z = scene->tiles / 2;
    c->x = c->tile_x * 128 + 40;
    c->z = c->tile_z * 128 + 70;
    c->y = scene->heights[c->tile_z * (scene->tiles + 1) + c->tile_x] - 150;
    c->pitch = 128 + turn * 40;
    c->yaw = turn * 512 + 100;
    return 0;
}

static int
check(const char* program, const char* only, int width, int height)
{
    const struct TbLaneApi* const lane = lane_open(program, g_lane ? g_lane : REFERENCE_LANE);
    const struct TbLaneApi* const fast = lane_open(program, g_lane ? g_lane : FAST_LANE);
    struct TbTextures* const textures = tb_textures_new();
    int const count = width * height;
    toripixel_t* const want = picture_new(count);
    toripixel_t* const got = picture_new(count);
    int failures = 0;
    for( int i = 0; i < SCENES; i++ )
    {
        struct TbScene* scene;
        struct TbWorld* world;
        if( only && strcmp(only, g_scenes[i]) != 0 )
            continue;
        scene = tb_scene_new(tb_scene_find(g_scenes[i]), textures);
        world = tb_world_new(scene);
        for( int station = 0; station < scene->camera_count + STREET_CAMERAS; station++ )
        {
            int const camera = station < scene->camera_count
                                   ? station
                                   : street_camera(scene, station - scene->camera_count);
            struct TbView* const view = tb_view_new(scene, world, camera, width, height);
            printf("%s:%d\n", scene->name, station);
            /* The second time with the models that ask for one given a depth buffer. */
            for( int depth = 0; depth < 2; depth++ )
            {
                static const int cores[] = { 1, 4 };
                const struct ToriDraw_FrameKernel* const kernels[] = {
                    lane->frame_reverse, lane->frame_bands, lane->frame_sheets
                };
                struct List l = list_new(view, depth);
                struct Contender c;
                char name[64];
                contender_open(
                    &c, lane, lane->sd_branching_perface, lane->frame_per_model, 1, textures, view);
                picture_clear(want, view);
                contender_draw(&c, &l, want);
                contender_close(&c);
                if( !depth )
                {
                    contender_open(
                        &c, fast, fast->sd_branching, fast->frame_per_model, 1, textures, view);
                    picture_clear(got, view);
                    contender_draw(&c, &l, got);
                    contender_close(&c);
                    failures += report("(the painter's lanes, C and asm)", want, got, count, 5);
                }
                for( int k = 0; k < 3; k++ )
                    for( int n = 0; n < (k ? 2 : 1); n++ )
                    {
                        contender_open(
                            &c, lane, lane->sd_branching, kernels[k], cores[n], textures, view);
                        picture_clear(got, view);
                        contender_draw(&c, &l, got);
                        contender_close(&c);
                        snprintf(
                            name, sizeof(name), "%s, %d core%s%s", kernels[k]->name, cores[n],
                            n ? "s" : "", depth ? ", depth" : "");
                        failures += report(name, want, got, count, 0);
                    }
                free(l.models);
            }
            tb_view_free(view);
        }
        tb_world_free(world);
        tb_scene_free(scene);
    }
    tb_textures_free(textures);
    picture_free(want);
    picture_free(got);
    printf(failures ? "%d FAILED\n" : "all agree\n", failures);
    return failures != 0;
}

/** Frames on several cores, over and over, against one core's: for faults that need
 *  two cores to meet. */
static int
stress(const char* program, const char* only, int width, int height, int times)
{
    const struct TbLaneApi* const lane = lane_open(program, g_lane ? g_lane : FAST_LANE);
    struct TbTextures* const textures = tb_textures_new();
    int const count = width * height;
    toripixel_t* const want = picture_new(count);
    toripixel_t* const got = picture_new(count);
    long frames = 0, wrong = 0;
    for( int i = 0; i < SCENES; i++ )
    {
        struct TbScene* scene;
        struct TbWorld* world;
        if( only && strcmp(only, g_scenes[i]) != 0 )
            continue;
        scene = tb_scene_new(tb_scene_find(g_scenes[i]), textures);
        world = tb_world_new(scene);
        for( int camera = 0; camera < scene->camera_count; camera++ )
        {
            struct TbView* const view = tb_view_new(scene, world, camera, width, height);
            struct List l = list_new(view, true);
            struct Contender one, many[2];
            contender_open(
                &one, lane, lane->sd_branching, lane->frame_reverse, 1, textures, view);
            contender_open(
                &many[0], lane, lane->sd_branching, lane->frame_bands, 4, textures, view);
            contender_open(
                &many[1], lane, lane->sd_branching, lane->frame_sheets, 4, textures, view);
            picture_clear(want, view);
            contender_draw(&one, &l, want);
            for( int t = 0; t < times; t++ )
            {
                picture_clear(got, view);
                contender_draw(&many[t & 1], &l, got);
                frames++;
                wrong += memcmp(want, got, (size_t)count * sizeof(*got)) != 0;
            }
            contender_close(&one);
            contender_close(&many[0]);
            contender_close(&many[1]);
            free(l.models);
            tb_view_free(view);
        }
        tb_world_free(world);
        tb_scene_free(scene);
    }
    tb_textures_free(textures);
    picture_free(want);
    picture_free(got);
    printf("%ld frames on four cores, %ld wrong\n", frames, wrong);
    return wrong != 0;
}

/* ---- Timing ------------------------------------------------------------ */

/**
 * Whole frames, over all of a scene's cameras in turn.
 *
 * In turn matters: a frame repeated on its own is one the branch predictor gets to
 * know by heart, and a game's camera moves. The figure is the mean over the cameras of
 * the faster half of each one's rounds.
 */
#define ROUNDS 12
#define CORES_MAX 8

struct Row
{
    const char* name;
    int cores;
    struct Contender contender;
    double ns[TB_CAMERAS_MAX][ROUNDS];
    double us;
    double log_speedup;
};

static int
by_value(const void* a, const void* b)
{
    double const x = *(const double*)a, y = *(const double*)b;
    return (x > y) - (x < y);
}

static double
row_us(struct Row* row, int cameras)
{
    double sum = 0;
    for( int c = 0; c < cameras; c++ )
    {
        qsort(row->ns[c], ROUNDS, sizeof(row->ns[c][0]), by_value);
        for( int i = 0; i < ROUNDS / 2; i++ )
            sum += row->ns[c][i];
    }
    return sum / (cameras * (ROUNDS / 2)) / 1000;
}

static void
run(const char* program, const char* only, const int* cores, int core_counts, int width, int height)
{
    const struct TbLaneApi* const lane = lane_open(program, g_lane ? g_lane : FAST_LANE);
    struct TbTextures* const textures = tb_textures_new();
    toripixel_t* const pixels = picture_new(width * height);
    static struct Row rows[2 + 2 * CORES_MAX];
    const struct ToriDraw_FrameKernel* kernels[2 + 2 * CORES_MAX];
    int row_count = 0, scenes = 0;
    struct TbTimer timer;
    tb_timer_calibrate(&timer);
#if defined(__APPLE__)
    (void)tb_pin_to_one_core(); /* only raises the priority class here */
#endif
    kernels[row_count] = lane->frame_per_model;
    rows[row_count++] = (struct Row){ .name = "painter", .cores = 1 };
    kernels[row_count] = lane->frame_reverse;
    rows[row_count++] = (struct Row){ .name = "reverse", .cores = 1 };
    for( int k = 0; k < core_counts; k++ )
    {
        kernels[row_count] = lane->frame_sheets;
        rows[row_count++] = (struct Row){ .name = "sheets", .cores = cores[k] };
        kernels[row_count] = lane->frame_bands;
        rows[row_count++] = (struct Row){ .name = "bands", .cores = cores[k] };
    }
    printf("# %dx%d, %s lane, mean over each scene's cameras\n", width, height, g_lane ? g_lane : FAST_LANE);
    printf("%-10s %11s", "", "painter");
    for( int k = 1; k < row_count; k++ )
        printf("  %7s x%d", rows[k].name, rows[k].cores);
    printf("   (world order, not included)\n");
    for( int i = 0; i < SCENES; i++ )
    {
        struct TbScene* scene;
        struct TbWorld* world;
        struct TbView* views[TB_CAMERAS_MAX];
        struct List lists[TB_CAMERAS_MAX];
        double order_us = 0;
        int cameras;
        if( only && strcmp(only, g_scenes[i]) != 0 )
            continue;
        scene = tb_scene_new(tb_scene_find(g_scenes[i]), textures);
        world = tb_world_new(scene);
        cameras = scene->camera_count;
        for( int c = 0; c < cameras; c++ )
        {
            double best = 1e18;
            views[c] = tb_view_new(scene, world, c, width, height);
            lists[c] = list_new(views[c], false);
            tb_world_set_camera(
                world, &scene->cameras[c], views[c]->camera.projection_scale, width, height);
            for( int r = 0; r < 5; r++ )
            {
                uint64_t const start = tb_tick_start();
                double t;
                tb_world_order(world, TB_TRAVERSAL_BUCKET);
                t = (double)(tb_tick_stop() - start) * timer.ns_per_tick;
                best = t < best ? t : best;
            }
            order_us += best / 1000 / cameras;
        }
        /* One row at a time: another's threads spinning would take its cores. */
        for( int k = 0; k < row_count; k++ )
        {
            struct Row* const row = &rows[k];
            contender_open(
                &row->contender, lane, lane->sd_branching, kernels[k], row->cores, textures,
                views[0]);
            for( int r = -1; r < ROUNDS; r++ )
                for( int c = 0; c < cameras; c++ )
                {
                    uint64_t const start = tb_tick_start();
                    contender_draw(&row->contender, &lists[c], pixels);
                    if( r >= 0 )
                        row->ns[c][r] = (double)(tb_tick_stop() - start) * timer.ns_per_tick;
                }
            contender_close(&row->contender);
            row->us = row_us(row, cameras);
            row->log_speedup += log(rows[0].us / row->us);
        }
        scenes++;
        printf("%-10s %8.0f us", g_scenes[i], rows[0].us);
        for( int k = 1; k < row_count; k++ )
            printf("  %8.2fx ", rows[0].us / rows[k].us);
        printf("   %5.0f us\n", order_us);
        fflush(stdout);
        for( int c = 0; c < cameras; c++ )
        {
            free(lists[c].models);
            tb_view_free(views[c]);
        }
        tb_world_free(world);
        tb_scene_free(scene);
    }
    if( scenes > 1 )
    {
        printf("%-10s %11s", "geo. mean", "");
        for( int k = 1; k < row_count; k++ )
            printf("  %8.2fx ", exp(rows[k].log_speedup / scenes));
        printf("\n");
    }
    tb_textures_free(textures);
    picture_free(pixels);
}

int
main(int argc, char** argv)
{
    int cores[CORES_MAX], core_counts = 0, times = 0;
    int width = TB_WIDTH, height = TB_HEIGHT;
    bool checking = false, only_one = false;
    const char* scene = NULL;
    for( int i = 1; i < argc; i++ )
    {
        if( strcmp(argv[i], "--check") == 0 )
            checking = true;
        else if( strcmp(argv[i], "--stress") == 0 && i + 1 < argc )
            times = atoi(argv[++i]);
        else if( strcmp(argv[i], "--lane") == 0 && i + 1 < argc )
            g_lane = argv[++i];
        else if( strcmp(argv[i], "--child") == 0 && i + 1 < argc )
            i++; /* toribench's web runner counts its browsers */
        else if( strcmp(argv[i], "--scene") == 0 && i + 1 < argc )
            scene = argv[++i];
        else if( strcmp(argv[i], "--size") == 0 && i + 2 < argc )
        {
            width = atoi(argv[++i]);
            height = atoi(argv[++i]);
        }
        else if( strcmp(argv[i], "--cores") == 0 && i + 1 < argc && core_counts < CORES_MAX )
        {
            int const n = atoi(argv[++i]);
            only_one = n == 0;
            if( n )
                cores[core_counts++] = n;
        }
        else
        {
            fprintf(
                stderr, "globalraster [--check | --stress N] [--scene NAME] [--size W H] [--lane NAME]\n"
                        "             [--cores N]...   time sheets and bands on N cores (1 and 4; 0: neither)\n");
            return 2;
        }
    }
    if( times )
        return stress(argv[0], scene, width, height, times);
    if( checking )
        return check(argv[0], scene, width, height);
    if( !core_counts && !only_one )
    {
        cores[core_counts++] = 1;
        cores[core_counts++] = 4;
    }
    run(argv[0], scene, cores, core_counts, width, height);
    return 0;
}
