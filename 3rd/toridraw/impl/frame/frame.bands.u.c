#ifndef TORIDRAW_IMPL_FRAME_BANDS_U_C
#define TORIDRAW_IMPL_FRAME_BANDS_U_C

/*
 * One frame on several cores: `bands` and `sheets`.
 *
 * Two phases, each a queue the workers take from:
 *
 *   models   the next few models: all that needs no other model. Project, sort, and
 *            rows sorted into the bands they cross, or a finished sheet
 *   bands    the next band of the screen: every model's part of it, nearest first,
 *            against the band's coverage; then what was set aside, farthest first
 *
 * No worker writes what another may write, so there are no locks: a model's output
 * belongs to the worker that made it; a band's pixels, coverage and fragments to the
 * worker that has the band. A band is whole rows of blocks, so no two share a
 * coverage byte or a block word.
 */

#include "impl/frame/frame.state.u.c"

#define FRAME_BANDS_MAX (TORIDRAW_FRAME_WORKERS_MAX * 4)
/** Models a worker takes at a time. */
#define FRAME_GRAIN 8

enum FrameOutKind
{
    FRAME_OUT_NOTHING,
    FRAME_OUT_ROWS,
    FRAME_OUT_SHEET,
    FRAME_OUT_DEFER,
};

/** What a worker made of a model. Its box is on screen; x0 is a multiple of eight. */
struct FrameOut
{
    int worker;
    enum FrameOutKind kind;
    int x0, x1, y0, y1;
    /** A sheet's places in its worker's `sheet` and `sheet_cover`; top left is
     *  (x0, y0). */
    size_t pixels, cover;
    int stride, cover_stride;
};

struct FrameBin
{
    /** Entries of the worker's rows, near to far. A triangle is in every band it
     *  crosses. */
    uint32_t* entries;
    int count, capacity;
};

/** Where a model's stretch of a band's bin starts and ends. */
struct FrameStretch
{
    int from, to;
};

struct FrameWorker
{
    struct FrameRows rows;
    struct FrameBin bins[FRAME_BANDS_MAX];
    toripixel_t* sheet;
    size_t sheet_used, sheet_capacity;
    uint8_t* sheet_cover;
    size_t sheet_cover_used, sheet_cover_capacity;
    /** The target a model's rows are measured against, and sheets are drawn with. */
    struct FrameTarget target;
};

struct FramePass
{
    struct FrameWorker workers[TORIDRAW_FRAME_WORKERS_MAX];
    /** A band's fragments; its pixels and coverage are the screen's. */
    struct FrameTarget bands[FRAME_BANDS_MAX];
    struct FrameOut* outs;
    int out_capacity;
    /** `band_count` per model. */
    struct FrameStretch* stretches;
    int stretch_capacity;
    /** The band of each row of blocks. */
    uint8_t* band_of;
    int band_of_capacity;

    /* The frame in hand. */
    struct ToriDraw_FrameState* state;
    const struct ToriDraw_Kernel* table;
    const struct ToriDraw_Frame* frame;
    bool sheets;
    int band_count;
    /** The next model and the next band to take, and models dealt with. */
    int next_model, next_band, models_done;
};

static void
frame_pass_free(struct FramePass* pass)
{
    if( !pass )
        return;
    for( int i = 0; i < TORIDRAW_FRAME_WORKERS_MAX; i++ )
    {
        struct FrameWorker* const w = &pass->workers[i];
        frame_rows_free(&w->rows);
        for( int b = 0; b < FRAME_BANDS_MAX; b++ )
            TORIDRAW_FREE(w->bins[b].entries);
        TORIDRAW_FREE(w->sheet);
        TORIDRAW_FREE(w->sheet_cover);
        frame_target_free(&w->target);
    }
    for( int b = 0; b < FRAME_BANDS_MAX; b++ )
        frame_target_free(&pass->bands[b]);
    TORIDRAW_FREE(pass->outs);
    TORIDRAW_FREE(pass->stretches);
    TORIDRAW_FREE(pass->band_of);
    TORIDRAW_FREE(pass);
}

