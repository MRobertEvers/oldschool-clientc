#include "game/frame_log.h"

#include "game/core.h"
#include "ledger/ledger_kinds.h"
#include "scheduler/game_core_scheduler.h"
#include "telemetry/telemetry.h"

#include <assert.h>

void
GameCore_LogLateFrame(
    struct GameCore const* core,
    struct FrameTimeBreakdown const* parts)
{
    struct SchedulerTurn longest;

    assert(core);
    assert(parts);
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) <= 0 )
        return;
    longest = GameCoreScheduler_GetLongestTurn(core->scheduler);
    TORI_TELEM_LINE(
        PACER,
        "late: frame %u, %.1f ms: before the step %.1f, step %.1f with %.1f of Tasks, draw %.1f, "
        "Tasks %.1f; "
        "the longest turn %.2f ms, %s, %s %u\n",
        core->timing.frames,
        (double)parts->all_us / 1000.0,
        (double)parts->before_us / 1000.0,
        (double)parts->step_us / 1000.0,
        (double)parts->slice_us / 1000.0,
        (double)parts->draw_us / 1000.0,
        (double)parts->tasks_us / 1000.0,
        (double)longest.us / 1000.0,
        longest.name,
        LedgerKindId_Name(longest.kind),
        longest.amount);
}

void
GameCore_LogLateStep(
    struct GameCore const* core,
    uint64_t from_us,
    uint64_t end_us)
{
    assert(core);
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) <= 0 )
        return;
    TORI_TELEM_LINE(
        PACER,
        "late: after frame %u, %.1f ms: steps during long frames %.1f\n",
        core->timing.frames,
        (double)(end_us - core->timing.began_us) / 1000.0,
        (double)(end_us - from_us) / 1000.0);
}

void
GameCore_LogTierChange(
    struct GameCore const* core,
    int was_fps)
{
    assert(core);
    if( ToriTelemetry_Level(TORI_TELEM_SRC_PACER) <= 0 )
        return;
    TORI_TELEM_LINE(
        PACER,
        "tier: frame %u, %d to %d fps\n",
        core->timing.frames,
        was_fps,
        FrameTiming_GetTierFps(&core->timing));
}
