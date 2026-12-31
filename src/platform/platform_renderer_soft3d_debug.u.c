#ifndef PLATFORM_SDL2_RENDERER_SOFT3D_DEBUG_U_C
#define PLATFORM_SDL2_RENDERER_SOFT3D_DEBUG_U_C

/*
 * Measurement and diagnostic probes for the software renderer.
 *
 * Included by platform_renderer_soft3d.c once the command and scene types
 * are in scope. Everything here is instrumentation: nothing in this file puts
 * a pixel on the screen that a shipping frame depends on, and the renderer
 * keeps only a one-line call at each site.
 *
 * They stay RUNTIME-armed rather than compile-time gated, unlike the toridraw
 * NDJSON log next door: these sites are per-frame, per-command or per-model
 * rather than per-face, so an unarmed build pays one predicted branch, and the
 * recipes in docs/archive/2026-08/LARGE_LOCS_PAINTER.md and docs/archive/2026-08/java_parity/PLAN.md are
 * written against a stock binary -- a probe that needs a rebuild to answer a
 * question about the build you already have is a probe nobody reaches for.
 * Every accessor reads its variable once into a static; see the getenv
 * hot-path rule.
 *
 * Diagnostics -- what is drawing, or not drawing:
 *
 *   TORIRS_SPRITE_CENSUS=1        how often the opaque sprite fast path's
 *                                 precondition holds, and over how much area
 *   TORIRS_DRAW_TRACE=<vertices>  why a model of at least that many vertices
 *                                 did or did not rasterize, edge-triggered
 *   TORIRS_PIXOWNER=x0,x1,y0,y1[,RRGGBB]
 *                                 which draw command last wrote each pixel of
 *                                 a rect
 *   TORIRS_PIXOWNER_OUT=<path>    where that goes (default stderr)
 *   TORIRS_PIXOWNER_AT=<frame>    which frame to report (default: the last)
 *
 * Ablations -- decompose the frame by deletion. Each renders a deliberately
 * wrong image and exists only to be timed against the baseline:
 *
 *   TORIRS_ABL_NOMODELS=1         drop the 3D model pass entirely
 *   TORIRS_ABL_NORASTER=1         keep project + hittest + sort, write no pixels
 *   TORIRS_ABL_NOCHROME=1         keep the 3D pass, drop 2D drawing around it
 *
 * A/B arms -- two implementations of the same thing, one binary:
 *
 *   TORIDRAW_FRAME_AB_KERNELS=a,b face-sort kernel per frame-A/B arm
 *   TORIDRAW_FRAME_AB_BATCH=a,b   raster batching per frame-A/B arm
 *
 * And one compile-time census, because poisoning the framebuffer changes what
 * the frame looks like:
 *
 *   make -C src TORIDRAW_PROBE_CFLAGS=-DTORIDRAW_FB_POISON=1
 *   TORIDRAW_FB_POISON_FILE=<path>   where the census goes (default stderr)
 *
 * Output goes through TORIRS_REPORT, not TORIRS_LOG: it is already gated by
 * the flag that turned it on, and TORIRS_LOG is compiled out under OPT=1 --
 * the only build whose numbers anyone wants.
 */

/* Defined below the probes, in the renderer. The walk at the bottom of this
 * file drives the command stream itself, so it needs both. */
static void
soft3d_execute_measured(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand const* cmd);
static int
soft3d_cmd_is_draw(enum ToriRS_RenderCommandKind kind);

/* ---- sprite opacity census (TORIRS_SPRITE_CENSUS=1) ---------------------- *
 *
 * A fast path is worth only what its precondition is worth, and that has to be
 * counted rather than assumed -- the opaque-sprite one measured as no change
 * at all.
 */

static double g_spr_opaque_n;
static double g_spr_opaque_px;
static double g_spr_mixed_n;
static double g_spr_mixed_px;

static void
soft3d_dbg_sprite_census_dump(void)
{
    double n = g_spr_opaque_n + g_spr_mixed_n;
    double px = g_spr_opaque_px + g_spr_mixed_px;
    if( n <= 0.0 )
        return;
    TORIRS_REPORT(
        "\n=== sprite opacity census ===\n"
        "all-opaque : %10.0f blits (%5.1f%%)  %12.0f px (%5.1f%%)\n"
        "mixed      : %10.0f blits (%5.1f%%)  %12.0f px (%5.1f%%)\n",
        g_spr_opaque_n, 100.0 * g_spr_opaque_n / n, g_spr_opaque_px,
        px > 0 ? 100.0 * g_spr_opaque_px / px : 0.0,
        g_spr_mixed_n, 100.0 * g_spr_mixed_n / n, g_spr_mixed_px,
        px > 0 ? 100.0 * g_spr_mixed_px / px : 0.0);
}

static int
soft3d_dbg_sprite_census_armed(void)
{
    static int armed = -1;
    if( armed < 0 )
    {
        armed = getenv("TORIRS_SPRITE_CENSUS") ? 1 : 0;
        if( armed )
            atexit(soft3d_dbg_sprite_census_dump);
    }
    return armed;
}

