#include "tb_suite.h"

#include "tb_draw.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PIXELS (TB_WIDTH * TB_HEIGHT)
/* Long enough that the clock's step is nothing, short enough to dodge an
 * interruption. */
#define SLICE_NS 100000.0

struct Suite
{
    const struct TbLanes* lanes;
    const struct TbOptions* options;
    const struct TbTextures* textures;
    struct TbTimer timer;
    toripixel_t* pixels;
    float* depth;
    FILE* out;
    uint32_t seed;
};

static int
slices_for(
    const struct Suite* s,
    double ns)
{
    /* A coarse clock needs slices of at least two hundred of its steps. */
    double const least = s->timer.resolution_ns * 200;
    double const slice = least > SLICE_NS ? least : SLICE_NS;
    int const n = (int)(ns / slice) + 1;
    return n > TB_SLICES_MAX - 2 ? TB_SLICES_MAX - 2 : n;
}

static bool
wanted(
    const struct TbOptions* o,
    const char* job)
{
    return !o->job || strstr(job, o->job);
}

static void
emit(
    struct Suite* s,
    const char* kind,
    const char* job,
    const char* scene,
    double units,
    const struct TbCompetitor* c,
    int count,
    const struct TbContestResult* r)
{
    for( int i = 0; i < count; i++ )
        fprintf(
            s->out,
            "R\t%s\t%s\t%s\t%s\t%s\t%.3f\t%.1f\t%d\t%d\n",
            kind,
            job,
            scene,
            c[i].name,
            c[i].lane,
            r->ns[i],
            units,
            c[i].reference,
            c[i].reachable);
    fprintf(
        s->out,
        "T\t%s\t%s\t%s\t%.3f\t%.3f\t%d\t%d\n",
        kind,
        job,
        scene,
        r->leader_ns,
        r->twin_ns,
        r->rounds_kept,
        r->rounds_dropped);
    fflush(s->out);
}

static struct TbContestOptions
contest_options(struct Suite* s)
{
    struct TbContestOptions const o = {
        .placements = s->options->placements,
        .rounds = s->options->rounds,
        .seed = s->seed,
    };
    s->seed = s->seed * 1664525u + 1013904223u;
    return o;
}

/* ---- Pipelines and stages ---------------------------------------------- */

enum StageWork
{
    WORK_FRAME,
    WORK_PROJECT,
    WORK_PROJECT_SORT,
};

struct PipelineSelf
{
    struct TbRun run;
    const struct TbView* view;
    toripixel_t* pixels;
    enum StageWork work;
    /** A frame has begun and not ended. */
    bool open;
    /** Where each slice of the draw list starts; one more than there are. */
    int start[TB_SLICES_MAX + 1];
    int slices;
};

/* The warm-up slice may leave a frame open; the timed pass starts a new one. */
static void
pipeline_prepare(void* self)
{
    struct PipelineSelf* p = self;
    if( p->open )
        tb_run_end(&p->run);
    p->open = false;
}

static void
pipeline_place(
    void* self,
    uint32_t random)
{
    struct PipelineSelf* p = self;
    pipeline_prepare(p);
    tb_run_place(&p->run, p->view, random);
}

static void
pipeline_slice(
    void* self,
    int index)
{
    struct PipelineSelf* p = self;
    if( p->work != WORK_FRAME )
    {
        tb_run_stages(
            &p->run, p->view, p->work == WORK_PROJECT_SORT, p->start[index], p->start[index + 1]);
        return;
    }
    if( !p->open )
        tb_run_begin(&p->run, p->view);
    p->open = true;
    tb_run_draws(&p->run, p->view, p->pixels, p->start[index], p->start[index + 1]);
    if( index == p->slices - 1 )
    {
        tb_run_translucent(&p->run, p->view, p->pixels);
        tb_run_end(&p->run);
        p->open = false;
    }
}

static void*
pipeline_clone(void* self)
{
    struct PipelineSelf* copy = malloc(sizeof(*copy));
    assert(copy);
    *copy = *(struct PipelineSelf*)self;
    copy->run.scratch = NULL;
    copy->run.padding = NULL;
    copy->open = false;
    return copy;
}

static void
pipeline_discard(void* self)
{
    struct PipelineSelf* p = self;
    pipeline_prepare(p);
    tb_run_free(&p->run);
    free(p);
}

/** Cut the draw list where the work is even, judged by faces. */
static void
cut_slices(
    struct PipelineSelf* p,
    int slices)
{
    const struct TbDraw* draws = p->view->draws[p->run.pipeline->order];
    double total = 0, done = 0;
    int next = 1;
    for( int i = 0; i < p->view->draw_count; i++ )
        total += draws[i].handle.u.model.model->face_count + 6;
    p->start[0] = 0;
    for( int i = 0; i < p->view->draw_count && next < slices; i++ )
    {
        done += draws[i].handle.u.model.model->face_count + 6;
        if( done >= total * next / slices )
            p->start[next++] = i + 1;
    }
    while( next <= slices )
        p->start[next++] = p->view->draw_count;
    p->slices = slices;
}

