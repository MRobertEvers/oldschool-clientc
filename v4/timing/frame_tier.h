#ifndef V4_TIMING_FRAME_TIER_H
#define V4_TIMING_FRAME_TIER_H

/*
 * How long a frame is: 50, 30 or 12 a second, by what this machine manages. One rule, all of it
 * settings; it reads no clock and touches nothing else.
 *
 * What a frame needs = its own work (game and picture), at `percentile` of the last `window`
 * frames, plus one visit to each Task (scheduler/game_core_scheduler.h). And its own work has to
 * leave `free_percent` of the frame to the Tasks, or a map would come in a few ms at a time. Is
 * that not so in a frame of this tier for `drop_after` frames in a row, it goes to the first lower
 * tier in which it does. After `idle_after` frames in a row with no Task busy the frame is short
 * again: not after one, for Tasks that wait for a read are not busy, and it would go to and fro. Up
 * one tier after `climb_after` frames in which the tier above would have fitted with
 * `climb_spare_percent` to spare; twice as many after a climb that did not last.
 *
 * One late frame alone changes nothing. `climb_after` counts frames of the fastest tier, and a
 * longer one counts for as many as fit in it: 40 are 0.8 s at 50 a second, but would be 3.3 s at
 * 12, with little to do in them.
 */

#include <stdbool.h>
#include <stdint.h>

enum
{
    FRAME_TIER_MAX = 4,
    FRAME_TIER_WINDOW_MAX = 64
};

struct FrameTierSettings
{
    int fps[FRAME_TIER_MAX]; /* fastest first */
    int fps_count;
    int window; /* 1..FRAME_TIER_WINDOW_MAX */
    int percentile;
    int drop_after;
    int idle_after;
    int climb_after;
    int climb_spare_percent;
    int free_percent; /* RevConfig: [frame] work_slice_free_percent */
};

struct FrameTier
{
    int tier; /* an index into fps[] */
    uint32_t last_us[FRAME_TIER_WINDOW_MAX];
    int last_count;
    int last_at;
    int too_slow;
    int idle;
    int room;
    int since;
    int climb_wait;
    bool climbed;
};

struct FrameTierSettings
FrameTier_Defaults(void); /* 50/30/12, 11, 50, 4, 10, 40, 20, 25 */
void
FrameTier_Init(
    struct FrameTier* t,
    struct FrameTierSettings const* settings);
/* After each frame. `own_us`: its game and picture. `visits_us`: what its
 * visits to Tasks took. Returns the tier of the next frame. */
int
FrameTier_Next(
    struct FrameTier* t,
    struct FrameTierSettings const* settings,
    uint32_t own_us,
    uint32_t visits_us,
    bool tasks_busy);
uint32_t
FrameTier_FrameDurationUs(
    struct FrameTier const* t,
    struct FrameTierSettings const* settings);

#endif
