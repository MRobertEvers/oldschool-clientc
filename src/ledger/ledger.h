#ifndef LEDGER_H
#define LEDGER_H

/*
 * THE FRAME LEDGER: how much of a frame the work nobody waits for may take.
 *
 * A frame has work it must do (its packets, scripts and logic, then its
 * picture) and work that may be spread over frames: a world being built,
 * zones baked and sent to the GPU, sounds decoded, cache reads answered, old
 * models freed. The ledger is the one place that says whether a unit of the
 * second sort may start now. Nothing else holds a budget of its own.
 *
 * HOW A FRAME USES IT
 *
 *     Ledger_Open(l, start, period);     the frame begins
 *     ... the frame's work; small sliced work may ask already ...
 *     Ledger_Drawn(l, next_frame);       the picture is made
 *     while( there is work )
 *         if( !Ledger_Ask(l, kind, amount, gpu_bytes) )
 *             break;                     not this kind any more this frame
 *         else do that unit;
 *     Ledger_Done(l);                    whoever asked stops asking
 *
 * A unit says its KIND and its AMOUNT before it runs (ledger_kinds.h). Its
 * cost is the kind's learned microseconds per amount times the amount, and it
 * starts only when that fits before the deadline. The caller never times
 * anything: a run of asks for one kind is measured between the ledger's own
 * reads of the clock, one every LEDGER_CLOCK_EVERY_US of promised work.
 *
 * A REFUSAL IS THE KIND'S, not the frame's: the caller goes on to the next
 * kind, whose units may be smaller. A kind refused for LEDGER_STARVE_FRAMES
 * frames is the first to be asked in the next (Ledger_Starved), and if even
 * then its unit fits nowhere, one such unit a frame is let through, and its
 * estimate falls quickly if it was wrong.
 *
 * AN AMOUNT IS WHAT THE COST FOLLOWS. A unit with a cost of its own besides (a
 * call that waits for another process) says so in its amount, or the small
 * ones teach a rate that keeps the large ones out.
 *
 * THE DEADLINE is when the next frame is due less a RESERVE for what the
 * browser, the driver and the timer take. ONE FLOOR: a frame that has nothing
 * left still gives the sliced work period / LEDGER_FLOOR_DIV in all, whoever
 * asks, and up to three times that while frame after frame has only the floor
 * to give. Before the picture the sliced work has at most the floor, and half
 * of it when the frame is not expected to have room.
 *
 * A WORK SLICE (Ledger::slice_us) is how long a frame may be while there is work that
 * can run, where the client draws faster than that: the deadline, the floor and the GPU
 * bytes are then of a frame of that length. It ends as soon as nothing more can run, so
 * work that waits for a worker or a read leaves the client at its own pace.
 *
 * A frame that ran late does not have the rest of the next refresh to fill:
 * both Chrome and WebKit start it as soon as the page is free (measured,
 * main/main_slice.c), so a late frame gives the floor like any other.
 *
 * GPU BYTES are a second price: a rate a second, so a frame of a 144 Hz
 * display is given as many fewer as it is shorter.
 *
 * WORK THAT CAN BE CUT asks for as much as there is room for (Ledger_AskUpTo),
 * and is held to more: it may not be why a frame is late. A unit in a hundred
 * takes several times what it was learned to, so one starts only when
 * LEDGER_SURE times its cost ends before the next frame is due: units get
 * smaller towards the end of a frame. What it sends must be taken by the GPU by
 * then too, at the GPU bytes' rate, or the next frame's draw waits for it. The
 * floor is given only by a frame that is late by its own work.
 *     A unit that cannot be cut (least == most) is sure enough when its cost fits and a
 * quarter of the frame is left (LEDGER_TAIL_DIV), or half as much with each frame that its
 * kind got nothing in: on a slow machine eight times its cost is more than a frame ever
 * has. A kind
 * for which there is no room at all is let through, in its least amount, in the
 * next frame that is late anyway after LEDGER_STARVE_FRAMES frames, and after
 * LEDGER_STARVE_LONG in whatever frame it is.
 *
 * COUNTED (Ledger_SetCounted): no clock is read and nothing is learned. A
 * kind runs while its amount this frame is under LedgerKind::counted_amount.
 * For runs whose frames are not the wall clock's (tests, frame-locked runs):
 * the same units run in the same frames on every machine.
 *
 * Depends on libc alone, keeps no state of its own, and is header-only, as
 * the task runner that asks it is. One thread. `make -C src
 * check-ledger-module` compiles it alone and runs its test.
 */