/* ---- Models ------------------------------------------------------------ */

/** Sort a model's rows, from `first` on, into the bands they cross, so that no band
 *  has to look at a triangle that is not in it. */
static void
frame_bin_rows(struct FramePass* pass, struct FrameWorker* w, int model, int first)
{
    const struct FrameOut* const out = &pass->outs[model];
    struct FrameStretch* const stretches = &pass->stretches[model * pass->band_count];
    int const height = pass->state->screen.height;
    int const from = pass->band_of[out->y0 >> 3], to = pass->band_of[(out->y1 - 1) >> 3];
    for( int b = from; b <= to; b++ )
    {
        struct FrameBin* const bin = &w->bins[b];
        frame_reserve(
            (void**)&bin->entries, &bin->capacity, bin->count + w->rows.count - first,
            sizeof(*bin->entries));
        stretches[b].from = bin->count;
    }
    for( int i = first; i < w->rows.count; i++ )
    {
        uint32_t const entry = w->rows.entries[i];
        const int* const y = frame_row_y(frame_entry_kind(entry), frame_entry_row(&w->rows, entry));
        int const y0 = y[0] < 0 ? 0 : y[0];
        int const y1 = y[2] > height ? height : y[2];
        for( int b = pass->band_of[y0 >> 3]; b <= pass->band_of[(y1 - 1) >> 3]; b++ )
            w->bins[b].entries[w->bins[b].count++] = entry;
    }
    for( int b = from; b <= to; b++ )
        stretches[b].to = w->bins[b].count;
}

/** Draw a model's rows, from `first` on, on a sheet of its own. */
static void
frame_sheet_draw(struct FrameWorker* w, struct FrameOut* out, int first)
{
    struct FrameTarget* const t = &w->target;
    size_t const high = (size_t)(out->y1 - out->y0);
    size_t pixels, bits;
    /* Room for the kernels' writes past a span's end. */
    out->stride = (out->x1 - out->x0 + 24 + 3) & ~3;
    out->cover_stride = (out->x1 - out->x0 + 7) / 8 + 8;
    out->pixels = w->sheet_used;
    out->cover = w->sheet_cover_used;
    pixels = high * (size_t)out->stride;
    bits = high * (size_t)out->cover_stride;
    if( w->sheet_used + pixels > w->sheet_capacity )
    {
        w->sheet_capacity = (w->sheet_used + pixels) * 2;
        w->sheet = TORIDRAW_REALLOC(w->sheet, w->sheet_capacity * sizeof(*w->sheet));
        assert(w->sheet);
    }
    if( w->sheet_cover_used + bits > w->sheet_cover_capacity )
    {
        w->sheet_cover_capacity = (w->sheet_cover_used + bits) * 2;
        w->sheet_cover = TORIDRAW_REALLOC(w->sheet_cover, w->sheet_cover_capacity);
        assert(w->sheet_cover);
    }
    w->sheet_used += pixels;
    w->sheet_cover_used += bits;
    memset(w->sheet_cover + out->cover, 0, bits);

    /* The kernels think in screen coordinates. Put the sheet under them. */
    t->pixels = w->sheet + out->pixels - (ptrdiff_t)out->y0 * out->stride - out->x0;
    t->cover = w->sheet_cover + out->cover - (ptrdiff_t)out->y0 * out->cover_stride - out->x0 / 8;
    t->stride = out->stride;
    t->x_room = out->x0 + out->stride;
    t->cover_stride = out->cover_stride;
    t->y_from = out->y0;
    t->y_to = out->y1;
    for( int i = first; i < w->rows.count; i++ )
    {
        uint32_t const entry = w->rows.entries[i];
        frame_row_draw(t, frame_entry_kind(entry), frame_entry_row(&w->rows, entry));
    }
    t->y_from = 0;
    t->y_to = t->height;
}

