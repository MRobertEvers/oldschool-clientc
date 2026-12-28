/*
 * The work slice's steps (work_steps.h) with the ledger they are for, on machines of a
 * clock the test moves: links with nothing but libc.
 */
#include "ledger/ledger.h"
#include "ledger/ledger_kinds.h"
#include "ledger/work_steps.h"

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

enum
{
    /* A display of 120 Hz, and what this machine takes: a frame's own work, an area
     * change's until the zones round the player are there, and the rest of it. */
    PERIOD = 8333,
    OWN_US = 2000,
    BLANK_US = 1000,
    NEAR_US = 100000,
    FAR_US = 100000,
};

struct Machine
{
    uint64_t us;
    struct Ledger ledger;
    struct WorkSteps steps;
    struct WorkSliceRule rule;
    /* Times as slow as this one, in tenths, and how far a frame's own work strays, in
     * hundredths. */
    uint32_t slow;
    uint32_t strays;
    uint32_t seed;
    /* What is left of an area change's work, and what a read is still to bring. */
    int64_t near_left;
    int64_t far_left;
    int reads;
    /* What the last change came to. */
    uint64_t t_near;
    uint64_t t_whole;
    uint32_t longest;
    bool box;
    /* How often a frame's length became another between two changes. */
    int turns;
    uint32_t length;
};

static uint64_t
machine_now(void* ud)
{
    return ((struct Machine*)ud)->us;
}

static uint32_t
machine_random(struct Machine* m)
{
    m->seed = m->seed * 1664525u + 1013904223u;
    return m->seed >> 8;
}

static void
machine_start(
    struct Machine* m,
    uint32_t slow,
    struct WorkSliceRule rule)
{
    *m = (struct Machine){ .us = 1000000, .slow = slow, .seed = 7, .rule = rule, .strays = 10 };
    Ledger_Init(&m->ledger, machine_now, m);
    WorkSteps_Init(&m->steps);
}

/* Nine units in ten are small, and most of the work is in the tenth. */
static uint32_t
machine_unit(struct Machine* m)
{
    return (machine_random(m) % 10u == 0u ? 700u : 40u) * m->slow / 10u;
}

static void
machine_frame(struct Machine* m)
{
    uint64_t const begin = m->us;
    bool const awaited = m->near_left > 0 || (WorkSteps_Boxed(&m->steps) && m->far_left > 0);
    uint32_t const own = (awaited ? BLANK_US : OWN_US) * m->slow / 10u;
    uint32_t const stray = own * m->strays / 100u;
    bool ran = false;

    m->ledger.holding = awaited;
    m->ledger.slice_us = WorkSteps_LengthUs(&m->steps, &m->rule);
    if( !m->steps.changing )
    {
        m->turns += m->length != 0u && m->ledger.slice_us != m->length;
        m->length = m->ledger.slice_us;
    }
    Ledger_Open(&m->ledger, begin, PERIOD);
    m->us += own - stray + (stray > 0u ? machine_random(m) % (2u * stray) : 0u);
    Ledger_Drawn(&m->ledger, Ledger_FrameEnd(&m->ledger, begin + PERIOD > m->us ? begin + PERIOD : m->us));
    if( m->reads > 0 )
        m->reads--;
    while( m->reads == 0 && m->near_left + m->far_left > 0 &&
           Ledger_Ask(&m->ledger, LEDGER_BUILD, 1, 0) )
    {
        uint32_t const us = machine_unit(m);

        ran = true;
        m->us += us;
        if( m->near_left > 0 )
        {
            m->near_left = m->near_left > us ? m->near_left - us : 0;
            if( m->near_left == 0 )
            {
                WorkSteps_Near(&m->steps, m->ledger.frame.sliced_us);
                m->t_near = m->us;
            }
        }
        else
            m->far_left = m->far_left > us ? m->far_left - us : 0;
    }
    Ledger_Done(&m->ledger);
    if( m->steps.changing && m->near_left == 0 &&
        (m->far_left == 0 || !WorkSteps_Boxed(&m->steps)) )
        WorkSteps_ChangeEnd(&m->steps);
    if( ran && m->us - begin > m->longest )
        m->longest = (uint32_t)(m->us - begin);
    if( m->us < begin + PERIOD )
        m->us = begin + PERIOD;
    WorkSteps_Frame(&m->steps, &m->rule,
        &(struct WorkStepsFrame){
            .took_us = (uint32_t)(m->us - begin),
            .own_us = m->ledger.frame.own_us,
            .sliced_us = m->ledger.frame.sliced_us,
            .drew = !awaited,
            .left_over = m->ledger.frame.refused > 0,
        });
}

