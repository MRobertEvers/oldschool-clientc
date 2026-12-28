/*
 * The frame ledger alone (ledger.h), on a clock the test moves: links with
 * nothing but libc.
 */
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        checks++;                                                                                  \
        if( !(cond) )                                                                              \
        {                                                                                          \
            failures++;                                                                            \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                            \
            printf(__VA_ARGS__);                                                                   \
            printf("\n");                                                                          \
        }                                                                                          \
    } while( 0 )

static int checks;
static int failures;

struct Clock
{
    uint64_t us;
    uint64_t step;
    int reads;
};

static uint64_t
clock_now(void* ud)
{
    struct Clock* clock = ud;
    clock->reads++;
    return clock->us / clock->step * clock->step;
}

enum
{
    PERIOD = 16667,
};

static void
start(
    struct Ledger* l,
    struct Clock* clock,
    uint64_t step)
{
    clock->us = 1000000;
    clock->step = step;
    clock->reads = 0;
    Ledger_Init(l, clock_now, clock);
}

/* One frame: `own_us` of its own work, then units of `kind` until refused.
 * How many ran. */
static int
frame(
    struct Ledger* l,
    struct Clock* clock,
    uint32_t own_us,
    int kind,
    uint32_t amount,
    uint32_t unit_us)
{
    uint64_t const begin = clock->us;
    int units = 0;
    Ledger_Open(l, begin, PERIOD);
    clock->us += own_us;
    Ledger_Drawn(l, begin + PERIOD);
    while( units < 10000 && Ledger_Ask(l, kind, amount, 0) )
    {
        clock->us += unit_us;
        units++;
    }
    Ledger_Done(l);
    if( clock->us < begin + PERIOD )
        clock->us = begin + PERIOD;
    return units;
}

static void
test_fills_a_frame_and_no_more(void)
{
    struct Ledger l;
    struct Clock clock;
    int units = 0;
    uint64_t end = 0;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
        units = frame(&l, &clock, 3000, LEDGER_BAKE, 100, 200);
    /* 16,667 less 1,000 kept back less 3,000 of its own: 12,667 at 200. */
    CHECK(units >= 58 && units <= 63, "a frame is filled: %d units", units);
    Ledger_Open(&l, clock.us, PERIOD);
    clock.us += 3000;
    Ledger_Drawn(&l, clock.us - 3000 + PERIOD);
    while( Ledger_Ask(&l, LEDGER_BAKE, 100, 0) )
        clock.us += 200;
    end = clock.us - l.start_us;
    CHECK(end <= PERIOD - 1000 + 20, "and ends at its deadline: %llu", (unsigned long long)end);
    CHECK(!l.frame.squeezed, "it was not squeezed");
}

static void
test_cost_is_by_amount(void)
{
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    for( int f = 0; f < 200; f++ )
        frame(&l, &clock, 1000, LEDGER_UPLOAD, 256, 512);
    CHECK(
        l.kind[LEDGER_UPLOAD].us_per_amount > 1.9f && l.kind[LEDGER_UPLOAD].us_per_amount < 2.4f,
        "2 us a KB: %f",
        (double)l.kind[LEDGER_UPLOAD].us_per_amount);
    Ledger_Open(&l, clock.us, PERIOD);
    clock.us += 14000;
    Ledger_Drawn(&l, l.start_us + PERIOD);
    /* 1,667 us are left before the deadline (the floor, 2,083, reaches 16,083). */
    CHECK(!Ledger_Ask(&l, LEDGER_UPLOAD, 2000, 0), "4 ms do not fit");
    CHECK(Ledger_Ask(&l, LEDGER_UPLOAD, 256, 0), "half a ms does");
}

static void
test_a_refusal_is_the_kinds(void)
{
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
    {
        frame(&l, &clock, 1000, LEDGER_BUILD, 1, 6000);
        frame(&l, &clock, 1000, LEDGER_FREE, 64, 50);
    }
    Ledger_Open(&l, clock.us, PERIOD);
    clock.us += 12000;
    Ledger_Drawn(&l, l.start_us + PERIOD);
    CHECK(!Ledger_Ask(&l, LEDGER_BUILD, 1, 0), "a 6 ms unit does not fit");
    CHECK(Ledger_Ask(&l, LEDGER_FREE, 64, 0), "the next kind's does");
}

