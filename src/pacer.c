#include "telemetry/telemetry.h"
#include "pacer.h"

#include "log/torirs_log.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

void
ToriRS_Pacer_Init(
    struct ToriRS_Pacer* pacer, enum ToriRS_PacerKind kind, int period_ms, int mindel_ms)
{
    assert(pacer);
    assert(period_ms > 0);
    assert(mindel_ms >= 0);

    memset(pacer, 0, sizeof(*pacer));
    pacer->kind = kind;
    pacer->period_ms = period_ms;
    pacer->mindel_ms = mindel_ms;
    /* GameShell's own initialisers: ratio 256 is "exactly on budget" and del 1
     * is the value the loop falls back to whenever it is behind. */
    pacer->ratio = 256;
    pacer->del_ms = mindel_ms < 1 ? 0 : 1;
    pacer->count = 0;
    pacer->last_logic_ticks = 0;
    /* TORIRS_PACER_TRACE: telemetry's pacer source's level. */
    pacer->trace = ToriTelemetry_Level(TORI_TELEM_SRC_PACER) > 0;

    pacer->draw_period_ms = period_ms;
    pacer->cap_period_ms = 0;
    pacer->adapt = !(getenv("TORIRS_PACER_ADAPT") &&
                     atoi(getenv("TORIRS_PACER_ADAPT")) == 0);
    pacer->adapt_behind = 0;
    pacer->adapt_ahead = 0;
    pacer->retry_at_us = 0;
    pacer->probation_until_us = 0;
    pacer->retry_backoff_ms = TORIRS_PACER_RETRY_MS;
    pacer->probation = 0;
}

int
ToriRS_Pacer_DrawPeriodMs(struct ToriRS_Pacer const* pacer)
{
    int period;

    assert(pacer);
    period = pacer->draw_period_ms > 0 ? pacer->draw_period_ms : pacer->period_ms;
    /* The configured cap and the adaptive budget are the same lever: the
     * screen draws at whichever asks for the longer gap. */
    if( pacer->cap_period_ms > period )
        period = pacer->cap_period_ms;
    return period;
}

void
ToriRS_Pacer_SetCapFps(struct ToriRS_Pacer* pacer, int fps)
{
    assert(pacer);
    pacer->cap_period_ms = fps > 0 ? 1000 / fps : 0;
}

/*
 * At the fallback budget, and the retry is due: try the base budget again,
 * on probation (struct ToriRS_Pacer retry_*). The work a fallback frame
 * reports cannot say whether a base-period frame would fit -- it carries the
 * extra logic ticks a longer period runs -- so the only sure answer is to
 * try. True when it switched.
 */
static bool
pacer_retry_due(struct ToriRS_Pacer* pacer, uint64_t now_us)
{
    if( pacer->retry_at_us == 0u || now_us < pacer->retry_at_us )
        return false;
    pacer->draw_period_ms = pacer->period_ms;
    pacer->adapt_ahead = 0;
    pacer->adapt_behind = 0;
    pacer->probation = 1;
    pacer->probation_until_us = now_us + (uint64_t)TORIRS_PACER_PROBATION_MS * 1000u;
    pacer->retry_at_us = 0u;
    TORIRS_ERR("pacer: trying %d ms frames again\n", pacer->period_ms);
    return true;
}

/*
 * Move the draw budget to match what this machine can actually do.
 *
 * The signal is the wait itself, which is the one number that already
 * distinguishes the two regimes: a frame that waited essentially nothing did
 * not fit its budget, whatever the frame rate says. Frame rate alone cannot
 * tell "48 fps with 4 ms of sleep" from "48 fps flat out", and only the second
 * is worth giving up frames to fix.
 *
 * Stepping back up is deliberately harder than stepping down. It requires the
 * WORK to fit the base budget with room to spare -- not merely that the
 * current, larger budget is being met, which a machine at 24 ms would satisfy
 * at 33 ms and then immediately miss at 20 ms. That asymmetry is what stops
 * the budget oscillating between the two rates.
 *
 * But that test alone is a trap: a fallback frame runs more logic ticks than
 * a base one, so its work can stay over the bar after the scene got cheap
 * again. The timed retry (pacer_retry_due) is the way back that does not
 * depend on it; its backoff is what keeps a truly heavy scene from flapping.
 */
