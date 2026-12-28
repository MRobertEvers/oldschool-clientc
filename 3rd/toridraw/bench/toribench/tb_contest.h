#ifndef TORIBENCH_CONTEST_H
#define TORIBENCH_CONTEST_H

/*
 * A CONTEST times competitors that do one job on one input, against each other,
 * inside one process.
 *
 * What it defends against, and how:
 *
 *   an interruption      the work is cut into short SLICES, each timed alone; an
 *                        interruption spoils one slice of one round
 *   drift                every ROUND runs each competitor once, in a new order
 *   a changing clock     a round is thrown away when the yardstick moved in it
 *   slow outliers        a slice's cost is the mean of the faster half of its
 *                        rounds
 *   where memory landed  a PLACEMENT gives everybody freshly allocated scratch
 *
 * The last is the largest. One kernel timed against itself with its buffers left
 * where they were came out 2.5% to 3.8% apart, a different way in each process,
 * with standard errors near 0.1%: no number of rounds sees that error. Even new
 * placements leave about 1.2%, so the caller repeats the contest in several
 * processes and takes its error bars from the spread BETWEEN them.
 */

#include "tb_timer.h"

#include <stdbool.h>
#include <stdint.h>

#define TB_COMPETITORS_MAX 128
#define TB_SLICES_MAX 80
#define TB_ROUNDS_MAX 64

struct TbCompetitor
{
    char name[96];
    const char* lane;
    /** What the job's scores are measured from. One per contest. */
    bool reference;
    /** False when only direct replay reaches the kernel. */
    bool reachable;
    /** Work this competitor cannot leave out but should not be charged for:
     *  the index of the competitor that does only that work, or -1. */
    int less;
    int slices;

    void* self;
    /** NULL when there is no scratch to move. */
    void (*place)(void* self, uint32_t random);
    /** Untimed, before each pass. May be NULL. */
    void (*prepare)(void* self);
    void (*slice)(void* self, int index);
    /** A second, independent instance, for the control, and its end. */
    void* (*clone)(void* self);
    void (*discard)(void* self);
};

struct TbContestOptions
{
    int placements;
    int rounds;
    uint32_t seed;
};

struct TbContestResult
{
    /** One frame, or one replay, in nanoseconds. */
    double ns[TB_COMPETITORS_MAX];
    /** The leader against itself, in a contest of their own afterwards. */
    int leader;
    double leader_ns;
    double twin_ns;
    int rounds_kept;
    int rounds_dropped;
};

void
tb_contest_run(
    struct TbCompetitor* competitors, int count, const struct TbContestOptions* options,
    const struct TbTimer* timer, struct TbContestResult* out);

#endif