static void
test_one_floor(void)
{
    struct Ledger l;
    struct Clock clock;
    uint64_t drawn;
    uint32_t const floor_us = PERIOD / LEDGER_FLOOR_DIV;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
    {
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
        frame(&l, &clock, 1000, LEDGER_FREE, 64, 100);
    }
    /* A frame that is over already: two kinds share one floor. */
    Ledger_Open(&l, clock.us, PERIOD);
    clock.us += 30000;
    Ledger_Drawn(&l, l.start_us + PERIOD);
    CHECK(l.frame.squeezed, "nothing was left");
    drawn = clock.us;
    for( int i = 0; i < 9 && Ledger_Ask(&l, LEDGER_BAKE, 100, 0); i++ )
        clock.us += 100;
    while( Ledger_Ask(&l, LEDGER_FREE, 64, 0) )
        clock.us += 100;
    CHECK(
        clock.us - drawn <= floor_us + 20,
        "one floor in all: %llu",
        (unsigned long long)(clock.us - drawn));
    CHECK(
        clock.us - drawn >= floor_us - 220,
        "all of it: %llu",
        (unsigned long long)(clock.us - drawn));
}

static void
test_the_floor_grows_while_squeezed(void)
{
    struct Ledger l;
    struct Clock clock;
    int first;
    int last = 0;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    first = frame(&l, &clock, 30000, LEDGER_BAKE, 100, 100);
    for( int f = 0; f < 80; f++ )
        last = frame(&l, &clock, 30000, LEDGER_BAKE, 100, 100);
    CHECK(first >= 18 && first <= 21, "one floor at first: %d", first);
    CHECK(last >= 56 && last <= 63, "three times it in the end: %d", last);
    frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    CHECK(l.squeezed_frames == 0, "a frame with room ends it");
}

static void
test_holding_gives_half_the_period(void)
{
    struct Ledger l;
    struct Clock clock;
    int units;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    l.holding = true;
    units = frame(&l, &clock, 30000, LEDGER_BAKE, 100, 100);
    CHECK(units >= 80 && units <= 84, "behind the loading box: %d", units);
}

static void
test_starved_is_first_then_forced(void)
{
    struct Ledger l;
    struct Clock clock;
    int waited = 0;

    start(&l, &clock, 1);
    frame(&l, &clock, 1000, LEDGER_BUILD, 1, 40000);
    /* 40 ms a unit: it fits in no frame. */
    for( ;; waited++ )
    {
        bool ran;
        Ledger_Open(&l, clock.us, PERIOD);
        clock.us += 1000;
        Ledger_Drawn(&l, l.start_us + PERIOD);
        if( waited == LEDGER_STARVE_FRAMES )
            CHECK(Ledger_Starved(&l) == LEDGER_BUILD, "it is asked first: %d", Ledger_Starved(&l));
        else
            CHECK(Ledger_Starved(&l) == LEDGER_NO_KIND, "not yet, frame %d", waited);
        ran = Ledger_Ask(&l, LEDGER_BUILD, 1, 0);
        if( ran )
        {
            clock.us += 40000;
            CHECK(!Ledger_Ask(&l, LEDGER_BUILD, 1, 0), "one a frame");
        }
        Ledger_Done(&l);
        clock.us += PERIOD;
        if( ran || waited > 20 )
            break;
    }
    CHECK(waited == LEDGER_STARVE_FRAMES, "let through after %d frames", waited);
}

/* One reading far too high keeps a kind out; let through, it is back within a
 * few of those. */
static void
test_a_wrong_estimate_is_forgotten(void)
{
    struct Ledger l;
    struct Clock clock;
    int frames = 0;

    start(&l, &clock, 1);
    for( int f = 0; f < 60; f++ )
        frame(&l, &clock, 1000, LEDGER_UPLOAD, 256, 200);
    l.kind[LEDGER_UPLOAD].us_per_amount = 400.0f; /* 100 ms a piece */
    while( frame(&l, &clock, 1000, LEDGER_UPLOAD, 256, 200) < 10 && frames < 1000 )
        frames++;
    CHECK(frames < 60, "back in after %d frames", frames);
}

