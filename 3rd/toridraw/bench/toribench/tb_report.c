#include "tb_report.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NAME_MAX_ 96
#define SCENES_MAX 24

/* One competitor of one job, on every scene and in every process. */
struct Entry
{
    char kind[12];
    char job[64];
    char name[NAME_MAX_];
    char lane[24];
    bool reference;
    bool reachable;
    double ns[SCENES_MAX][TB_PROCESSES_MAX];

    /* Worked out by score_all. */
    double score;
    /** Half width of a 95% interval on the score, percent. */
    double error;
    bool best;
    /** Not separable from the best. */
    bool tied;
};

struct Twin
{
    char job[64];
    double square_sum;
    int count;
};

struct TbReport
{
    struct Entry* entries;
    int count;
    int capacity;
    struct Twin* twins;
    int twin_count;
    int twin_capacity;
    char scenes[SCENES_MAX][64];
    double units[SCENES_MAX];
    int scene_count;
    int processes;
    long rounds_kept;
    long rounds_dropped;
};

struct TbReport*
tb_report_new(void)
{
    struct TbReport* r = calloc(1, sizeof(*r));
    assert(r);
    return r;
}

void
tb_report_free(struct TbReport* r)
{
    if( !r )
        return;
    free(r->entries);
    free(r->twins);
    free(r);
}

static int
scene_index(
    struct TbReport* r,
    const char* name)
{
    for( int i = 0; i < r->scene_count; i++ )
        if( strcmp(r->scenes[i], name) == 0 )
            return i;
    assert(r->scene_count < SCENES_MAX);
    snprintf(r->scenes[r->scene_count], sizeof(r->scenes[0]), "%s", name);
    return r->scene_count++;
}

static struct Entry*
entry_for(
    struct TbReport* r,
    const char* kind,
    const char* job,
    const char* name,
    const char* lane)
{
    struct Entry* e;
    for( int i = 0; i < r->count; i++ )
    {
        e = &r->entries[i];
        if( strcmp(e->job, job) == 0 && strcmp(e->name, name) == 0 && strcmp(e->lane, lane) == 0 )
            return e;
    }
    if( r->count == r->capacity )
    {
        r->capacity = r->capacity ? r->capacity * 2 : 512;
        r->entries = realloc(r->entries, (size_t)r->capacity * sizeof(*r->entries));
        assert(r->entries);
    }
    e = &r->entries[r->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->kind, sizeof(e->kind), "%s", kind);
    snprintf(e->job, sizeof(e->job), "%s", job);
    snprintf(e->name, sizeof(e->name), "%s", name);
    snprintf(e->lane, sizeof(e->lane), "%s", lane);
    return e;
}

static struct Twin*
twin_for(
    struct TbReport* r,
    const char* job)
{
    struct Twin* t;
    for( int i = 0; i < r->twin_count; i++ )
        if( strcmp(r->twins[i].job, job) == 0 )
            return &r->twins[i];
    if( r->twin_count == r->twin_capacity )
    {
        r->twin_capacity = r->twin_capacity ? r->twin_capacity * 2 : 128;
        r->twins = realloc(r->twins, (size_t)r->twin_capacity * sizeof(*r->twins));
        assert(r->twins);
    }
    t = &r->twins[r->twin_count++];
    memset(t, 0, sizeof(*t));
    snprintf(t->job, sizeof(t->job), "%s", job);
    return t;
}

static int
split(
    char* line,
    char** field,
    int most)
{
    int n = 0;
    line[strcspn(line, "\r\n")] = '\0';
    while( n < most )
    {
        char* tab = strchr(line, '\t');
        field[n++] = line;
        if( !tab )
            break;
        *tab = '\0';
        line = tab + 1;
    }
    return n;
}

