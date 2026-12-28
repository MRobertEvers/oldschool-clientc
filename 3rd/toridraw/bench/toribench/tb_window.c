#include "tb_window.h"

#include "tb_draw.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- Pictures that explain the picture --------------------------------- */

enum Overlay
{
    OVERLAY_NONE,
    /** Which class of kernel drew each pixel. */
    OVERLAY_KERNELS,
    /** How many times each pixel was drawn. */
    OVERLAY_OVERDRAW,
    /** Where this pipeline and the plain painter disagree. */
    OVERLAY_DIFFERENCE,
    OVERLAY_COUNT,
};

struct ClassMap
{
    toripixel_t* colour;
    int* count;
    int width;
    int height;
};

/* Colours a face's pixels by its class, with a plain half-space fill: this has
 * to be right, not fast. */
static void
map_face(
    void* user,
    const struct ToriDraw_RasterTarget* target,
    const struct ToriDraw_RasterFaceSD* face)
{
    static const toripixel_t colour[TORIDRAW_RASTER_FACE_SD_CLASS_COUNT] = {
        [TORIDRAW_RASTER_FACE_SD_GOURAUD] = 0x2FAE7E,
        [TORIDRAW_RASTER_FACE_SD_FLAT] = 0x1D5FB8,
        [TORIDRAW_RASTER_FACE_SD_TEXTURED] = 0xD98018,
        [TORIDRAW_RASTER_FACE_SD_TEXTURED_FLAT] = 0xD98018,
    };
    struct ClassMap* map = user;
    int x[3], y[3], x0, x1, y0, y1;
    int64_t area;
    int const light = 70 + (face->shade[0] & 127) * 60 / 127;
    toripixel_t c = face->opacity < 0xFF ? 0xD617BE : colour[face->face_class];

    if( face->near_clipped )
        return;
    c = (c >> 16 & 255) * (unsigned)light / 130 << 16 |
        (c >> 8 & 255) * (unsigned)light / 130 << 8 | (c & 255) * (unsigned)light / 130;
    for( int k = 0; k < 3; k++ )
    {
        x[k] = target->screen_vertices_x[face->vertex[k]] + target->projection_center_x;
        y[k] = target->screen_vertices_y[face->vertex[k]] + target->projection_center_y;
    }
    area = (int64_t)(x[1] - x[0]) * (y[2] - y[0]) - (int64_t)(x[2] - x[0]) * (y[1] - y[0]);
    if( area == 0 )
        return;
    x0 = x1 = x[0];
    y0 = y1 = y[0];
    for( int k = 1; k < 3; k++ )
    {
        x0 = x[k] < x0 ? x[k] : x0;
        x1 = x[k] > x1 ? x[k] : x1;
        y0 = y[k] < y0 ? y[k] : y0;
        y1 = y[k] > y1 ? y[k] : y1;
    }
    x0 = x0 < 0 ? 0 : x0;
    y0 = y0 < 0 ? 0 : y0;
    x1 = x1 > map->width ? map->width : x1;
    y1 = y1 > map->height ? map->height : y1;
    for( int py = y0; py < y1; py++ )
        for( int px = x0; px < x1; px++ )
        {
            bool inside = true;
            for( int k = 0; k < 3; k++ )
            {
                int const n = (k + 1) % 3;
                int64_t const side =
                    (int64_t)(x[n] - x[k]) * (py - y[k]) - (int64_t)(y[n] - y[k]) * (px - x[k]);
                inside &= area > 0 ? side >= 0 : side <= 0;
            }
            if( !inside )
                continue;
            map->colour[py * map->width + px] = c;
            map->count[py * map->width + px]++;
        }
}

static void
draw_class_map(
    const struct TbLaneApi* lane,
    const struct TbTextures* textures,
    const struct TbView* view,
    bool overdraw,
    toripixel_t* pixels)
{
    int const n = view->width * view->height;
    struct ClassMap map = { pixels, calloc((size_t)n, sizeof(int)), view->width, view->height };
    struct ToriDraw_RasterKernelSDVTable const vtable = {
        .draw = { map_face, map_face, map_face, map_face }
    };
    struct ToriDraw_RasterKernelSD const kernel = {
        .name = "class map",
        .draw_model = lane->walk_per_face,
        .vtable = &vtable,
        .user_data = &map,
        .flags = TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_FACE_SORTING,
    };
    struct TbRun run;
    assert(map.count);
    for( int i = 0; i < n; i++ )
        pixels[i] = 0x20242C;
    tb_run_init(&run, lane, &g_tb_pipelines[0], textures, view->width, view->height);
    run.table.raster = &kernel;
    tb_run_place(&run, view, 1);
    tb_run_draws(&run, view, pixels, 0, view->draw_count);
    tb_run_free(&run);
    if( overdraw )
        for( int i = 0; i < n; i++ )
        {
            int const heat = map.count[i] > 8 ? 8 : map.count[i];
            pixels[i] = (toripixel_t)(heat * 31 << 16 | heat * heat * 3 << 8 | (heat ? 40 : 0));
        }
    free(map.count);
}