static void
test_only(void)
{
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    Ledger_Open(&l, clock.us, PERIOD);
    Ledger_Drawn(&l, l.start_us + PERIOD);
    Ledger_Only(&l, LEDGER_LAND);
    CHECK(!Ledger_Ask(&l, LEDGER_BAKE, 1, 0), "another kind waits");
    CHECK(Ledger_Ask(&l, LEDGER_LAND, 1, 0), "the starved one runs");
    CHECK(!Ledger_Ask(&l, LEDGER_LAND, 1, 0), "once");
    Ledger_Only(&l, LEDGER_NO_KIND);
    CHECK(
        Ledger_Ask(&l, LEDGER_BAKE, 1, 0) && Ledger_Ask(&l, LEDGER_LAND, 1, 0), "then all as ever");
}

static void
test_before_the_picture(void)
{
    struct Ledger l;
    struct Clock clock;
    int units;

    start(&l, &clock, 1);
    l.kind[LEDGER_BAKE].late = true;
    for( int f = 0; f < 200; f++ )
        frame(&l, &clock, 4000, LEDGER_SOUND, 1, 100);
    Ledger_Open(&l, clock.us, PERIOD);
    CHECK(!Ledger_Ask(&l, LEDGER_BAKE, 100, 0), "the bake waits for the picture");
    for( units = 0; Ledger_Ask(&l, LEDGER_SOUND, 1, 0); units++ )
        clock.us += 100;
    CHECK(units >= 18 && units <= 21, "a sound does not, up to a floor: %d", units);
    Ledger_Done(&l);
    clock.us += 4000;
    Ledger_Drawn(&l, l.start_us + PERIOD);
    CHECK(
        l.frame.own_us >= 4000 && l.frame.own_us < 4100, "own work without it: %u", l.frame.own_us);

    /* A frame whose own work is expected to fill it: half a floor. */
    for( int f = 0; f < 400; f++ )
        frame(&l, &clock, 16000, LEDGER_SOUND, 1, 100);
    Ledger_Open(&l, clock.us, PERIOD);
    for( units = 0; Ledger_Ask(&l, LEDGER_SOUND, 1, 0); units++ )
        clock.us += 100;
    CHECK(units >= 8 && units <= 11, "half a floor: %d", units);
}

static void
test_gpu_bytes(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t sent = 0;

    start(&l, &clock, 1);
    CHECK(
        (l.period_us = PERIOD, Ledger_GpuBytesPerFrame(&l)) == 8000160u,
        "480 MB a second at 60 Hz");
    CHECK((l.period_us = 6944, Ledger_GpuBytesPerFrame(&l)) == 3333120u, "and at 144");
    Ledger_Open(&l, clock.us, 6944);
    Ledger_Drawn(&l, l.start_us + 6944);
    while( Ledger_Ask(&l, LEDGER_UPLOAD, 256, 262144) )
    {
        sent += 262144;
        clock.us += 10;
    }
    CHECK(
        sent <= 3333120u && sent > 3333120u - 262144u, "pieces up to the frame's bytes: %u", sent);
    CHECK(Ledger_Ask(&l, LEDGER_BAKE, 1, 0), "work with no bytes goes on");
    Ledger_Open(&l, clock.us, 6944);
    Ledger_Drawn(&l, l.start_us + 6944);
    CHECK(Ledger_Ask(&l, LEDGER_UPLOAD, 9000, 9000000), "one piece larger than that goes alone");
    CHECK(!Ledger_Ask(&l, LEDGER_UPLOAD, 1, 1024), "and nothing after it");
}

static void
test_the_reserve_is_learned(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t top;

    start(&l, &clock, 1);
    l.display_paced = true;
    for( int f = 0; f < 4; f++ )
    {
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
        clock.us += PERIOD; /* the next refresh was missed although we kept to our part */
    }
    top = l.reserve_us;
    CHECK(top > 3000 && top <= PERIOD / 3, "more is kept back: %u", top);
    for( int f = 0; f < 2000; f++ )
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    CHECK(l.reserve_us == l.reserve_min_us, "and given back: %u", l.reserve_us);
    /* A frame of our own that ran over teaches nothing, nor does a pause. */
    frame(&l, &clock, 40000, LEDGER_BAKE, 100, 100);
    frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    clock.us += 3000000;
    frame(&l, &clock, 1000, LEDGER_BAKE, 100, 100);
    CHECK(l.reserve_us == l.reserve_min_us, "nothing learned: %u", l.reserve_us);
}