bool
tb_report_read(
    struct TbReport* r,
    FILE* in,
    int process)
{
    char line[1024];
    bool any = false;
    assert(r);
    assert(in);
    assert(process >= 0);
    assert(process < TB_PROCESSES_MAX);
    while( fgets(line, sizeof(line), in) )
    {
        char* f[16];
        int const n = split(line, f, 16);
        if( n == 10 && strcmp(f[0], "R") == 0 )
        {
            struct Entry* e = entry_for(r, f[1], f[2], f[4], f[5]);
            int const scene = scene_index(r, f[3]);
            e->ns[scene][process] = atof(f[6]);
            r->units[scene] = atof(f[7]);
            e->reference = atoi(f[8]) != 0;
            e->reachable = atoi(f[9]) != 0;
            any = true;
        }
        else if( n == 8 && strcmp(f[0], "T") == 0 )
        {
            struct Twin* t = twin_for(r, f[2]);
            double const off = log(atof(f[5]) / atof(f[4]));
            t->square_sum += off * off;
            t->count++;
            r->rounds_kept += atoi(f[6]);
            r->rounds_dropped += atoi(f[7]);
        }
        else
        {
            fprintf(stderr, "toribench: unexpected line from a run: %s\n", line);
            return false;
        }
    }
    if( process + 1 > r->processes )
        r->processes = process + 1;
    return any;
}

/* ---- Scores ------------------------------------------------------------ */

/** Two-sided 95% points of Student's t. */
static double
student_t(int freedom)
{
    static const double t[] = { 0,     12.71, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365,
                                2.306, 2.262, 2.228, 2.201, 2.179, 2.160, 2.145 };
    if( freedom < 1 )
        return INFINITY;
    return freedom < (int)(sizeof(t) / sizeof(t[0])) ? t[freedom] : 1.96;
}

/**
 * How many times faster `a` is than `b`, as a logarithm: the mean over scenes
 * within each process, then the mean and 95% half-width over processes. Each
 * process has one vote, because samples inside one share its memory layout.
 */
static void
compare(
    const struct TbReport* r,
    const struct Entry* a,
    const struct Entry* b,
    double* mean,
    double* half)
{
    double value[TB_PROCESSES_MAX], sum = 0, square = 0;
    int n = 0;
    for( int p = 0; p < r->processes; p++ )
    {
        double logs = 0;
        int scenes = 0;
        for( int s = 0; s < r->scene_count; s++ )
            if( a->ns[s][p] > 0 && b->ns[s][p] > 0 )
            {
                logs += log(b->ns[s][p] / a->ns[s][p]);
                scenes++;
            }
        if( scenes )
            value[n++] = logs / scenes;
    }
    for( int i = 0; i < n; i++ )
        sum += value[i];
    *mean = n ? sum / n : NAN;
    for( int i = 0; i < n; i++ )
        square += (value[i] - *mean) * (value[i] - *mean);
    *half = n > 1 ? student_t(n - 1) * sqrt(square / (n - 1) / n) : INFINITY;
}

static double
twin_floor(
    const struct TbReport* r,
    const char* job)
{
    for( int i = 0; i < r->twin_count; i++ )
        if( strcmp(r->twins[i].job, job) == 0 )
            return sqrt(r->twins[i].square_sum / r->twins[i].count);
    return 0;
}

/* Copies of one lane on an idle machine agree to 0.3%, and with error bars to
 * match that is still a "winner". Nobody should choose a kernel for it. */
#define WORTH_KNOWING 0.01

/** Whether a lead of `mean` (a logarithm) is no lead. It has to beat the spread
 *  between processes, what one kernel shows against itself, and indifference. */
static bool
too_close(
    const struct TbReport* r,
    const char* job,
    double mean,
    double half)
{
    return mean <= half || mean <= twin_floor(r, job) || mean <= WORTH_KNOWING;
}

static const struct Entry*
reference_of(
    const struct TbReport* r,
    const char* job)
{
    for( int i = 0; i < r->count; i++ )
        if( r->entries[i].reference && strcmp(r->entries[i].job, job) == 0 )
            return &r->entries[i];
    return NULL;
}

