#include "clock/game_clock.h"

#include <assert.h>
#include <string.h>

void
GameClock_Init(struct GameClock* clock)
{
    assert(clock);
    memset(clock, 0, sizeof(*clock));
    clock->base = GAME_CLOCK_WALL;
    clock->speed = GAME_CLOCK_SPEED_REAL;
    clock->cycles_per_frame = 1;
}

void
GameClock_SetSource(
    struct GameClock* clock,
    enum GameClockSource source)
{
    assert(clock);
    /* CYCLES is WALL under a frame lock; STEP is the world's alone. */
    assert(source == GAME_CLOCK_WALL || source == GAME_CLOCK_VIRTUAL || source == GAME_CLOCK_RECORDED);
    assert(!clock->held);
    clock->base = source;
}

void
GameClock_Lock(
    struct GameClock* clock,
    enum GameClockLock reason,
    int on)
{
    assert(clock);
    assert(reason == GAME_CLOCK_LOCK_BOUNDED || reason == GAME_CLOCK_LOCK_PARTY || reason == GAME_CLOCK_LOCK_UNLOCKED);
    /* A party's lock step outlives the party: never released. */
    assert(on || reason != GAME_CLOCK_LOCK_PARTY);
    /* Under WALL a lock changes the source (to CYCLES): not while held. */
    assert(!clock->held || clock->base != GAME_CLOCK_WALL);
    if( on )
        clock->locks |= (unsigned)reason;
    else
        clock->locks &= ~(unsigned)reason;
}

void
GameClock_SetSpeed(
    struct GameClock* clock,
    int milli)
{
    assert(clock);
    assert(milli > 0);
    clock->speed = milli;
}

void
GameClock_SetCyclesPerFrame(
    struct GameClock* clock,
    int k)
{
    assert(clock);
    assert(k >= 1);
    assert(GAME_CLOCK_CYCLES_PER_TICK % k == 0);
    clock->cycles_per_frame = k;
}

void
GameClock_SetSeekCyclesPerFrame(
    struct GameClock* clock,
    int cycles)
{
    assert(clock);
    assert(cycles >= 0);
    assert(cycles <= GAME_CLOCK_SEEK_CYCLES_PER_FRAME_MAX);
    clock->seek_cycles_per_frame = cycles;
}

void
GameClock_SetWorldStep(
    struct GameClock* clock,
    int step_ms)
{
    assert(clock);
    assert(step_ms >= 0);
    clock->world_step_ms = step_ms;
}

void
GameClock_SetWorldStallCap(
    struct GameClock* clock,
    int cap_ms)
{
    assert(clock);
    assert(cap_ms >= 0);
    clock->world_stall_cap_ms = cap_ms;
}

void
GameClock_SetWorldWatched(
    struct GameClock* clock,
    int watched)
{
    assert(clock);
    clock->world_watched = watched != 0;
}

void
GameClock_Hold(
    struct GameClock* clock,
    int held)
{
    assert(clock);
    clock->held = held != 0;
}

void
GameClock_SetPacedNow(
    struct GameClock* clock,
    uint64_t ms)
{
    assert(clock);
    clock->paced_now = ms;
}

void
GameClock_SetVirtualNow(
    struct GameClock* clock,
    uint64_t ms)
{
    assert(clock);
    clock->virtual_now = ms;
}

void
GameClock_SetRecordedNow(
    struct GameClock* clock,
    uint64_t ms)
{
    assert(clock);
    clock->recorded_now = ms;
}

void
GameClock_SetAsleepTotal(
    struct GameClock* clock,
    uint64_t ms)
{
    assert(clock);
    if( ms > clock->asleep_total )
        clock->asleep_total = ms;
}

uint64_t
GameClock_AsleepTotalMs(struct GameClock const* clock)
{
    assert(clock);
    return clock->asleep_total;
}

enum GameClockSource
GameClock_Source(struct GameClock const* clock)
{
    assert(clock);
    if( clock->base == GAME_CLOCK_WALL && clock->locks != 0 )
        return GAME_CLOCK_CYCLES;
    return clock->base;
}

int
GameClock_FrameLocked(struct GameClock const* clock)
{
    assert(clock);
    return clock->locks != 0;
}

int
GameClock_Unlocked(struct GameClock const* clock)
{
    assert(clock);
    return (clock->locks & GAME_CLOCK_LOCK_UNLOCKED) != 0;
}