static void
pacer_adapt(struct ToriRS_Pacer* pacer, uint64_t now_us, uint64_t wait_us)
{
    int const base = pacer->period_ms;

    if( !pacer->adapt || base <= 0 )
        return;
    if( TORIRS_PACER_FALLBACK_PERIOD_MS <= base )
        return; /* nothing to fall back to */

    /* A base-period try that has held for the whole probation: the next
     * fall-back starts the backoff over. */
    if( pacer->probation && pacer->draw_period_ms <= base && now_us >= pacer->probation_until_us )
    {
        pacer->probation = 0;
        pacer->retry_backoff_ms = TORIRS_PACER_RETRY_MS;
    }

    if( wait_us < 1000u )
    {
        /* Did not fit: the deadline was already behind us. */
        pacer->adapt_ahead = 0;
        if( pacer->draw_period_ms >= TORIRS_PACER_FALLBACK_PERIOD_MS )
        {
            pacer_retry_due(pacer, now_us);
            return;
        }
        if( ++pacer->adapt_behind < TORIRS_PACER_ADAPT_FRAMES )
            return;
        pacer->draw_period_ms = TORIRS_PACER_FALLBACK_PERIOD_MS;
        pacer->adapt_behind = 0;
        /* A try of the base budget that could not hold: wait longer before
         * the next one, so a scene that truly costs more than the base does
         * not flap between the two rates. */
        if( pacer->probation )
        {
            pacer->retry_backoff_ms *= 2;
            if( pacer->retry_backoff_ms > TORIRS_PACER_RETRY_MAX_MS )
                pacer->retry_backoff_ms = TORIRS_PACER_RETRY_MAX_MS;
            pacer->probation = 0;
        }
        pacer->retry_at_us = now_us + (uint64_t)pacer->retry_backoff_ms * 1000u;
        TORIRS_ERR("pacer: cannot hold %d ms frames; drawing every %d ms "
            "(~%d fps) so the wait can give the CPU back. The world still "
            "ticks at %d ms. TORIRS_PACER_ADAPT=0 to pin it.\n",
            base, pacer->draw_period_ms, 1000 / pacer->draw_period_ms, base);
        return;
    }

    pacer->adapt_behind = 0;
    if( pacer->draw_period_ms <= base )
        return;
    if( pacer_retry_due(pacer, now_us) )
        return;

    /* Room to spare only counts if the work would fit the BASE budget. */
    {
        uint64_t const budget_us = (uint64_t)pacer->draw_period_ms * 1000u;
        uint64_t const work_us = wait_us >= budget_us ? 0u : budget_us - wait_us;
        if( work_us * 10u > (uint64_t)base * 1000u * 8u )
        {
            pacer->adapt_ahead = 0;
            return;
        }
    }
    if( ++pacer->adapt_ahead < TORIRS_PACER_ADAPT_FRAMES )
        return;
    pacer->draw_period_ms = base;
    pacer->adapt_ahead = 0;
    pacer->retry_at_us = 0u;
    TORIRS_ERR("pacer: frames fit %d ms again; drawing every %d ms\n",
        base, base);
}

void
ToriRS_Pacer_NoteFrame(struct ToriRS_Pacer* pacer, uint64_t now_us, uint64_t wait_us)
{
    assert(pacer);

    /* Before the trace gate: the budget adapts whether or not anyone asked
     * for a trace. */
    if( !pacer->began_early )
        pacer_adapt(pacer, now_us, wait_us);

    if( !pacer->trace )
        return;

    if( pacer->trace_prev_us != 0 )
        pacer->trace_period_us += now_us - pacer->trace_prev_us;
    pacer->trace_prev_us = now_us;
    if( pacer->trace_start_us == 0 )
    {
        pacer->trace_start_us = now_us;
        return;
    }

    pacer->trace_wait_us += wait_us;
    pacer->trace_del_us += (uint64_t)(pacer->del_ms > 0 ? pacer->del_ms : 0) * 1000u;
    pacer->trace_ratio_sum += (uint64_t)pacer->ratio;
    pacer->trace_frames++;
    if( pacer->del_ms <= pacer->mindel_ms )
        pacer->trace_at_mindel++;

    if( now_us - pacer->trace_start_us >= 2000000u && pacer->trace_frames > 0 )
    {
        double n = (double)pacer->trace_frames;
        double win_ms = (double)(now_us - pacer->trace_start_us) / 1000.0;
        double period = pacer->trace_period_us / 1000.0 / n;
        double wait = pacer->trace_wait_us / 1000.0 / n;
        double req = pacer->trace_del_us / 1000.0 / n;

        /*
         * `work` is what is left of the period once the wait is taken out, and
         * it is the number that says which regime this is. Work under the
         * budget with a wait filling the rest means the cap is being met; work
         * at or over the budget with the wait pinned to mindel is the shape
         * that costs the Java client 41% of its frame.
         */
        if( pacer->kind == TORIRS_PACER_GAMESHELL )
            TORI_TELEM_LINE(PACER,
                "[pacer] gameshell fps=%.2f period=%.2f work=%.2f wait=%.2f "
                "(req %.2f) ratio=%.0f atmin=%.0f%% budget=%dms\n",
                n * 1000.0 / win_ms,
                period,
                period - wait,
                wait,
                req,
                (double)pacer->trace_ratio_sum / n,
                100.0 * (double)pacer->trace_at_mindel / n,
                pacer->period_ms);
        else
            /* No del and no ratio on this pacer -- it waits to a deadline and
             * lets App_RunOnce count the ticks -- so printing either would be
             * printing an Init value back. */
            TORI_TELEM_LINE(PACER,
                "[pacer] deadline fps=%.2f period=%.2f work=%.2f wait=%.2f "
                "budget=%dms\n",
                n * 1000.0 / win_ms,
                period,
                period - wait,
                wait,
                pacer->period_ms);

        pacer->trace_start_us = now_us;
        pacer->trace_wait_us = 0;
        pacer->trace_period_us = 0;
        pacer->trace_del_us = 0;
        pacer->trace_ratio_sum = 0;
        pacer->trace_frames = 0;
        pacer->trace_at_mindel = 0;
    }
}