static double
time_frame(
    struct Suite* s,
    struct TbRun* run,
    const struct TbView* view)
{
    double best = 1e18;
    for( int i = 0; i < 3; i++ )
    {
        uint64_t const start = tb_tick_start();
        double ns;
        tb_run_frame(run, view, s->pixels);
        ns = (double)(tb_tick_stop() - start) * s->timer.ns_per_tick;
        best = ns < best ? ns : best;
    }
    return best;
}

static struct TbCompetitor*
add_pipeline(
    struct Suite* s,
    struct TbCompetitor* c,
    struct PipelineSelf* p,
    const struct TbLaneApi* lane,
    const struct TbPipeline* pipeline,
    const struct TbView* view,
    enum StageWork work,
    int slices)
{
    memset(c, 0, sizeof(*c));
    memset(p, 0, sizeof(*p));
    tb_run_init(&p->run, lane, pipeline, s->textures, view->width, view->height);
    p->view = view;
    p->pixels = s->pixels;
    p->work = work;
    cut_slices(p, slices);
    snprintf(c->name, sizeof(c->name), "%s", pipeline->name);
    c->lane = lane->name;
    c->reachable = true;
    c->less = -1;
    c->slices = slices;
    c->self = p;
    c->place = pipeline_place;
    c->prepare = pipeline_prepare;
    c->slice = pipeline_slice;
    c->clone = pipeline_clone;
    c->discard = pipeline_discard;
    return c;
}

static void
free_pipelines(
    struct PipelineSelf* p,
    int count)
{
    for( int i = 0; i < count; i++ )
        tb_run_free(&p[i].run);
}

static void
run_pipeline_group(
    struct Suite* s,
    const char* group,
    const struct TbView* view,
    const char* where)
{
    static struct PipelineSelf self[TB_COMPETITORS_MAX];
    static struct TbCompetitor c[TB_COMPETITORS_MAX];
    struct TbContestResult r;
    struct TbContestOptions o;
    char job[96];
    int count = 0, slices = 0;

    snprintf(job, sizeof(job), "frame.%s", group);
    if( !wanted(s->options, job) )
        return;
    for( int l = 0; l < s->lanes->count; l++ )
        for( int i = 0; i < g_tb_pipeline_count; i++ )
        {
            const struct TbPipeline* p = &g_tb_pipelines[i];
            if( strcmp(p->group, group) != 0 || !tb_pipeline_suits(p, view->scene) )
                continue;
            assert(count < TB_COMPETITORS_MAX);
            if( slices == 0 )
            {
                struct TbRun probe;
                tb_run_init(&probe, s->lanes->lane[l], p, s->textures, view->width, view->height);
                tb_run_place(&probe, view, 1);
                slices = slices_for(s, time_frame(s, &probe, view));
                tb_run_free(&probe);
            }
            add_pipeline(
                s, &c[count], &self[count], s->lanes->lane[l], p, view, WORK_FRAME, slices);
            c[count].reference = count == 0;
            count++;
        }
    if( count == 0 )
        return;
    o = contest_options(s);
    tb_contest_run(c, count, &o, &s->timer, &r);
    emit(s, "frame", job, where, view->draw_count, c, count, &r);
    free_pipelines(self, count);
}

/* Stage kernels are named by the table that differs only in them. */
static const struct TbPipeline*
pipeline_named(const char* name)
{
    for( int i = 0; i < g_tb_pipeline_count; i++ )
        if( strcmp(g_tb_pipelines[i].name, name) == 0 )
            return &g_tb_pipelines[i];
    assert(!"no pipeline has that name");
    return NULL;
}

/** Whether a lane has assembly that reads the corners a sort can leave behind. */
static bool
has_run_doors(const struct TbLaneApi* lane)
{
    for( int i = 0; i < lane->leaf_count; i++ )
        if( strcmp(lane->leaves[i].name, "run_flat_opaque") == 0 )
            return true;
    return false;
}

/**
 * The face sorts. Under the batched walk a sort also leaves each face's corners
 * in y order for the assembly to read, which is more work, so the two are two
 * jobs: comparing across them once made the assembly lane's sort look a third
 * slower than the same code without the extra output.
 */