static void
score_all(struct TbReport* r)
{
    for( int i = 0; i < r->count; i++ )
    {
        struct Entry* e = &r->entries[i];
        const struct Entry* reference = reference_of(r, e->job);
        double mean, half;
        assert(reference);
        compare(r, e, reference, &mean, &half);
        e->score = 1000 * exp(mean);
        e->error = e == reference ? 0 : 100 * (exp(half) - 1);
        e->best = false;
        e->tied = false;
    }
    for( int i = 0; i < r->count; i++ )
    {
        struct Entry* best = NULL;
        bool seen = false;
        for( int j = 0; j < i; j++ )
            seen |= strcmp(r->entries[j].job, r->entries[i].job) == 0;
        if( seen )
            continue;
        for( int j = i; j < r->count; j++ )
            if( strcmp(r->entries[j].job, r->entries[i].job) == 0 &&
                (!best || r->entries[j].score > best->score) )
                best = &r->entries[j];
        best->best = true;
        for( int j = i; j < r->count; j++ )
        {
            struct Entry* e = &r->entries[j];
            double mean, half;
            if( e == best || strcmp(e->job, best->job) != 0 )
                continue;
            compare(r, best, e, &mean, &half);
            e->tied = too_close(r, best->job, mean, half);
        }
    }
}

bool
tb_report_settled(const struct TbReport* r)
{
    struct TbReport* mutable_report = (struct TbReport*)r;
    score_all(mutable_report);
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry* e = &r->entries[i];
        /* Tied on a wide interval: more processes could still separate them. */
        if( e->tied && e->error > 1.0 )
            return false;
    }
    return true;
}

/* ---- Printing ---------------------------------------------------------- */

static int
by_job_then_score(
    const void* a,
    const void* b)
{
    const struct Entry* x = *(const struct Entry* const*)a;
    const struct Entry* y = *(const struct Entry* const*)b;
    int const kind = strcmp(x->kind, y->kind), job = strcmp(x->job, y->job);
    if( kind )
        return kind;
    if( job )
        return job;
    return (x->score < y->score) - (x->score > y->score);
}

static double
typical_ns(
    const struct TbReport* r,
    const struct Entry* e,
    int scene)
{
    double logs = 0;
    int n = 0;
    for( int p = 0; p < r->processes; p++ )
        if( e->ns[scene][p] > 0 )
        {
            logs += log(e->ns[scene][p]);
            n++;
        }
    return n ? exp(logs / n) : 0;
}

static const struct Entry**
sorted_entries(struct TbReport* r)
{
    const struct Entry** list = malloc((size_t)(r->count ? r->count : 1) * sizeof(*list));
    assert(list);
    for( int i = 0; i < r->count; i++ )
        list[i] = &r->entries[i];
    qsort(list, (size_t)r->count, sizeof(*list), by_job_then_score);
    return list;
}

static void
print_jobs(
    struct TbReport* r,
    const struct Entry** list,
    bool every_kernel)
{
    const char* job = "";
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry* e = list[i];
        int scene = 0;
        if( strcmp(e->kind, "kernel") == 0 && !every_kernel )
            continue;
        if( strcmp(job, e->job) != 0 )
        {
            job = e->job;
            printf("\n%s   (one kernel against itself: %.1f%%)\n", job, 100 * twin_floor(r, job));
        }
        while( scene < r->scene_count && typical_ns(r, e, scene) == 0 )
            scene++;
        printf(
            "  %6.0f %-7s %-10s %-52.52s",
            e->score,
            e->best   ? "best"
            : e->tied ? "tied"
                      : "",
            e->lane,
            e->name);
        if( scene < r->scene_count )
            printf(" %9.1f us %s", typical_ns(r, e, scene) / 1000, r->scenes[scene]);
        if( e->reference )
            printf("  reference");
        else if( isfinite(e->error) )
            printf("  +-%.1f%%", e->error);
        if( !e->reachable )
            printf("  not used by any table");
        printf("\n");
    }
}