#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum
{
    LEDGER_KINDS_MAX = 32,
    LEDGER_STARVE_FRAMES = 8,
    LEDGER_STARVE_LONG = 24,
    /* Times its learned cost that must be left before the next frame. */
    LEDGER_SURE = 8,
    LEDGER_TAIL_DIV = 4,
    /* A kind's first readings, of which the first may be the driver's or the store's own
     * beginning: the estimate falls faster while there are few. */
    LEDGER_EARLY = 64,
    LEDGER_CLOCK_EVERY_US = 250,
    /* What a kind's first unit is taken to cost, unless its owner knows better
     * (LedgerKind::first_us). */
    LEDGER_FIRST_US = 500,
    LEDGER_FLOOR_DIV = 8,
    /* Squeezed frames in a row after which the floor is at its largest: three
     * times its size (1 + LEDGER_SQUEEZED_MAX / 32). */
    LEDGER_SQUEEZED_MAX = 64,
    /* A reading shorter than this many steps of the clock is mostly rounding:
     * it is added up with the next ones before anything is learned from it. */
    LEDGER_CLOCK_STEPS = 8,
    /* Longer than this between two frames is a pause (a hidden tab, a dragged
     * window), not a frame: nothing is learned from it. */
    LEDGER_PAUSE_US = 250000,
    /* The game's cycle, and what a 60 Hz display's frame is taken to have
     * (Ledger_FrameEnd). */
    LEDGER_CYCLE_US = 20000,
    LEDGER_DISPLAY_US = 15000,
};

#define LEDGER_NO_LIMIT UINT32_MAX
#define LEDGER_NO_KIND (-1)

/*
 * A CLOCK THAT IS COUNTED AND NOT READ, for a run that must slice its work the same
 * way every time: a unit that is let through moves it on by its amount at its kind's
 * price. It is the owner's (`now_us` of the ledger reads it), who moves it on for the
 * frame's own work too. Every rule here is the same with it.
 */
struct LedgerPrices
{
    uint64_t now_ns;
    uint32_t ns_per_amount[LEDGER_KINDS_MAX];
};

struct LedgerKind
{
    /* The learned cost: 19 of 20 readings are under it. 0: never ran. */
    float us_per_amount;
    float sum_us;
    float sum_amount;
    uint32_t first_us;
    /* Taken since it first ran, up to LEDGER_EARLY. */
    uint32_t readings;
    /* Counted: the amount a frame, and how far past it work already begun may
     * run (Ledger_AskOn). */
    uint32_t counted_amount;
    uint32_t counted_over;
    /* This frame. */
    uint32_t used_amount;
    /* Frames in a row it asked and nothing of it ran. */
    uint16_t idle_frames;
    /* Never before the picture. */
    bool late;
    bool wanted;
    bool ran;
    /* Since the ledger was made: units let through, asks refused, and units let
     * through though they did not fit. */
    uint32_t units;
    uint32_t refused;
    uint32_t forced;
};

/* What a frame's sliced work came to: for the caller's traces. */
struct LedgerFrame
{
    uint32_t sliced_us; /* in units, before and after the picture */
    uint32_t own_us;    /* the frame's own work, up to Ledger_Drawn */
    uint32_t gpu_bytes;
    uint32_t refused;
    bool squeezed; /* only the floor was left */
};