static void
run_sorts(
    struct Suite* s,
    const struct TbView* view,
    const char* where,
    double faces,
    bool with_corners)
{
    static struct PipelineSelf self[TB_COMPETITORS_MAX];
    static struct TbCompetitor c[TB_COMPETITORS_MAX];
    static const char* const tables[] = { "painter",
                                          "painter, bucket sort",
                                          "painter, full-size scene" };
    const char* job = with_corners ? "sort.faces+corners" : "sort.faces";
    struct TbContestResult r;
    struct TbContestOptions o;
    int const slices = 4;
    int count = 0, kept = 0;

    if( !wanted(s->options, job) )
        return;
    for( int l = 0; l < s->lanes->count; l++ )
    {
        const struct TbLaneApi* lane = s->lanes->lane[l];
        if( with_corners && !has_run_doors(lane) )
            continue;
        for( int k = 0; k < 3; k++ )
        {
            const struct TbPipeline* p = pipeline_named(tables[k]);
            /* A full-size scene has no room for the corners. */
            if( with_corners && k == 2 )
                continue;
            /* A sort reads what the projection just wrote, so it is timed with
             * its projection and charged for the difference. */
            for( int sorting = 0; sorting < 2; sorting++ )
            {
                assert(count < TB_COMPETITORS_MAX);
                add_pipeline(
                    s,
                    &c[count],
                    &self[count],
                    lane,
                    p,
                    view,
                    sorting ? WORK_PROJECT_SORT : WORK_PROJECT,
                    slices);
                if( !with_corners )
                    self[count].run.table.raster = lane->sd_branching_perface;
                count++;
            }
            snprintf(
                c[count - 1].name,
                sizeof(c[count - 1].name),
                "%s",
                k == 0   ? lane->sort_bitonic_radix->name
                : k == 1 ? "bucket"
                         : "bucket, full-size scene");
            c[count - 1].less = count - 2;
            c[count - 1].reference = count == 2;
        }
    }
    if( count == 0 )
        return;
    o = contest_options(s);
    tb_contest_run(c, count, &o, &s->timer, &r);
    /* The projections alone are not competitors; drop them before reporting. */
    for( int i = 0; i < count; i++ )
        if( c[i].less >= 0 )
        {
            r.ns[kept] = r.ns[i];
            c[kept++] = c[i];
        }
    emit(s, "stage", job, where, faces, c, kept, &r);
    free_pipelines(self, count);
}

static void
run_stages(
    struct Suite* s,
    const struct TbView* view,
    const char* where)
{
    static struct PipelineSelf self[TB_COMPETITORS_MAX];
    static struct TbCompetitor c[TB_COMPETITORS_MAX];
    bool const parallel = view->scene->mode == TB_SCENE_PARALLEL;
    const struct TbPipeline* prepared = pipeline_named("painter");
    const struct TbPipeline* portable = pipeline_named("painter, portable projection");
    char const* const project_job = parallel ? "project.parallel" : "project.perspective";
    struct TbContestResult r;
    struct TbContestOptions o;
    double vertices = 0, faces = 0;
    int count = 0;
    int const slices = 4;

    for( int i = 0; i < view->draw_count; i++ )
    {
        vertices += view->draws[0][i].handle.u.model.model->vertex_count;
        faces += view->draws[0][i].handle.u.model.model->face_count;
    }
    if( wanted(s->options, project_job) )
    {
        for( int l = 0; l < s->lanes->count; l++ )
            for( int k = 0; k < 2; k++ )
            {
                add_pipeline(
                    s,
                    &c[count],
                    &self[count],
                    s->lanes->lane[l],
                    k ? portable : prepared,
                    view,
                    WORK_PROJECT,
                    slices);
                snprintf(c[count].name, sizeof(c[count].name), k ? "portable" : "prepared");
                c[count].reference = count == 0;
                count++;
            }
        o = contest_options(s);
        tb_contest_run(c, count, &o, &s->timer, &r);
        emit(s, "stage", project_job, where, vertices, c, count, &r);
        free_pipelines(self, count);
    }
    if( !parallel )
    {
        run_sorts(s, view, where, faces, false);
        run_sorts(s, view, where, faces, true);
    }
}

/* ---- Where the scratch lies ------------------------------------------- */

/**
 * One lane against itself, with the arrays of its scratch put in different
 * places. The last lane is the one asked about: the runs name it.
 */
