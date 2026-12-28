#ifndef TORIBENCH_SUITE_H
#define TORIBENCH_SUITE_H

/* Every contest, run once: what one benchmark process does. */

#include "tb_contest.h"
#include "tb_lane.h"

#include <stdio.h>

#define TB_LANES_MAX 16

struct TbOptions
{
    bool full;
    /** Whole seconds per process are not promised; these set the work. */
    int placements;
    int rounds;
    int processes;
    /** Keep adding processes while something is too close to call. */
    bool settle;
    int triangles;
    /** Only contests whose job contains this. NULL for all. */
    const char* job;
    /** Only this scene. -1 for the mode's own choice. */
    int scene;
    const char* lane;
    /** Saved children to report on, in place of running any. */
    const char* from;
    const char* json;
    /** Test the harness: one lane four times under four names. Every job
     *  should come out a tie. */
    bool self_test;
    /** Close the window after this many frames. 0: when asked to. */
    int frames;
    /** Which process of the run this is. */
    int process;
};

struct TbLanes
{
    const struct TbLaneApi* lane[TB_LANES_MAX];
    int count;
};

/** Run every contest and write one R line per result, and one T line per
 *  contest, to `out`. */
void
tb_suite_run(const struct TbLanes* lanes, const struct TbOptions* options, FILE* out);

/** Print the jobs, kernels and lanes there are. */
void
tb_suite_list(const struct TbLanes* lanes);

/** Draw everything once. False when a kernel drew nothing. Whether a kernel
 *  drew the RIGHT thing is the library's own tests' business: here kernels are
 *  taken as correct, and small differences between lanes as approximation. */
bool
tb_suite_check(const struct TbLanes* lanes);

#endif