/** Whole-frame cost by method: ordering and drawing together. */
static void
print_methods(const struct TbReport* r)
{
    static const struct
    {
        const char* label;
        const char* job;
        const char* order;
    } methods[] = {
        { "painter",      "frame.painter",      "world.order"   },
        { "segment",     "frame.segment",     "world.order"   },
        { "depth buffer", "frame.depth",        "world.visible" },
        { "client depth", "frame.client-depth", "world.order"   },
    };
    for( int s = 0; s < r->scene_count; s++ )
    {
        bool titled = false;
        for( int m = 0; m < 4; m++ )
        {
            const struct Entry *draw = NULL, *order = NULL;
            double draw_ns = 0, order_ns = 0;
            for( int i = 0; i < r->count; i++ )
            {
                const struct Entry* e = &r->entries[i];
                double const ns = typical_ns(r, e, s);
                if( ns == 0 )
                    continue;
                if( strcmp(e->job, methods[m].job) == 0 && (!draw || ns < draw_ns) )
                {
                    draw = e;
                    draw_ns = ns;
                }
                /* The live client's traversal, not the quickest one here. */
                if( strcmp(e->job, methods[m].order) == 0 &&
                    (strcmp(e->name, "bucket") == 0 || strcmp(e->name, "visible-only") == 0) )
                {
                    order = e;
                    order_ns = ns;
                }
            }
            if( !draw || !order )
                continue;
            if( !titled )
                printf("\nwhole frame, %s\n", r->scenes[s]);
            titled = true;
            printf(
                "  %-14s %8.1f us = %6.1f ordering the world + %8.1f drawing (%s, %s)\n",
                methods[m].label,
                (draw_ns + order_ns) / 1000,
                order_ns / 1000,
                draw_ns / 1000,
                draw->lane,
                draw->name);
        }
    }
}

/** Name the same lane's others that cannot be told from `best`. */
static void
print_too_close(
    const struct TbReport* r,
    const struct Entry* best,
    const struct Entry** list)
{
    int n = 0;
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry* e = list[i];
        double mean, half;
        if( e == best || strcmp(e->job, best->job) != 0 || strcmp(e->lane, best->lane) != 0 )
            continue;
        compare(r, best, e, &mean, &half);
        if( too_close(r, best->job, mean, half) )
            printf("%s%s", n++ ? "; " : "   (too close to call: ", e->name);
    }
    if( n )
        printf(")");
}

/** The lane that does best over the frame jobs, and where another beats it. */
static void
print_answer(
    struct TbReport* r,
    const struct Entry** list)
{
    const char* best_lane = NULL;
    double best_mean = -INFINITY;
    bool titled = false;
    for( int i = 0; i < r->count; i++ )
    {
        double logs = 0;
        int n = 0;
        if( strcmp(r->entries[i].job, "frame.painter") != 0 )
            continue;
        for( int j = 0; j < r->count; j++ )
        {
            const struct Entry* e = &r->entries[j];
            bool top = strcmp(e->kind, "frame") == 0 && strcmp(e->lane, r->entries[i].lane) == 0;
            for( int k = 0; top && k < r->count; k++ )
                top = strcmp(r->entries[k].job, e->job) != 0 ||
                      strcmp(r->entries[k].lane, e->lane) != 0 || r->entries[k].score <= e->score;
            if( top )
            {
                logs += log(e->score);
                n++;
            }
        }
        if( n && logs / n > best_mean )
        {
            best_mean = logs / n;
            best_lane = r->entries[i].lane;
        }
    }
    printf("\nrecommendation\n");
    if( !best_lane )
    {
        printf("  none: no painter frames were timed\n");
        return;
    }
    printf("  build for: %s\n", best_lane);
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry* e = list[i];
        bool top = strcmp(e->lane, best_lane) == 0 || strcmp(e->lane, "-") == 0;
        for( int k = 0; top && k < i; k++ )
            top = strcmp(list[k]->job, e->job) != 0 || strcmp(list[k]->lane, e->lane) != 0;
        if( top && strcmp(e->kind, "kernel") != 0 && strcmp(e->job, "world.visible") != 0 &&
            strcmp(e->job, "world.movers") != 0 )
        {
            printf("  %-22s %s", e->job, e->name);
            print_too_close(r, e, list);
            printf("\n");
        }
    }
    /* Where the compile-time choice leaves speed behind. */
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry *winner = list[i], *ours = NULL;
        double mean, half;
        if( !winner->best || strcmp(winner->lane, best_lane) == 0 ||
            strcmp(winner->lane, "-") == 0 )
            continue;
        for( int k = i + 1; k < r->count && !ours; k++ )
            if( strcmp(list[k]->job, winner->job) == 0 && strcmp(list[k]->lane, best_lane) == 0 )
                ours = list[k];
        if( !ours || ours->tied )
            continue;
        compare(r, winner, ours, &mean, &half);
        if( !titled )
            printf("\nanother lane does better at\n");
        titled = true;
        printf(
            "  %-40s %s from %s, by %.0f%% (+-%.0f%%)\n",
            winner->job,
            winner->name,
            winner->lane,
            100 * (exp(mean) - 1),
            100 * (exp(half) - 1));
    }
}