static void
run_layouts(
    struct Suite* s,
    const struct TbView* view,
    const char* where)
{
    static const char* const names[TB_LAYOUT_COUNT] = {
        [TB_LAYOUT_MALLOC] = "as malloc puts them",
        [TB_LAYOUT_ALIGNED] = "all on a 64 KB boundary",
        [TB_LAYOUT_STAGGERED] = "staggered",
        [TB_LAYOUT_SNUG] = "sized to the largest model",
        [TB_LAYOUT_ONE_BLOCK] = "sized, staggered, one block",
    };
    static const struct
    {
        const char* job;
        enum StageWork work;
    } kinds[] = {
        { "variant.scratch.frame",   WORK_FRAME        },
        { "variant.scratch.sort",    WORK_PROJECT_SORT },
        { "variant.scratch.project", WORK_PROJECT      },
    };
    static struct PipelineSelf self[TB_LAYOUT_COUNT];
    static struct TbCompetitor c[TB_LAYOUT_COUNT];
    const struct TbLaneApi* lane = s->lanes->lane[s->lanes->count - 1];
    const struct TbPipeline* p = pipeline_named("painter");
    for( int k = 0; k < 3; k++ )
    {
        struct TbContestResult r;
        struct TbContestOptions o;
        int slices = 4;
        if( !wanted(s->options, kinds[k].job) || view->scene->mode == TB_SCENE_PARALLEL )
            continue;
        if( kinds[k].work == WORK_FRAME )
        {
            struct TbRun probe;
            tb_run_init(&probe, lane, p, s->textures, view->width, view->height);
            tb_run_place(&probe, view, 1);
            slices = slices_for(s, time_frame(s, &probe, view));
            tb_run_free(&probe);
        }
        for( int i = 0; i < TB_LAYOUT_COUNT; i++ )
        {
            add_pipeline(s, &c[i], &self[i], lane, p, view, kinds[k].work, slices);
            self[i].run.layout = (enum TbLayout)i;
            snprintf(c[i].name, sizeof(c[i].name), "%s", names[i]);
            c[i].reference = i == 0;
        }
        o = contest_options(s);
        tb_contest_run(c, TB_LAYOUT_COUNT, &o, &s->timer, &r);
        emit(s, "stage", kinds[k].job, where, view->draw_count, c, TB_LAYOUT_COUNT, &r);
        free_pipelines(self, TB_LAYOUT_COUNT);
    }
}

/* ---- World order ------------------------------------------------------- */

struct WorldSelf
{
    struct TbWorld* world;
    /** TB_TRAVERSAL_COUNT stands for putting the movers back. */
    enum TbTraversal traversal;
};

static void
world_slice(
    void* self,
    int index)
{
    struct WorldSelf* w = self;
    (void)index;
    if( w->traversal == TB_TRAVERSAL_COUNT )
        tb_world_refresh_movers(w->world);
    else
        tb_world_order(w->world, w->traversal);
}

static void
run_world(
    struct Suite* s,
    struct TbWorld* world,
    const struct TbView* view,
    const char* where)
{
    static const enum TbTraversal order[] = {
        TB_TRAVERSAL_WORLD3D, TB_TRAVERSAL_BUCKET, TB_TRAVERSAL_PAINT3, TB_TRAVERSAL_PAINT4
    };
    struct WorldSelf self[4], other[2];
    struct TbCompetitor c[4];
    struct TbContestResult r;
    struct TbContestOptions o;

    if( wanted(s->options, "world.order") )
    {
        for( int i = 0; i < 4; i++ )
        {
            self[i].world = world;
            self[i].traversal = order[i];
            memset(&c[i], 0, sizeof(c[i]));
            snprintf(c[i].name, sizeof(c[i].name), "%s", tb_traversal_name(order[i]));
            c[i].lane = "-";
            c[i].reference = i == 0;
            c[i].reachable = true;
            c[i].less = -1;
            c[i].slices = 1;
            c[i].self = &self[i];
            c[i].slice = world_slice;
        }
        o = contest_options(s);
        tb_contest_run(c, 4, &o, &s->timer, &r);
        emit(s, "world", "world.order", where, view->draw_count, c, 4, &r);
    }
    /* Each does a job of its own, so each is alone in its contest. */
    for( int i = 0; i < 2; i++ )
    {
        const char* job = i ? "world.movers" : "world.visible";
        if( !wanted(s->options, job) )
            continue;
        other[i].world = world;
        other[i].traversal = i ? TB_TRAVERSAL_COUNT : TB_TRAVERSAL_VISIBLE;
        memset(&c[0], 0, sizeof(c[0]));
        snprintf(c[0].name, sizeof(c[0].name), i ? "re-register" : "visible-only");
        c[0].lane = "-";
        c[0].reference = true;
        c[0].reachable = true;
        c[0].less = -1;
        c[0].slices = 1;
        c[0].self = &other[i];
        c[0].slice = world_slice;
        o = contest_options(s);
        tb_contest_run(c, 1, &o, &s->timer, &r);
        emit(s, "world", job, where, view->draw_count, c, 1, &r);
    }
}

/* ---- Direct replay ----------------------------------------------------- */

struct LeafSelf
{
    const struct TbLeaf* leaf;
    const struct TbRecording* recording;
    struct TbReplayTarget target;
    float clear_key;
    int slices;
};

static void
leaf_prepare(void* self)
{
    struct LeafSelf* l = self;
    if( l->leaf->depth != TB_DEPTH_NONE )
        for( int i = 0; i < PIXELS; i++ )
            l->target.depth[i] = l->clear_key;
}

