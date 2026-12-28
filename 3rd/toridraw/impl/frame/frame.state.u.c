#ifndef TORIDRAW_IMPL_FRAME_STATE_U_C
#define TORIDRAW_IMPL_FRAME_STATE_U_C

/*
 * What the coverage kernels keep between frames, and what they all do with a model.
 */

#include "impl/frame/frame.model.u.c"

struct FramePass;

struct ToriDraw_FrameState
{
    struct ToriDraw_FrameWorkers workers;
    /** A scratch view per worker after the first, which uses the caller's scene. */
    struct ToriDraw_Scene* views[TORIDRAW_FRAME_WORKERS_MAX];
    /** The picture: its coverage, and in `reverse` its fragments too. */
    struct FrameTarget screen;
    size_t cover_capacity, full_capacity;
    /** A picture per worker to draw deferred models on. */
    toripixel_t* copies[TORIDRAW_FRAME_WORKERS_MAX];
    size_t copy_capacity[TORIDRAW_FRAME_WORKERS_MAX];
    /** bands and sheets; NULL until one of them runs. */
    struct FramePass* pass;
};

static void
frame_target_free(struct FrameTarget* t)
{
    TORIDRAW_FREE(t->fragments);
    TORIDRAW_FREE(t->deferred);
    TORIDRAW_FREE(t->deferred_bits);
    TORIDRAW_FREE(t->spare_row);
}

/** Forget the last frame and take this one's size. Leaves cover and full alone. */
static void
frame_target_begin(
    struct FrameTarget* t, int width, int height, int stride, int x_room, toripixel_t* pixels)
{
    t->width = width;
    t->height = height;
    t->y_from = 0;
    t->y_to = height;
    t->pixels = pixels;
    t->stride = stride;
    t->x_room = x_room;
    t->fragment_count = 0;
    t->deferred_count = 0;
    t->deferred_bits_used = 0;
    if( t->spare_row_capacity < width + 64 )
    {
        TORIDRAW_FREE(t->spare_row);
        t->spare_row_capacity = width + 64;
        t->spare_row = TORIDRAW_CALLOC((size_t)t->spare_row_capacity, sizeof(*t->spare_row));
        assert(t->spare_row);
    }
}

/** The clip rectangle, as toridraw_raster_context_init works it out. */
static void
frame_clip_rectangle(const struct ToriDraw_ViewPort* v, int* left, int* top, int* right, int* bottom)
{
    *left = v->clip_left > 0 ? v->clip_left : 0;
    *top = v->clip_top > 0 ? v->clip_top : 0;
    *right = v->clip_right > 0 ? v->clip_right : v->width;
    *bottom = v->clip_bottom > 0 ? v->clip_bottom : v->height;
}

/**
 * Point the screen at the frame's picture, nothing covered. False if the clip
 * rectangle is empty, which draws nothing.
 */
static bool
frame_screen_begin(struct ToriDraw_FrameState* state, const struct ToriDraw_Frame* frame)
{
    struct FrameTarget* const t = &state->screen;
    int const stride = frame->view_port->stride ? frame->view_port->stride : frame->view_port->width;
    int left, top, right, bottom;
    int width, height;
    size_t cover, full;
    frame_clip_rectangle(frame->view_port, &left, &top, &right, &bottom);
    width = right - left;
    height = bottom - top;
    if( width <= 0 || height <= 0 )
        return false;
    assert(stride >= right);
    frame_target_begin(
        t, width, height, stride, stride - left,
        frame->pixels + left + (ptrdiff_t)top * stride);
    t->cover_stride = frame_cover_stride(width);
    t->block_words = (width + 511) / 512;
    cover = (size_t)((height + 7) / 8 * 8) * (size_t)t->cover_stride;
    full = (size_t)((height + 7) / 8) * (size_t)t->block_words;
    if( cover > state->cover_capacity )
    {
        TORIDRAW_FREE(t->cover);
        t->cover = TORIDRAW_MALLOC(cover);
        assert(t->cover);
        state->cover_capacity = cover;
    }
    if( full > state->full_capacity )
    {
        TORIDRAW_FREE(t->full);
        t->full = TORIDRAW_MALLOC(full * sizeof(*t->full));
        assert(t->full);
        state->full_capacity = full;
    }
    frame_coverage_clear(t);
    return true;
}