/** One plain blit, classified by whether the whole sprite was opaque. */
static void
soft3d_dbg_sprite_census_note(struct ToriDraw_Sprite* spr, int px)
{
    assert(spr);
    if( !soft3d_dbg_sprite_census_armed() )
        return;
    if( ToriDraw_SpriteAlphaClass(spr) == TORIDRAW_SPRITE_ALPHA_ALL_OPAQUE )
    {
        g_spr_opaque_n += 1.0;
        g_spr_opaque_px += (double)px;
    }
    else
    {
        g_spr_mixed_n += 1.0;
        g_spr_mixed_px += (double)px;
    }
}

/* ---- draw trace (TORIRS_DRAW_TRACE=<min_vertex_count>) ------------------- *
 *
 * Per-frame, unsampled, why a big model did or did not rasterize.
 *
 * Built for "I can still mouse over and click the Queen but nothing is drawn".
 * That symptom localises in soft3d_draw_model and nowhere else, because the
 * pick there runs BEFORE the face sort: a model that projects VISIBLE and then
 * sorts to zero faces stays fully clickable and paints nothing. The
 * TORIDRAW_SORT_DEBUG/NDJSON counters answer the same question but are gated
 * and sampled, so they miss the transition that causes it.
 *
 * Vertex count selects the model rather than an element id, because element
 * ids change every time the entity respawns and the model that matters here is
 * the largest thing in the scene.
 *
 * Edge-triggered: the last verdict is remembered so the trace can be left on
 * for a whole session and still only speak when something changes. Per-frame
 * logging is what made the first version unusable -- the volume buried the one
 * frame that mattered.
 */

static int g_draw_trace_last_cull = -999;
static int g_draw_trace_last_sorted = -999;
static int g_draw_trace_drawn_frames = 0;

static int
soft3d_dbg_draw_trace_min_vertices(void)
{
    static int cached = -1;
    if( cached < 0 )
    {
        char const* v = ToriTelemetry_DebugEnv("TORIRS_DRAW_TRACE");
        cached = (v && *v) ? atoi(v) : 0;
    }
    return cached;
}

/** Is this the model the trace was armed for? */
static int
soft3d_dbg_draw_trace_watches(struct ToriRS_RenderCommand_Model const* cmd)
{
    int const min_vertices = soft3d_dbg_draw_trace_min_vertices();

    assert(cmd);
    return min_vertices > 0 && ToriDraw_ModelKindIsFull(cmd->model.kind) &&
           cmd->model.u.model.model &&
           cmd->model.u.model.model->vertex_count >= min_vertices;
}

/**
 * The projection verdict: 0 is TORIDRAW_CULL_VISIBLE. Anything else and the
 * model is gone before the sort ever sees it.
 */
static void
soft3d_dbg_draw_trace_cull(
    struct ToriRS_RenderCommand_Model const* cmd,
    struct ToriDraw_Position const* position,
    int cull)
{
    struct ToriDraw_Model const* m;
    struct ToriDraw_BoundsCylinder const* bc;

    assert(cmd);
    assert(position);
    if( !soft3d_dbg_draw_trace_watches(cmd) )
        return;

    m = cmd->model.u.model.model;
    bc = m->has_bounds_cylinder ? &m->bounds_cylinder : NULL;
    if( cull != g_draw_trace_last_cull )
    {
        TORIRS_REPORT(
            "draw_trace: element=%d vc=%d faces=%d CULL %d -> %d (0=visible) "
            "pos=(%d,%d,%d) radius=%d min_y=%d max_y=%d bias=%d after %d drawn frames\n",
            cmd->element_id, m->vertex_count, m->face_count, g_draw_trace_last_cull, cull,
            position->x, position->y, position->z, bc ? bc->radius : -1, bc ? bc->min_y : 0,
            bc ? bc->max_y : 0, bc ? bc->min_z_depth_any_rotation : -1,
            g_draw_trace_drawn_frames);
        g_draw_trace_last_cull = cull;
        g_draw_trace_drawn_frames = 0;
    }
    if( cull != TORIDRAW_CULL_VISIBLE )
        g_draw_trace_drawn_frames++;
}

/**
 * Faces surviving the depth/priority sort. Zero here after a VISIBLE cull is
 * exactly the invisible-but-clickable state.
 *
 * Only the transitions matter: went-to-zero is that state, came-back is the
 * recovery. A drifting face count on a model that keeps drawing is noise.
 */
static void
soft3d_dbg_draw_trace_sorted(
    struct ToriRS_RenderCommand_Model const* cmd,
    int sorted)
{
    assert(cmd);
    if( !soft3d_dbg_draw_trace_watches(cmd) )
        return;

    if( (sorted <= 0) != (g_draw_trace_last_sorted <= 0) )
    {
        TORIRS_REPORT(
            "draw_trace: element=%d SORTED %d -> %d %s after %d frames\n",
            cmd->element_id, g_draw_trace_last_sorted, sorted,
            sorted <= 0 ? "(RASTERIZES NOTHING - invisible but still clickable)"
                        : "(drawing again)",
            g_draw_trace_drawn_frames);
        g_draw_trace_drawn_frames = 0;
    }
    g_draw_trace_last_sorted = sorted;
    g_draw_trace_drawn_frames++;
}

