/*
 * The frame history (perf/frame_history.h): the store the frame loop makes
 * every frame, and the arithmetic the frame-time panel and the Client
 * Settings Status rows and chart read off it.
 *
 * The rules worth a test, each because getting it wrong reads as a different
 * client rather than as a broken one:
 *   - the mean is over the frames HELD: three frames averaged against seven
 *     zeroes read as a client three times faster than it is;
 *   - the newest is found across the wrap: read the wrong way the readout
 *     shows the oldest frame once a lap, a stutter that is not there;
 *   - the store saturates: a wrapped sample makes the worst frame the best;
 *   - an interval is the next frame's start less this one's, right across the
 *     32-bit wrap of the start;
 *   - p99 is exact by rank, and max is the max;
 *   - the histogram puts a frame past the scale in the last bin, not nowhere.
 *
 *   make -C src test-frame-history
 */
#include "perf/frame_history.h"

#include <stdio.h>
#include <string.h>

static int g_failures;

#define CHECK(condition, ...)                                                                      \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* Static: 8 KB each, and some tests hold two. */
static struct FrameHistory g_history;

static void
test_empty(void)
{
    struct FrameHistorySummary sum;
    uint32_t work[4];
    uint32_t interval[4];

    printf("TEST: an unused history reads as nothing, not as zero frames of work\n");
    FrameHistory_Reset(&g_history);
    CHECK(FrameHistory_Held(&g_history) == 0, "a fresh history holds %d", FrameHistory_Held(&g_history));
    CHECK(FrameHistory_NewestUs(&g_history) == 0, "a fresh history claimed a newest frame");
    CHECK(FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES) == 0, "a fresh history claimed a mean");
    CHECK(FrameHistory_Copy(&g_history, work, interval, 4) == 0, "a fresh history copied frames");
    FrameHistory_Summarise(&g_history, FRAME_HISTORY_FRAMES, 20000, &sum);
    CHECK(sum.frames == 0 && sum.work_max_us == 0 && sum.busy_permille == 0, "a fresh history summarised");

    /* One frame is held but not complete: it has no interval yet. */
    FrameHistory_Push(&g_history, 5000, 1000);
    CHECK(FrameHistory_Held(&g_history) == 1, "one frame pushed, %d held", FrameHistory_Held(&g_history));
    CHECK(FrameHistory_Copy(&g_history, work, interval, 4) == 0, "the newest frame has no interval to copy");
}

static void
test_mean_over_held(void)
{
    printf("TEST: the mean is over what is held, not over the window\n");
    FrameHistory_Reset(&g_history);
    FrameHistory_Push(&g_history, 9000, 0);
    FrameHistory_Push(&g_history, 10000, 20000);
    FrameHistory_Push(&g_history, 11000, 40000);
    CHECK(FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES) == 10000, "the mean is %u, not 10000",
        FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES));
    CHECK(FrameHistory_NewestUs(&g_history) == 11000, "the newest is not the last pushed");

    /* Ten slow frames then ten fast ones: the panel's mean of ten must not
     * still be carrying the slow ones, and one slow frame among nine fast
     * moves it by its share. */
    for( int i = 0; i < FRAME_HISTORY_MEAN_FRAMES; i++ )
        FrameHistory_Push(&g_history, 100000, 0);
    for( int i = 0; i < FRAME_HISTORY_MEAN_FRAMES; i++ )
        FrameHistory_Push(&g_history, 1000, 0);
    CHECK(FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES) == 1000, "a slow frame outlived the window: %u",
        FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES));
    FrameHistory_Push(&g_history, 101000, 0);
    CHECK(FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES) == 11000, "one slow frame in ten: %u",
        FrameHistory_MeanUs(&g_history, FRAME_HISTORY_MEAN_FRAMES));
}