/* ---- One picture to a file --------------------------------------------- */

static bool
write_bmp(
    const char* path,
    const toripixel_t* pixels,
    int width,
    int height)
{
    uint8_t header[54] = { 'B', 'M' };
    uint32_t const bytes = (uint32_t)(width * height * 4);
    uint32_t const fields[] = {
        54 + bytes, 0, 54, 40, (uint32_t)width, (uint32_t)-height, 1u | 32u << 16, 0, bytes,
        0,          0, 0,  0
    };
    FILE* f = fopen(path, "wb");
    bool ok;
    if( !f )
    {
        perror(path);
        return false;
    }
    for( int i = 0; i < 13; i++ )
        for( int k = 0; k < 4; k++ )
            header[2 + i * 4 + k] = (uint8_t)(fields[i] >> (k * 8));
    ok = fwrite(header, sizeof(header), 1, f) == 1 &&
         fwrite(pixels, 4, (size_t)(width * height), f) == (size_t)(width * height);
    return fclose(f) == 0 && ok;
}

int
tb_shot(
    const struct TbLanes* lanes,
    int scene_index,
    int camera,
    const char* name,
    const char* path)
{
    int const width = 1200, height = 760;
    struct TbTextures* textures = tb_textures_new();
    struct TbScene* scene = tb_scene_new(scene_index, textures);
    struct TbWorld* world = scene->mode == TB_SCENE_ICONS ? NULL : tb_world_new(scene);
    const struct TbLaneApi* lane = lanes->lane[lanes->count - 1];
    toripixel_t* pixels = malloc((size_t)(width * height) * sizeof(*pixels));
    const struct TbPipeline* pipeline = NULL;
    struct TbView* view;
    bool ok;

    assert(pixels);
    if( camera < 0 || camera >= scene->camera_count )
        camera = 0;
    view = tb_view_new(scene, world, camera, width, height);
    for( int i = 0; i < g_tb_pipeline_count; i++ )
        if( tb_pipeline_suits(&g_tb_pipelines[i], scene) &&
            (!pipeline || strcmp(g_tb_pipelines[i].name, name) == 0) )
            pipeline = &g_tb_pipelines[i];
    assert(pipeline);
    if( strcmp(name, "kernels") == 0 )
        draw_class_map(lane, textures, view, false, pixels);
    else
    {
        struct TbRun run;
        tb_run_init(&run, lane, pipeline, textures, width, height);
        tb_run_place(&run, view, 1);
        tb_run_frame(&run, view, pixels);
        tb_run_free(&run);
        printf("%s, camera %d, %s on %s\n", scene->name, camera, pipeline->name, lane->name);
    }
    ok = write_bmp(path, pixels, width, height);
    tb_view_free(view);
    tb_world_free(world);
    tb_scene_free(scene);
    tb_textures_free(textures);
    free(pixels);
    return ok ? 0 : 1;
}

/* ---- The window -------------------------------------------------------- */

#if defined(TB_NO_SDL)

int
tb_window_run(
    const struct TbLanes* lanes,
    const struct TbOptions* options)
{
    (void)lanes;
    (void)options;
    fprintf(stderr, "toribench: built without SDL, so there is no window\n");
    return 2;
}

#else

#define SDL_MAIN_HANDLED
#include <SDL.h>

static void
draw_difference(
    toripixel_t* pixels,
    const toripixel_t* reference,
    int n)
{
    for( int i = 0; i < n; i++ )
    {
        int const r = pixels[i] >> 16 & 255, g = pixels[i] >> 8 & 255, b = pixels[i] & 255;
        struct TbDifference const d = tb_compare(&pixels[i], &reference[i], 1);
        int const grey = (r * 3 + g * 6 + b) / 14;
        pixels[i] = d.percent_large > 0 ? 0xFF5A1E : (toripixel_t)(grey * 0x10101);
    }
}

struct Window
{
    const struct TbLanes* lanes;
    struct TbTextures* textures;
    struct TbScene* scene;
    struct TbWorld* world;
    struct TbView* view;
    struct TbRun run;
    toripixel_t* pixels;
    toripixel_t* reference;
    int scene_index;
    int camera;
    int lane;
    int pipeline;
    enum Overlay overlay;
    /** Frames since the last change, and the quickest of the recent ones. */
    double recent[32];
    int frames;
};