/* ---- ablation arms (measurement only) ------------------------------------ *
 *
 * Three deletions that decompose `render` by subtraction rather than by
 * instrumentation: in-code timers cost a large share of the frame on the XP
 * box (TORIRS_PERF's took ~69% before it was removed), and three runs of a
 * build that simply does less cannot be skewed that way.
 *
 * Read once each; off is one predicted branch.
 */

/** Drop the whole 3D model pass -- projection, hittest, face sort and raster. */
static int
soft3d_dbg_abl_nomodels(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = getenv("TORIRS_ABL_NOMODELS") ? 1 : 0;
    return armed;
}

/**
 * Keep the projection, the hittest and the face sort; write no pixels. The
 * difference against the baseline is what rasterisation actually costs, and
 * the difference against NOMODELS is what deciding-what-to-draw costs.
 */
static int
soft3d_dbg_abl_noraster(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = getenv("TORIRS_ABL_NORASTER") ? 1 : 0;
    return armed;
}

/**
 * Keep the 3D pass and every state/resource command; drop the 2D *drawing*
 * outside it -- the sidebar, chatback, minimap, compass and every sprite and
 * glyph composing them.
 *
 * This puts an upper bound on what damage-gated chrome rasterisation could
 * recover, by deleting all of it: a damage system that never redrew a single
 * chrome pixel could not beat this number.
 */
static int
soft3d_dbg_abl_nochrome(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = getenv("TORIRS_ABL_NOCHROME") ? 1 : 0;
    return armed;
}

/* ---- A/B arms ------------------------------------------------------------ */

/*
 * Which stores the framebuffer clear uses; see the call site.
 *
 * The whole-buffer clear is still under test, so the frame A/B arm picks:
 * arm B clears non-temporally, arm A -- and so every build with the A/B off --
 * keeps the ordinary stores.
 *
 * Gated exactly as that call site is: the Apple clear is one memset_pattern4
 * over the whole buffer and has no arm to A/B, so defining this there would
 * only be an unused function.
 */
#if !defined(__APPLE__)
static int
soft3d_dbg_full_clear_nt(void)
{
    return ToriDraw_FrameAbArm();
}
#endif

/*
 * The frame A/B brackets the clear AND the rasterization that follows it,
 * because the two are coupled through the cache. The arm is read once, inside
 * the region, so the clear and the accounting cannot disagree about which arm
 * this frame was.
 */
static void
soft3d_dbg_frame_ab_begin(struct ToriPlatform_Renderer_Soft3D* soft)
{
    assert(soft);
    (void)soft;

    ToriDraw_FrameAbBegin();
    /* Nothing to set per frame any more: the batch arm is a property of the
     * TABLE each arm holds, decided once in soft3d_dbg_frame_ab_kernels_init.
     * It used to be a process-wide runtime flag flipped between frames, which
     * meant the arm's raster kernel and the arm's stash decision were two
     * separate things that had to be kept in step by hand. */
}

static void
soft3d_dbg_frame_ab_end(void)
{
    ToriDraw_FrameAbEnd();
}

/*
 * The two arms of the in-frame A/B, from the environment. Each starts as a
 * copy of the stock kernel and takes a face-sort kernel by name and a batch
 * setting, so an arm differs from the baseline in exactly what was named.
 */
static int
soft3d_dbg_name_is(const char* name, size_t len, const char* want, char digit)
{
    if( len == 1 && name[0] == digit )
        return 1;
    return len == strlen(want) && memcmp(name, want, len) == 0;
}

/* A WHOLE-NAME COMPARE, not a first letter: `bucket` and `bitonic_radix` share
 * theirs. `0` and `1` stay as the numeric spellings of the same two. */
static const struct ToriDraw_FaceCullSortKernel*
soft3d_dbg_face_sort_kernel_by_name(const char* name, size_t len)
{
    assert(name);
    if( soft3d_dbg_name_is(name, len, "bucket", '0') )
        return ToriDraw_FaceCullSortKernelGetBucket();
    if( soft3d_dbg_name_is(name, len, "bitonic_radix", '1') )
        return ToriDraw_FaceCullSortKernelGetBitonicRadix();
    return NULL;
}

static const struct ToriDraw_Kernel*
soft3d_painter_kernel_by_name(char const* name, size_t length);