struct Ledger
{
    struct LedgerKind kind[LEDGER_KINDS_MAX];
    uint64_t (*now_us)(void* ud);
    void* now_ud;
    /* NULL: the clock is a real one. */
    struct LedgerPrices* prices;
    bool counted;
    /* The frame has nothing on the screen to keep smooth (the loading box):
     * the floor is half the period. */
    bool holding;
    /* The frame starts are a display's, so one that comes a period late is a
     * refresh lost. */
    bool display_paced;
    uint32_t clock_step_us;
    uint32_t reserve_min_us;
    uint32_t gpu_bytes_per_ms;

    uint32_t period_us;
    /* WORK SLICE; 0: a frame is never longer than its period. */
    uint32_t slice_us;
    uint32_t reserve_us;
    /* The frame's own work, learned as a kind's cost is. */
    float own_us;

    uint64_t start_us;
    uint64_t drawn_us;
    uint64_t deadline_us;
    /* When the GPU has taken what was sent, at that rate. */
    uint64_t gpu_us;
    /* When the next frame is due, and whether this one's own work was over
     * later than that (or nothing on the screen is to be kept smooth). */
    uint64_t next_us;
    bool spent;
    /* The last read of the clock, and what was promised since. */
    uint64_t clock_us;
    uint32_t promised_us;
    /* While set (Ledger_Only), the one kind that may run, and one unit of it. */
    int only;
    /* The units running since clock_us. */
    int run_kind;
    uint32_t run_amount;
    /* It was let through though it did not fit. */
    bool run_forced;
    /* The deadline was the next frame's, not the floor's, and what ran ended
     * inside it: if the next frame is late, it was not our work. */
    bool kept;
    /* It may end after its period: a next one that is late says nothing. */
    bool lengthened;
    bool drawn;
    bool left_over;
    bool forced;
    uint32_t squeezed_frames;
    struct LedgerFrame frame;
    struct LedgerFrame last;
};

/* A unit of `kind` is let through. */
static inline void
ledger_let_through(
    struct Ledger* l,
    struct LedgerKind* kind,
    uint32_t amount)
{
    kind->used_amount += amount;
    kind->ran = true;
    kind->units++;
    kind->forced += l->run_forced;
    if( l->prices )
        l->prices->now_ns += (uint64_t)amount * l->prices->ns_per_amount[kind - l->kind];
}

static inline void
ledger_refuse(
    struct Ledger* l,
    struct LedgerKind* kind)
{
    l->frame.refused++;
    kind->refused++;
}

/* `now_us`: the clock everything here is in, microseconds. */
static inline void
Ledger_Init(
    struct Ledger* l,
    uint64_t (*now_us)(void* ud),
    void* now_ud)
{
    assert(l);
    assert(now_us);
    memset(l, 0, sizeof(*l));
    l->now_us = now_us;
    l->now_ud = now_ud;
    l->clock_step_us = 1;
    l->reserve_min_us = 1000;
    l->reserve_us = 1000;
    l->gpu_bytes_per_ms = 480000;
    l->run_kind = LEDGER_NO_KIND;
    l->only = LEDGER_NO_KIND;
    for( int k = 0; k < LEDGER_KINDS_MAX; k++ )
    {
        l->kind[k].counted_amount = LEDGER_NO_LIMIT;
        l->kind[k].first_us = LEDGER_FIRST_US;
    }
}

/* The clock's step: 1 us natively, 5 or 100 in Chrome, 1000 in WebKit. Spins
 * for a few of them. A clock that stands still (a test's) has a step of 1. */
static inline uint32_t
Ledger_MeasureClockStep(struct Ledger const* l)
{
    uint64_t least = UINT64_MAX;
    uint64_t last;
    int changes = 0;

    assert(l);
    last = l->now_us(l->now_ud);
    for( int i = 0; i < 2000000 && changes < 5; i++ )
    {
        uint64_t const now = l->now_us(l->now_ud);
        if( now == last )
            continue;
        if( now - last < least )
            least = now - last;
        last = now;
        changes++;
    }
    return changes < 5 ? 1u : (uint32_t)least;
}