static void
frame_pass_model(struct FramePass* pass, struct FrameHand* hand, int i)
{
    struct FrameWorker* const w = &pass->workers[hand->worker];
    struct FrameTarget* const t = &w->target;
    struct FrameOut* const out = &pass->outs[i];
    const struct ToriDraw_FrameModel* const model = &pass->frame->models[i];
    int const first = w->rows.count;
    int const first_solid = w->rows.solid_count, first_texture = w->rows.texture_count;
    int box[4];
    out->worker = hand->worker;
    out->kind = FRAME_OUT_NOTHING;
    frame_box_reset(t);
    /* Nothing is covered yet: only what is off screen is hidden. */
    switch( frame_hand_model(hand, &pass->state->screen, model, box) )
    {
    case FRAME_MODEL_HIDDEN:
        return;
    case FRAME_MODEL_DEFER:
        out->kind = FRAME_OUT_DEFER;
        t->box_x0 = box[0];
        t->box_x1 = box[1] + 1;
        t->box_y0 = box[2];
        t->box_y1 = box[3] + 1;
        break;
    case FRAME_MODEL_DRAWN:
        out->kind = FRAME_OUT_ROWS;
        break;
    }
    out->x0 = t->box_x0 < 0 ? 0 : t->box_x0 & ~7;
    out->x1 = t->box_x1 > t->width ? t->width : t->box_x1;
    out->y0 = t->box_y0 < 0 ? 0 : t->box_y0;
    out->y1 = t->box_y1 > t->height ? t->height : t->box_y1;
    if( out->x0 >= out->x1 || out->y0 >= out->y1 )
    {
        out->kind = FRAME_OUT_NOTHING;
        return;
    }
    if( out->kind != FRAME_OUT_ROWS )
        return;
    /* A translucent face needs what is behind it, which a sheet has not got. */
    if( pass->sheets && !ToriDraw_ModelRead(model->handle)->face_alphas )
    {
        frame_sheet_draw(w, out, first);
        out->kind = FRAME_OUT_SHEET;
        /* The rows are spent. */
        w->rows.count = first;
        w->rows.solid_count = first_solid;
        w->rows.texture_count = first_texture;
        return;
    }
    frame_bin_rows(pass, w, i, first);
}

/* ---- Bands ------------------------------------------------------------- */

/** One sheet into one band: 56 pixels at a time, where the sheet has them and
 *  nothing nearer does. */
static void
frame_sheet_composite(
    struct FrameTarget* t, const struct FrameOut* out, const struct FrameWorker* w)
{
    int const y0 = out->y0 > t->y_from ? out->y0 : t->y_from;
    int const y1 = out->y1 < t->y_to ? out->y1 : t->y_to;
    int const wide = out->x1 - out->x0;
    for( int y = y0; y < y1; y++ )
    {
        const toripixel_t* const from =
            w->sheet + out->pixels + (ptrdiff_t)(y - out->y0) * out->stride;
        const uint8_t* const bits =
            w->sheet_cover + out->cover + (ptrdiff_t)(y - out->y0) * out->cover_stride;
        toripixel_t* const to = t->pixels + (ptrdiff_t)y * t->stride + out->x0;
        uint8_t* const cover = t->cover + (ptrdiff_t)y * t->cover_stride + out->x0 / 8;
        for( int x = 0; x < wide; x += FRAME_PIECE )
        {
            uint64_t const word = frame_load64(cover + x / 8);
            uint64_t left =
                frame_load64(bits + x / 8) & ~word & ((1ull << FRAME_PIECE) - 1);
            if( !left )
                continue;
            frame_store64(cover + x / 8, word | left);
            do
            {
                int const at = frame_first_bit(left) & ~3;
                unsigned int const four = (unsigned int)(left >> at) & 15;
                if( __builtin_expect(out->x0 + x + at + 4 <= t->x_room, 1) )
                    frame_pixels4_store(
                        to + x + at,
                        frame_pixels4_select(
                            frame_pixels4_mask(four), frame_pixels4_load(from + x + at),
                            frame_pixels4_load(to + x + at)));
                else
                    for( int k = 0; k < 4; k++ )
                        if( four >> k & 1 )
                            to[x + at + k] = from[x + at + k];
                left &= ~(15ull << at);
            } while( left );
        }
    }
}