static void
soft3d_dbg_frame_ab_kernels_init(struct ToriPlatform_Renderer_Soft3D* soft)
{
    static int announced;
    const char* v;
    int arm;

    assert(soft);
    assert(soft->kernel);

    soft->batch_ab[0] = -1;
    soft->batch_ab[1] = -1;
    /* A table by value per arm. Naming a sort per arm then writes the table's
     * OWN stage-2 slot; this used to copy the raster kernel and overwrite its
     * deprecated projection/face_sort pair, which made this harness the last
     * reader keeping those two fields alive. */
    /* The stock table, not the held one: an arm that names a sort or a raster times
     * that stage, which a whole-frame kernel would draw over. TORIDRAW_FRAME_AB_FRAME
     * names those. */
    for( arm = 0; arm < 2; arm++ )
        soft->kernel_ab[arm] = *ToriDraw_KernelGetStock();

    v = getenv("TORIDRAW_FRAME_AB_KERNELS");
    if( v )
    {
        const char* comma = strchr(v, ',');
        const char* names[2] = { v, comma ? comma + 1 : v };
        size_t lens[2] = { comma ? (size_t)(comma - v) : strlen(v),
                           comma ? strlen(comma + 1) : strlen(v) };
        for( arm = 0; arm < 2; arm++ )
        {
            const struct ToriDraw_FaceCullSortKernel* k =
                soft3d_dbg_face_sort_kernel_by_name(names[arm], lens[arm]);
            if( k )
                soft->kernel_ab[arm].face_sort = k;
        }
    }
    v = getenv("TORIDRAW_FRAME_AB_BATCH");
    if( v )
    {
        const char* comma = strchr(v, ',');
        soft->batch_ab[0] = v[0] == '1';
        soft->batch_ab[1] = comma ? comma[1] == '1' : soft->batch_ab[0];
        /*
         * An arm that names a batch setting names a RASTER: with the
         * whole-model run door, or the same four callbacks without it. That is
         * the honest A/B -- TORIDRAW_RASTER_BATCH=0 as a process flag also
         * stopped the sort filling the stash, so it moved work out of stage 2
         * as well and the two arms differed in more than the batcher.
         */
        for( arm = 0; arm < 2; arm++ )
            soft->kernel_ab[arm].raster = soft->batch_ab[arm]
                                              ? ToriDraw_RasterKernelSDGetBranching()
                                              : ToriDraw_RasterKernelSDGetBranchingPerFace();
    }
    v = getenv("TORIDRAW_FRAME_AB_FRAME");
    if( v )
    {
        const char* comma = strchr(v, ',');
        const char* names[2] = { v, comma ? comma + 1 : v };
        size_t lens[2] = { comma ? (size_t)(comma - v) : strlen(v),
                           comma ? strlen(comma + 1) : strlen(v) };
        for( arm = 0; arm < 2; arm++ )
        {
            const struct ToriDraw_Kernel* const named =
                soft3d_painter_kernel_by_name(names[arm], lens[arm]);

            /* A misspelt arm would time one kernel against itself. */
            assert(named);
            soft->kernel_ab[arm].frame = named->frame;
            if( named->frame->flags & TORIDRAW_FRAME_KERNEL_FLAG_DRAWS_BRANCHING )
                soft->kernel_ab[arm].raster = named->raster;
        }
    }
    /* Init runs again on every relayout; say it once. */
    if( ToriDraw_FrameAbEnabled() && !announced++ )
        TORIRS_REPORT(
            "soft3d: frame A/B arms: A face_sort=%s batch=%d frame=%s, B face_sort=%s batch=%d "
            "frame=%s\n",
            soft->kernel_ab[0].face_sort->name,
            soft->batch_ab[0],
            soft->kernel_ab[0].frame->name,
            soft->kernel_ab[1].face_sort->name,
            soft->batch_ab[1],
            soft->kernel_ab[1].frame->name);
}

/* ---- frame kernel check (TORIRS_SOFT3D_FRAME_CHECK=1) -------------------- *
 *
 * With a frame kernel that keeps the world until END_3D, draw each model as it
 * arrives as well, through the C painter, and compare the two pictures. What it can
 * see that no still scene can: a model that stood in another pose, or had gone, by the
 * time the kept list was drawn. The frame shown is the painter's.
 * TORIRS_SOFT3D_FRAME_CHECK_OUT=<path> keeps the first pair that differ, as
 * <path>.painter.ppm and <path>.kernel.ppm.
 */
static bool
soft3d_dbg_frame_check_armed(void)
{
    static int armed = -1;
    if( armed < 0 )
        armed = getenv("TORIRS_SOFT3D_FRAME_CHECK") ? 1 : 0;
    return armed != 0;
}

static struct
{
    int* pixels;
    size_t capacity;
    long frames;
    long wrong;
    long models;
} g_soft3d_frame_check;

/* BEGIN_3D: the kernel under test starts from what the painter does. */
static void
soft3d_dbg_frame_check_begin(struct ToriPlatform_Renderer_Soft3D const* soft)
{
    size_t const need = (size_t)soft->stride * (size_t)soft->height;

    if( g_soft3d_frame_check.capacity < need )
    {
        g_soft3d_frame_check.pixels = ToriMem_Realloc(
            ToriMem_Render(), g_soft3d_frame_check.pixels, need * sizeof(int));
        assert(g_soft3d_frame_check.pixels);
        g_soft3d_frame_check.capacity = need;
    }
    memcpy(g_soft3d_frame_check.pixels, soft->pixels, need * sizeof(int));
}

static void
soft3d_dbg_frame_check_model(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd)
{
    struct ToriDraw_Kernel painter = *ToriDraw_KernelGetSoftwarePainter();
    struct ToriDraw_Position position = cmd->position;

    /* The C kernels: the assembly rounds some edges its own way. */
    painter.raster = ToriDraw_RasterKernelSDGetBranchingPerFace();
    ToriDraw_RenderModelWithTable(
        cmd->model, soft->scene, &position, &soft->view_port_3d, &soft->camera_3d, soft->pixels,
        &painter);
}

