#ifndef TORIDRAW_CENSUS_RELAXED_COUNT_H
#define TORIDRAW_CENSUS_RELAXED_COUNT_H

/*
 * Add to a process-wide tally that several threads keep: scratch views project and
 * sort side by side (toridraw.h, ToriDraw_SceneScratchViewNew).
 *
 * A load and a store, each atomic, and not one atomic add: the same instructions as
 * `tally += n`. Two threads may lose a count to each other. The tally is for a line
 * in a log, and its writers are the hottest code there is.
 */
#define TORIDRAW_RELAXED_COUNT(tally, n)                                                           \
    __atomic_store_n(                                                                              \
        &(tally), __atomic_load_n(&(tally), __ATOMIC_RELAXED) + (n), __ATOMIC_RELAXED)

#endif