static void
frame_pass_band(struct FramePass* pass, int band)
{
    struct FrameTarget* const t = &pass->bands[band];
    for( int i = pass->frame->model_count - 1; i >= 0; i-- )
    {
        const struct FrameOut* const out = &pass->outs[i];
        const struct FrameWorker* w;
        if( out->kind == FRAME_OUT_NOTHING || out->y0 >= t->y_to || out->y1 <= t->y_from ||
            frame_box_hidden(t, out->x0, out->x1 - 1, out->y0, out->y1 - 1) )
            continue;
        w = &pass->workers[out->worker];
        frame_box_reset(t);
        if( out->kind == FRAME_OUT_DEFER )
        {
            frame_defer(t, &pass->frame->models[i], out->x0, out->x1 - 1, out->y0, out->y1 - 1);
            continue;
        }
        if( out->kind == FRAME_OUT_SHEET )
        {
            frame_sheet_composite(t, out, w);
            frame_box_add(t, out->x0, out->x1, out->y0, out->y1);
        }
        else
        {
            struct FrameStretch const s = pass->stretches[i * pass->band_count + band];
            const uint32_t* const entries = w->bins[band].entries;
            for( int k = s.from; k < s.to; k++ )
                frame_row_draw(
                    t, frame_entry_kind(entries[k]), frame_entry_row(&w->rows, entries[k]));
        }
        frame_coverage_refresh(t);
    }
}

/* ---- Workers ----------------------------------------------------------- */

FRAME_INLINE void
frame_pause(void)
{
#if defined(__aarch64__) || (defined(__ARM_ARCH) && __ARM_ARCH >= 7)
    __asm__ volatile("yield");
#elif defined(__i386__) || defined(__x86_64__)
    __asm__ volatile("pause");
#endif
}

/** Until every model is dealt with. Not until every worker is here: one that never
 *  woke holds nothing. */
static void
frame_pass_models_wait(const struct FramePass* pass)
{
    const struct ToriDraw_FrameWorkers* const workers = &pass->state->workers;
    /* The others are microseconds behind, unless something else has their core. */
    for( int spins = 0;
         __atomic_load_n(&pass->models_done, __ATOMIC_ACQUIRE) < pass->frame->model_count; spins++ )
    {
        if( spins < 2000 )
            frame_pause();
        else
            workers->yield(workers->pool);
    }
}

static void
frame_pass_work(void* argument, int worker)
{
    struct FramePass* const pass = argument;
    int const model_count = pass->frame->model_count;
    struct FrameHand hand;
    frame_hand_begin(&hand, pass->state, worker, pass->frame, pass->table);
    hand.walk.target = &pass->workers[worker].target;
    hand.walk.rows = &pass->workers[worker].rows;
    for( ;; )
    {
        int const from = __atomic_fetch_add(&pass->next_model, FRAME_GRAIN, __ATOMIC_RELAXED);
        int const to = from + FRAME_GRAIN < model_count ? from + FRAME_GRAIN : model_count;
        if( from >= model_count )
            break;
        for( int i = from; i < to; i++ )
            frame_pass_model(pass, &hand, i);
        __atomic_fetch_add(&pass->models_done, to - from, __ATOMIC_RELEASE);
    }
    frame_pass_models_wait(pass);
    for( ;; )
    {
        int const band = __atomic_fetch_add(&pass->next_band, 1, __ATOMIC_RELAXED);
        if( band >= pass->band_count )
            break;
        /* What blends reads only its own band, so a band can be finished at once. */
        frame_pass_band(pass, band);
        frame_target_finish(&hand, &pass->bands[band]);
    }
}