static void
soft3d_dbg_frame_check_write(
    char const* out, char const* which, int const* pixels, int width, int height)
{
    char path[1024];
    FILE* file;

    snprintf(path, sizeof(path), "%s.%s.ppm", out, which);
    file = fopen(path, "wb");
    assert(file);
    fprintf(file, "P6 %d %d 255\n", width, height);
    for( int i = 0; i < width * height; i++ )
    {
        fputc(pixels[i] >> 16 & 0xFF, file);
        fputc(pixels[i] >> 8 & 0xFF, file);
        fputc(pixels[i] & 0xFF, file);
    }
    fclose(file);
}

/* END_3D, after the kernel drew `models` models into the other picture. */
static void
soft3d_dbg_frame_check_end(struct ToriPlatform_Renderer_Soft3D const* soft, int models)
{
    size_t const count = (size_t)soft->stride * (size_t)soft->height;
    size_t different = 0;

    for( size_t i = 0; i < count; i++ )
        /* Colour alone. The top byte is nobody's: under a texture that has alpha the
         * painter's own spans leave two different values in it. */
        different += ((g_soft3d_frame_check.pixels[i] ^ soft->pixels[i]) & 0xFFFFFF) != 0;
    g_soft3d_frame_check.frames++;
    g_soft3d_frame_check.models += models;
    if( different )
    {
        char const* const out = getenv("TORIRS_SOFT3D_FRAME_CHECK_OUT");

        g_soft3d_frame_check.wrong++;
        if( out && g_soft3d_frame_check.wrong == 1 )
        {
            soft3d_dbg_frame_check_write(out, "painter", soft->pixels, soft->stride, soft->height);
            soft3d_dbg_frame_check_write(
                out, "kernel", g_soft3d_frame_check.pixels, soft->stride, soft->height);
        }
        TORIRS_REPORT(
            "soft3d: frame check: %lu pixels differ in world frame %ld\n",
            (unsigned long)different,
            g_soft3d_frame_check.frames);
    }
    if( g_soft3d_frame_check.frames % 100 == 0 )
        TORIRS_REPORT(
            "soft3d: frame check: %ld world frames, %ld wrong, %ld models a frame\n",
            g_soft3d_frame_check.frames,
            g_soft3d_frame_check.wrong,
            g_soft3d_frame_check.models / g_soft3d_frame_check.frames);
}

static void
soft3d_dbg_frame_check_release(void)
{
    ToriMem_Free(ToriMem_Render(), g_soft3d_frame_check.pixels);
    g_soft3d_frame_check.pixels = NULL;
    g_soft3d_frame_check.capacity = 0;
}

/* ---- pixel ownership (TORIRS_PIXOWNER=x0,x1,y0,y1[,RRGGBB]) -------------- *
 *
 * Which draw command last wrote each pixel of a rect.
 *
 * The rect is snapshotted after every command and the pixels that changed are
 * attributed to that command. Filtering by a final colour answers the question
 * a screenshot cannot -- "what is painting THIS" -- naming the loc id or
 * terrain tile rather than leaving the reader to guess from a draw-order dump.
 * Written to TORIRS_PIXOWNER_OUT (default stderr) at frame TORIRS_PIXOWNER_AT
 * (default: the last frame rendered).
 *
 * O(commands x rect), so keep the rect small; it is inert unless armed and the
 * unarmed render loop is untouched.
 */

struct PixOwnerRec
{
    int cmd_index;
    int kind;      /* enum ToriRS_RenderCommandKind */
    int element_id;
    int loc_id;
    int terrain;   /* 1 = terrain tile */
    int tile_x, tile_z, tile_level;
    int world_x, world_y, world_z;
};

static int g_pixowner_armed = -1;
static int g_pixowner_rect[4];
static int g_pixowner_want_colour = -1;
static long g_pixowner_at = -1;
static long g_pixowner_frame;
static uint32_t* g_pixowner_prev;
static struct PixOwnerRec* g_pixowner_owner; /* one per rect pixel */
static int g_pixowner_cmd_index;
static int g_pixowner_active; /* this frame is the one being recorded */

static int
soft3d_dbg_pixowner_armed(void)
{
    if( g_pixowner_armed < 0 )
    {
        char const* env = getenv("TORIRS_PIXOWNER");
        char const* at = getenv("TORIRS_PIXOWNER_AT");
        char colour[16] = { 0 };
        g_pixowner_armed = 0;
        if( env && env[0] )
        {
            int got = sscanf(env, "%d,%d,%d,%d,%15s", &g_pixowner_rect[0], &g_pixowner_rect[1],
                             &g_pixowner_rect[2], &g_pixowner_rect[3], colour);
            if( got >= 4 )
            {
                g_pixowner_armed = 1;
                if( got >= 5 && colour[0] )
                    g_pixowner_want_colour = (int)strtol(colour, NULL, 16);
            }
        }
        g_pixowner_at = (at && at[0]) ? strtol(at, NULL, 0) : -1;
    }
    return g_pixowner_armed;
}