static void
machine_frames(
    struct Machine* m,
    int frames)
{
    for( int f = 0; f < frames; f++ )
        machine_frame(m);
}

/* An area change of `tenths` of the usual work, to its end. */
static void
machine_change(
    struct Machine* m,
    uint32_t tenths,
    int reads)
{
    uint64_t const begin = m->us;

    m->near_left = (int64_t)NEAR_US * m->slow / 10 * tenths / 10;
    m->far_left = (int64_t)FAR_US * m->slow / 10 * tenths / 10;
    m->reads = reads;
    m->longest = 0;
    m->box = false;
    WorkSteps_Change(&m->steps, &m->rule);
    while( m->near_left + m->far_left > 0 )
    {
        machine_frame(m);
        m->box = m->box || WorkSteps_Boxed(&m->steps);
    }
    m->t_near -= begin;
    m->t_whole = m->us - begin;
    CHECK(!WorkSteps_Boxed(&m->steps), "the box goes with the change");
}

static void
test_what_a_machine_settles_on(void)
{
    /* Slow in tenths, the frames a second it works at between changes and for one, the
     * box, and the longest a change after the first may take to show. */
    static struct
    {
        uint32_t slow;
        int fps;
        int change_fps;
        bool box;
        uint32_t near_ms;
    } const cases[] = {
        { 10, 50, 50, false, 300 },
        { 40, 50, 30, false, 1000 },
        { 100, 30, 12, true, 4000 },
        { 400, 12, 12, true, 20000 },
    };

    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct Machine m;

        machine_start(&m, cases[i].slow, WorkSliceRule_Default());
        CHECK(WorkSteps_LengthUs(&m.steps, &m.rule) == 20000, "it begins at the first step");
        machine_frames(&m, 100);
        machine_change(&m, 10, 0);
        machine_frames(&m, 600);
        m.turns = 0;
        for( int change = 0; change < 6; change++ )
        {
            machine_change(&m, 10, 0);
            CHECK(m.box == cases[i].box, "x%u, change %d: box %d", cases[i].slow, change, m.box);
            CHECK(
                m.steps.change_step == m.rule.step_count ||
                    m.rule.step_fps[m.steps.change_step] == cases[i].change_fps,
                "x%u, change %d: step %d", cases[i].slow, change, m.steps.change_step);
            CHECK(
                m.box || m.t_near <= cases[i].near_ms * 1000u,
                "x%u: near after %u us", cases[i].slow, (unsigned)m.t_near);
            CHECK(
                !m.box || m.t_whole <= cases[i].near_ms * 1000u,
                "x%u: whole after %u us", cases[i].slow, (unsigned)m.t_whole);
            machine_frames(&m, 300);
            CHECK(
                WorkSteps_LengthUs(&m.steps, &m.rule) == 1000000u / (uint32_t)cases[i].fps,
                "x%u, after change %d: %u us", cases[i].slow, change,
                WorkSteps_LengthUs(&m.steps, &m.rule));
        }
        CHECK(m.turns == 0, "x%u: its frames stay as long, %d turns", cases[i].slow, m.turns);
    }
}

static void
test_it_comes_back(void)
{
    struct Machine m;

    machine_start(&m, 100, WorkSliceRule_Default());
    machine_frames(&m, 100);
    for( int change = 0; change < 6; change++ )
    {
        machine_change(&m, 10, 0);
        machine_frames(&m, 50);
    }
    CHECK(m.box, "slow, it has the box");
    CHECK(WorkSteps_LengthUs(&m.steps, &m.rule) == 33333, "and longer frames");
    /* What slowed it is over. */
    m.slow = 10;
    machine_frames(&m, 32 + WORK_STEPS_UP);
    CHECK(WorkSteps_LengthUs(&m.steps, &m.rule) == 20000, "short frames again");
    for( int change = 0; change < 4; change++ )
        machine_change(&m, 10, 0);
    CHECK(!m.box, "and no box");
    CHECK(m.steps.change_step == 0, "at the first step: %d", m.steps.change_step);
}