static void
test_newest_across_the_wrap(void)
{
    printf("TEST: the newest frame is found across the wrap\n");
    FrameHistory_Reset(&g_history);
    for( int i = 0; i < FRAME_HISTORY_FRAMES; i++ )
        FrameHistory_Push(&g_history, (uint64_t)(1000 + i), 0);
    CHECK(FrameHistory_NewestUs(&g_history) == 1000 + FRAME_HISTORY_FRAMES - 1, "the newest across the wrap is %u",
        FrameHistory_NewestUs(&g_history));
    CHECK(FrameHistory_Held(&g_history) == FRAME_HISTORY_FRAMES, "a full history holds %d",
        FrameHistory_Held(&g_history));
    FrameHistory_Push(&g_history, 7777, 0);
    CHECK(FrameHistory_NewestUs(&g_history) == 7777, "the first frame after the wrap was lost");
    CHECK(FrameHistory_Held(&g_history) == FRAME_HISTORY_FRAMES, "the held count passed the size");
}

static void
test_saturates(void)
{
    printf("TEST: a frame longer than the counter saturates rather than wrapping\n");
    FrameHistory_Reset(&g_history);
    FrameHistory_Push(&g_history, (uint64_t)UINT32_MAX + 1000, 0);
    CHECK(FrameHistory_NewestUs(&g_history) == UINT32_MAX, "an enormous frame read as %u",
        FrameHistory_NewestUs(&g_history));
    FrameHistory_Push(&g_history, UINT32_MAX, 0);
    CHECK(FrameHistory_NewestUs(&g_history) == UINT32_MAX, "the largest exact value was clamped");
}

static void
test_intervals_across_the_clock_wrap(void)
{
    uint32_t work[8];
    uint32_t interval[8];
    uint64_t const near_wrap = (uint64_t)UINT32_MAX - 15000u;
    int n;

    printf("TEST: an interval is the next start less this one, across the 32-bit wrap\n");
    FrameHistory_Reset(&g_history);
    /* Four frames 20 ms apart whose starts cross 2^32 us (71 minutes). */
    for( int i = 0; i < 4; i++ )
        FrameHistory_Push(&g_history, (uint64_t)(4000 + i), near_wrap + (uint64_t)i * 20000u);
    n = FrameHistory_Copy(&g_history, work, interval, 8);
    CHECK(n == 3, "four frames are three complete ones, not %d", n);
    for( int i = 0; i < n; i++ )
    {
        CHECK(interval[i] == 20000, "frame %d's interval is %u", i, interval[i]);
        CHECK(work[i] == (uint32_t)(4000 + i), "frame %d's work is %u: oldest first", i, work[i]);
    }
    /* A copy smaller than what is held keeps the NEWEST, oldest first. */
    n = FrameHistory_Copy(&g_history, work, interval, 2);
    CHECK(n == 2 && work[0] == 4001 && work[1] == 4002, "a short copy kept %u, %u", work[0], work[1]);
}