static void
test_a_coarse_clock(void)
{
    struct Ledger l;
    struct Clock clock;
    float us;

    start(&l, &clock, 1000);
    l.clock_step_us = 1000;
    for( int f = 0; f < 400; f++ )
        frame(&l, &clock, 1000, LEDGER_BAKE, 100, 130);
    us = l.kind[LEDGER_BAKE].us_per_amount;
    CHECK(us > 1.2f && us < 1.9f, "1.3 us a vertex on a 1 ms clock: %f", (double)us);
}

static void
test_few_clock_reads(void)
{
    struct Ledger l;
    struct Clock clock;
    int units = 0;

    start(&l, &clock, 1);
    for( int f = 0; f < 200; f++ )
        frame(&l, &clock, 1000, LEDGER_LAND, 1, 1);
    clock.reads = 0;
    units = frame(&l, &clock, 1000, LEDGER_LAND, 1, 1);
    CHECK(units > 3000, "small units: %d", units);
    CHECK(clock.reads < units / 100, "are not each timed: %d reads", clock.reads);
}

static void
test_counted(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t used = 0;
    int runs = 0;

    start(&l, &clock, 1);
    Ledger_SetCounted(&l, true);
    l.kind[LEDGER_BAKE].counted_amount = 1000;
    l.kind[LEDGER_BAKE].counted_over = 500;
    clock.reads = 0;
    for( int f = 0; f < 2; f++ )
    {
        Ledger_Open(&l, 5, PERIOD);
        CHECK(Ledger_Ask(&l, LEDGER_FREE, 1000000, 0), "a kind with no count is not limited");
        Ledger_Drawn(&l, 0);
        for( used = 0; Ledger_Ask(&l, LEDGER_BAKE, 300, 0); used += 300 )
            ;
        CHECK(used == 1200, "a unit starts while any of the amount is left: %u", used);
        for( ; Ledger_AskOn(&l, LEDGER_BAKE, 100, 1u << 30); used += 100 )
            runs++;
        CHECK(used == 1500, "one already begun may run over: %u", used);
        Ledger_Done(&l);
    }
    CHECK(runs == 6, "the same every frame: %d", runs);
    CHECK(clock.reads == 0, "no clock is read: %d", clock.reads);
    CHECK(Ledger_Starved(&l) == LEDGER_NO_KIND, "and nothing is starved");
}

/* A frame's end is the pace's, whenever the pacer has the next one begin. */
/* A client that draws faster than a work slice: a frame with work in it is as long as the
 * slice, at a slice's rates; one without, or whose work is done, is not. */