/* ---- Models with a depth buffer of their own --------------------------- */

/** Whether `scene` lets models have one: ToriDraw_RasterPainter's caller's rule. */
static bool
frame_scene_depth_tests(const struct ToriDraw_Frame* frame)
{
    const struct ToriDraw_ViewPort* const v = frame->view_port;
    int left, top, right, bottom;
    frame_clip_rectangle(v, &left, &top, &right, &bottom);
    return (frame->scene->flags & TORIDRAW_SCENE_MODEL_ZBUFFER) != 0 ||
           ToriDraw_SceneHasZBuffer(frame->scene, v->stride ? v->stride : v->width, bottom);
}

FRAME_INLINE bool
frame_model_depth_tests(const struct ToriDraw_FrameModel* m)
{
    return (ToriDraw_ModelRead(m->handle)->flags & TORIDRAW_MODEL_FLAG_ZBUFFER) != 0;
}

/**
 * The deferred models' depth buffer, sized before any view of the scene is taken: the
 * views share it, under frame_lock, and must not each grow their own copy of the
 * pointer.
 */
static void
frame_depth_reserve(const struct ToriDraw_FrameState* state, const struct ToriDraw_Frame* frame)
{
    for( int i = 0; i < frame->model_count; i++ )
        if( frame_model_depth_tests(&frame->models[i]) )
        {
            bool const ready = ToriDraw_SceneZBufferResize(
                frame->scene, state->screen.width, state->screen.height);
            assert(ready);
            (void)ready;
            return;
        }
}

/** Set a model aside with the pixels of its box that nothing nearer has covered. */
static void
frame_defer(
    struct FrameTarget* t, const struct ToriDraw_FrameModel* model, int x0, int x1, int y0, int y1)
{
    struct FrameDeferred* d;
    struct FrameFragment* f;
    size_t bytes;
    x0 = x0 < 0 ? 0 : x0 & ~7;
    x1 = x1 >= t->width ? t->width - 1 : x1;
    y0 = y0 < t->y_from ? t->y_from : y0;
    y1 = y1 >= t->y_to ? t->y_to - 1 : y1;
    if( x0 > x1 || y0 > y1 )
        return;
    frame_reserve(
        (void**)&t->deferred, &t->deferred_capacity, t->deferred_count + 1, sizeof(*t->deferred));
    d = &t->deferred[t->deferred_count];
    d->model = model;
    d->x0 = x0;
    d->x1 = x1 + 1;
    d->y0 = y0;
    d->y1 = y1 + 1;
    d->bits = t->deferred_bits_used;
    d->bits_stride = (d->x1 - x0 + 7) / 8;
    bytes = (size_t)d->bits_stride * (size_t)(d->y1 - y0);
    if( d->bits + bytes > t->deferred_bits_capacity )
    {
        t->deferred_bits_capacity = (d->bits + bytes) * 2;
        t->deferred_bits = TORIDRAW_REALLOC(t->deferred_bits, t->deferred_bits_capacity);
        assert(t->deferred_bits);
    }
    t->deferred_bits_used += bytes;
    for( int y = y0; y < d->y1; y++ )
        for( int k = 0; k < d->bits_stride; k++ )
            t->deferred_bits[d->bits + (size_t)(y - y0) * (size_t)d->bits_stride + (size_t)k] =
                (uint8_t)~t->cover[(ptrdiff_t)y * t->cover_stride + x0 / 8 + k];
    /* Nothing it draws hides anything: what is behind may show through it. */
    f = frame_fragment_push(t);
    f->alpha = FRAME_FRAGMENT_MODEL;
    f->offset = t->deferred_count++;
}

