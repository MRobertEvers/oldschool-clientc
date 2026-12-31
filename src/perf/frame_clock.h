#ifndef SRC_PERF_FRAME_CLOCK_H
#define SRC_PERF_FRAME_CLOCK_H

/*
 * Five things the frame loop counts off the wall clock or off its own
 * frames, each its own struct because each is its own decision:
 *
 * The step: how many fixed logic cycles a frame runs. The frame's elapsed
 * time goes into an accumulator; whole cycles are paid out of it and the
 * remainder is carried, so the rate is exactly one cycle per cycle length
 * however fast or slow frames arrive. A stall is clamped to the catch-up
 * bound and what it lost is dropped rather than owed. The clamped elapsed
 * time is kept as the frame's length: the movers interpolate it, the logic
 * steps whole cycles out of it, and the ink and afterimage advance by it. A
 * frame-locked run pays a set number of cycles instead and empties the
 * accumulator; cycles paid and not run are handed back -- to the accumulator,
 * or, on a frame-locked run, owed to the next frame-locked frame, which pays
 * them on top of its own.
 *
 * The serials: logic cycles run since boot (the reference loopCycle every
 * blink, rotation and debounce reads), frames run since boot (what "this
 * frame" means to the pacing), and the time of the last frame that reached
 * the link watch. Each only counts up or is set by its one writer.
 *
 * The fps window: frames drawn in the last whole second, the figure the ping
 * reply reports. The count closes on the first drawn frame a second or more
 * after the window opened. Beside it, every frame drawn since boot: what a
 * frame-rate readout differences.
 *
 * The idle timer: wall time since the last input (the reference measures it
 * in nanoseconds, client.method2057). It says once when that passes the
 * timeout, and again every FRAME_CLOCK_IDLE_REPEAT_MS while no input comes.
 *
 * The frame history: the last 1,024 frames' work and starts, in
 * microseconds (perf/frame_history.h). Written every frame whether or not
 * anything shows it: the newest is the last frame's work, the mean of the
 * last ten is what the frame-time panel reads, and the Client Settings Status
 * chart is full the moment it opens.
 *
 * Nothing here reads a clock or input, runs a cycle or sends a packet. The
 * caller passes the time in milliseconds, the cycle length and the catch-up
 * bound, says whether the frame had input, runs the cycles it is paid and
 * notes each one it ran, says when a frame starts, and sends the idle timer
 * when told to.
 */

#include "perf/frame_history.h"

#include <stdint.h>

/** No mouse or keyboard for this long and an OSRS client logs itself out:
 *  deob client.java:9616, `field983` = 15000 cycles of 20 ms (its default; the
 *  setIdleTimeout clamp allows 15000..90000, five to thirty minutes). The
 *  client passes the era's own timeout instead (features
 *  idle_logout_cycles: Client-TS is 4500); this stays for the tests. */
#define FRAME_CLOCK_IDLE_TIMEOUT_MS 300000u

/** While still idle, asked again this much later: the reference sets the
 *  idle count back to 14500 of its 15000 when it fires, 500 cycles = 10 s
 *  (Client-TS does the same, `idleCycles -= 500`).
 *  (Inferred: the transcripts do not carry the client's IDLE packets.) */
#define FRAME_CLOCK_IDLE_REPEAT_MS 10000u

/** 20ms logic cycles in one second — the client's own clock read as wall time. */
#define APP_LOGIC_CYCLES_PER_SECOND 50

/** The most a replay seek pays a frame (GameClock_SetSeekCyclesPerFrame, GAME_CLOCK_SEEK_CYCLES_PER_FRAME_MAX): ten server ticks. */
#define APP_LOGIC_CYCLES_PER_FRAME_MAX 300

struct FrameClockStep
{
    /** The time the last frame was paid at; 0 before the first. */
    uint64_t last_ms;
    /** Unspent time, carried between frames. */
    double accum_ms;
    /** The clamped elapsed time of the frame just paid. */
    uint64_t frame_ms;
    /** Cycles a frame-locked frame was paid and did not run, paid by the
     *  next frame-locked frame. Always 0 when each frame pays one cycle. */
    int cycles_owed;
};

struct FrameClockSerial
{
    /** Logic cycles run since boot (reference loopCycle). */
    uint64_t logic_cycle;
    /** Frames run since boot: what "this frame" means to the pacing. */
    uint64_t run_once;
    /** Wall clock at the last frame that reached the link watch; 0 before
     *  the first. */
    uint64_t last_frame_ms;
};

struct FrameClockFps
{
    /** Frames drawn in the last closed window. */
    int fps;
    /** Frames drawn since the open window started. */
    int window_frames;
    uint64_t window_start_ms;
    /** Frames drawn since boot. */
    uint64_t drawn;
};