static inline void
Ledger_SetCounted(
    struct Ledger* l,
    bool counted)
{
    assert(l);
    l->counted = counted;
}

/* Settles where one reading in twenty is above it. */
static inline float
ledger_learned(
    float estimate,
    float reading)
{
    if( estimate <= 0.0f )
        return reading * 1.5f;
    return estimate * (reading > estimate ? 1.095f : 0.995f);
}

static inline uint32_t
ledger_cost(
    struct LedgerKind const* kind,
    uint32_t amount)
{
    float const us = kind->us_per_amount * (float)amount;
    if( kind->us_per_amount <= 0.0f )
        return kind->first_us;
    /* Past any frame: a cost, not an overflow. */
    return us > 1e9f ? 1000000000u : (uint32_t)(us + 0.5f);
}

/* `us` of `amount` ran: what it teaches. */
static inline void
ledger_learn(
    struct Ledger const* l,
    struct LedgerKind* kind,
    uint32_t us,
    uint32_t amount)
{
    float const shortest = (float)(LEDGER_CLOCK_STEPS * l->clock_step_us);
    float reading;

    kind->sum_us += (float)us;
    kind->sum_amount += (float)amount;
    if( kind->sum_us < shortest && !l->run_forced )
        return;
    reading = (kind->sum_us > shortest ? kind->sum_us : shortest) / kind->sum_amount;
    /* Let through against its estimate, and cheaper than that: the estimate
     * is what keeps it out, so it falls by halves. It would have few other
     * readings to fall by. */
    if( l->run_forced && reading < kind->us_per_amount )
        kind->us_per_amount = (kind->us_per_amount + reading) / 2.0f;
    else if( kind->sum_us >= shortest )
    {
        if( reading < kind->us_per_amount && kind->readings < LEDGER_EARLY )
            kind->us_per_amount -= (kind->us_per_amount - reading) / (float)(4u + kind->readings);
        else
            kind->us_per_amount = ledger_learned(kind->us_per_amount, reading);
        kind->readings += kind->readings < LEDGER_EARLY;
    }
    kind->sum_us = 0.0f;
    kind->sum_amount = 0.0f;
}

/* Read the clock: what ran since the last read is charged to its kind. */
static inline void
ledger_settle(struct Ledger* l)
{
    uint64_t const now = l->now_us(l->now_ud);
    if( l->run_amount > 0 )
    {
        uint32_t const us = now > l->clock_us ? (uint32_t)(now - l->clock_us) : 0u;
        l->frame.sliced_us += us;
        if( l->drawn && now > l->deadline_us )
            l->kept = false;
        ledger_learn(l, &l->kind[l->run_kind], us, l->run_amount);
    }
    l->run_amount = 0;
    l->run_forced = false;
    l->promised_us = 0;
    l->clock_us = now;
}

/* What the browser and the driver take after us cannot be read, only its
 * effect: the last frame kept its deadline and this one came a refresh late. */
static inline void
ledger_learn_reserve(
    struct Ledger* l,
    uint64_t interval_us)
{
    if( !l->display_paced || !l->kept || l->lengthened || interval_us > LEDGER_PAUSE_US )
        return;
    if( interval_us > l->period_us + l->period_us / 2 )
        l->reserve_us += l->period_us / 16;
    else if( l->reserve_us > l->reserve_min_us )
        l->reserve_us -= l->period_us / 2048;
    if( l->reserve_us > l->period_us / 3 )
        l->reserve_us = l->period_us / 3;
    if( l->reserve_us < l->reserve_min_us )
        l->reserve_us = l->reserve_min_us;
}

/* How long this frame may be with sliced work in it. */
static inline uint32_t
Ledger_LengthUs(struct Ledger const* l)
{
    assert(l);
    return l->slice_us > l->period_us ? l->slice_us : l->period_us;
}