static void
leaf_slice(
    void* self,
    int index)
{
    struct LeafSelf* l = self;
    int const from = (int)((int64_t)l->recording->count * index / l->slices);
    int const to = (int)((int64_t)l->recording->count * (index + 1) / l->slices);
    if( to > from )
        l->leaf->replay(&l->target, l->recording->triangles + from, to - from);
}

static void
set_leaf(
    struct Suite* s,
    struct LeafSelf* l,
    const struct TbLeaf* leaf,
    const struct TbRecording* r)
{
    l->leaf = leaf;
    l->recording = r;
    l->target = r->target;
    l->target.pixels = s->pixels;
    l->target.depth = s->depth;
    /* Behind everything the camera can see. */
    l->clear_key = leaf->depth == TB_DEPTH_CLIENT ? 0.0f : -1e30f;
    l->slices = 1;
}

static void
draw_leaf(
    struct Suite* s,
    struct LeafSelf* l)
{
    for( int i = 0; i < PIXELS; i++ )
        s->pixels[i] = TB_BACKGROUND;
    leaf_prepare(l);
    leaf_slice(l, 0);
}

static void
run_leaf_job(
    struct Suite* s,
    const char* job,
    const char* label,
    const struct TbRecording* recording,
    const char* where)
{
    static struct LeafSelf self[TB_COMPETITORS_MAX];
    static struct TbCompetitor c[TB_COMPETITORS_MAX];
    struct TbContestResult r;
    struct TbContestOptions o;
    int count = 0, slices = 1;

    for( int l = 0; l < s->lanes->count; l++ )
        for( int i = 0; i < s->lanes->lane[l]->leaf_count; i++ )
        {
            const struct TbLeaf* leaf = &s->lanes->lane[l]->leaves[i];
            struct TbCompetitor* k = &c[count];
            if( strcmp(leaf->job, job) != 0 )
                continue;
            assert(count < TB_COMPETITORS_MAX);
            set_leaf(s, &self[count], leaf, recording);
            memset(k, 0, sizeof(*k));
            snprintf(k->name, sizeof(k->name), "%s", leaf->name);
            k->lane = s->lanes->lane[l]->name;
            k->reference = count == 0;
            k->reachable = leaf->reachable;
            k->less = -1;
            k->self = &self[count];
            k->prepare = leaf_prepare;
            k->slice = leaf_slice;
            count++;
        }
    if( count == 0 )
        return;
    {
        double best = 1e18;
        for( int i = 0; i < 3; i++ )
        {
            uint64_t start;
            double ns;
            leaf_prepare(&self[0]);
            start = tb_tick_start();
            leaf_slice(&self[0], 0);
            ns = (double)(tb_tick_stop() - start) * s->timer.ns_per_tick;
            best = ns < best ? ns : best;
        }
        slices = slices_for(s, best);
    }
    for( int i = 0; i < count; i++ )
    {
        self[i].slices = slices;
        c[i].slices = slices;
    }
    o = contest_options(s);
    tb_contest_run(c, count, &o, &s->timer, &r);
    emit(s, "kernel", label, where, recording->pixels, c, count, &r);
}

static bool
is_variant(const char* job)
{
    return strncmp(job, "variant.", 8) == 0;
}

static void
run_replays(
    struct Suite* s,
    enum TbCorpus corpus,
    const struct TbView* view,
    const char* where)
{
    struct TbRecording* recording =
        tb_record(s->lanes->lane[0], s->textures, view, corpus, s->options->triangles);
    /* Jobs in the order the first lane lists them, each once. */
    if( recording->count > 0 )
        for( int l = 0; l < s->lanes->count; l++ )
            for( int i = 0; i < s->lanes->lane[l]->leaf_count; i++ )
            {
                const struct TbLeaf* leaf = &s->lanes->lane[l]->leaves[i];
                bool seen = leaf->corpus != corpus || !wanted(s->options, leaf->job) ||
                            is_variant(leaf->job);
                for( int m = 0; m <= l && !seen; m++ )
                    for( int j = 0; j < (m == l ? i : s->lanes->lane[m]->leaf_count); j++ )
                        seen |= strcmp(s->lanes->lane[m]->leaves[j].job, leaf->job) == 0;
                if( !seen )
                    run_leaf_job(s, leaf->job, leaf->job, recording, where);
            }
    tb_recording_free(recording);
}

/* ---- The variant grid -------------------------------------------------- */