/** Everything nearer than `d` has been set aside or drawn, and everything behind it
 *  is in the picture. */
static void
frame_deferred_draw(
    struct ToriDraw_FrameState* state, int worker, struct FrameTarget* t,
    const struct FrameDeferred* d, struct ToriDraw_Scene* scene, struct ToriDraw_Camera* camera,
    const struct ToriDraw_Kernel* table)
{
    size_t const size = (size_t)t->width * (size_t)t->height;
    struct ToriDraw_Position position = d->model->position;
    /* The same rectangle, moved to the copy's corner. */
    struct ToriDraw_ViewPort view_port = {
        .width = t->width,
        .height = t->height,
        .stride = t->width,
        .x_center = t->width >> 1,
        .y_center = t->height >> 1,
        .clip_right = t->width,
        .clip_bottom = t->height,
    };
    toripixel_t* copy;
    if( state->copy_capacity[worker] < size )
    {
        TORIDRAW_FREE(state->copies[worker]);
        state->copies[worker] = TORIDRAW_MALLOC(size * sizeof(*copy));
        assert(state->copies[worker]);
        state->copy_capacity[worker] = size;
    }
    copy = state->copies[worker];
    for( int y = d->y0; y < d->y1; y++ )
        memcpy(
            copy + (ptrdiff_t)y * t->width + d->x0, t->pixels + (ptrdiff_t)y * t->stride + d->x0,
            (size_t)(d->x1 - d->x0) * sizeof(*copy));
    if( ToriDraw_RenderModel1ProjectWithTable(
            d->model->handle, scene, &position, &view_port, camera, table) !=
        TORIDRAW_CULL_VISIBLE )
        return;
    if( table->raster->flags & TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_FACE_SORTING )
        ToriDraw_RenderModel2SortFacesWithTable(d->model->handle, scene, table);
    frame_lock();
    ToriDraw_RenderModel3RasterWithTable(scene, &view_port, camera, copy, table);
    frame_unlock();
    for( int y = d->y0; y < d->y1; y++ )
    {
        const uint8_t* const bits =
            t->deferred_bits + d->bits + (size_t)(y - d->y0) * (size_t)d->bits_stride;
        const toripixel_t* const from = copy + (ptrdiff_t)y * t->width;
        toripixel_t* const to = t->pixels + (ptrdiff_t)y * t->stride;
        for( int x = d->x0; x < d->x1; x++ )
            if( bits[(x - d->x0) >> 3] >> (x & 7) & 1 )
                to[x] = from[x];
    }
}

/* ---- What every coverage kernel does ----------------------------------- */

/**
 * Whatever a worker's scene must have, given to the caller's before any view of it is
 * taken. The walk reads the corners a sort can keep, whether or not the table's own
 * raster does.
 */
static void
frame_scene_ready(
    const struct ToriDraw_FrameState* state, const struct ToriDraw_Frame* frame,
    const struct ToriDraw_Kernel* table)
{
    struct ToriDraw_RasterKernelSD walk = *table->raster;
    struct ToriDraw_Kernel with_walk = *table;
    bool ready;
    walk.draw_model = frame_walk_model;
    with_walk.raster = &walk;
    ready = ToriDraw_KernelEnsureScratch(frame->scene, &with_walk);
    assert(ready);
    (void)ready;
    if( frame_scene_depth_tests(frame) )
        frame_depth_reserve(state, frame);
}

/** One worker's hands: whose scratch it uses, and where its triangles go. */
struct FrameHand
{
    struct ToriDraw_FrameState* state;
    int worker;
    const struct ToriDraw_Frame* frame;
    struct ToriDraw_Scene* scene;
    struct ToriDraw_ViewPort view_port;
    /** The caller's table, for deferred models; and it again with the walk as its
     *  raster. */
    const struct ToriDraw_Kernel* table;
    struct ToriDraw_Kernel walk_table;
    struct ToriDraw_RasterKernelSD walk_kernel;
    struct FrameWalk walk;
    bool depth_tests;
};