static void
soft3d_dbg_pixowner_begin(void)
{
    int rect_w = g_pixowner_rect[1] - g_pixowner_rect[0] + 1;
    int rect_h = g_pixowner_rect[3] - g_pixowner_rect[2] + 1;
    size_t count;

    g_pixowner_frame++;
    /* -1 = "the last frame": record every frame and let the final one win. */
    g_pixowner_active = (g_pixowner_at < 0 || g_pixowner_frame == g_pixowner_at);
    g_pixowner_cmd_index = 0;
    if( !g_pixowner_active || rect_w <= 0 || rect_h <= 0 )
        return;
    count = (size_t)rect_w * (size_t)rect_h;
    if( !g_pixowner_prev )
    {
        g_pixowner_prev = ToriMem_Calloc(ToriMem_Render(), count, sizeof(*g_pixowner_prev));
        assert(g_pixowner_prev);
        g_pixowner_owner = ToriMem_Calloc(ToriMem_Render(), count, sizeof(*g_pixowner_owner));
        assert(g_pixowner_owner);
    }
    for( size_t i = 0; i < count; i++ )
    {
        g_pixowner_owner[i].cmd_index = -1;
        g_pixowner_owner[i].element_id = -1;
        g_pixowner_owner[i].loc_id = -1;
    }
}

static void
soft3d_dbg_pixowner_after_command(
    struct ToriPlatform_Renderer_Soft3D const* soft,
    struct ToriRS_RenderCommand const* cmd)
{
    int x0 = g_pixowner_rect[0], x1 = g_pixowner_rect[1];
    int y0 = g_pixowner_rect[2], y1 = g_pixowner_rect[3];
    int rect_w = x1 - x0 + 1;
    int index = g_pixowner_cmd_index++;

    assert(soft);
    assert(cmd);
    if( !g_pixowner_active )
        return;
    if( x1 >= soft->width )
        x1 = soft->width - 1;
    if( y1 >= soft->height )
        y1 = soft->height - 1;

    for( int y = y0; y <= y1; y++ )
    {
        for( int x = x0; x <= x1; x++ )
        {
            size_t slot = (size_t)(y - y0) * (size_t)rect_w + (size_t)(x - x0);
            uint32_t now = (uint32_t)soft->pixels[y * soft->stride + x] & 0xFFFFFFu;
            if( now == g_pixowner_prev[slot] )
                continue;
            g_pixowner_prev[slot] = now;
            g_pixowner_owner[slot].cmd_index = index;
            g_pixowner_owner[slot].kind = (int)cmd->kind;
            if( cmd->kind == TORIRSRC_DRAW_MODEL )
            {
                g_pixowner_owner[slot].element_id = cmd->u.model.element_id;
                g_pixowner_owner[slot].terrain = cmd->u.model.pick_terrain ? 1 : 0;
                g_pixowner_owner[slot].tile_x = cmd->u.model.pick_tile_x;
                g_pixowner_owner[slot].tile_z = cmd->u.model.pick_tile_z;
                g_pixowner_owner[slot].tile_level = cmd->u.model.pick_tile_level;
                g_pixowner_owner[slot].world_x = cmd->u.model.world_position.x;
                g_pixowner_owner[slot].world_y = cmd->u.model.world_position.y;
                g_pixowner_owner[slot].world_z = cmd->u.model.world_position.z;
                /* No loc id here: the renderer has no World to resolve an
                 * element through. `cmd=` indexes the same stream
                 * TORIRS_DRAW_ORDER prints, which carries the loc id -- that is
                 * the join, and it keeps this probe free of a world lookup. */
                g_pixowner_owner[slot].loc_id = -1;
            }
            else
            {
                g_pixowner_owner[slot].element_id = -1;
                g_pixowner_owner[slot].loc_id = -1;
                g_pixowner_owner[slot].terrain = 0;
            }
        }
    }
}

/** One row per (owner, colour), sorted by pixel count. */
/* The rect buffers live until the renderer that recorded them is freed. */
static void
soft3d_dbg_pixowner_release(void)
{
    ToriMem_Free(ToriMem_Render(), g_pixowner_prev);
    ToriMem_Free(ToriMem_Render(), g_pixowner_owner);
    g_pixowner_prev = NULL;
    g_pixowner_owner = NULL;
}

struct PixOwnerAgg
{
    uint32_t colour;
    struct PixOwnerRec rec;
    int pixels;
};