/** Mean pixels per row: what decides whether drawing four at a time pays. */
static double
row_width(const struct TbTriangle* t)
{
    int const x = abs(t->x[1] - t->x[0]), y = abs(t->x[2] - t->x[0]), z = abs(t->x[2] - t->x[1]);
    int const widest = x > y ? (x > z ? x : z) : (y > z ? y : z);
    double const area = fabs(
        (double)(t->x[1] - t->x[0]) * (t->y[2] - t->y[0]) -
        (double)(t->x[2] - t->x[0]) * (t->y[1] - t->y[0]));
    int low = t->y[0], high = t->y[0];
    for( int k = 1; k < 3; k++ )
    {
        low = t->y[k] < low ? t->y[k] : low;
        high = t->y[k] > high ? t->y[k] : high;
    }
    return high > low ? area / 2 / (high - low) : widest;
}

/**
 * The solid variants, over the scene's own mix and then over narrow, middling
 * and wide triangles apart. One answer for all of them would hide the only
 * thing a step of four or eight depends on.
 */
static void
run_variants(
    struct Suite* s,
    const struct TbView* view,
    const char* where)
{
    static const char* const jobs[] = { "variant.flat.opaque",
                                        "variant.flat.alpha",
                                        "variant.gouraud.opaque",
                                        "variant.gouraud.alpha" };
    static const struct
    {
        const char* name;
        double from;
        double to;
    } widths[] = {
        { "",                0,  1e9 },
        { "/rows-under-4px", 0,  4   },
        { "/rows-4-to-16px", 4,  16  },
        { "/rows-over-16px", 16, 1e9 },
    };
    struct TbRecording* all;
    bool any = false;

    for( int j = 0; j < 4; j++ )
        any |= wanted(s->options, jobs[j]);
    if( !any )
        return;
    all = tb_record(s->lanes->lane[0], s->textures, view, TB_CORPUS_SOLID, 1 << 20);
    for( int w = 0; w < 4; w++ )
    {
        struct TbRecording some = *all;
        int matching = 0;
        some.triangles = malloc((size_t)(all->count + 1) * sizeof(*some.triangles));
        assert(some.triangles);
        for( int i = 0; i < all->count; i++ )
        {
            double const width = row_width(&all->triangles[i]);
            if( width >= widths[w].from && width < widths[w].to )
                some.triangles[matching++] = all->triangles[i];
        }
        some.count = matching < s->options->triangles ? matching : s->options->triangles;
        for( int i = 0; i < some.count; i++ )
            some.triangles[i] = some.triangles[(int)((int64_t)i * matching / some.count)];
        some.pixels = tb_recording_pixels(&some);
        for( int j = 0; j < 4 && some.count > 0; j++ )
        {
            char label[96];
            snprintf(label, sizeof(label), "%s%s", jobs[j], widths[w].name);
            if( wanted(s->options, jobs[j]) )
                run_leaf_job(s, jobs[j], label, &some, where);
        }
        if( s->options->process == 0 )
            fprintf(
                stderr,
                "variants, %s%s: %d of %d triangles\n",
                where,
                widths[w].name,
                matching,
                all->count);
        free(some.triangles);
    }
    tb_recording_free(all);
}

static void
run_textured_variant(
    struct Suite* s,
    const struct TbView* view,
    const char* where)
{
    static const char* const jobs[] = { "variant.tex.opaque", "variant.tex.keyed" };
    struct TbRecording* all;
    if( !wanted(s->options, jobs[0]) && !wanted(s->options, jobs[1]) )
        return;
    all = tb_record(
        s->lanes->lane[0], s->textures, view, TB_CORPUS_TEXTURED, s->options->triangles);
    for( int j = 0; j < 2 && all->count > 0; j++ )
        if( wanted(s->options, jobs[j]) )
            run_leaf_job(s, jobs[j], jobs[j], all, where);
    tb_recording_free(all);
}

/* ---- The suite --------------------------------------------------------- */

static bool
suite_open(
    struct Suite* s,
    const struct TbLanes* lanes,
    const struct TbOptions* options,
    FILE* out)
{
    memset(s, 0, sizeof(*s));
    assert(lanes);
    assert(lanes->count > 0);
    s->lanes = lanes;
    s->options = options;
    s->out = out;
    s->seed = 0x9E3779B9u * (uint32_t)(options->process + 1);
    s->textures = tb_textures_new();
    s->pixels = malloc(PIXELS * sizeof(*s->pixels));
    s->depth = malloc(PIXELS * sizeof(*s->depth));
    assert(s->pixels);
    assert(s->depth);
    tb_timer_calibrate(&s->timer);
    return true;
}

static void
suite_close(struct Suite* s)
{
    tb_textures_free((struct TbTextures*)s->textures);
    free(s->pixels);
    free(s->depth);
}

