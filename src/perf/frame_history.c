#include "perf/frame_history.h"

#include <assert.h>
#include <string.h>

void
FrameHistory_Reset(struct FrameHistory* history)
{
    assert(history);
    memset(history, 0, sizeof(*history));
}

int
FrameHistory_Held(struct FrameHistory const* history)
{
    assert(history);
    return history->pushed >= FRAME_HISTORY_FRAMES ? FRAME_HISTORY_FRAMES : (int)history->pushed;
}

/* The slot of the frame `back` frames before the newest (0 is the newest). */
static uint32_t
fh_slot(
    struct FrameHistory const* history,
    int back)
{
    return (uint32_t)(history->pushed - 1u - (uint64_t)back) & (FRAME_HISTORY_FRAMES - 1);
}

uint32_t
FrameHistory_NewestUs(struct FrameHistory const* history)
{
    assert(history);
    /* No emptiness test: a reset history is zeroes, so the slot before slot 0
     * already reads 0, the answer an emptiness test would give. */
    return history->work_us[fh_slot(history, 0)];
}

uint32_t
FrameHistory_MeanUs(
    struct FrameHistory const* history,
    int count)
{
    uint64_t total = 0;
    int held;

    assert(history);
    assert(count > 0);
    held = FrameHistory_Held(history);
    if( count > held )
        count = held;
    if( count <= 0 )
        return 0;
    for( int i = 0; i < count; i++ )
        total += history->work_us[fh_slot(history, i)];
    return (uint32_t)(total / (uint64_t)count);
}

/* Complete frames held: every held frame but the newest, which has no
 * interval until the next one starts. */
static int
fh_complete(struct FrameHistory const* history)
{
    int const held = FrameHistory_Held(history);
    return held > 0 ? held - 1 : 0;
}

int
FrameHistory_Copy(
    struct FrameHistory const* history,
    uint32_t* out_work_us,
    uint32_t* out_interval_us,
    int capacity)
{
    int count;

    assert(history);
    assert(out_work_us);
    assert(out_interval_us);
    assert(capacity > 0);
    count = fh_complete(history);
    if( count > capacity )
        count = capacity;
    /* Oldest first: frame `back` is the (back)th before the newest, and its
     * interval runs to the start of the frame after it. */
    for( int i = 0; i < count; i++ )
    {
        int const back = count - i;
        uint32_t const slot = fh_slot(history, back);
        uint32_t const next = fh_slot(history, back - 1);
        out_work_us[i] = history->work_us[slot];
        out_interval_us[i] = history->start_us[next] - history->start_us[slot];
    }
    return count;
}

/* The k-th smallest of `v[0..n)`, 0-based, reordering `v`. Hoare's select: the
 * summary's one pass over 1,024 frames, no sort. */
static uint32_t
fh_select(
    uint32_t* v,
    int n,
    int k)
{
    int lo = 0;
    int hi = n - 1;

    assert(n > 0);
    assert(k >= 0);
    assert(k < n);
    while( lo < hi )
    {
        uint32_t const pivot = v[lo + (hi - lo) / 2];
        int i = lo;
        int j = hi;
        while( i <= j )
        {
            while( v[i] < pivot )
                i++;
            while( v[j] > pivot )
                j--;
            if( i <= j )
            {
                uint32_t const t = v[i];
                v[i] = v[j];
                v[j] = t;
                i++;
                j--;
            }
        }
        if( k <= j )
            hi = j;
        else if( k >= i )
            lo = i;
        else
            return v[k];
    }
    return v[k];
}

void
FrameHistory_Summarise(
    struct FrameHistory const* history,
    int count,
    uint32_t scale_us,
    struct FrameHistorySummary* out)
{
    uint32_t work[FRAME_HISTORY_FRAMES];
    uint64_t work_total = 0;
    uint64_t interval_total = 0;
    int complete;

    assert(history);
    assert(count >= 0);
    assert(scale_us > 0);
    assert(out);
    memset(out, 0, sizeof(*out));
    complete = fh_complete(history);
    if( count > complete )
        count = complete;
    if( count == 0 )
        return;
    for( int back = count; back >= 1; back-- )
    {
        uint32_t const slot = fh_slot(history, back);
        uint32_t const w = history->work_us[slot];
        uint32_t const interval = history->start_us[fh_slot(history, back - 1)] - history->start_us[slot];
        uint64_t bin = (uint64_t)w * FRAME_HISTORY_BINS / scale_us;
        work[count - back] = w;
        work_total += w;
        interval_total += interval;
        if( w > out->work_max_us )
            out->work_max_us = w;
        if( bin >= FRAME_HISTORY_BINS )
            bin = FRAME_HISTORY_BINS - 1;
        if( out->bins[bin] < UINT16_MAX )
            out->bins[bin]++;
    }
    out->frames = count;
    out->work_mean_us = (uint32_t)(work_total / (uint64_t)count);
    out->interval_mean_us = (uint32_t)(interval_total / (uint64_t)count);
    /* Work can exceed the interval only through clock skew between the two
     * reads; it is still all of the loop's time. */
    out->busy_permille = interval_total == 0 || work_total >= interval_total
                             ? (interval_total == 0 ? 0u : 1000u)
                             : (uint32_t)(work_total * 1000u / interval_total);
    /* The 99th percentile by nearest rank: ceil(0.99 n), 1-based. */
    out->work_p99_us = fh_select(work, count, (count * 99 + 99) / 100 - 1);
}