static void
test_a_work_slice(void)
{
    static uint32_t const cases[][3] = {
        /* The pace, when the next is due, and the end, with a slice of 20 ms. */
        { 8333,  8333,  15000 },
        { 6944,  9000,  15000 },
        { 16667, 16667, 15000 },
        { 20000, 20000, 15000 },
        { 33333, 33333, 33333 },
        /* Uncapped: due as soon as it is drawn. */
        { 20000, 4000,  15000 },
    };
    struct Ledger l;
    struct Clock clock;
    int run = 0;

    start(&l, &clock, 1);
    l.slice_us = 20000;
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        clock.us += 100000;
        Ledger_Open(&l, clock.us, cases[i][0]);
        CHECK(
            Ledger_FrameEnd(&l, clock.us + cases[i][1]) == clock.us + cases[i][2],
            "a pace of %u, the next due after %u, a slice of 20000",
            cases[i][0],
            cases[i][1]);
        CHECK(Ledger_FrameEnd(&l, 0) == 0, "due at once");
    }
    /* The floor and the GPU's bytes are of a frame that long. */
    Ledger_Open(&l, clock.us, 8333);
    CHECK(Ledger_FloorUs(&l) == 20000 / LEDGER_FLOOR_DIV, "the floor of the slice");
    CHECK(Ledger_GpuBytesPerFrame(&l) == l.gpu_bytes_per_ms * 20u, "its GPU bytes");
    l.slice_us = 0;
    CHECK(Ledger_FloorUs(&l) == 8333 / LEDGER_FLOOR_DIV, "and without one, of the period");

    /* 4 ms of its own: at 8.3 ms a unit of 4 fits no frame, in a slice two do. */
    for( int sliced = 0; sliced < 2; sliced++ )
    {
        start(&l, &clock, 1);
        l.slice_us = sliced ? 20000 : 0;
        l.kind[LEDGER_BUILD].us_per_amount = 4000.0f;
        run = 0;
        for( int f = 0; f < 4; f++ )
        {
            uint64_t const begin = clock.us;

            Ledger_Open(&l, begin, 8333);
            clock.us += 4000;
            Ledger_Drawn(&l, Ledger_FrameEnd(&l, begin + 8333));
            while( Ledger_Ask(&l, LEDGER_BUILD, 1, 0) )
            {
                clock.us += 4000;
                run++;
            }
            Ledger_Done(&l);
            CHECK(clock.us - begin <= 15000, "never past the slice");
            if( clock.us < begin + 8333 )
                clock.us = begin + 8333;
        }
        CHECK(run == (sliced ? 8 : 0), "%d units in four frames, sliced %d", run, sliced);
    }

    /* On a display, a frame lengthened by work is no refresh lost: the reserve stays. */
    start(&l, &clock, 1);
    l.slice_us = 20000;
    l.display_paced = true;
    for( int f = 0; f < 50; f++ )
    {
        Ledger_Open(&l, clock.us, 8333);
        clock.us += 3000;
        Ledger_Drawn(&l, Ledger_FrameEnd(&l, l.start_us + 8333));
        clock.us = l.start_us + 16667;
    }
    CHECK(l.reserve_us == l.reserve_min_us, "the reserve is not taught by it: %u", l.reserve_us);
}

/* Units that cannot be cut, on a machine ten times as slow: one in ten takes 7 ms, more
 * than a frame has left, and the others next to nothing. What they are learned to cost keeps
 * them out, until one is let through and it falls. They get half of the room all the same. */
static void
test_a_few_large_units_keep_no_small_ones_out(void)
{
    struct Ledger l;
    struct Clock clock;
    uint64_t room = 0;
    uint64_t sliced = 0;
    uint32_t seed = 1;
    int none = 0;

    start(&l, &clock, 1);
    l.slice_us = 20000;
    for( int f = 0; f < 3000; f++ )
    {
        uint64_t const begin = clock.us;
        uint64_t const end = begin + 15000;
        int units = 0;

        Ledger_Open(&l, begin, 8333);
        clock.us += 10000;
        room += end - clock.us;
        Ledger_Drawn(&l, end);
        while( Ledger_Ask(&l, LEDGER_BUILD, 1, 0) )
        {
            seed = seed * 1664525u + 1013904223u;
            clock.us += (seed >> 8) % 10u == 0u ? 7000 : 300;
            units++;
        }
        Ledger_Done(&l);
        sliced += clock.us - begin - 10000;
        none = units > 0 ? 0 : none + 1;
        CHECK(none <= LEDGER_STARVE_FRAMES, "nothing ran for %d frames", none);
        if( clock.us < end )
            clock.us = end;
    }
    CHECK(sliced * 5u > room * 2u, "%u us of %u", (unsigned)sliced, (unsigned)room);
}

/* A phone: frames of 50 ms, 22 of them its own work and now and then 36, and a unit that
 * cannot be cut (a GPU buffer), of 0.6 ms but for one in ten of 5, and the first of 16:
 * learned to cost what the slow ones do. Eight times that is more than any frame has left:
 * no two frames in a row are without one all the same, once the first is forgotten. */
static void
test_a_long_frame_has_room_for_an_uncut_unit(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t seed = 3;
    int none = 0;
    int late = 0;

    start(&l, &clock, 1);
    l.slice_us = 33333;
    for( int f = 0; f < 600; f++ )
    {
        uint64_t const begin = clock.us;
        int units = 0;

        Ledger_Open(&l, begin, 50000);
        clock.us += f == 0 ? 5000 : f % 3 ? 22000 : 36000;
        Ledger_Drawn(&l, begin + 50000);
        while( Ledger_AskUpTo(&l, LEDGER_BUFFER, 1, 1, 0) )
        {
            seed = seed * 1664525u + 1013904223u;
            clock.us += f == 0 && units == 0 ? 16000 : (seed >> 8) % 10u == 0u ? 5000 : 600;
            units++;
        }
        Ledger_Done(&l);
        none = units > 0 ? 0 : none + 1;
        CHECK(f < 8 || none < 2, "frame %d is the second without one", f);
        late += clock.us > begin + 50000;
        if( clock.us < begin + 50000 )
            clock.us = begin + 50000;
    }
    CHECK(l.kind[LEDGER_BUFFER].us_per_amount > 3500.0f, "it is learned to be a long one");
    CHECK(late == 0, "%d frames were late", late);
}