static void
test_summary(void)
{
    struct FrameHistorySummary sum;
    uint64_t start = 0;

    printf("TEST: mean, exact p99, max, busy and the histogram\n");
    FrameHistory_Reset(&g_history);
    /* 200 complete frames, 20 ms apart: work 1..200 ms/20 in 100 us steps,
     * so ranks are known exactly, then one more frame to close the last. */
    for( int i = 1; i <= 200; i++ )
    {
        FrameHistory_Push(&g_history, (uint64_t)i * 100u, start);
        start += 20000;
    }
    FrameHistory_Push(&g_history, 0, start);
    FrameHistory_Summarise(&g_history, FRAME_HISTORY_FRAMES, 24000, &sum);
    CHECK(sum.frames == 200, "%d frames summarised, not 200", sum.frames);
    CHECK(sum.work_max_us == 20000, "max %u", sum.work_max_us);
    /* Nearest rank: ceil(0.99 * 200) = 198th smallest = 19800 us. */
    CHECK(sum.work_p99_us == 19800, "p99 %u, not 19800", sum.work_p99_us);
    CHECK(sum.work_mean_us == 10050, "mean %u, not 10050", sum.work_mean_us);
    CHECK(sum.interval_mean_us == 20000, "interval %u", sum.interval_mean_us);
    /* 10.05 ms of every 20: 502 permille. */
    CHECK(sum.busy_permille == 502, "busy %u permille", sum.busy_permille);
    {
        int total = 0;
        for( int b = 0; b < FRAME_HISTORY_BINS; b++ )
            total += sum.bins[b];
        CHECK(total == 200, "the bins hold %d frames, not every one", total);
        /* Scale 24 ms in 12 bins of 2 ms: 0..1.9 ms is bin 0 (19 frames). */
        CHECK(sum.bins[0] == 19, "bin 0 holds %u", sum.bins[0]);
        CHECK(sum.bins[11] == 0, "nothing reached 22 ms, bin 11 holds %u", sum.bins[11]);
    }

    /* A frame past the scale is counted in the last bin, not dropped. */
    FrameHistory_Push(&g_history, 0, start + 20000);
    g_history.work_us[(g_history.pushed - 2) & (FRAME_HISTORY_FRAMES - 1)] = 90000;
    FrameHistory_Summarise(&g_history, 1, 24000, &sum);
    CHECK(sum.frames == 1 && sum.bins[FRAME_HISTORY_BINS - 1] == 1, "a 90 ms frame on a 24 ms scale went nowhere");
    CHECK(sum.work_max_us == 90000 && sum.work_p99_us == 90000, "one frame's p99 and max are it");

    /* Asked for fewer than held: only the newest `count`. */
    FrameHistory_Summarise(&g_history, 3, 24000, &sum);
    CHECK(sum.frames == 3, "three asked, %d summarised", sum.frames);
}

static void
test_p99_of_a_spike(void)
{
    struct FrameHistorySummary sum;

    printf("TEST: p99 is a rank: ten spikes in 1,023 frames sit just past it, eleven would not\n");
    FrameHistory_Reset(&g_history);
    for( int i = 0; i < FRAME_HISTORY_FRAMES; i++ )
        FrameHistory_Push(&g_history, (i % 100) == 50 ? 50000u : 5000u, (uint64_t)i * 16667u);
    FrameHistory_Summarise(&g_history, FRAME_HISTORY_FRAMES, 33334, &sum);
    /* 1,023 complete frames, ten spikes among them: rank ceil(0.99 * 1023)
     * = 1013 is the last of the 1,013 fast ones. */
    CHECK(sum.frames == FRAME_HISTORY_FRAMES - 1, "%d complete frames", sum.frames);
    CHECK(sum.work_p99_us == 5000, "p99 %u", sum.work_p99_us);
    /* The newest 500 hold five spikes: rank 495 is fast. */
    FrameHistory_Summarise(&g_history, 500, 33334, &sum);
    CHECK(sum.work_p99_us == 5000, "p99 of 500 frames with five spikes is %u", sum.work_p99_us);
    /* One more spike moves the rank onto it. */
    g_history.work_us[(g_history.pushed - 2) & (FRAME_HISTORY_FRAMES - 1)] = 50000;
    FrameHistory_Summarise(&g_history, FRAME_HISTORY_FRAMES, 33334, &sum);
    CHECK(sum.work_p99_us == 50000, "eleven spikes: p99 %u", sum.work_p99_us);
    CHECK(sum.work_max_us == 50000, "max %u", sum.work_max_us);
}

int
main(void)
{
    test_empty();
    test_mean_over_held();
    test_newest_across_the_wrap();
    test_saturates();
    test_intervals_across_the_clock_wrap();
    test_summary();
    test_p99_of_a_spike();
    if( g_failures )
    {
        printf("frame_history_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("frame_history_test: all passed\n");
    return 0;
}
