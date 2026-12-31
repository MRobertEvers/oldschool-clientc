#ifndef V4_WORLD_SEQUENCE_TIMING_H
#define V4_WORLD_SEQUENCE_TIMING_H

/*
 * How the frames of a sequence follow each other: calculations without state, for whatever plays
 * one from a known cycle on: a loc, a graphic, a projectile, an object of a plugin, and the sounds
 * that go with their frames. (v3's World counts those of players and npcs itself.)
 */
#include <stdbool.h>
#include <stdint.h>

struct World_SeqInfo;

/* The frame after so many cycles. `repeats_all`: all of it is played again and again, as a graphic
 * does; else only its end is, as a loc does. -1: it has no such end, and is over. */
int
SequenceTiming_FindFrame(
    struct World_SeqInfo const* sequence,
    uint64_t cycles,
    bool repeats_all);
/* The cycles until it has been played once. */
int
SequenceTiming_MeasureDuration(struct World_SeqInfo const* sequence);

#endif
