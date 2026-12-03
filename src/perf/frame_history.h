#ifndef SRC_PERF_FRAME_HISTORY_H
#define SRC_PERF_FRAME_HISTORY_H

/*
 * The last 1,024 frames: each one's work and the time it started.
 *
 * Written every frame by App_NoteFrameTime whether or not anything shows it,
 * so a reader is never waiting for it to fill: the frame-time panel's mean,
 * the plugin API's frame_work_us and the Client Settings Status chart all read
 * frames that were already taken.
 *
 * It replaced the ten-sample FrameTimeRing. The store is the one per-frame
 * write the client monitor adds to a closed page, and it is held to the old
 * ring's cost: two stores and a count, where the ring had a store, a modulo,
 * a head and a capped count. @see FrameHistory_Push.
 *
 * Work is the frame's own time, closed before the pacing sleep. The interval
 * of frame i is the start of frame i + 1 less its own start, so the gap
 * between the two is pacing sleep or vsync wait: a frame that was slow to
 * arrive and one that was slow to compute look different. The newest frame
 * has no interval until the next one starts.
 *
 * Every reader here works on frames the history already holds and allocates
 * nothing; the summary and the copy are paid only by whoever asks.
 */

#include <assert.h>
#include <stdint.h>

/** Frames held: about 17 s at 60 fps. A power of two, so the slot is a mask. */
#define FRAME_HISTORY_FRAMES 1024

/** What the frame-time panel averages: small on purpose, so it moves while
 *  you watch it rather than settling. */
#define FRAME_HISTORY_MEAN_FRAMES 10

/** Bins of the histogram strip beside the Status chart. */
#define FRAME_HISTORY_BINS 12

_Static_assert(
    (FRAME_HISTORY_FRAMES & (FRAME_HISTORY_FRAMES - 1)) == 0,
    "the slot is a mask of the frame count");

struct FrameHistory
{
    /** Saturating: a frame longer than about 71 minutes is the largest
     *  duration there is rather than a wrapped small one, which would make
     *  the worst frame of a session read as the best. */
    uint32_t work_us[FRAME_HISTORY_FRAMES];
    /** The low 32 bits of the frame's start (PlatformWindow_TicksUs). An
     *  interval is a difference of two, which unsigned arithmetic gets right
     *  across the wrap. */
    uint32_t start_us[FRAME_HISTORY_FRAMES];
    /** Frames pushed since the reset. The slot the NEXT frame lands in is
     *  this masked; the frames held are this capped at the size. */
    uint64_t pushed;
};

/** What FrameHistory_Summarise reads off the frames asked about. Every time
 *  is in microseconds. A field that has no frames to come from is 0, and
 *  `frames` says so. */
struct FrameHistorySummary
{
    /** Complete frames summarised: frames with an interval. */
    int frames;
    uint32_t work_mean_us;
    /** Exact: the 99th of every hundred, by rank, not a bin edge. */
    uint32_t work_p99_us;
    uint32_t work_max_us;
    uint32_t interval_mean_us;
    /** Work over interval, in thousandths: how much of the loop's time the
     *  frames were working. */
    uint32_t busy_permille;
    /** Work, binned over [0, scale_us): FRAME_HISTORY_BINS equal bins, a
     *  frame at or past the scale in the last one. */
    uint16_t bins[FRAME_HISTORY_BINS];
};

void
FrameHistory_Reset(struct FrameHistory* history);

/**
 * Record one frame: its work and when it started.
 *
 * Inline, because this is the frame loop's one store and its cost is the
 * point. The old ring paid a call, a saturating store, a modulo by ten, a
 * head store and a capped count; this is a saturating store, a second store
 * and an add. Nothing here tests whether anything is reading.
 */
static inline void
FrameHistory_Push(
    struct FrameHistory* history,
    uint64_t work_us,
    uint64_t start_us)
{
    uint32_t at;

    assert(history);
    at = (uint32_t)history->pushed & (FRAME_HISTORY_FRAMES - 1);
    history->work_us[at] = work_us > UINT32_MAX ? UINT32_MAX : (uint32_t)work_us;
    history->start_us[at] = (uint32_t)start_us;
    history->pushed++;
}

/** Frames held: the frames pushed, up to FRAME_HISTORY_FRAMES. */
int
FrameHistory_Held(struct FrameHistory const* history);

/** The most recent frame's work, or 0 when none has been recorded -- the same
 *  answer, because a reset history is zeroes. */
uint32_t
FrameHistory_NewestUs(struct FrameHistory const* history);

/** Mean work of the newest `count` frames HELD, not of `count` slots: a
 *  history three frames old is not averaged against seven zeroes. 0 when
 *  there are none. */
uint32_t
FrameHistory_MeanUs(
    struct FrameHistory const* history,
    int count);

/**
 * The newest `capacity` COMPLETE frames, oldest first: their work and their
 * interval. The newest frame is left out because it has no interval yet.
 * Returns how many were written.
 */
int
FrameHistory_Copy(
    struct FrameHistory const* history,
    uint32_t* out_work_us,
    uint32_t* out_interval_us,
    int capacity);

/**
 * Summarise the newest `count` complete frames (fewer when fewer are held).
 * `scale_us` is the histogram's full height; it must be positive.
 */
void
FrameHistory_Summarise(
    struct FrameHistory const* history,
    int count,
    uint32_t scale_us,
    struct FrameHistorySummary* out);

#endif /* SRC_PERF_FRAME_HISTORY_H */
