#ifndef V4_TIMING_FRAME_TIMING_H
#define V4_TIMING_FRAME_TIMING_H

/*
 * The time of a frame: how long it is, how many steps of the game are due in it, until when Tasks
 * may run, whether it was late, and what it was made of.
 *
 * It reads no clock and calls nobody: it is told what time it is, in microseconds. A frame-locked
 * run has no clock: `now_us` is 0 there, and each frame has one step.
 *
 *     FrameTiming_BeginFrame(t, began_us, next_frame_us, now_us);
 *     FrameTiming_TakeDueSteps(t, began_us);            the game does so many
 *     FrameTiming_BeginShortSlice(t, now_us, length);   Tasks, until what it returns
 *     FrameTiming_EndShortSlice(t, now_us);
 *     FrameTiming_BeginDrawing(t, now_us);              the renderer
 *     FrameTiming_EndDrawing(t, now_us);                Tasks, until the next step or frame
 *     FrameTiming_EndFrame(t, now_us, next_frame_us, &parts);
 *     FrameTiming_ChooseTier(t, visits_us, tasks_busy);
 *
 * In a frame that is longer than a step (30 or 12 pictures a second, or a cap) more steps come due
 * before the next picture. After _EndFrame, whenever it is FrameTiming_NextStepUs:
 *
 *     FrameTiming_TakeDueSteps(t, step_us);
 *     FrameTiming_CountLateStep(t, from_us, now_us);
 *     FrameTiming_AddLongFrameStep(t, now_us - from_us);
 */

#include "perf/frame_clock.h"
#include "timing/frame_tier.h"

#include <stdbool.h>
#include <stdint.h>

enum
{
    TIMING_STEP_MS = 20,
    /* v3's. After a longer pause the rest is left out: the game does not race to catch up. */
    TIMING_STEPS_MOST = 5
};

struct FrameTiming
{
    bool frame_locked;
    bool steps_by_clock; /* of a frame-locked run: it has the steps that are due all the same */
    struct FrameClockStep clock;
    struct FrameTierSettings tier_settings;
    struct FrameTier tier;

    /* ---- this frame ---- */
    uint64_t began_us;
    uint64_t length_us;      /* how long it is to be */
    uint64_t step_us;        /* when GameCore_Step began */
    uint64_t slice_began_us; /* its Tasks before the picture, */
    uint64_t slice_us;       /* and how long they took */
    uint64_t draw_us;        /* when the renderer had its turn */
    uint64_t drawn_us;       /* when that was over */
    uint64_t long_steps_us;  /* what the steps since the last picture took */
    uint64_t work_us;        /* of the frame before: what is not Tasks' */

    /* ---- since the start ---- */
    uint32_t frames;
    uint32_t late; /* over after the next one was to begin */
    uint32_t tier_changes;
    uint32_t long_frame_steps; /* done in a frame longer than a step, before its next picture */
    uint64_t longest_us;
};

/* What a frame was made of, in its order. */
struct FrameParts
{
    uint64_t all_us;
    uint64_t before_us; /* until GameCore_Step */
    uint64_t step_us;   /* the short slice included */
    uint64_t slice_us;
    uint64_t draw_us;
    uint64_t tasks_us; /* after the picture */
};

void
FrameTiming_Init(
    struct FrameTiming* t,
    bool frame_locked,
    bool steps_by_clock);
/* Another choice of tiers; it begins with the first. */
void
FrameTiming_SetTiers(
    struct FrameTiming* t,
    struct FrameTierSettings const* settings);

/* ---- how long ---- */

/* By the tier, and never more frames a second than `most_fps`. 0: no such limit. */
uint32_t
FrameTiming_FrameDurationUs(
    struct FrameTiming const* t,
    int most_fps);
int
FrameTiming_TierFps(struct FrameTiming const* t);
/* A step that takes many frames (a login's): until when it may go on in this one. */
uint64_t
FrameTiming_LongStepEndUs(
    uint64_t now_us,
    uint32_t frame_duration_us);

/* ---- a frame ---- */

void
FrameTiming_BeginFrame(
    struct FrameTiming* t,
    uint64_t began_us,
    uint64_t next_frame_us,
    uint64_t now_us);
/* How many steps are due by then, TIMING_STEPS_MOST at most. They count as done. */
int
FrameTiming_TakeDueSteps(
    struct FrameTiming* t,
    uint64_t at_us);
/* Returns until when Tasks may run before the picture. */
uint64_t
FrameTiming_BeginShortSlice(
    struct FrameTiming* t,
    uint64_t now_us,
    uint32_t frame_duration_us);
void
FrameTiming_EndShortSlice(
    struct FrameTiming* t,
    uint64_t now_us);
void
FrameTiming_BeginDrawing(
    struct FrameTiming* t,
    uint64_t now_us);
void
FrameTiming_EndDrawing(
    struct FrameTiming* t,
    uint64_t now_us);
/* True: it was late. `parts` is written then, and else left alone. */
bool
FrameTiming_EndFrame(
    struct FrameTiming* t,
    uint64_t now_us,
    uint64_t next_frame_us,
    struct FrameParts* parts);
/* The tier of the next frame (frame_tier.h). Returns the pictures a second until now if it is
 * another one, else 0. */
int
FrameTiming_ChooseTier(
    struct FrameTiming* t,
    uint32_t visits_us,
    bool tasks_busy);

/* ---- the steps in a long frame ---- */

/* When the next one is due. UINT64_MAX: with the next picture, for this frame is no longer than a
 * step. */
uint64_t
FrameTiming_NextStepUs(struct FrameTiming const* t);
/* True: it began in time and was over after the next picture was due. */
bool
FrameTiming_CountLateStep(
    struct FrameTiming* t,
    uint64_t from_us,
    uint64_t end_us);
void
FrameTiming_AddLongFrameStep(
    struct FrameTiming* t,
    uint64_t took_us);

#endif