/* A frame begins at `start_us`; frames are `period_us` apart. */
static inline void
Ledger_Open(
    struct Ledger* l,
    uint64_t start_us,
    uint32_t period_us)
{
    assert(l);
    assert(period_us > 0);
    if( l->period_us == period_us && start_us > l->start_us )
        ledger_learn_reserve(l, start_us - l->start_us);
    l->last = l->frame;
    memset(&l->frame, 0, sizeof(l->frame));
    l->left_over = false;
    for( int k = 0; k < LEDGER_KINDS_MAX; k++ )
    {
        struct LedgerKind* kind = &l->kind[k];
        l->left_over = l->left_over || kind->wanted;
        if( !kind->wanted || kind->ran )
            kind->idle_frames = 0;
        else if( kind->idle_frames < UINT16_MAX )
            kind->idle_frames++;
        kind->wanted = false;
        kind->ran = false;
        kind->used_amount = 0;
    }
    l->period_us = period_us;
    l->start_us = start_us;
    l->drawn_us = 0;
    l->deadline_us = start_us + Ledger_LengthUs(l) - l->reserve_us;
    l->clock_us = start_us;
    l->promised_us = 0;
    l->run_kind = LEDGER_NO_KIND;
    l->run_amount = 0;
    l->drawn = false;
    l->kept = false;
    l->lengthened = false;
    l->forced = false;
}

static inline uint32_t
Ledger_FloorUs(struct Ledger const* l)
{
    uint32_t floor_us;
    assert(l);
    if( l->holding )
        return Ledger_LengthUs(l) / 2;
    floor_us = Ledger_LengthUs(l) / LEDGER_FLOOR_DIV;
    return floor_us + floor_us * l->squeezed_frames / 32u;
}

/*
 * Where a frame ends for the sliced work: when the next one is due, and never past
 * the frame's own PACE, wherever the pacer has put the next one. A pacer behind its
 * time, or one that rounds, puts it later than the pace, and work that filled the gap
 * would be what keeps it behind.
 *
 * The game's cycle, 20 ms, is no display's pace: at that and at anything faster the
 * frame ends within a 60 Hz one, less a tenth for the unit that runs past what it was
 * to cost. A slower pace is a machine that needs all of its frame.
 *
 * And not before the WORK SLICE is over, by the same measure. 0, the next frame is wanted
 * at once, stays 0.
 */
static inline uint32_t
ledger_pace(uint32_t length_us)
{
    return length_us <= LEDGER_CYCLE_US && length_us > LEDGER_DISPLAY_US ? LEDGER_DISPLAY_US
                                                                         : length_us;
}

static inline uint64_t
Ledger_FrameEnd(
    struct Ledger const* l,
    uint64_t next_frame_us)
{
    uint64_t pace;
    uint64_t slice;
    uint64_t end;

    assert(l);
    if( next_frame_us == 0u )
        return 0u;
    pace = l->start_us + ledger_pace(l->period_us);
    slice = l->start_us + ledger_pace(l->slice_us);
    end = next_frame_us > pace ? pace : next_frame_us;
    return l->slice_us > 0u && end < slice ? slice : end;
}

/* The frame's own work is done and its picture made: the rest is the sliced
 * work's, until `next_frame_us`, when the next frame is due (0: at once, there
 * is nothing but the floor), or this one is to end before it (Ledger_FrameEnd). */
static inline void
Ledger_Drawn(
    struct Ledger* l,
    uint64_t next_frame_us)
{
    uint32_t const left_before = l->left_over;
    uint64_t floor_end;
    uint32_t floor_us;

    assert(l);
    assert(l->period_us > 0);
    l->drawn = true;
    if( l->counted )
        return;
    ledger_settle(l);
    l->run_kind = LEDGER_NO_KIND;
    l->drawn_us = l->clock_us;
    l->frame.own_us = (uint32_t)(l->clock_us - l->start_us) - l->frame.sliced_us;
    if( l->frame.own_us < LEDGER_PAUSE_US )
        l->own_us = ledger_learned(l->own_us, (float)l->frame.own_us);
    l->next_us = next_frame_us;
    l->spent = l->clock_us >= next_frame_us || l->holding;
    l->deadline_us = next_frame_us > l->reserve_us ? next_frame_us - l->reserve_us : 0;
    floor_us = Ledger_FloorUs(l);
    floor_end = l->clock_us + (floor_us > l->frame.sliced_us ? floor_us - l->frame.sliced_us : 0u);
    l->kept = l->deadline_us >= floor_end;
    l->frame.squeezed = !l->kept;
    l->lengthened = next_frame_us > l->start_us + l->period_us;
    if( l->kept )
        l->squeezed_frames = 0;
    else
    {
        l->deadline_us = floor_end;
        if( !left_before )
            l->squeezed_frames = 0;
        else if( l->squeezed_frames < LEDGER_SQUEEZED_MAX )
            l->squeezed_frames++;
    }
}