/* The same phone where the unit takes 2 ms and one in ten 18: learned to cost more than half
 * of what is left. Every frame has room for some all the same, and only one in a hundred is late. */
static void
test_a_dear_uncut_unit_is_made_in_every_frame(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t seed = 5;
    int made = 0;
    int none = 0;
    int late = 0;

    start(&l, &clock, 1);
    l.slice_us = 33333;
    for( int f = 0; f < 600; f++ )
    {
        uint64_t const begin = clock.us;
        int units = 0;

        Ledger_Open(&l, begin, 50000);
        clock.us += 22000;
        Ledger_Drawn(&l, begin + 50000);
        while( Ledger_AskUpTo(&l, LEDGER_BUFFER, 1, 1, 0) )
        {
            seed = seed * 1664525u + 1013904223u;
            clock.us += (seed >> 8) % 10u == 0u ? 18000 : 2000;
            units++;
        }
        Ledger_Done(&l);
        if( f >= 100 )
        {
            made += units;
            none += units == 0;
            late += clock.us > begin + 50000;
        }
        if( clock.us < begin + 50000 )
            clock.us = begin + 50000;
    }
    CHECK(l.kind[LEDGER_BUFFER].us_per_amount > 12000.0f, "it is learned to be a dear one");
    CHECK(none < 25, "%d frames of 500 made none", none);
    CHECK(made > 1500, "%d in 500 frames", made);
    CHECK(late < 10, "%d frames of 500 were late", late);
}

static void
test_a_frame_ends_at_its_pace(void)
{
    /* The pace, when the next is due after the frame's start, and the end. */
    static uint32_t const cases[][3] = {
        { 6944,  6944,  6944  },
        { 7000,  9000,  7000  },
        { 8000,  7600,  7600  },
        { 8000,  12000, 8000  },
        { 15000, 15500, 15000 },
        { 16667, 16667, 15000 },
        { 20000, 20000, 15000 },
        { 20000, 9000,  9000  },
        { 33333, 33333, 33333 },
        { 33333, 40000, 33333 },
    };
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        clock.us += 100000;
        Ledger_Open(&l, clock.us, cases[i][0]);
        CHECK(
            Ledger_FrameEnd(&l, clock.us + cases[i][1]) == clock.us + cases[i][2],
            "a pace of %u, the next due after %u",
            cases[i][0],
            cases[i][1]);
        CHECK(Ledger_FrameEnd(&l, 0) == 0, "due at once");
    }
    /* A pacer that puts each next frame 2 ms late: no frame's work is why. */
    for( int f = 0; f < 200; f++ )
    {
        uint64_t const begin = clock.us;

        Ledger_Open(&l, begin, 7000);
        clock.us += 3500;
        Ledger_Drawn(&l, Ledger_FrameEnd(&l, begin + 9000));
        while( Ledger_Ask(&l, LEDGER_BAKE, 100, 0) )
            clock.us += 90;
        Ledger_Done(&l);
        CHECK(
            clock.us <= begin + 7000, "it ends within the pace: %u", (unsigned)(clock.us - begin));
        clock.us = begin + 9000;
    }
}

static uint64_t
priced_now(void* ud)
{
    return ((struct LedgerPrices*)ud)->now_ns / 1000u;
}

/* A clock that the units themselves move on: a frame fills up, refuses, and lets a
 * starved kind through as over a real one, and the same way every time. */
