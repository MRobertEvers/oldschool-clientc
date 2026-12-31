#ifndef V4_PLATFORM_FRAME_REPORT_H
#define V4_PLATFORM_FRAME_REPORT_H

/* What the loop says of its frames: the telemetry sources fps, draw_summary and long_frame. */
#include <stdbool.h>
#include <stdint.h>

/* The work of the frame that began at `begin_us` is over now. */
void
FrameReport_AddFrame(
    uint64_t begin_us,
    uint64_t end_us,
    bool drew);

#endif