/* Before the picture: the floor, or half of it when the frame's own work is
 * expected to reach its end. */
static inline bool
ledger_fits_early(
    struct Ledger const* l,
    uint32_t cost)
{
    uint64_t const at = l->clock_us + l->promised_us + cost;
    uint32_t const sliced = l->frame.sliced_us + l->promised_us + cost;
    uint32_t const own_so_far = (uint32_t)(l->clock_us - l->start_us) - l->frame.sliced_us;
    uint32_t const own = (uint32_t)l->own_us;
    uint32_t const own_left = own > own_so_far ? own - own_so_far : 0u;
    uint32_t const floor_us = Ledger_LengthUs(l) / LEDGER_FLOOR_DIV;
    return sliced <= (at + own_left <= l->deadline_us ? floor_us : floor_us / 2u);
}

static inline bool
ledger_fits(
    struct Ledger const* l,
    uint32_t cost)
{
    if( !l->drawn )
        return ledger_fits_early(l, cost);
    return l->clock_us + l->promised_us + cost <= l->deadline_us;
}

static inline uint32_t
Ledger_GpuBytesPerFrame(struct Ledger const* l)
{
    assert(l);
    return (uint32_t)((uint64_t)l->gpu_bytes_per_ms * Ledger_LengthUs(l) / 1000u);
}

static inline bool
ledger_ask_counted(
    struct Ledger* l,
    struct LedgerKind* kind,
    uint32_t amount,
    bool begun)
{
    uint64_t const limit = (uint64_t)kind->counted_amount + (begun ? kind->counted_over : 0u);
    if( kind->counted_amount != LEDGER_NO_LIMIT && kind->used_amount >= limit )
    {
        ledger_refuse(l, kind);
        return false;
    }
    ledger_let_through(l, kind, amount);
    return true;
}

static inline bool
ledger_ask(
    struct Ledger* l,
    int k,
    uint32_t amount,
    uint32_t gpu_bytes,
    bool begun)
{
    struct LedgerKind* kind;
    uint32_t cost;

    assert(l);
    assert(k >= 0 && k < LEDGER_KINDS_MAX);
    assert(amount > 0);
    kind = &l->kind[k];
    kind->wanted = true;
    if( l->counted )
        return ledger_ask_counted(l, kind, amount, begun);
    cost = ledger_cost(kind, amount);
    if( l->run_kind != k || l->run_forced || l->promised_us + cost >= LEDGER_CLOCK_EVERY_US )
        ledger_settle(l);
    if( (!l->drawn && kind->late) || (l->only != LEDGER_NO_KIND && (k != l->only || kind->ran)) ||
        /* A piece larger than a frame's bytes still goes, alone. */
        (gpu_bytes > 0 && l->frame.gpu_bytes > 0 &&
         (uint64_t)l->frame.gpu_bytes + gpu_bytes > Ledger_GpuBytesPerFrame(l)) )
    {
        ledger_refuse(l, kind);
        return false;
    }
    if( !ledger_fits(l, cost) )
    {
        if( !l->drawn || l->forced || kind->idle_frames < LEDGER_STARVE_FRAMES )
        {
            ledger_refuse(l, kind);
            return false;
        }
        l->forced = true;
        l->run_forced = true;
    }
    l->run_kind = k;
    l->run_amount += amount;
    l->promised_us += cost;
    l->frame.gpu_bytes += gpu_bytes;
    ledger_let_through(l, kind, amount);
    return true;
}

