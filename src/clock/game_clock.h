#ifndef CLOCK_GAME_CLOCK_H
#define CLOCK_GAME_CLOCK_H

/*
 * THE GAME CLOCK (docs/archive/2026-12/GAME_CLOCK.md): the one place the client decides what
 * time it is in the game.
 *
 * One `struct GameClock`, owned by the host (MainHost::clock) and configured
 * by it at boot from the knobs it reads (TORIRS_LOGIC_CYCLES_PER_FRAME,
 * TORIRS_EMBED_CLOCK_MS, TORIRS_MAX_FRAMES, --unlocked, --replay-speed). It
 * keeps no file-scope state and reads no environment: everything it knows is
 * in the struct, so a test makes as many as it likes.
 *
 * Every frame the host hands it the wall clock (and the reading of whatever
 * external source is in force: the pacer's estimate, the content test's
 * virtual clock, a command recording's timestamp) and gets back the frame's
 * times. Every reader of game time asks the clock:
 *
 *   game_ms    App_RunOnce's `now`: the app's timers, the link watch, the ink,
 *              the logic accumulator. Monotonic; continuous across a change
 *              of source or speed.
 *   frame_ms   what the frame's input and the command bus are stamped with
 *              (unscaled: the source's own reading).
 *   world      what a transport's world ticks on (GameClock_World): the embed
 *              server's 600 ms schedule, a replay's playhead.
 *
 * THE SOURCE. Exactly one is in force for a frame:
 *
 *   WALL      real time x speed (1000 = real time), read off the pacer's
 *             estimate of the wall clock.
 *   CYCLES    frame-locked (TORIRS_MAX_FRAMES, a party host, the unlocked
 *             clock): 20 ms for every frame that ran a logic cycle. Speed
 *             does not reach it.
 *   VIRTUAL   the content test's clock (20 ms a frame, may hold).
 *   RECORDED  a command recording's own timestamps (TORIRS_CMD_REPLAY).
 *   STEP      TORIRS_EMBED_CLOCK_MS: a WORLD source only (see below).
 *
 * The host names the base source (WALL, VIRTUAL, RECORDED); any frame lock
 * turns WALL into CYCLES. The lock has three independent reasons because
 * they are released independently: a replay's unlock comes and goes, a
 * bounded run's lock is for the run, a party host's is never released.
 * VIRTUAL and RECORDED runs may be frame-locked too (a quest run sets
 * TORIRS_MAX_FRAMES): their frames then pay k cycles while their time stays
 * the test's or the recording's.
 *
 * THE WORLD a transport ticks on is advanced once a frame, by the first rule
 * that applies:
 *
 *   VIRTUAL source        the virtual clock's steps x k
 *   watched (a TORIRS_DRIVE_ON_DEMAND client's world, GameClock_SetWorldWatched):
 *                         the step a frame (TORIRS_EMBED_CLOCK_MS), else
 *                         20 ms a frame while frame-locked (20 ms a frame that
 *                         ran a cycle while unlocked), else the wall; x k
 *   frame-locked, or a speed other than real time
 *                         the cycles run x 20 ms
 *   a world step          TORIRS_EMBED_CLOCK_MS x k a frame (STEP)
 *   otherwise             the wall, each frame's step capped by the stall cap
 *                         (a replay's: a stall is not recorded time)
 *
 * Only its steps mean anything (the embed server schedules on deltas, the
 * replay advances by them); `stepped` says whether this frame moved it.
 *
 * ASLEEP is not a source: it is how long, in total, the platform has put the
 * client away -- the machine asleep, the page or app hidden
 * (PlatformWindow_AsleepMs). The host hands it over each frame and the link
 * watch reads it to tell a session that came back from sleep. No game time is
 * made from it.
 */

#include <stdint.h>

/** One logic cycle; 30 of them are one 600 ms server tick. */
#define GAME_CLOCK_CYCLE_MS 20
#define GAME_CLOCK_CYCLES_PER_TICK 30
/** Speed, in thousandths of real time. */
#define GAME_CLOCK_SPEED_REAL 1000
/** A frame-locked run that starts locked starts its CYCLES clock here (the
 *  content test's virtual clock's origin). */