static void
soft3d_dbg_pixowner_end(void)
{
    int x0 = g_pixowner_rect[0], x1 = g_pixowner_rect[1];
    int y0 = g_pixowner_rect[2], y1 = g_pixowner_rect[3];
    int rect_w = x1 - x0 + 1;
    int rect_h = y1 - y0 + 1;
    char const* out_path;
    struct PixOwnerAgg* agg;
    int agg_count = 0;
    FILE* out;

    if( !g_pixowner_active )
        return;

    /* With no TORIRS_PIXOWNER_AT every frame is recorded and every frame
     * prints; the file is opened "w" so the last frame is what survives, which
     * is the usual want. Point _OUT at a file rather than reading stderr. */
    out_path = getenv("TORIRS_PIXOWNER_OUT");
    out = (out_path && out_path[0]) ? fopen(out_path, "w") : stderr;
    if( !out )
        out = stderr;

    fprintf(out, "# pixel owners, rect x%d..%d y%d..%d, frame %ld\n", x0, x1, y0, y1,
            g_pixowner_frame);
    if( g_pixowner_want_colour >= 0 )
        fprintf(out, "# filtered to colour %06x\n", (unsigned)g_pixowner_want_colour);
    fprintf(out, "# colour cmd kind elem loc terrain tile pixels\n");

    agg = ToriMem_Calloc(ToriMem_Render(), (size_t)rect_w * (size_t)rect_h, sizeof(*agg));
    assert(agg);
    for( int i = 0; i < rect_w * rect_h; i++ )
    {
        uint32_t colour = g_pixowner_prev[i];
        struct PixOwnerRec* rec = &g_pixowner_owner[i];
        int found = -1;
        if( rec->cmd_index < 0 )
            continue;
        if( g_pixowner_want_colour >= 0 && colour != (uint32_t)g_pixowner_want_colour )
            continue;
        for( int a = 0; a < agg_count && found < 0; a++ )
            if( agg[a].colour == colour && agg[a].rec.cmd_index == rec->cmd_index )
                found = a;
        if( found < 0 )
        {
            found = agg_count++;
            agg[found].colour = colour;
            agg[found].rec = *rec;
        }
        agg[found].pixels++;
    }
    for( int a = 0; a < agg_count; a++ )
    {
        int best = a;
        for( int b = a + 1; b < agg_count; b++ )
            if( agg[b].pixels > agg[best].pixels )
                best = b;
        if( best != a )
        {
            struct PixOwnerAgg tmp = agg[a];
            agg[a] = agg[best];
            agg[best] = tmp;
        }
        fprintf(out, "%06x cmd=%d kind=%d elem=%d loc=%d %s", (unsigned)agg[a].colour,
                agg[a].rec.cmd_index, agg[a].rec.kind, agg[a].rec.element_id,
                agg[a].rec.loc_id, agg[a].rec.terrain ? "TERRAIN" : "loc");
        if( agg[a].rec.terrain )
            fprintf(out, " tile=%d,%d L%d", agg[a].rec.tile_x, agg[a].rec.tile_z,
                    agg[a].rec.tile_level);
        else
            fprintf(out, " wpos=%d,%d,%d", agg[a].rec.world_x, agg[a].rec.world_y,
                    agg[a].rec.world_z);
        fprintf(out, " pixels=%d\n", agg[a].pixels);
    }
    ToriMem_Free(ToriMem_Render(), agg);

    if( out != stderr )
        fclose(out);
}

/* ---- framebuffer poison census (-DTORIDRAW_FB_POISON=1) ------------------ *
 *
 * Survivor census for the frame clear. Poison is a colour the palette cannot
 * produce, so any pixel still carrying it at end of frame was written by the
 * clear and by nothing else.
 *
 * Compile-time, unlike everything above, because it changes what the clear
 * writes: an armed frame is not a frame anyone can look at.
 */

#if defined(TORIDRAW_FB_POISON) && TORIDRAW_FB_POISON

#define FB_POISON_VALUE 0xFFDEADBEu
/** Frames to let the scene come up before anything is believed. */
#define FB_POISON_WARMUP 12

/** What the frame clear writes. Poison when the census is compiled in. */
#define SOFT3D_DBG_CLEAR_COLOUR FB_POISON_VALUE

static unsigned long long g_fb_poison_frames;
static unsigned long long g_fb_poison_survivors;
static unsigned long long g_fb_poison_total;
static int g_fb_poison_min_x = 1 << 30;
static int g_fb_poison_max_x = -1;
static int g_fb_poison_min_y = 1 << 30;
static int g_fb_poison_max_y = -1;
static unsigned g_fb_poison_worst;
static unsigned g_fb_poison_best = 0xFFFFFFFFu;
static unsigned g_fb_poison_last;
static unsigned long long g_fb_poison_blank;
static unsigned long long g_fb_poison_counted;
static int g_fb_poison_atexit;
static long g_fb_poison_warmup;