/* May the next unit of `kind`, `amount` large and sending `gpu_bytes`, start
 * now? A yes is to be used at once. */
static inline bool
Ledger_Ask(
    struct Ledger* l,
    int kind,
    uint32_t amount,
    uint32_t gpu_bytes)
{
    return ledger_ask(l, kind, amount, gpu_bytes, false);
}

/* The same for the next unit of something already begun, which in counted mode
 * may run LedgerKind::counted_over past the frame's amount. */
static inline bool
Ledger_AskOn(
    struct Ledger* l,
    int kind,
    uint32_t amount,
    uint32_t gpu_bytes)
{
    return ledger_ask(l, kind, amount, gpu_bytes, true);
}

/* When the GPU will have taken `bytes` more, sent once `us` have passed. */
static inline uint64_t
ledger_gpu_after(
    struct Ledger const* l,
    uint64_t us,
    uint32_t bytes)
{
    uint64_t const from = l->gpu_us > us ? l->gpu_us : us;
    return from + (uint64_t)bytes * 1000u / l->gpu_bytes_per_ms;
}

/* What of `kind`, by its learned cost, ends surely in time: 0 to `most`. */
static inline uint32_t
ledger_room(
    struct Ledger const* l,
    struct LedgerKind const* kind,
    uint32_t least,
    uint32_t most,
    uint32_t gpu_bytes)
{
    uint64_t const at = l->clock_us + l->promised_us;
    uint64_t left;
    double amount;

    if( !l->drawn )
        return ledger_fits_early(l, ledger_cost(kind, least)) ? least : 0u;
    if( l->spent )
    {
        /* The next frame begins at once: the floor is the GPU's time too. */
        if( gpu_bytes > 0 &&
            ledger_gpu_after(l, at + ledger_cost(kind, least), gpu_bytes) > l->deadline_us )
            return 0u;
        left = l->deadline_us > at ? l->deadline_us - at : 0u;
    }
    else
    {
        uint64_t const until = l->next_us > at ? l->next_us - at : 0u;
        uint64_t sure = until / LEDGER_SURE;
        uint64_t const end = l->next_us > l->reserve_us ? l->next_us - l->reserve_us : 0u;
        /* One that cannot be cut has nothing smaller to try. */
        if( least == most )
        {
            uint32_t const waited = kind->idle_frames < 16u ? kind->idle_frames : 16u;
            uint64_t const tail = (Ledger_LengthUs(l) / LEDGER_TAIL_DIV) >> waited;
            if( until > tail )
                sure = until;
        }
        left = end > at ? end - at : 0u;
        left = sure < left ? sure : left;
        /* The next frame's draw waits for what the GPU has not taken yet. */
        if( gpu_bytes > 0 && l->frame.gpu_bytes > 0 &&
            ledger_gpu_after(l, at + ledger_cost(kind, least), gpu_bytes) > l->next_us )
            return 0u;
    }
    /* Never ran: its least, to learn from. */
    if( kind->us_per_amount <= 0.0f )
        return kind->first_us <= left ? least : 0u;
    amount = (double)left / (double)kind->us_per_amount;
    return amount >= (double)most ? most : (uint32_t)amount;
}

/* How much of `kind`, `least` to `most`, may run now, sending `gpu_bytes`; 0:
 * nothing (WORK THAT CAN BE CUT, above). The answer is to be used at once.
 * `least` == `most`: a unit that cannot be cut, held to the same. */