/** `hand` must not move afterwards. */
static void
frame_hand_begin(
    struct FrameHand* hand, struct ToriDraw_FrameState* state, int worker,
    const struct ToriDraw_Frame* frame, const struct ToriDraw_Kernel* table)
{
    memset(hand, 0, sizeof(*hand));
    hand->state = state;
    hand->worker = worker;
    hand->frame = frame;
    hand->scene = worker == 0 ? frame->scene : state->views[worker];
    hand->view_port = *frame->view_port;
    hand->table = table;
    hand->walk_kernel = *table->raster;
    hand->walk_kernel.name = "frame walk";
    hand->walk_kernel.draw_model = frame_walk_model;
    hand->walk_kernel.user_data = &hand->walk;
    hand->walk_table = *table;
    hand->walk_table.raster = &hand->walk_kernel;
    hand->depth_tests = frame_scene_depth_tests(frame);
    /* ToriDraw_RenderFrame prepared the caller's. */
    if( worker != 0 )
        ToriDraw_ScenePrepareProjectionCamera(hand->scene, frame->camera);
}

enum FrameModelResult
{
    FRAME_MODEL_HIDDEN,
    FRAME_MODEL_DRAWN,
    /** It has a depth buffer: `box` is what it could touch. */
    FRAME_MODEL_DEFER,
};

/**
 * Project, sort and walk one model, stopping as soon as `target` is known to hide it:
 * before projection by its bounds, before the sort by its exact box.
 */
static enum FrameModelResult
frame_hand_model(
    struct FrameHand* hand, const struct FrameTarget* target,
    const struct ToriDraw_FrameModel* model, int box[4])
{
    struct ToriDraw_Position position = model->position;
    struct ToriDraw_Camera* const camera = hand->frame->camera;
    bool boxed;
    if( frame_model_hidden(
            target, hand->scene, ToriDraw_ModelRead(model->handle), &position, camera) )
        return FRAME_MODEL_HIDDEN;
    if( ToriDraw_RenderModel1ProjectWithTable(
            model->handle, hand->scene, &position, &hand->view_port, camera, &hand->walk_table) !=
        TORIDRAW_CULL_VISIBLE )
        return FRAME_MODEL_HIDDEN;
    boxed = frame_projected_box(target, hand->scene, &box[0], &box[1], &box[2], &box[3]);
    if( boxed && frame_box_hidden(target, box[0], box[1], box[2], box[3]) )
        return FRAME_MODEL_HIDDEN;
    if( hand->depth_tests && frame_model_depth_tests(model) )
    {
        if( !boxed )
        {
            box[0] = box[2] = 0;
            box[1] = target->width - 1;
            box[3] = target->height - 1;
        }
        return FRAME_MODEL_DEFER;
    }
    if( ToriDraw_RenderModel2SortFacesWithTable(model->handle, hand->scene, &hand->walk_table) <= 0 )
        return FRAME_MODEL_HIDDEN;
    if( hand->walk.rows )
        frame_rows_reserve(hand->walk.rows, hand->scene->tmp_face_order_count);
    ToriDraw_RenderModel3RasterWithRasterKernel(
        hand->scene, &hand->view_port, camera, hand->frame->pixels, &hand->walk_kernel);
    return FRAME_MODEL_DRAWN;
}

/** Everything opaque is drawn: put what was set aside over it, farthest first. */
static void
frame_target_finish(struct FrameHand* hand, struct FrameTarget* t)
{
    for( int i = t->fragment_count - 1; i >= 0; i-- )
    {
        const struct FrameFragment* const f = &t->fragments[i];
        if( __builtin_expect(f->alpha == FRAME_FRAGMENT_MODEL, 0) )
            frame_deferred_draw(
                hand->state, hand->worker, t, &t->deferred[f->offset], hand->scene,
                hand->frame->camera, hand->table);
        else
            frame_fragment_draw(t, f);
    }
}

#endif