static bool
job_needs_scene(
    const struct TbOptions* o,
    bool full,
    const char* name,
    bool* solid,
    bool* textured)
{
    /* Quick runs draw three scenes and replay nothing. */
    bool const quick_scene =
        strcmp(name, "village") == 0 || strcmp(name, "crowd") == 0 || strcmp(name, "hall") == 0;
    bool const replays = full || o->job;
    *solid = replays && (strcmp(name, "village") == 0 || strcmp(name, "crowd") == 0);
    *textured = replays && (strcmp(name, "hall") == 0 || strcmp(name, "marsh") == 0);
    if( o->scene >= 0 )
        return strcmp(name, tb_scene_name(o->scene)) == 0;
    return full || quick_scene || (o->job && *textured);
}

void
tb_suite_run(
    const struct TbLanes* lanes,
    const struct TbOptions* options,
    FILE* out)
{
    struct Suite s;
    static const int cameras[] = { 0, 4 };
    suite_open(&s, lanes, options, out);
    for( int i = 0; i < TB_SCENE_COUNT; i++ )
    {
        struct TbScene* scene;
        struct TbWorld* world = NULL;
        bool solid, textured;
        if( !job_needs_scene(options, options->full, tb_scene_name(i), &solid, &textured) )
            continue;
        scene = tb_scene_new(i, s.textures);
        if( scene->mode != TB_SCENE_ICONS )
            world = tb_world_new(scene);
        /* A second station makes the realistic scenes count double. */
        for( int k = 0; k < (options->full && scene->realistic ? 2 : 1); k++ )
        {
            struct TbView* view = tb_view_new(scene, world, cameras[k], TB_WIDTH, TB_HEIGHT);
            char where[64];
            snprintf(where, sizeof(where), "%s:%d", scene->name, cameras[k]);
            for( int p = 0; p < g_tb_pipeline_count; p++ )
            {
                bool first = true;
                for( int q = 0; q < p; q++ )
                    first &= strcmp(g_tb_pipelines[q].group, g_tb_pipelines[p].group) != 0;
                if( first )
                    run_pipeline_group(&s, g_tb_pipelines[p].group, view, where);
            }
            if( scene->mode == TB_SCENE_WORLD || scene->mode == TB_SCENE_PARALLEL )
                run_stages(&s, view, where);
            if( scene->mode == TB_SCENE_WORLD )
                run_world(&s, world, view, where);
            if( k == 0 && solid )
                run_replays(&s, TB_CORPUS_SOLID, view, where);
            if( k == 0 && solid )
            {
                run_variants(&s, view, where);
                run_layouts(&s, view, where);
            }
            if( k == 0 && textured )
            {
                run_replays(&s, TB_CORPUS_TEXTURED, view, where);
                run_textured_variant(&s, view, where);
            }
            tb_view_free(view);
        }
        tb_world_free(world);
        tb_scene_free(scene);
    }
    suite_close(&s);
}

void
tb_suite_list(const struct TbLanes* lanes)
{
    printf("lanes:\n");
    for( int l = 0; l < lanes->count; l++ )
        printf(
            "  %-12s %d kernels by direct replay\n",
            lanes->lane[l]->name,
            lanes->lane[l]->leaf_count);
    printf("\nscenes:\n");
    for( int i = 0; i < TB_SCENE_COUNT; i++ )
        printf("  %s\n", tb_scene_name(i));
    printf("\nframe jobs (whole kernel tables):\n");
    for( int i = 0; i < g_tb_pipeline_count; i++ )
        printf("  frame.%-18s %s\n", g_tb_pipelines[i].group, g_tb_pipelines[i].name);
    printf("\nstage jobs: project.perspective project.parallel sort.faces sort.faces+corners\n");
    printf("world jobs: world.order world.visible world.movers\n\nkernel jobs:\n");
    for( int l = 0; l < lanes->count; l++ )
        for( int i = 0; i < lanes->lane[l]->leaf_count; i++ )
        {
            const struct TbLeaf* leaf = &lanes->lane[l]->leaves[i];
            printf(
                "  %-42s %-12s %s%s\n",
                leaf->job,
                lanes->lane[l]->name,
                leaf->name,
                leaf->reachable ? "" : "  (no table reaches it)");
        }
}

/* ---- Checking ---------------------------------------------------------- */

static int
drawn_pixels(const struct Suite* s, int background)
{
    int n = 0;
    for( int i = 0; i < PIXELS; i++ )
        n += (s->pixels[i] & 0xFFFFFF) != background;
    return n;
}

