/*
 * HOW MUCH ROOM A FRAME HAS for work that nobody waits for: its ledger (ledger/ledger.h), made and
 * opened here.
 *
 * One translation unit of the App layer (app/app_internal.h). The rule is in app/work/app_work.h.
 */

#include "app/app_internal.h"
#include "engine/world_builder/world_builder.h"
#include "telemetry/telemetry.h"

#include <assert.h>
#include <stdio.h>

/* Nothing on the screen to keep smooth: the boot, a world that is not there
 * yet. */
static bool
app_slice_holding(struct App* app)
{
    return !RS_ClientPhase_Ready(&app->phase) || WorldLoadState_Inflight(&app->world_load) ||
           (app->scene && ToriDraw_SceneWorldAwaited(app->scene));
}

void
app_slice_init(struct App* app)
{
    assert(app);
    Ledger_Init(&app->ledger, app_runner_clock, app);
    RevConfigProfile_RequireFrame(&app->revconfig_profile);
    WorkSteps_Init(&app->slice.steps);
    for( int k = LEDGER_FIRST_LATE; k < LEDGER_KIND_COUNT; k++ )
        app->ledger.kind[k].late = true;
    /* The few whose first unit is a large one: a guess on the safe side, for
     * the first world a client builds beside a drawn one. */
    app->ledger.kind[LEDGER_SCAN].first_us = 3000;
    app->ledger.kind[LEDGER_FACES].first_us = 3000;
    app->ledger.clock_step_us = Ledger_MeasureClockStep(&app->ledger);
    /* What a frame may send the GPU, as a rate: 16 MB of a 60 Hz frame. A
     * phone's bus is shared with everything else it draws. */
#if defined(TORIRS_PLATFORM_ANDROID) || defined(__ANDROID__)
    app->ledger.gpu_bytes_per_ms = 480000;
#else
    app->ledger.gpu_bytes_per_ms = 960000;
#endif
    app_priced_init(app);
}

/* TORIRS_REBUILD_TIMING: what the ledger has learned by a commit, a kind's
 * cost and the frames it has been waiting. */
void
app_slice_report(struct App const* app)
{
    struct Ledger const* l = &app->ledger;
    char line[1024];
    int n;

    if( !WorldBuilder_TimingOn() )
        return;
    n = snprintf(line, sizeof(line), "period=%u reserve=%u own=%.0f squeezed=%u step=%u", l->period_us, l->reserve_us,
        (double)l->own_us, l->squeezed_frames, l->clock_step_us);
    for( int k = 0; k < LEDGER_KIND_COUNT && n < (int)sizeof(line); k++ )
        if( l->kind[k].us_per_amount > 0.0f )
            n += snprintf(line + n, sizeof(line) - (size_t)n, " %s=%.4g/%u", LedgerKindId_Name(k),
                (double)l->kind[k].us_per_amount, (unsigned)l->kind[k].idle_frames);
    TORI_TELEM_LINE(REBUILD_TIMING, "ledger: %s\n", line);
}

/* What the last frame came to, one that began at the ledger's start. */
static void
app_work_steps_frame(
    struct App* app,
    uint64_t start_us)
{
    struct Ledger const* const l = &app->ledger;
    uint64_t const took_us = start_us > l->start_us ? start_us - l->start_us : 0u;

    if( l->start_us == 0u || took_us > LEDGER_PAUSE_US * 4u )
        return;
    WorkSteps_Frame(
        &app->slice.steps,
        &app->revconfig_profile.frame.work_slice,
        &(struct WorkStepsFrame){
            .took_us = (uint32_t)took_us,
            .own_us = l->frame.own_us,
            .sliced_us = l->frame.sliced_us,
            /* One that only polled says nothing of what one that draws takes. */
            .drew = app->slice.frame_drawn && !l->holding,
            .left_over = l->frame.refused > 0,
        });
}

void
App_FrameOpen(
    struct App* app,
    uint64_t start_us,
    uint32_t period_us,
    bool display_paced)
{
    assert(app);
    if( app_priced_frame(app) )
        start_us = app_priced_frame_open(app);
    Ledger_SetCounted(&app->ledger, !App_SlicesWork(app));
    /* A frame-locked run's frames are as long as they are. */
    app->ledger.slice_us = 0;
    if( !App_FrameLocked(app) )
    {
        app_work_steps_frame(app, start_us);
        app->ledger.slice_us =
            WorkSteps_LengthUs(&app->slice.steps, &app->revconfig_profile.frame.work_slice);
    }
    app->ledger.display_paced = display_paced;
    app->ledger.holding = app_slice_holding(app);
    /* Frame locked, a world comes in over frames as it does on a clock: so many
     * vertices a frame, about 5 ms of a desktop's bake, and more while there is
     * nothing to see. */
    app->ledger.kind[LEDGER_BAKE].counted_amount = (app->ledger.holding ? 4u : 3u) * 65536u;
    Ledger_Open(&app->ledger, start_us, period_us);
    app->slice.frame_open = 1;
    app->slice.frame_drawn = 0;
}