enum ToriRS_PacerKind
ToriRS_Pacer_KindFromName(char const* name, int* ok)
{
    assert(name);
    assert(ok);

    if( strcmp(name, "gameshell") == 0 )
    {
        *ok = 1;
        return TORIRS_PACER_GAMESHELL;
    }
    if( strcmp(name, "deadline") == 0 )
    {
        *ok = 1;
        return TORIRS_PACER_DEADLINE;
    }
    *ok = 0;
    return TORIRS_PACER_GAMESHELL;
}

char const*
ToriRS_Pacer_KindName(enum ToriRS_PacerKind kind)
{
    return kind == TORIRS_PACER_DEADLINE ? "deadline" : "gameshell";
}

int
ToriRS_Pacer_LastLogicTicks(struct ToriRS_Pacer const* pacer)
{
    assert(pacer);
    return pacer->last_logic_ticks;
}

/*
 * `GameShell.run()`'s rate estimator, transcribed.
 *
 * `otim` holds the last ten iteration timestamps. The one at `opos` is the
 * oldest, so `now - otim[opos]` is how long the last ten iterations took, and
 * `deltime * 2560 / that` is 256 when the client is exactly on its budget.
 * Everything below -- including the odd-looking bump of the whole ring by the
 * pending wait -- is the reference's, kept shape-for-shape so this can be
 * compared against the Java client rather than merely resemble it.
 */
static void
gameshell_update_rate(struct ToriRS_Pacer* pacer, uint64_t now_ms)
{
    int prev_ratio = pacer->ratio;
    int prev_del = pacer->del_ms;
    uint64_t oldest;

    assert(pacer);

    pacer->ratio = 300;
    /*
     * The value a frame that is BEHIND ends up waiting, because nothing below
     * reassigns it outside the on-budget branch.
     *
     * The reference hard-codes 1 here, and its `mindel` clamp at the bottom can
     * only ever raise that -- so a faithful transcription has no way to express
     * "do not wait at all", and 1 ms is exactly the floor that costs the Java
     * client 41 % of its frame on the XP box. Letting a `mindel_ms` of 0 reach
     * through to here is this pacer's one deliberate divergence, and it is the
     * arm that measured what the floor is worth (23.0 fps -> 43.4 fps).
     */
    pacer->del_ms = pacer->mindel_ms < 1 ? 0 : 1;

    oldest = pacer->otim[pacer->opos];
    if( oldest == 0 )
    {
        /* No sample yet at this slot: keep the previous estimate rather than
         * inventing one from a zero timestamp. */
        pacer->ratio = prev_ratio;
        pacer->del_ms = prev_del;
    }
    else if( now_ms > oldest )
    {
        /* Widen before multiplying, and clamp before narrowing: TORIRS_FRAME_MS
         * is caller-supplied, and a large period over a one-millisecond window
         * overflows both the multiply and the int it lands in. The clamp below
         * would then be reading a wrapped value. */
        uint64_t scaled = (uint64_t)pacer->period_ms * 2560u / (now_ms - oldest);
        pacer->ratio = scaled > 256 ? 257 : (int)scaled;
    }

    if( pacer->ratio < 25 )
        pacer->ratio = 25;
    if( pacer->ratio > 256 )
    {
        /* On or under budget: cap the catch-up and spend the slack waiting.
         * `oldest` is deliberately still the pre-update value here, exactly as
         * in the reference -- the ring is written below. */
        pacer->ratio = 256;
        pacer->del_ms = (int)((int64_t)pacer->period_ms - (int64_t)((now_ms - oldest) / 10));
    }
    if( pacer->del_ms > pacer->period_ms )
        pacer->del_ms = pacer->period_ms;

    pacer->otim[pacer->opos] = now_ms;
    pacer->opos = (pacer->opos + 1) % TORIRS_PACER_OTIM_COUNT;

    /*
     * Push the whole history forward by the wait we are about to take, so the
     * next estimate measures work and not work-plus-wait. A del of 1 or less is
     * not worth the pass, and a negative del -- which the branch above can
     * produce when the last ten iterations overran -- must never walk the ring
     * backwards; `> 1` covers both.
     */
    if( pacer->del_ms > 1 )
    {
        for( int i = 0; i < TORIRS_PACER_OTIM_COUNT; i++ )
            if( pacer->otim[i] != 0 )
                pacer->otim[i] += (uint64_t)pacer->del_ms;
    }

    if( pacer->del_ms < pacer->mindel_ms )
        pacer->del_ms = pacer->mindel_ms;
}