static void
frame_pass_begin(struct FramePass* pass)
{
    const struct FrameTarget* const screen = &pass->state->screen;
    int const count = pass->state->workers.count;
    int const blocks_high = (screen->height + 7) / 8;
    int const cot16 = toridraw_projection_cot16(
        pass->frame->camera->projection_mode, pass->frame->camera->projection_scale,
        pass->frame->camera->fov_rpi2048);
    /* Enough of them that a busy strip of the screen does not hold up a frame. */
    pass->band_count = count == 1 ? 1 : count * 4;
    if( pass->band_count > blocks_high )
        pass->band_count = blocks_high;
    frame_reserve(
        (void**)&pass->outs, &pass->out_capacity, pass->frame->model_count, sizeof(*pass->outs));
    frame_reserve(
        (void**)&pass->stretches, &pass->stretch_capacity,
        pass->frame->model_count * pass->band_count, sizeof(*pass->stretches));
    frame_reserve((void**)&pass->band_of, &pass->band_of_capacity, blocks_high, 1);
    for( int b = 0; b < pass->band_count; b++ )
    {
        struct FrameTarget* const t = &pass->bands[b];
        int const from = blocks_high * b / pass->band_count;
        int const to = blocks_high * (b + 1) / pass->band_count;
        frame_target_begin(
            t, screen->width, screen->height, screen->stride, screen->x_room, screen->pixels);
        t->cover = screen->cover;
        t->cover_stride = screen->cover_stride;
        t->full = screen->full;
        t->block_words = screen->block_words;
        t->camera_cot16 = cot16;
        t->y_from = from * 8;
        t->y_to = to * 8 > screen->height ? screen->height : to * 8;
        memset(pass->band_of + from, b, (size_t)(to - from));
    }
    for( int i = 0; i < count; i++ )
    {
        struct FrameWorker* const w = &pass->workers[i];
        frame_target_begin(&w->target, screen->width, screen->height, 0, 0, NULL);
        w->target.camera_cot16 = cot16;
        w->rows.count = w->rows.solid_count = w->rows.texture_count = 0;
        w->sheet_used = w->sheet_cover_used = 0;
        for( int b = 0; b < pass->band_count; b++ )
            w->bins[b].count = 0;
    }
    pass->next_model = 0;
    pass->next_band = 0;
    pass->models_done = 0;
}

static void
frame_draw_parallel(
    struct ToriDraw_FrameState* state, const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame, bool sheets)
{
    if( !frame_screen_begin(state, frame) )
        return;
    if( !state->pass )
    {
        state->pass = TORIDRAW_CALLOC(1, sizeof(*state->pass));
        assert(state->pass);
    }
    state->pass->state = state;
    state->pass->table = table;
    state->pass->frame = frame;
    state->pass->sheets = sheets;
    frame_pass_begin(state->pass);
    frame_scene_ready(state, frame, table);
    for( int i = 1; i < state->workers.count; i++ )
    {
        if( !state->views[i] )
            state->views[i] = ToriDraw_SceneScratchViewNew(frame->scene);
        else
            ToriDraw_SceneScratchViewSync(state->views[i], frame->scene);
    }
    state->workers.run(state->workers.pool, frame_pass_work, state->pass);
}

static void
frame_draw_bands(
    struct ToriDraw_FrameState* state, const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame)
{
    frame_draw_parallel(state, table, frame, false);
}

static void
frame_draw_sheets(
    struct ToriDraw_FrameState* state, const struct ToriDraw_Kernel* table,
    const struct ToriDraw_Frame* frame)
{
    frame_draw_parallel(state, table, frame, true);
}

#endif