/* A frame that drew nothing says nothing of what one that draws takes. */
static void
test_a_frame_that_did_not_draw(void)
{
    struct Machine m;

    machine_start(&m, 100, WorkSliceRule_Default());
    machine_frames(&m, 100);
    CHECK(WorkSteps_LengthUs(&m.steps, &m.rule) == 33333, "slow, its frames are longer");
    for( int f = 0; f < 1000; f++ )
        WorkSteps_Frame(&m.steps, &m.rule, &(struct WorkStepsFrame){ .took_us = PERIOD, .own_us = 200 });
    CHECK(WorkSteps_LengthUs(&m.steps, &m.rule) == 33333, "and as long after many that only polled");
}

/* On the edge between two steps: its own work takes just what the first step leaves it, a
 * little more or less from frame to frame, and in the second case as much as decides it for
 * longer than what is asked for (`slower`: each half of 150 frames). */
static void
test_a_machine_on_the_edge(void)
{
    for( int waves = 0; waves < 2; waves++ )
    {
        struct Machine m;
        int most = 0;

        machine_start(&m, 56, WorkSliceRule_Default());
        m.strays = 15;
        for( int f = 0; f < 2000; f++ )
        {
            if( waves )
                m.slow = f / 150 % 2 ? 70 : 35;
            machine_frame(&m);
        }
        /* Down, and an up after 40, 80, 160 ... frames and the down after it. */
        for( int need = WORK_STEPS_UP, f = 0; f < 2000; f += need, need *= 2 )
            most += 2;
        CHECK(m.turns <= (waves ? most : 1), "%d turns in 2000 frames, waves %d", m.turns, waves);
        CHECK(!waves || m.turns >= 2, "it was on both sides");
    }
}

static void
test_another_list_and_no_bar(void)
{
    struct WorkSliceRule rule = WorkSliceRule_Default();
    struct Machine m;
    bool seen[4] = { false };

    CHECK(WorkSliceRule_ReadSteps(&rule, "60,40,25,10"), "a list of four");
    rule.loading_bar = 0;
    for( uint32_t slow = 10; slow <= 400; slow = slow * 5 / 4 )
    {
        machine_start(&m, slow, rule);
        machine_frames(&m, 200);
        for( int change = 0; change < 3; change++ )
        {
            uint32_t length;

            machine_change(&m, 10, 0);
            CHECK(!m.box, "x%u: no box without the bar", slow);
            machine_frames(&m, 100);
            length = WorkSteps_LengthUs(&m.steps, &m.rule);
            for( int step = 0; step < 4; step++ )
                seen[step] = seen[step] || length == 1000000u / (uint32_t)rule.step_fps[step];
        }
    }
    for( int step = 0; step < 4; step++ )
        CHECK(seen[step], "a machine works at %d frames a second", rule.step_fps[step]);
    /* One number: no steps, and with the bar the box alone. */
    for( int bar = 0; bar < 2; bar++ )
    {
        CHECK(WorkSliceRule_ReadSteps(&rule, "50"), "one number");
        rule.loading_bar = bar;
        machine_start(&m, 400, rule);
        machine_frames(&m, 100);
        machine_change(&m, 10, 0);
        CHECK(m.turns == 0 && m.length == 20000, "one length, %d turns", m.turns);
        CHECK(m.box == (bar != 0), "the box if there is a bar: %d", m.box);
    }
}

/* What an area change waits for besides its work is not the frame's length's fault. */
static void
test_a_read_moves_no_step(void)
{
    struct Machine m;

    machine_start(&m, 10, WorkSliceRule_Default());
    machine_frames(&m, 100);
    for( int change = 0; change < 3; change++ )
    {
        machine_change(&m, 10, 600);
        CHECK(!m.box && m.steps.change_step == 0, "five seconds of reads, step %d", m.steps.change_step);
    }
    CHECK(m.steps.near_us < 2 * NEAR_US, "nor is it its work: %u us", m.steps.near_us);
}

/* One heavy place among others gives no other place the box. */
static void
test_a_heavy_place(void)
{
    struct Machine m;

    machine_start(&m, 40, WorkSliceRule_Default());
    machine_frames(&m, 100);
    for( int change = 0; change < 12; change++ )
    {
        machine_change(&m, change % 4 == 3 ? 40 : 10, 0);
        CHECK(change % 4 == 3 || !m.box, "change %d", change);
        machine_frames(&m, 100);
    }
}

int
main(void)
{
    test_what_a_machine_settles_on();
    test_it_comes_back();
    test_a_frame_that_did_not_draw();
    test_a_machine_on_the_edge();
    test_another_list_and_no_bar();
    test_a_read_moves_no_step();
    test_a_heavy_place();
    printf("work_steps_test: %d checks, %d failures\n", checks, failures);
    return failures != 0;
}
