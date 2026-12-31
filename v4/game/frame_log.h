#ifndef V4_GAME_FRAME_LOG_H
#define V4_GAME_FRAME_LOG_H

/* The pacer's lines about single frames (the telemetry source PACER). Off, they cost a look at its
 * level. */

#include <stdint.h>

struct FrameTimeBreakdown;
struct GameCore;

/* A frame that is over too late: what it was made of. */
void
GameCore_LogLateFrame(
    struct GameCore const* core,
    struct FrameTimeBreakdown const* parts);
/* A step during a long frame that ended after the next picture was due. */
void
GameCore_LogLateStep(
    struct GameCore const* core,
    uint64_t from_us,
    uint64_t end_us);
void
GameCore_LogTierChange(
    struct GameCore const* core,
    int was_fps);

#endif