struct FrameClockIdle
{
    /** Wall ms of the last input; 0 until the first note arms it. */
    uint64_t last_input_ms;
    /** When it is due next, once it has said so since the last input; 0: not yet. */
    uint64_t next_due_ms;
};

struct FrameClock
{
    struct FrameClockStep step;
    struct FrameClockSerial serial;
    struct FrameClockFps fps;
    struct FrameClockIdle idle;
    struct FrameHistory frame_history;
};

/** Nothing paid, nothing counted, no input missed. */
void
FrameClock_Reset(struct FrameClock* clock);

/** A frame that runs no logic (the loading screen): its time is not owed to
 *  the next frame that does. */
void
FrameClockStep_Skip(
    struct FrameClockStep* step,
    uint64_t now_ms);

/**
 * Pay this frame: the time since the last paid frame (none on the first),
 * clamped to `max_ticks` cycles, goes into the accumulator, which pays out
 * whole cycles of `tick_ms`, at most `max_ticks`. A clamped stall empties the
 * accumulator first. Returns the cycles paid; the clamped elapsed time is the
 * frame's length (FrameClockStep_FrameMs).
 */
int
FrameClockStep_Pay(
    struct FrameClockStep* step,
    uint64_t now_ms,
    int tick_ms,
    int max_ticks);

/** A frame-locked frame runs `ticks` cycles whatever the wall clock says,
 *  plus any cycles owed by the last one: the debt is cleared, the
 *  accumulator is emptied and the frame is that many cycles long. Returns
 *  the cycles paid. */
int
FrameClockStep_PayLocked(
    struct FrameClockStep* step,
    int ticks,
    int tick_ms);

/** A frame-locked frame whose clock is HELD (GameClock_Hold: the content
 *  test's virtual clock did not step) pays nothing: no cycle, no mover time,
 *  and the debt and the accumulator are kept for the frame that does pay.
 *  Returns 0. */
int
FrameClockStep_PayHeld(struct FrameClockStep* step);

/** A frame-locked frame was paid `cycles` more than it ran: the next
 *  frame-locked frame pays them (FrameClockStep_PayLocked). Replaces any
 *  debt not yet paid. */
void
FrameClockStep_Owe(
    struct FrameClockStep* step,
    int cycles);

/** Cycles owed to the next frame-locked frame. */
static inline int
FrameClockStep_CyclesOwed(struct FrameClockStep const* step)
{
    return step->cycles_owed;
}

/** `cycles` paid out and not run: back into the accumulator. */
void
FrameClockStep_Refund(
    struct FrameClockStep* step,
    int cycles,
    int tick_ms);

/** The length of the frame just paid, in milliseconds. */
uint64_t
FrameClockStep_FrameMs(struct FrameClockStep const* step);

/** A frame was drawn at `now_ms`: count it, since boot and in the window,
 *  and close the window when it is a second or more old. */
void
FrameClockFps_NoteDrawn(
    struct FrameClockFps* fps,
    uint64_t now_ms);

/** Frames drawn in the last closed window; 0 before the first closes. */
int
FrameClockFps_Fps(struct FrameClockFps const* fps);

/** Frames drawn since boot. */
static inline uint64_t
FrameClockFps_Drawn(struct FrameClockFps const* fps)
{
    return fps->drawn;
}

/** A logic cycle is about to run: the logic cycle counts up by one. */
void
FrameClockSerial_NoteLogicCycle(struct FrameClockSerial* serial);

/** A frame starts: the frame serial counts up by one. */
void
FrameClockSerial_NoteRunOnce(struct FrameClockSerial* serial);

/** The frame at `now_ms` reached the link watch. */
void
FrameClockSerial_NoteFrameAt(
    struct FrameClockSerial* serial,
    uint64_t now_ms);

/** Logic cycles run since boot; 0 before the first. */
static inline uint64_t
FrameClockSerial_LogicCycle(struct FrameClockSerial const* serial)
{
    return serial->logic_cycle;
}

/** Frames run since boot. */
static inline uint64_t
FrameClockSerial_RunOnce(struct FrameClockSerial const* serial)
{
    return serial->run_once;
}

/** Wall clock of the last frame that reached the link watch; 0 before the
 *  first. */
static inline uint64_t
FrameClockSerial_LastFrameMs(struct FrameClockSerial const* serial)
{
    return serial->last_frame_ms;
}

/**
 * One frame at `now_ms`: `had_input` resets the clock. Returns 1 on the frame
 * the idle timer is due -- `timeout_ms` past the last input, then every
 * FRAME_CLOCK_IDLE_REPEAT_MS after while no input comes -- and 0 on every other.
 */
int
FrameClockIdle_Note(
    struct FrameClockIdle* idle,
    int had_input,
    uint64_t now_ms,
    uint64_t timeout_ms);

#endif /* SRC_PERF_FRAME_CLOCK_H */
