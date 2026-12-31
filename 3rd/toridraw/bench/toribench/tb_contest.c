#include "tb_contest.h"

#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* How far the yardstick may move within a round. */
#define YARDSTICK_TOLERANCE 0.03

static uint32_t
next_random(uint32_t* state)
{
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static void
shuffle(
    int* order,
    int count,
    uint32_t* random)
{
    for( int i = count - 1; i > 0; i-- )
    {
        int const j = (int)(next_random(random) % (uint32_t)(i + 1));
        int const swap = order[i];
        order[i] = order[j];
        order[j] = swap;
    }
}

static int
compare_floats(
    const void* a,
    const void* b)
{
    float const x = *(const float*)a, y = *(const float*)b;
    return (x > y) - (x < y);
}

static double
faster_half(
    float* samples,
    int count)
{
    int const half = (count + 1) / 2;
    double sum = 0;
    qsort(samples, (size_t)count, sizeof(*samples), compare_floats);
    for( int i = 0; i < half; i++ )
        sum += samples[i];
    return sum / half;
}

/** samples[competitor][slice][round] for one placement. */
typedef float Samples[TB_COMPETITORS_MAX][TB_SLICES_MAX][TB_ROUNDS_MAX];

static void
run_pass(
    struct TbCompetitor* c,
    Samples* samples,
    int index,
    int round)
{
    /* The slice that ran before this pass was somebody else's. Run one of our
     * own first, so no competitor pays to evict another's code. */
    if( c->prepare )
        c->prepare(c->self);
    c->slice(c->self, c->slices / 2);
    if( c->prepare )
        c->prepare(c->self);
    for( int s = 0; s < c->slices; s++ )
    {
        uint64_t const start = tb_tick_start();
        c->slice(c->self, s);
        (*samples)[index][s][round] = (float)(tb_tick_stop() - start);
    }
}

static double
placement_cost(
    const struct TbCompetitor* c,
    Samples* samples,
    int index,
    int rounds)
{
    double ticks = 0;
    for( int s = 0; s < c->slices; s++ )
        ticks += faster_half((*samples)[index][s], rounds);
    return ticks;
}

/** Time `count` competitors, each as often as the others. Adds up ticks over
 *  the placements into `total`. */
static void
run_placements(
    struct TbCompetitor* const* c,
    int count,
    const struct TbContestOptions* options,
    uint32_t* random,
    Samples* samples,
    double* total,
    struct TbContestResult* out)
{
    for( int i = 0; i < count; i++ )
        total[i] = 0;
    for( int p = 0; p < options->placements; p++ )
    {
        int round = 0, attempts = 0;
        for( int i = 0; i < count; i++ )
            if( c[i]->place )
                c[i]->place(c[i]->self, next_random(random));
        while( round < options->rounds )
        {
            int order[TB_COMPETITORS_MAX];
            uint64_t before, after;
            for( int i = 0; i < count; i++ )
                order[i] = i;
            shuffle(order, count, random);
            before = tb_yardstick();
            for( int i = 0; i < count; i++ )
                run_pass(c[order[i]], samples, order[i], round);
            after = tb_yardstick();
            attempts++;
            /* A machine that never settles still has to finish. */
            if( fabs((double)after / (double)before - 1.0) > YARDSTICK_TOLERANCE &&
                attempts < options->rounds * 2 )
            {
                out->rounds_dropped++;
                continue;
            }
            round++;
        }
        out->rounds_kept += round;
        for( int i = 0; i < count; i++ )
            total[i] += placement_cost(c[i], samples, i, options->rounds);
    }
}

void
tb_contest_run(
    struct TbCompetitor* competitors,
    int count,
    const struct TbContestOptions* options,
    const struct TbTimer* timer,
    struct TbContestResult* out)
{
    Samples* samples = malloc(sizeof(*samples));
    struct TbCompetitor* all[TB_COMPETITORS_MAX];
    double total[TB_COMPETITORS_MAX];
    double const scale = timer->ns_per_tick / options->placements;
    uint32_t random;

    assert(competitors);
    assert(options);
    assert(timer);
    assert(out);
    assert(samples);
    assert(count > 0);
    assert(count <= TB_COMPETITORS_MAX);
    assert(options->rounds > 0);
    assert(options->rounds <= TB_ROUNDS_MAX);
    assert(options->placements > 0);
    memset(out, 0, sizeof(*out));
    random = options->seed | 1u;

    for( int i = 0; i < count; i++ )
    {
        assert(competitors[i].slices > 0);
        assert(competitors[i].slices <= TB_SLICES_MAX);
        all[i] = &competitors[i];
    }
    run_placements(all, count, options, &random, samples, total, out);
    out->leader = -1;
    for( int i = 0; i < count; i++ )
    {
        double const base = competitors[i].less < 0 ? 0 : total[competitors[i].less];
        out->ns[i] = (total[i] - base) * scale;
        if( competitors[i].less < 0 && (out->leader < 0 || total[i] < total[out->leader]) )
            out->leader = i;
    }
    if( out->leader < 0 )
        out->leader = 0;

    /*
     * The control: the leader against its own double, in a contest of their own.
     * It must not run among the others. Two names for one piece of code give
     * that code twice the practice in the branch predictor, and a contest that
     * did so found "winners" 17% ahead of byte-for-byte the same kernel.
     */
    {
        struct TbCompetitor first = competitors[out->leader], second = first;
        struct TbCompetitor* pair[2] = { &first, &second };
        double both[2];
        if( first.clone )
            second.self = first.clone(first.self);
        run_placements(pair, 2, options, &random, samples, both, out);
        out->leader_ns = both[0] * scale;
        out->twin_ns = both[1] * scale;
        if( first.clone && first.discard )
            first.discard(second.self);
    }
    free(samples);
}