/** A kernel made for the grid draws exactly what the library's own does. */
static bool
draws_like_library(
    struct Suite* s,
    const struct TbLaneApi* lane,
    const struct TbLeaf* leaf,
    const struct TbRecording* recording)
{
    toripixel_t* ours;
    struct LeafSelf self;
    int differ = 0;
    if( !leaf->same_as )
        return true;
    ours = malloc(PIXELS * sizeof(*ours));
    assert(ours);
    memcpy(ours, s->pixels, PIXELS * sizeof(*ours));
    for( int i = 0; i < lane->leaf_count; i++ )
        if( strcmp(lane->leaves[i].name, leaf->same_as) == 0 )
        {
            set_leaf(s, &self, &lane->leaves[i], recording);
            draw_leaf(s, &self);
            for( int p = 0; p < PIXELS; p++ )
                differ += ((ours[p] ^ s->pixels[p]) & 0xFFFFFF) != 0;
            free(ours);
            if( differ )
                printf(
                    "FAIL %s: %s on %s differs from %s in %d pixels\n",
                    leaf->job,
                    leaf->name,
                    lane->name,
                    leaf->same_as,
                    differ);
            return differ == 0;
        }
    free(ours);
    printf("FAIL %s names %s, which no lane has\n", leaf->name, leaf->same_as);
    return false;
}

static bool
check_leaves(
    struct Suite* s,
    enum TbCorpus corpus,
    const struct TbView* view)
{
    struct TbRecording* recording = tb_record(s->lanes->lane[0], s->textures, view, corpus, 12000);
    bool ok = recording->count > 0;
    int drawn = 0;
    if( !ok )
        printf("FAIL %s: nothing recorded\n", view->scene->name);
    for( int l = 0; ok && l < s->lanes->count; l++ )
        for( int i = 0; i < s->lanes->lane[l]->leaf_count; i++ )
        {
            const struct TbLeaf* leaf = &s->lanes->lane[l]->leaves[i];
            struct LeafSelf self;
            if( leaf->corpus != corpus )
                continue;
            set_leaf(s, &self, leaf, recording);
            draw_leaf(s, &self);
            drawn++;
            if( drawn_pixels(s, TB_BACKGROUND) < 500 )
            {
                printf("FAIL %s on %s drew nothing\n", leaf->name, s->lanes->lane[l]->name);
                ok = false;
            }
            ok &= draws_like_library(s, s->lanes->lane[l], leaf, recording);
        }
    printf("  %d kernels replayed, over %d triangles\n", drawn, recording->count);
    tb_recording_free(recording);
    return ok;
}

bool
tb_suite_check(const struct TbLanes* lanes)
{
    struct TbOptions const options = { 0 };
    struct Suite s;
    bool ok = true;
    suite_open(&s, lanes, &options, stdout);
    for( int i = 0; i < TB_SCENE_COUNT; i++ )
    {
        struct TbScene* scene = tb_scene_new(i, s.textures);
        struct TbWorld* world = scene->mode == TB_SCENE_ICONS ? NULL : tb_world_new(scene);
        struct TbView* view = tb_view_new(scene, world, 0, TB_WIDTH, TB_HEIGHT);
        struct TbSceneStats t;
        tb_scene_stats(scene, &t);
        printf(
            "%-8s %6d models %7d faces | four-vertex %4.1f%% gouraud %4.1f%% flat %4.1f%% textured "
            "%4.1f%% translucent %4.1f%% | %d in view | %016llx\n",
            scene->name,
            t.models,
            t.faces,
            100.0 * t.four_vertex_models / t.models,
            100.0 * t.gouraud_faces / t.faces,
            100.0 * t.flat_faces / t.faces,
            100.0 * t.textured_faces / t.faces,
            100.0 * t.translucent_faces / t.faces,
            view->draw_count,
            (unsigned long long)tb_scene_fingerprint(scene));
        for( int p = 0; p < g_tb_pipeline_count; p++ )
            for( int l = 0; l < lanes->count; l++ )
            {
                struct TbRun run;
                if( !tb_pipeline_suits(&g_tb_pipelines[p], scene) ||
                    g_tb_pipelines[p].kind == TB_PIPELINE_NO_RASTER )
                    continue;
                tb_run_init(
                    &run, lanes->lane[l], &g_tb_pipelines[p], s.textures, TB_WIDTH, TB_HEIGHT);
                tb_run_place(&run, view, 1);
                tb_run_frame(&run, view, s.pixels);
                tb_run_free(&run);
                if( drawn_pixels(&s, tb_view_background(view)) < PIXELS / 20 )
                {
                    printf(
                        "FAIL %s, %s on %s: %d pixels drawn\n",
                        scene->name,
                        g_tb_pipelines[p].name,
                        lanes->lane[l]->name,
                        drawn_pixels(&s, tb_view_background(view)));
                    ok = false;
                }
            }
        if( strcmp(scene->name, "village") == 0 )
            ok &= check_leaves(&s, TB_CORPUS_SOLID, view);
        if( strcmp(scene->name, "hall") == 0 )
            ok &= check_leaves(&s, TB_CORPUS_TEXTURED, view);
        tb_view_free(view);
        tb_world_free(world);
        tb_scene_free(scene);
    }
    suite_close(&s);
    return ok;
}