static inline uint32_t
Ledger_AskUpTo(
    struct Ledger* l,
    int k,
    uint32_t least,
    uint32_t most,
    uint32_t gpu_bytes)
{
    struct LedgerKind* kind;
    uint32_t amount;
    int fits;

    assert(l);
    assert(k >= 0 && k < LEDGER_KINDS_MAX);
    assert(least > 0);
    assert(most >= least);
    kind = &l->kind[k];
    kind->wanted = true;
    if( l->counted )
        return ledger_ask_counted(l, kind, most, false) ? most : 0u;
    /* What was promised is a guess too: read the clock before it weighs. */
    if( l->run_kind != k || l->run_forced ||
        l->promised_us + ledger_cost(kind, least) >= LEDGER_CLOCK_EVERY_US ||
        (l->promised_us > 0 &&
         l->clock_us + (uint64_t)LEDGER_SURE * LEDGER_CLOCK_EVERY_US * 2u > l->next_us) )
        ledger_settle(l);
    amount = 0u;
    fits = (l->drawn || !kind->late) && (l->only == LEDGER_NO_KIND || (k == l->only && !kind->ran)) &&
           (gpu_bytes == 0 || l->frame.gpu_bytes == 0 ||
            (uint64_t)l->frame.gpu_bytes + gpu_bytes <= Ledger_GpuBytesPerFrame(l));
    if( fits )
        amount = ledger_room(l, kind, least, most, gpu_bytes);
    if( fits && amount < least && l->drawn && !l->forced &&
        kind->idle_frames >= (l->spent ? LEDGER_STARVE_FRAMES : LEDGER_STARVE_LONG) )
    {
        amount = least;
        l->forced = true;
        l->run_forced = true;
    }
    if( amount < least )
    {
        ledger_refuse(l, kind);
        return 0u;
    }
    l->run_kind = k;
    l->run_amount += amount;
    l->promised_us += ledger_cost(kind, amount);
    l->frame.gpu_bytes += gpu_bytes;
    if( gpu_bytes > 0 )
        l->gpu_us = ledger_gpu_after(l, l->clock_us + l->promised_us, gpu_bytes);
    ledger_let_through(l, kind, amount);
    return amount;
}

/* The caller stops asking for now: what it runs next is not the last unit's. */
static inline void
Ledger_Done(struct Ledger* l)
{
    assert(l);
    if( l->counted || l->run_kind == LEDGER_NO_KIND )
        return;
    if( l->run_amount > 0 )
        ledger_settle(l);
    l->run_kind = LEDGER_NO_KIND;
}

/* Is there no time left for anything? For a caller about to begin a pass;
 * a unit asks for itself. */
static inline bool
Ledger_Over(struct Ledger* l)
{
    assert(l);
    if( l->counted )
        return false;
    ledger_settle(l);
    return !ledger_fits(l, 1u);
}

/* Until the deadline; 0 when it has passed, and in counted mode. */
static inline uint32_t
Ledger_LeftUs(struct Ledger const* l)
{
    uint64_t now;
    assert(l);
    if( l->counted )
        return 0u;
    now = l->now_us(l->now_ud);
    return now < l->deadline_us ? (uint32_t)(l->deadline_us - now) : 0u;
}

/* Until called with LEDGER_NO_KIND: `kind` alone may run, and one unit of it.
 * For a starved kind's turn before the others are asked in their order. */
static inline void
Ledger_Only(
    struct Ledger* l,
    int kind)
{
    assert(l);
    assert(kind < LEDGER_KINDS_MAX);
    l->only = kind;
}

/* The kind to ask first: refused the longest, for LEDGER_STARVE_FRAMES frames
 * or more, and not yet run in this one. LEDGER_NO_KIND: none. */
static inline int
Ledger_Starved(struct Ledger const* l)
{
    int starved = LEDGER_NO_KIND;
    assert(l);
    if( l->counted )
        return LEDGER_NO_KIND;
    for( int k = 0; k < LEDGER_KINDS_MAX; k++ )
    {
        struct LedgerKind const* kind = &l->kind[k];
        if( kind->ran || kind->idle_frames < LEDGER_STARVE_FRAMES )
            continue;
        if( starved == LEDGER_NO_KIND || kind->idle_frames > l->kind[starved].idle_frames )
            starved = k;
    }
    return starved;
}

#endif