void
tb_report_print(
    struct TbReport* r,
    const char* heading,
    bool every_kernel)
{
    const struct Entry** list;
    assert(r);
    assert(heading);
    score_all(r);
    list = sorted_entries(r);
    printf("%s", heading);
    printf(
        "%d processes, %ld rounds kept, %ld dropped because the core changed speed\n",
        r->processes,
        r->rounds_kept,
        r->rounds_dropped);
    printf("scores: 1000 is the job's reference; twice as fast is 2000\n");
    if( r->processes < 3 )
        printf("WARNING: with fewer than 3 processes the error bars mean little\n");
    print_jobs(r, list, every_kernel);
    print_methods(r);
    print_answer(r, list);
    free(list);
}

static void
json_string(
    FILE* f,
    const char* s)
{
    fputc('"', f);
    for( ; *s; s++ )
    {
        if( *s == '"' || *s == '\\' )
            fputc('\\', f);
        if( *s == '\n' )
            fputs("\\n", f);
        else
            fputc(*s, f);
    }
    fputc('"', f);
}

bool
tb_report_json(
    struct TbReport* r,
    const char* heading,
    const char* path)
{
    FILE* f;
    assert(r);
    assert(path);
    f = fopen(path, "w");
    if( !f )
    {
        perror(path);
        return false;
    }
    score_all(r);
    fputs("{\n  \"machine\": ", f);
    json_string(f, heading);
    fprintf(f, ",\n  \"processes\": %d,\n  \"results\": [", r->processes);
    for( int i = 0; i < r->count; i++ )
    {
        const struct Entry* e = &r->entries[i];
        fprintf(f, "%s\n    {\"kind\": \"%s\", \"job\": ", i ? "," : "", e->kind);
        json_string(f, e->job);
        fputs(", \"name\": ", f);
        json_string(f, e->name);
        fputs(", \"lane\": ", f);
        json_string(f, e->lane);
        fprintf(
            f,
            ", \"score\": %.1f, \"error_percent\": %.2f, \"best\": %s, \"tied\": %s, "
            "\"reachable\": %s, \"ns\": {",
            e->score,
            isfinite(e->error) ? e->error : -1.0,
            e->best ? "true" : "false",
            e->tied ? "true" : "false",
            e->reachable ? "true" : "false");
        for( int s = 0, n = 0; s < r->scene_count; s++ )
            if( typical_ns(r, e, s) > 0 )
            {
                fputs(n++ ? ", " : "", f);
                json_string(f, r->scenes[s]);
                fprintf(f, ": %.1f", typical_ns(r, e, s));
            }
        fputs("}}", f);
    }
    fputs("\n  ]\n}\n", f);
    return fclose(f) == 0;
}