#define GAME_CLOCK_LOCKED_ORIGIN_MS 1000
/** The most a seek may pay a frame: ten server ticks. */
#define GAME_CLOCK_SEEK_CYCLES_PER_FRAME_MAX 300

enum GameClockSource
{
    GAME_CLOCK_WALL = 0,
    GAME_CLOCK_CYCLES,
    GAME_CLOCK_STEP,
    GAME_CLOCK_VIRTUAL,
    GAME_CLOCK_RECORDED,
};

/** Why frames are locked (pay k cycles each, whatever the wall says). */
enum GameClockLock
{
    /** TORIRS_MAX_FRAMES: a bounded run, from boot. */
    GAME_CLOCK_LOCK_BOUNDED = 1 << 0,
    /** A party host (api.drive.party_host): engaged at run time, never
     *  released -- the world has stepped 20 ms a frame since, and the wall
     *  may be behind it. */
    GAME_CLOCK_LOCK_PARTY = 1 << 1,
    /** The unlocked clock (--unlocked, a replay's unlock or seek): no frame
     *  cap either (the pacing part is main/'s). */
    GAME_CLOCK_LOCK_UNLOCKED = 1 << 2,
};

struct GameClockFrame
{
    /** PlatformWindow_Ticks64 at the frame's start: pacing, profiling,
     *  telemetry ONLY -- never game logic. */
    uint64_t wall_ms;
    /** The frame's input and command-bus stamp: the source's own reading
     *  (the frame clock outside VIRTUAL and RECORDED). */
    uint64_t frame_ms;
    /** The frame's game time: monotonic, never goes back. */
    uint64_t game_ms;
    /** Logic cycles this frame pays when frame-locked (k, or the seek's;
     *  0 when held); 0 when not locked: the accumulator pays from game_ms. */
    int cycles_due;
};

struct GameClockWorld
{
    uint64_t ms;
    /** This frame moved it (a party's READY counts these frames). */
    int stepped;
    /** The rule that moved it: WALL, CYCLES, STEP or VIRTUAL. */
    enum GameClockSource source;
};

/* The fields are the clock's own: read them through the functions below. */
struct GameClock
{
    /* configuration */
    enum GameClockSource base;
    unsigned locks;
    int speed;
    int cycles_per_frame;
    int seek_cycles_per_frame;
    int world_step_ms;
    int world_stall_cap_ms;
    int world_watched;
    int held;

    /* the external sources' readings, set before BeginFrame */
    uint64_t paced_now;
    uint64_t virtual_now;
    uint64_t recorded_now;
    /* the platform's asleep total, its highest reading */
    uint64_t asleep_total;

    uint64_t cycles_run;

    /* the frame clock (frame_ms outside VIRTUAL and RECORDED; CYCLES' reading) */
    int frame_started;
    uint64_t frame_clock_ms;
    uint64_t frame_wall_last;
    uint64_t frame_cycles_seen;

    /* game time */
    int game_started;
    enum GameClockSource game_source_last;
    uint64_t game_reading_last;
    uint64_t game_base;
    uint64_t game_carry;
    uint64_t stretch_origin;
    struct GameClockFrame frame;

    /* the world */
    int world_started;
    struct GameClockWorld world;
    uint64_t world_wall_last;
    uint64_t world_cycles_last;
    uint64_t world_virtual_last;
};

void
GameClock_Init(struct GameClock* clock);

/* ---- configuration (the host's) ---------------------------------------- */

/** The base source: WALL (the default), VIRTUAL or RECORDED. CYCLES is not
 *  set: it is WALL under a frame lock (GameClock_Lock). Not while held. */
void
GameClock_SetSource(
    struct GameClock* clock,
    enum GameClockSource source);

/** Engage (`on` != 0) or release a frame-lock reason. PARTY is never
 *  released. */
void
GameClock_Lock(
    struct GameClock* clock,
    enum GameClockLock reason,
    int on);