static void
test_priced(void)
{
    uint32_t first_run[3] = { 0 };

    for( int run = 0; run < 2; run++ )
    {
        struct LedgerPrices prices = { .now_ns = 5000000 };
        struct Ledger l;
        int most = 0;

        prices.ns_per_amount[LEDGER_SMALL] = 100000;
        prices.ns_per_amount[LEDGER_BUILD] = 40000000;
        Ledger_Init(&l, priced_now, &prices);
        l.prices = &prices;
        for( int f = 0; f < 60; f++ )
        {
            uint64_t const begin = priced_now(&prices);
            int units = 0;

            Ledger_Open(&l, begin, PERIOD);
            prices.now_ns += 4000u * 1000u;
            Ledger_Drawn(&l, begin + PERIOD);
            (void)Ledger_Ask(&l, LEDGER_BUILD, 1, 0);
            for( ; units < 10000 && Ledger_Ask(&l, LEDGER_SMALL, 1, 0); )
                units++;
            Ledger_Done(&l);
            most = units > most ? units : most;
            if( priced_now(&prices) < begin + PERIOD )
                prices.now_ns = (begin + PERIOD) * 1000u;
        }
        CHECK(most > 50 && most <= 127, "a frame of 0.1 ms units: %d", most);
        CHECK(l.kind[LEDGER_SMALL].refused >= 55, "each full frame refuses: %u", l.kind[LEDGER_SMALL].refused);
        CHECK(l.kind[LEDGER_BUILD].forced > 0, "one that fits in no frame is let through");
        if( run == 0 )
        {
            first_run[0] = l.kind[LEDGER_SMALL].units;
            first_run[1] = l.kind[LEDGER_BUILD].forced;
            first_run[2] = l.kind[LEDGER_BUILD].refused;
        }
        CHECK(first_run[0] == l.kind[LEDGER_SMALL].units && first_run[1] == l.kind[LEDGER_BUILD].forced &&
                  first_run[2] == l.kind[LEDGER_BUILD].refused,
            "the same again");
    }
}

static void
test_the_clocks_step(void)
{
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    CHECK(Ledger_MeasureClockStep(&l) == 1, "a clock that stands still");
}

/* A frame of work that can be cut, each unit `cost` us an amount; what the
 * k-th unit costs besides is `odd` times as much. Returns the amount done. */
static uint32_t
cut_frame(
    struct Ledger* l,
    struct Clock* clock,
    uint32_t own_us,
    uint32_t cost,
    int odd_unit,
    uint32_t odd,
    uint32_t* last)
{
    uint64_t const begin = clock->us;
    uint32_t done = 0;
    uint32_t n;
    int unit = 0;

    Ledger_Open(l, begin, PERIOD);
    clock->us += own_us;
    Ledger_Drawn(l, begin + PERIOD);
    while( (n = Ledger_AskUpTo(l, LEDGER_LAND, 2, 64, 0)) )
    {
        CHECK(n >= 2 && n <= 64, "between least and most: %u", n);
        clock->us += (uint64_t)n * cost * (unit++ == odd_unit ? odd : 1u);
        done += n;
        *last = n;
    }
    Ledger_Done(l);
    return done;
}

static void
test_work_that_can_be_cut(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t last = 0;
    uint32_t done;
    uint64_t begin;

    start(&l, &clock, 1);
    for( int i = 0; i < 200; i++ )
        (void)cut_frame(&l, &clock, 1000, 40, -1, 1, &last);
    begin = clock.us;
    done = cut_frame(&l, &clock, 1000, 40, -1, 1, &last);
    CHECK(done * 40 > PERIOD / 2, "most of the frame is used: %u", done);
    CHECK(clock.us < begin + PERIOD, "and it ends in time");
    CHECK(last < 16, "the units get smaller towards its end: %u", last);
    /* Any one unit that takes several times as long still ends in it. */
    for( int odd = 0; odd < 12; odd++ )
    {
        begin = clock.us;
        (void)cut_frame(&l, &clock, 1000, 40, odd, 6, &last);
        CHECK(clock.us <= begin + PERIOD, "unit %d six times as long: %d us over", odd,
            (int)(clock.us - begin - PERIOD));
    }
    /* No room: an on-time frame gives nothing, a late one the floor. */
    begin = clock.us;
    done = cut_frame(&l, &clock, PERIOD - 700, 40, -1, 1, &last);
    CHECK(done == 0, "no floor when it would make the frame late: %u", done);
    done = cut_frame(&l, &clock, PERIOD + 700, 40, -1, 1, &last);
    CHECK(done > 0 && done * 40 <= PERIOD, "the floor in a frame that is late anyway: %u", done);
}