static void
soft3d_dbg_fb_poison_dump(void)
{
    const char* path = getenv("TORIDRAW_FB_POISON_FILE");
    FILE* f = path ? fopen(path, "w") : stderr;
    double frames = (double)(g_fb_poison_frames ? g_fb_poison_frames : 1);

    assert(f);
    fprintf(f, "fb poison census over %llu frames\n", g_fb_poison_frames);
    fprintf(f, "  pixels cleared per frame: %.0f\n",
            (double)g_fb_poison_total / frames);
    fprintf(f, "  frames counted after %d warmup: %llu (%llu of them drew nothing)\n",
            FB_POISON_WARMUP, g_fb_poison_counted, g_fb_poison_blank);
    fprintf(f, "  survivors/frame: min %u, mean %.0f, max %u; last frame %u\n",
            g_fb_poison_best == 0xFFFFFFFFu ? 0u : g_fb_poison_best,
            (double)g_fb_poison_survivors
                / (double)(g_fb_poison_counted ? g_fb_poison_counted : 1),
            g_fb_poison_worst, g_fb_poison_last);
    if( g_fb_poison_max_x >= 0 )
        fprintf(f, "  survivor bbox: x %d..%d, y %d..%d (%dx%d)\n",
                g_fb_poison_min_x, g_fb_poison_max_x,
                g_fb_poison_min_y, g_fb_poison_max_y,
                g_fb_poison_max_x - g_fb_poison_min_x + 1,
                g_fb_poison_max_y - g_fb_poison_min_y + 1);
    else
        fprintf(f, "  survivor bbox: none -- every pixel was overdrawn\n");
    if( path )
        fclose(f);
}

static void
soft3d_dbg_fb_poison_scan(const struct ToriPlatform_Renderer_Soft3D* soft)
{
    const uint32_t* p = (const uint32_t*)soft->pixels;
    unsigned live = 0;
    int y;

    assert(soft);
    if( !g_fb_poison_atexit )
    {
        g_fb_poison_atexit = 1;
        atexit(soft3d_dbg_fb_poison_dump);
    }
    g_fb_poison_frames++;
    g_fb_poison_total += (unsigned)soft->width * (unsigned)soft->height;

    for( y = 0; y < soft->height; y++ )
    {
        const uint32_t* row = p + (size_t)y * (size_t)soft->width;
        int x;
        for( x = 0; x < soft->width; x++ )
        {
            if( row[x] != FB_POISON_VALUE )
                continue;
            live++;
            if( g_fb_poison_warmup < FB_POISON_WARMUP )
                continue;
            if( x < g_fb_poison_min_x ) g_fb_poison_min_x = x;
            if( x > g_fb_poison_max_x ) g_fb_poison_max_x = x;
            if( y < g_fb_poison_min_y ) g_fb_poison_min_y = y;
            if( y > g_fb_poison_max_y ) g_fb_poison_max_y = y;
        }
    }
    g_fb_poison_last = live;
    if( g_fb_poison_warmup < FB_POISON_WARMUP )
    {
        g_fb_poison_warmup++;
        return;
    }
    g_fb_poison_counted++;
    g_fb_poison_survivors += live;
    if( live > g_fb_poison_worst )
        g_fb_poison_worst = live;
    if( live < g_fb_poison_best )
        g_fb_poison_best = live;
    if( live * 2 >= (unsigned)soft->width * (unsigned)soft->height )
        g_fb_poison_blank++;
}

#define SOFT3D_DBG_FB_POISON_SCAN(soft) soft3d_dbg_fb_poison_scan((soft))

#else

#define SOFT3D_DBG_CLEAR_COLOUR         ((uint32_t)TORIRS_SOFT3D_BG)
#define SOFT3D_DBG_FB_POISON_SCAN(soft) ((void)0)

#endif /* TORIDRAW_FB_POISON */

/* ---- the probe-driven frame walk ----------------------------------------- *
 *
 * Two probes need to drive the command stream themselves rather than sit
 * inside it. They share one walk, so the renderer keeps a single plain loop
 * and pays nothing per command when neither is armed.
 */

static int
soft3d_dbg_frame_walk_armed(void)
{
    return soft3d_dbg_pixowner_armed() || soft3d_dbg_abl_nochrome();
}

/* Whether something armed asks about models one by one: who drew a pixel, whether one
 * model was culled. A frame kernel that draws the world at once has no answer. */
static bool
soft3d_dbg_needs_models(void)
{
    return soft3d_dbg_pixowner_armed() || soft3d_dbg_draw_trace_min_vertices() > 0;
}

static void
soft3d_dbg_frame_walk(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_Frame* frame)
{
    int const pixowner = soft3d_dbg_pixowner_armed();
    int const nochrome = soft3d_dbg_abl_nochrome();
    struct ToriRS_RenderCommand cmd;
    int depth_3d = 0;

    assert(soft);
    assert(frame);

    if( pixowner )
        soft3d_dbg_pixowner_begin();
    while( ToriRS_FrameNextCommand(frame, &cmd) )
    {
        /* NOCHROME drops 2D drawing outside the 3D pass. Loads/unloads and
         * BEGIN/END still run, or the scene state diverges from the command
         * stream and the 3D pass stops being comparable. */
        if( nochrome )
        {
            if( cmd.kind == TORIRSRC_BEGIN_3D )
                depth_3d++;
            else if( cmd.kind == TORIRSRC_END_3D && depth_3d > 0 )
                depth_3d--;
            else if( depth_3d == 0 && soft3d_cmd_is_draw(cmd.kind) )
                continue;
        }
        soft3d_execute_measured(soft, &cmd);
        if( pixowner )
            soft3d_dbg_pixowner_after_command(soft, &cmd);
    }
    if( pixowner )
        soft3d_dbg_pixowner_end();
}

#endif /* PLATFORM_SDL2_RENDERER_SOFT3D_DEBUG_U_C */
