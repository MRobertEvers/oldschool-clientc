#include "platform/frame_report.h"

#include "telemetry/telemetry.h"

#include <stdlib.h>

#define FPS_WINDOW_US 2000000u
#define SUMMARY_FRAMES 300

static int
compare_us(
    void const* a,
    void const* b)
{
    uint32_t const x = *(uint32_t const*)a;
    uint32_t const y = *(uint32_t const*)b;

    return (x > y) - (x < y);
}

void
FrameReport_AddFrame(
    uint64_t begin_us,
    uint64_t end_us,
    bool drew)
{
    static struct
    {
        uint64_t since_us;
        int drawn;
    } fps;
    static struct
    {
        uint32_t work_us[SUMMARY_FRAMES];
        int frames;
        int drawn;
    } summary;
    uint64_t const work_us = end_us - begin_us;

    if( TORI_TELEM_ON(FPS) )
    {
        if( fps.since_us == 0 )
            fps.since_us = begin_us;
        fps.drawn += drew;
        if( end_us - fps.since_us >= FPS_WINDOW_US )
        {
            TORI_TELEM_LINE(FPS, "[fps] %.1f\n", fps.drawn * 1e6 / (double)(end_us - fps.since_us));
            fps.since_us = end_us;
            fps.drawn = 0;
        }
    }
    if( TORI_TELEM_ON(DRAW_SUMMARY) )
    {
        summary.work_us[summary.frames] = (uint32_t)work_us;
        summary.drawn += drew;
        if( ++summary.frames == SUMMARY_FRAMES )
        {
            qsort(summary.work_us, SUMMARY_FRAMES, sizeof(summary.work_us[0]), compare_us);
            TORI_TELEM_LINE(
                DRAW_SUMMARY,
                "draw: %d of %d frames drawn; work: half under %.2f ms, 99 of 100 under %.2f, the "
                "longest %.2f\n",
                summary.drawn,
                summary.frames,
                (double)summary.work_us[SUMMARY_FRAMES / 2] / 1000.0,
                (double)summary.work_us[SUMMARY_FRAMES * 99 / 100] / 1000.0,
                (double)summary.work_us[SUMMARY_FRAMES - 1] / 1000.0);
            summary.frames = 0;
            summary.drawn = 0;
        }
    }
}