static void
test_cut_work_is_starved_no_longer_than_it_says(void)
{
    struct Ledger l;
    struct Clock clock;
    uint32_t last = 0;
    int frames = 0;

    start(&l, &clock, 1);
    for( int i = 0; i < 50; i++ )
        (void)cut_frame(&l, &clock, 1000, 40, -1, 1, &last);
    while( cut_frame(&l, &clock, PERIOD - 500, 40, -1, 1, &last) == 0 && frames < 100 )
        frames++;
    CHECK(frames == LEDGER_STARVE_LONG, "in a frame on time after %d", frames);
    CHECK(last == 2, "its least: %u", last);
    /* A unit larger than any floor: in a late frame, sooner. */
    l.kind[LEDGER_LAND].us_per_amount = 5000.0f;
    frames = 0;
    while( cut_frame(&l, &clock, PERIOD + 500, 5000, -1, 1, &last) == 0 && frames < 100 )
        frames++;
    CHECK(frames == LEDGER_STARVE_FRAMES, "in a late one after %d", frames);
}

static void
test_cut_work_counted_and_by_bytes(void)
{
    struct Ledger l;
    struct Clock clock;

    start(&l, &clock, 1);
    l.gpu_bytes_per_ms = 60000;
    Ledger_Open(&l, clock.us, PERIOD);
    Ledger_Drawn(&l, clock.us + PERIOD);
    CHECK(Ledger_AskUpTo(&l, LEDGER_UPLOAD, 1, 1, 900000) == 1, "a frame's bytes");
    CHECK(Ledger_AskUpTo(&l, LEDGER_UPLOAD, 1, 1, 900000) == 0, "and no more");
    CHECK(Ledger_AskUpTo(&l, LEDGER_LAND, 1, 5, 0) == 1, "of a kind that never ran, the least");
    Ledger_Done(&l);
    /* 60 KB a ms: what is sent late in a frame would not be taken in time. */
    clock.us += PERIOD;
    Ledger_Open(&l, clock.us, PERIOD);
    Ledger_Drawn(&l, clock.us + PERIOD);
    CHECK(Ledger_AskUpTo(&l, LEDGER_UPLOAD, 1, 1, 300000) == 1, "5 ms of the GPU's time");
    clock.us += 10000;
    CHECK(Ledger_AskUpTo(&l, LEDGER_UPLOAD, 1, 1, 420000) == 0, "7 ms with 6.7 left");
    Ledger_Done(&l);
    Ledger_SetCounted(&l, true);
    l.kind[LEDGER_LAND].counted_amount = 100;
    Ledger_Open(&l, clock.us, PERIOD);
    Ledger_Drawn(&l, 0);
    CHECK(Ledger_AskUpTo(&l, LEDGER_LAND, 1, 64, 0) == 64, "counted: the most");
    CHECK(Ledger_AskUpTo(&l, LEDGER_LAND, 1, 64, 0) == 64, "while any is left");
    CHECK(Ledger_AskUpTo(&l, LEDGER_LAND, 1, 64, 0) == 0, "then nothing");
}

int
main(void)
{
    test_fills_a_frame_and_no_more();
    test_cost_is_by_amount();
    test_a_refusal_is_the_kinds();
    test_one_floor();
    test_the_floor_grows_while_squeezed();
    test_holding_gives_half_the_period();
    test_starved_is_first_then_forced();
    test_a_wrong_estimate_is_forgotten();
    test_only();
    test_before_the_picture();
    test_gpu_bytes();
    test_the_reserve_is_learned();
    test_a_coarse_clock();
    test_few_clock_reads();
    test_counted();
    test_a_frame_ends_at_its_pace();
    test_a_work_slice();
    test_a_few_large_units_keep_no_small_ones_out();
    test_a_long_frame_has_room_for_an_uncut_unit();
    test_a_dear_uncut_unit_is_made_in_every_frame();
    test_priced();
    test_the_clocks_step();
    test_work_that_can_be_cut();
    test_cut_work_is_starved_no_longer_than_it_says();
    test_cut_work_counted_and_by_bytes();
    printf("ledger_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