int
GameClock_Speed(struct GameClock const* clock)
{
    assert(clock);
    return clock->speed;
}

int
GameClock_CyclesPerFrame(struct GameClock const* clock)
{
    assert(clock);
    if( clock->locks != 0 && clock->seek_cycles_per_frame > 0 )
        return clock->seek_cycles_per_frame;
    return clock->cycles_per_frame;
}

int
GameClock_SeekCyclesPerFrame(struct GameClock const* clock)
{
    assert(clock);
    return clock->seek_cycles_per_frame;
}

int
GameClock_Held(struct GameClock const* clock)
{
    assert(clock);
    return clock->held;
}

uint64_t
GameClock_CyclesRun(struct GameClock const* clock)
{
    assert(clock);
    return clock->cycles_run;
}

uint64_t
GameClock_GameMs(struct GameClock const* clock)
{
    assert(clock);
    return clock->frame.game_ms;
}

struct GameClockWorld const*
GameClock_World(struct GameClock const* clock)
{
    assert(clock);
    return &clock->world;
}

uint64_t
GameClock_WorldMs(struct GameClock const* clock)
{
    assert(clock);
    return clock->world.ms;
}

void
GameClock_NoteCyclesRun(
    struct GameClock* clock,
    int cycles)
{
    assert(clock);
    assert(cycles >= 0);
    clock->cycles_run += (uint64_t)cycles;
}

/*
 * The frame clock: a frame-locked run's time is 20 ms for every frame that
 * ran a logic cycle (a boot frame, a held one moves it not at all); outside
 * a lock it follows the wall's steps. A run locked from its first frame
 * starts at 1000 ms; one that locks later carries on from where the wall had
 * it, and one released carries on by the wall's steps, so it never runs
 * backwards or jumps. Kept every frame, whatever the source.
 */
static void
game_clock_frame_clock(
    struct GameClock* clock,
    uint64_t wall_ms)
{
    int const locked = clock->locks != 0;

    if( !clock->frame_started )
    {
        clock->frame_started = 1;
        clock->frame_clock_ms = locked ? GAME_CLOCK_LOCKED_ORIGIN_MS : wall_ms;
    }
    else if( locked )
    {
        if( clock->cycles_run != clock->frame_cycles_seen )
            clock->frame_clock_ms += GAME_CLOCK_CYCLE_MS;
    }
    else if( wall_ms > clock->frame_wall_last )
        clock->frame_clock_ms += wall_ms - clock->frame_wall_last;
    clock->frame_wall_last = wall_ms;
    clock->frame_cycles_seen = clock->cycles_run;
}

static uint64_t
game_clock_reading(
    struct GameClock const* clock,
    enum GameClockSource source)
{
    switch( source )
    {
    case GAME_CLOCK_RECORDED:
        return clock->recorded_now;
    case GAME_CLOCK_VIRTUAL:
        return clock->virtual_now;
    case GAME_CLOCK_CYCLES:
        return clock->frame_clock_ms;
    case GAME_CLOCK_WALL:
    case GAME_CLOCK_STEP:
        break;
    }
    return clock->paced_now;
}

/*
 * Game time: the source's steps, added up. Continuous across a change of
 * source (the frame of the change adds nothing) and of speed (only the time
 * since the last frame is scaled); a reading that went back is no time. The
 * speed reaches WALL only: a cycle-clocked frame's time is its cycles', so a
 * replay switched from 4x to Unlocked cannot carry its 4x into the unlocked
 * clock (20261207-215900.bin, tick 304). At k cycles a frame the result is
 * stretched by k about the first reading: a frame is k x 20 ms of game time.
 */
static uint64_t
game_clock_game_ms(
    struct GameClock* clock,
    enum GameClockSource source)
{
    uint64_t const reading = game_clock_reading(clock, source);
    uint64_t const k = (uint64_t)clock->cycles_per_frame;