/** Thousandths of real time; moves WALL only. A replay's speed limit. */
void
GameClock_SetSpeed(
    struct GameClock* clock,
    int milli);

/** k (TORIRS_LOGIC_CYCLES_PER_FRAME): a frame-locked frame pays k cycles and
 *  is k x 20 ms of game time. Must divide 30. */
void
GameClock_SetCyclesPerFrame(
    struct GameClock* clock,
    int k);

/** A replay seek's cycles a frame while frame-locked, in place of k for what
 *  a frame PAYS (0 puts k back). Game time keeps k's stretch. */
void
GameClock_SetSeekCyclesPerFrame(
    struct GameClock* clock,
    int cycles);

/** TORIRS_EMBED_CLOCK_MS: the world steps this many ms a frame (x k) when
 *  nothing above it in the world's rules applies. 0 = none. */
void
GameClock_SetWorldStep(
    struct GameClock* clock,
    int step_ms);

/** The most one frame's WALL step moves the world (a replay's 1000 ms: a
 *  stall is not recorded time). 0 = no cap. */
void
GameClock_SetWorldStallCap(
    struct GameClock* clock,
    int cap_ms);

/** A watched client's world (TORIRS_DRIVE_ON_DEMAND=1): its own rule. */
void
GameClock_SetWorldWatched(
    struct GameClock* clock,
    int watched);

/** HELD (the content test did not step its virtual clock this frame): a
 *  frame-locked frame pays no cycle. Set every frame by the content test. */
void
GameClock_Hold(
    struct GameClock* clock,
    int held);

/* ---- per frame ---------------------------------------------------------- */

/** The pacer's estimate of the wall clock: WALL's reading. */
void
GameClock_SetPacedNow(
    struct GameClock* clock,
    uint64_t ms);

/** The content test's virtual clock: VIRTUAL's reading. */
void
GameClock_SetVirtualNow(
    struct GameClock* clock,
    uint64_t ms);

/** A command recording's timestamp: RECORDED's reading. */
void
GameClock_SetRecordedNow(
    struct GameClock* clock,
    uint64_t ms);

/** The platform's running total of time the client was put away
 *  (PlatformWindow_AsleepMs). A reading lower than an earlier one is the
 *  noise of two clocks read a moment apart, and is not kept. */
void
GameClock_SetAsleepTotal(
    struct GameClock* clock,
    uint64_t ms);

struct GameClockFrame
GameClock_BeginFrame(
    struct GameClock* clock,
    uint64_t wall_ms);

/** The logic cycles that ran (after the settle fence: a cycle owed to the
 *  next frame is counted when it runs there). */
void
GameClock_NoteCyclesRun(
    struct GameClock* clock,
    int cycles);

/* ---- readers ------------------------------------------------------------ */

/** The source in force (WALL becomes CYCLES under a frame lock). */
enum GameClockSource
GameClock_Source(struct GameClock const* clock);

int
GameClock_FrameLocked(struct GameClock const* clock);

/** The unlocked clock is set (GAME_CLOCK_LOCK_UNLOCKED). */
int
GameClock_Unlocked(struct GameClock const* clock);

int
GameClock_Speed(struct GameClock const* clock);

/** What a frame-locked frame pays: the seek's cycles while one is set, k
 *  otherwise. */
int
GameClock_CyclesPerFrame(struct GameClock const* clock);

int
GameClock_SeekCyclesPerFrame(struct GameClock const* clock);

int
GameClock_Held(struct GameClock const* clock);

uint64_t
GameClock_CyclesRun(struct GameClock const* clock);

/** The last BeginFrame's game time. */
uint64_t
GameClock_GameMs(struct GameClock const* clock);

/** The world as the last BeginFrame left it. */
struct GameClockWorld const*
GameClock_World(struct GameClock const* clock);

uint64_t
GameClock_WorldMs(struct GameClock const* clock);

/** The asleep total (GameClock_SetAsleepTotal): only the difference of two
 *  readings means anything. 0 on a lane that cannot tell. */
uint64_t
GameClock_AsleepTotalMs(struct GameClock const* clock);

#endif