uint64_t
ToriRS_Pacer_BeginFrame(struct ToriRS_Pacer* pacer, uint64_t now_ms)
{
    int ticks = 0;
    int first = 0;

    assert(pacer);
    /* A pacer nobody called Init on is all-zero, which reads as a valid
     * GameShell pacer with a zero-millisecond budget -- a frame rate of
     * infinity and a logic clock that never advances. Catch it on frame one. */
    assert(pacer->period_ms > 0);

    if( pacer->kind == TORIRS_PACER_DEADLINE )
    {
        /* Logic follows the wall clock; App_RunOnce does the tick arithmetic. */
        pacer->last_logic_ticks = 0;
        return now_ms;
    }

    uint64_t const since_ms = now_ms > pacer->last_begin_ms ? now_ms - pacer->last_begin_ms : 0u;

    /* A stall (TORIRS_PACER_STALL_MS) starts the estimator afresh. */
    if( pacer->seeded && since_ms > TORIRS_PACER_STALL_MS )
        pacer->seeded = 0;
    pacer->last_begin_ms = now_ms;

    if( !pacer->seeded )
    {
        /* The reference fills the ring with `now` before entering the loop, so
         * the first iteration measures a zero-length window and takes the
         * on-budget branch. Seeding the logic clock to real time is ours: it is
         * what App_RunOnce would have started from anyway. */
        for( int i = 0; i < TORIRS_PACER_OTIM_COUNT; i++ )
            pacer->otim[i] = now_ms;
        pacer->logic_ms = now_ms;
        pacer->seeded = 1;
        first = 1;
    }

    gameshell_update_rate(pacer, now_ms);

    if( ToriRS_Pacer_DrawPeriodMs(pacer) > pacer->period_ms && !first )
    {
        uint64_t const before_ms = pacer->logic_ms;
        pacer->logic_ms += since_ms;
        pacer->last_logic_ticks =
            (int)(pacer->logic_ms / (uint64_t)pacer->period_ms - before_ms / (uint64_t)pacer->period_ms);
        pacer->count = 0;
        return pacer->logic_ms;
    }

    /*
     * `ratio` is 256ths of a logic tick per iteration, so this runs one tick
     * for every 256 accumulated. At ratio 256 that is one tick per draw; at the
     * ratio 25 floor it is eleven, which is the reference's catch-up ceiling.
     */
    assert(pacer->ratio > 0);
    while( pacer->count < 256 )
    {
        pacer->count += pacer->ratio;
        ticks++;
    }
    pacer->count &= 0xFF;

    pacer->last_logic_ticks = ticks;
    pacer->logic_ms += (uint64_t)ticks * (uint64_t)pacer->period_ms;
    return pacer->logic_ms;
}

int
ToriRS_Pacer_DrawDue(struct ToriRS_Pacer* pacer, uint64_t frame_start_ms)
{
    assert(pacer);
    if( frame_start_ms < pacer->next_draw_ms && !pacer->draw_owed )
        return 0;
    pacer->draw_taken = 1;
    pacer->draw_owed = 0;
    return 1;
}

/* A period after the last picture was due, or after this one began when that
 * has passed already. */
static uint64_t
pacer_scheduled(struct ToriRS_Pacer const* pacer, uint64_t frame_start_ms)
{
    uint64_t const period = (uint64_t)ToriRS_Pacer_DrawPeriodMs(pacer);
    uint64_t const next = pacer->next_draw_ms + period;
    return next > frame_start_ms ? next : frame_start_ms + period;
}