static void
window_reset(struct Window* w)
{
    tb_run_free(&w->run);
    while( !tb_pipeline_suits(&g_tb_pipelines[w->pipeline], w->scene) )
        w->pipeline = (w->pipeline + 1) % g_tb_pipeline_count;
    /* What the difference overlay compares with: the scene's first pipeline. */
    for( int i = 0; i < g_tb_pipeline_count; i++ )
        if( tb_pipeline_suits(&g_tb_pipelines[i], w->scene) )
        {
            tb_run_init(
                &w->run, w->lanes->lane[0], &g_tb_pipelines[i], w->textures, TB_WIDTH, TB_HEIGHT);
            tb_run_place(&w->run, w->view, 1);
            tb_run_frame(&w->run, w->view, w->reference);
            tb_run_free(&w->run);
            break;
        }
    tb_run_init(
        &w->run,
        w->lanes->lane[w->lane],
        &g_tb_pipelines[w->pipeline],
        w->textures,
        TB_WIDTH,
        TB_HEIGHT);
    tb_run_place(&w->run, w->view, 1);
    w->frames = 0;
}

static void
window_camera(
    struct Window* w,
    int camera)
{
    /* The run's scratch remembers the old view's camera by address. */
    tb_run_free(&w->run);
    tb_view_free(w->view);
    w->camera = (camera + w->scene->camera_count) % w->scene->camera_count;
    w->view = tb_view_new(w->scene, w->world, w->camera, TB_WIDTH, TB_HEIGHT);
    window_reset(w);
}

static void
window_scene(
    struct Window* w,
    int index)
{
    tb_run_free(&w->run);
    tb_view_free(w->view);
    w->view = NULL;
    tb_world_free(w->world);
    tb_scene_free(w->scene);
    w->scene_index = (index + TB_SCENE_COUNT) % TB_SCENE_COUNT;
    w->scene = tb_scene_new(w->scene_index, w->textures);
    w->world = w->scene->mode == TB_SCENE_ICONS ? NULL : tb_world_new(w->scene);
    window_camera(w, 0);
}

static void
window_step_pipeline(
    struct Window* w,
    int by)
{
    do
        w->pipeline = (w->pipeline + by + g_tb_pipeline_count) % g_tb_pipeline_count;
    while( !tb_pipeline_suits(&g_tb_pipelines[w->pipeline], w->scene) );
    window_reset(w);
}

static double
window_draw(
    struct Window* w,
    const struct TbTimer* timer)
{
    const struct TbLaneApi* lane = w->lanes->lane[w->lane];
    int const n = TB_WIDTH * TB_HEIGHT;
    uint64_t start;
    double ns, best;
    /* Showing the last picture emptied the caches. Warm them first, untimed. */
    tb_run_frame(&w->run, w->view, w->pixels);
    start = tb_tick_start();
    tb_run_frame(&w->run, w->view, w->pixels);
    ns = (double)(tb_tick_stop() - start) * timer->ns_per_tick;
    w->recent[w->frames++ % 32] = ns;
    best = ns;
    for( int i = 0; i < (w->frames < 32 ? w->frames : 32); i++ )
        best = w->recent[i] < best ? w->recent[i] : best;

    if( w->overlay == OVERLAY_DIFFERENCE )
        draw_difference(w->pixels, w->reference, n);
    else if( w->overlay != OVERLAY_NONE )
        draw_class_map(lane, w->textures, w->view, w->overlay == OVERLAY_OVERDRAW, w->pixels);
    return best;
}