    if( !clock->game_started )
    {
        clock->game_started = 1;
        clock->game_base = reading;
        clock->stretch_origin = reading;
    }
    else if( source == clock->game_source_last && reading > clock->game_reading_last )
    {
        uint64_t const step = reading - clock->game_reading_last;

        if( source == GAME_CLOCK_WALL && clock->speed != GAME_CLOCK_SPEED_REAL )
        {
            uint64_t const scaled = step * (uint64_t)clock->speed + clock->game_carry;
            clock->game_base += scaled / GAME_CLOCK_SPEED_REAL;
            clock->game_carry = scaled % GAME_CLOCK_SPEED_REAL;
        }
        else
            clock->game_base += step;
    }
    clock->game_source_last = source;
    clock->game_reading_last = reading;
    if( k == 1 )
        return clock->game_base;
    return clock->stretch_origin + (clock->game_base - clock->stretch_origin) * k;
}

/* The world's rules, in order (game_clock.h). */
static void
game_clock_world(
    struct GameClock* clock,
    enum GameClockSource source,
    uint64_t wall_ms)
{
    uint64_t const k = (uint64_t)clock->cycles_per_frame;
    int const locked = clock->locks != 0;
    uint64_t step = 0;
    int stepped;
    enum GameClockSource rule;

    if( !clock->world_started )
    {
        clock->world_started = 1;
        clock->world.ms = wall_ms;
        clock->world_wall_last = wall_ms;
        clock->world_virtual_last = clock->virtual_now;
    }
    if( source == GAME_CLOCK_VIRTUAL )
    {
        if( clock->virtual_now > clock->world_virtual_last )
            step = (clock->virtual_now - clock->world_virtual_last) * k;
        stepped = clock->virtual_now != clock->world_virtual_last;
        rule = GAME_CLOCK_VIRTUAL;
    }
    else if( clock->world_watched )
    {
        if( clock->world_step_ms > 0 )
        {
            step = (uint64_t)clock->world_step_ms;
            rule = GAME_CLOCK_STEP;
        }
        else if( !locked )
        {
            step = wall_ms > clock->world_wall_last ? wall_ms - clock->world_wall_last : 0;
            rule = GAME_CLOCK_WALL;
        }
        else if( clock->locks & GAME_CLOCK_LOCK_UNLOCKED )
        {
            step = clock->cycles_run != clock->world_cycles_last ? GAME_CLOCK_CYCLE_MS : 0;
            rule = GAME_CLOCK_CYCLES;
        }
        else
        {
            step = GAME_CLOCK_CYCLE_MS;
            rule = GAME_CLOCK_CYCLES;
        }
        stepped = step != 0 || rule == GAME_CLOCK_STEP;
        step *= k;
    }
    else if( locked || clock->speed != GAME_CLOCK_SPEED_REAL )
    {
        step = (clock->cycles_run - clock->world_cycles_last) * GAME_CLOCK_CYCLE_MS;
        stepped = step != 0;
        rule = GAME_CLOCK_CYCLES;
    }
    else if( clock->world_step_ms > 0 )
    {
        step = (uint64_t)clock->world_step_ms * k;
        stepped = 1;
        rule = GAME_CLOCK_STEP;
    }
    else
    {
        step = wall_ms > clock->world_wall_last ? wall_ms - clock->world_wall_last : 0;
        if( clock->world_stall_cap_ms > 0 && step > (uint64_t)clock->world_stall_cap_ms )
            step = (uint64_t)clock->world_stall_cap_ms;
        stepped = 1;
        rule = GAME_CLOCK_WALL;
    }
    clock->world.ms += step;
    clock->world.stepped = stepped;
    clock->world.source = rule;
    clock->world_wall_last = wall_ms;
    clock->world_cycles_last = clock->cycles_run;
    clock->world_virtual_last = clock->virtual_now;
}

struct GameClockFrame
GameClock_BeginFrame(
    struct GameClock* clock,
    uint64_t wall_ms)
{
    assert(clock);
    enum GameClockSource const source = GameClock_Source(clock);

    game_clock_frame_clock(clock, wall_ms);
    clock->frame.wall_ms = wall_ms;
    clock->frame.frame_ms = source == GAME_CLOCK_RECORDED  ? clock->recorded_now
                            : source == GAME_CLOCK_VIRTUAL ? clock->virtual_now
                                                           : clock->frame_clock_ms;
    clock->frame.game_ms = game_clock_game_ms(clock, source);
    clock->frame.cycles_due = clock->locks == 0 || clock->held ? 0 : GameClock_CyclesPerFrame(clock);
    game_clock_world(clock, source, wall_ms);
    return clock->frame;
}