static uint64_t
pacer_next_draw(
    struct ToriRS_Pacer const* pacer, uint64_t frame_start_ms, uint64_t now_ms)
{
    if( pacer->kind == TORIRS_PACER_DEADLINE )
        return pacer_scheduled(pacer, frame_start_ms);

    /* A duration, not a deadline: the reference sleeps `del` regardless of how
     * long the iteration took, which is precisely why it cannot recover the
     * time an overrun cost it. */
    /*
     * GameShell waits a DURATION. When the draw budget has stepped up, that
     * duration is what has to carry the extra wait -- `del` is computed
     * against the base period and would otherwise still be the 1 ms floor,
     * which is the flat-out regime this exists to leave.
     */
    {
        if( ToriRS_Pacer_DrawPeriodMs(pacer) > pacer->period_ms )
        {
            uint64_t const deadline = pacer_scheduled(pacer, frame_start_ms);
            if( deadline > now_ms )
                return deadline;
        }
    }
    if( pacer->del_ms <= 0 )
        return now_ms;
    return now_ms + (uint64_t)pacer->del_ms;
}

uint64_t
ToriRS_Pacer_WaitDeadline(
    struct ToriRS_Pacer* pacer, uint64_t frame_start_ms, uint64_t now_ms)
{
    assert(pacer);
    assert(pacer->period_ms > 0);
    pacer->began_early = frame_start_ms < pacer->next_draw_ms;
    if( !pacer->began_early )
    {
        pacer->draw_owed = !pacer->draw_taken;
        pacer->next_draw_ms = pacer_next_draw(pacer, frame_start_ms, now_ms);
    }
    pacer->draw_taken = 0;
    return pacer->next_draw_ms;
}

uint64_t
ToriRS_Pacer_NextRead(
    struct ToriRS_Pacer const* pacer, uint64_t frame_start_ms, uint64_t now_ms)
{
    assert(pacer);
    assert(pacer->period_ms > 0);
    if( ToriRS_Pacer_DrawPeriodMs(pacer) <= pacer->period_ms )
        return UINT64_MAX;
    uint64_t const cycle = (uint64_t)pacer->period_ms;
    uint64_t const since = now_ms > frame_start_ms ? now_ms - frame_start_ms : 0u;
    return frame_start_ms + (since / cycle + 1u) * cycle;
}

uint64_t
ToriRS_Pacer_LockedDeadline(struct ToriRS_Pacer* pacer, uint64_t now_ms)
{
    uint64_t period;
    uint64_t due;

    assert(pacer);
    assert(pacer->period_ms > 0);
    period = (uint64_t)pacer->period_ms;

    /* period_ms, not the draw budget: one frame is one 20 ms logic cycle
     * here, so a slower screen would be a slower world. */
    due = pacer->locked_due_ms + period;
    if( pacer->locked_due_ms == 0 || now_ms > due + period )
        due = now_ms;
    pacer->locked_due_ms = due;
    return due;
}

enum ToriRS_LoopWait
ToriRS_Pacer_LoopWait(struct ToriRS_LoopWaitInput const* in)
{
    assert(in);
    if( in->uncapped || in->replay || in->content_test )
        return TORIRS_LOOP_WAIT_NONE;
    if( in->async_runnable )
        return TORIRS_LOOP_WAIT_NONE;
    if( in->async_pending || in->main_waits_on_read )
        return TORIRS_LOOP_WAIT_NAP;
    return TORIRS_LOOP_WAIT_SLEEP;
}

char const*
ToriRS_Pacer_LoopWaitName(enum ToriRS_LoopWait wait)
{
    if( wait == TORIRS_LOOP_WAIT_NONE )
        return "none";
    if( wait == TORIRS_LOOP_WAIT_SLEEP )
        return "sleep";
    assert(wait == TORIRS_LOOP_WAIT_NAP);
    return "nap";
}

void
ToriRS_DisplayPeriod_Note(struct ToriRS_DisplayPeriod* display, uint64_t period_us)
{
    int at;

    assert(display);
    if( period_us < TORIRS_DISPLAY_PERIOD_MIN_US )
        return;
    /* Kept in order, shortest first. */
    for( at = display->window_count; at > 0 && display->window_us[at - 1] > period_us; at-- )
        display->window_us[at] = display->window_us[at - 1];
    display->window_us[at] = period_us;
    if( ++display->window_count < TORIRS_DISPLAY_PERIOD_WINDOW )
        return;
    display->estimate_us = display->window_us[TORIRS_DISPLAY_PERIOD_WINDOW / 4];
    display->window_count = 0;
}