int
tb_window_run(
    const struct TbLanes* lanes,
    const struct TbOptions* options)
{
    static const char* const overlays[OVERLAY_COUNT] = {
        "", " | kernel classes", " | overdraw", " | differences"
    };
    struct Window w;
    struct TbTimer timer;
    SDL_Window* window;
    SDL_Renderer* renderer;
    SDL_Texture* texture;
    bool running = true, turning = options->frames > 0;
    int shown = 0;
    uint32_t turned = 0;

    SDL_SetMainReady();
    if( SDL_Init(SDL_INIT_VIDEO) != 0 )
    {
        fprintf(stderr, "toribench: SDL: %s\n", SDL_GetError());
        return 1;
    }
    window = SDL_CreateWindow(
        "toribench",
        SDL_WINDOWPOS_CENTERED,
        SDL_WINDOWPOS_CENTERED,
        TB_WIDTH,
        TB_HEIGHT,
        SDL_WINDOW_RESIZABLE);
    renderer = window ? SDL_CreateRenderer(window, -1, 0) : NULL;
    texture = renderer ? SDL_CreateTexture(
                             renderer,
                             SDL_PIXELFORMAT_RGB888,
                             SDL_TEXTUREACCESS_STREAMING,
                             TB_WIDTH,
                             TB_HEIGHT)
                       : NULL;
    if( !texture )
    {
        fprintf(stderr, "toribench: SDL: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    SDL_RenderSetLogicalSize(renderer, TB_WIDTH, TB_HEIGHT);

    memset(&w, 0, sizeof(w));
    w.lanes = lanes;
    w.lane = lanes->count - 1;
    w.textures = tb_textures_new();
    w.pixels = malloc(TB_WIDTH * TB_HEIGHT * sizeof(*w.pixels));
    w.reference = malloc(TB_WIDTH * TB_HEIGHT * sizeof(*w.reference));
    assert(w.pixels);
    assert(w.reference);
    tb_timer_calibrate(&timer);
    window_scene(&w, options->scene < 0 ? 0 : options->scene);
    printf(
        "1-9, 0   scene          left, right   kernel table\n"
        "up, down lane           [ ]           camera\n"
        "space    turn through the cameras     k o d  kernels, overdraw, differences\n"
        "return   run the scored benchmark on this scene          escape  quit\n");

    while( running )
    {
        SDL_Event e;
        char title[256];
        double best;
        while( SDL_PollEvent(&e) )
        {
            SDL_Keycode const key = e.type == SDL_KEYDOWN ? e.key.keysym.sym : SDLK_UNKNOWN;
            if( e.type == SDL_QUIT || key == SDLK_ESCAPE )
                running = false;
            else if( key >= SDLK_1 && key <= SDLK_9 )
                window_scene(&w, (int)(key - SDLK_1));
            else if( key == SDLK_0 )
                window_scene(&w, 9);
            else if( key == SDLK_RIGHT )
                window_step_pipeline(&w, 1);
            else if( key == SDLK_LEFT )
                window_step_pipeline(&w, -1);
            else if( key == SDLK_UP || key == SDLK_DOWN )
            {
                w.lane = (w.lane + (key == SDLK_UP ? 1 : lanes->count - 1)) % lanes->count;
                window_reset(&w);
            }
            else if( key == SDLK_RIGHTBRACKET )
                window_camera(&w, w.camera + 1);
            else if( key == SDLK_LEFTBRACKET )
                window_camera(&w, w.camera - 1);
            else if( key == SDLK_SPACE )
                turning = !turning;
            else if( key == SDLK_k )
                w.overlay = w.overlay == OVERLAY_KERNELS ? OVERLAY_NONE : OVERLAY_KERNELS;
            else if( key == SDLK_o )
                w.overlay = w.overlay == OVERLAY_OVERDRAW ? OVERLAY_NONE : OVERLAY_OVERDRAW;
            else if( key == SDLK_d )
                w.overlay = w.overlay == OVERLAY_DIFFERENCE ? OVERLAY_NONE : OVERLAY_DIFFERENCE;
            else if( key == SDLK_RETURN )
            {
                struct TbOptions run = *options;
                run.scene = w.scene_index;
                run.process = 1;
                printf("\nWINDOWED: one process, beside a window. Do not compare with headless.\n");
                tb_suite_run(lanes, &run, stdout);
            }
        }
        if( !running )
            break;
        if( turning && SDL_GetTicks() - turned > 1500 )
        {
            window_camera(&w, w.camera + 1);
            turned = SDL_GetTicks();
        }
        best = window_draw(&w, &timer);
        snprintf(
            title,
            sizeof(title),
            "%s:%d | %s | %s | %.2f ms%s",
            w.scene->name,
            w.camera,
            g_tb_pipelines[w.pipeline].name,
            lanes->lane[w.lane]->name,
            best / 1e6,
            overlays[w.overlay]);
        SDL_SetWindowTitle(window, title);
        SDL_UpdateTexture(texture, NULL, w.pixels, TB_WIDTH * (int)sizeof(*w.pixels));
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, texture, NULL, NULL);
        SDL_RenderPresent(renderer);
        SDL_Delay(8);
        /* A counted run is a test: visit every pipeline and overlay. */
        if( options->frames > 0 )
        {
            w.overlay = (enum Overlay)(shown % OVERLAY_COUNT);
            if( shown % 4 == 3 )
                window_step_pipeline(&w, 1);
            if( shown % 40 == 39 )
                window_scene(&w, w.scene_index + 1);
            running &= ++shown < options->frames;
        }
    }
    tb_run_free(&w.run);
    tb_view_free(w.view);
    tb_world_free(w.world);
    tb_scene_free(w.scene);
    tb_textures_free(w.textures);
    free(w.pixels);
    free(w.reference);
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

#endif
