# One game clock (src/clock/game_clock.{h,c})

Owner decision, 2026-12-09: the client gets ONE clock module. Every reader
of game time asks it; nothing outside it reads the wall clock for game time
or keeps its own clock state.

## Why

On 2026-12-09 a replay restarted from tick 0 at tick 304 whenever its speed
went 4x -> Unlocked (20261207-215900.bin, an iPhone). The frame's time passed
through five transforms in a row, each a separate module with its own statics:

    wall (PlatformWindow_Ticks64)
      -> main_frame_clock           main/main_frame.c  (frame-locked: 20 ms a cycle-frame, origin 1000)
      -> ContentTest_Begin          game/content_test.c (quest runs: virtual 20 ms a frame, holds)
      -> ToriRS_Pacer_BeginFrame    the pacer's estimate (real-time runs only)
      -> App_SpeedScaleClock        app.c (replay speed; statics s_speed_*)
      -> app_frame_clock            app/app_frame.c (x k about a first reading; statics)
      => App_RunOnce(now_ms)        what the timers, the link watch, the ink read

and beside it, more clocks that must agree with the one above but are not it:

    on_demand_world_clock         main/main_frame.c (a watched client's world)
    embed_clock_step              platform/net_transport_embed.c (test clock, cycle clock,
                                  TORIRS_EMBED_CLOCK_MS poll clock, wall) -- four sources
    replay play()                 platform/net_transport_replay.c (cycles x 20 ms, or wall x speed)
    App_LogicCyclesRun            app.c (s_logic_cycles_run), handed to both transports
    App_SpeedUnlock / App_FrameLocked / App_FrameLockEngage / App_SetLogicCyclesPerFrame /
    app_logic_cycles_per_frame (env TORIRS_LOGIC_CYCLES_PER_FRAME, or the embed server's)
    g_torirs_max_frames            the frame lock's other source

The bug was two of these disagreeing (the speed scale applied after the
unlocked clock had already decided the frame's time). Fixed in 7bfe476ac;
the structure that let it happen is what this removes.

## The module

    src/clock/game_clock.h
    src/clock/game_clock.c
    src/clock/test/game_clock_test.c      make -C src test-game-clock

One `struct GameClock`, owned by the host (MainHost), instantiated at boot.
No file-scope statics. No getenv inside it: the host reads the knobs
(TORIRS_LOGIC_CYCLES_PER_FRAME, TORIRS_EMBED_CLOCK_MS, TORIRS_MAX_FRAMES,
--unlocked, --replay-speed) and configures it.

### Its one decision: the SOURCE of game time

    enum GameClockSource
    {
        GAME_CLOCK_WALL,      /* real time x speed (speed 1000 = real time)            */
        GAME_CLOCK_CYCLES,    /* frame-locked: game time = cycles run x 20 ms          */
        GAME_CLOCK_STEP,      /* a fixed step a frame (TORIRS_EMBED_CLOCK_MS=n)        */
        GAME_CLOCK_VIRTUAL,   /* the content test's clock (20 ms a frame, may hold)   */
        GAME_CLOCK_RECORDED,  /* cmd replay: the recording's own timestamps           */
    };

Exactly one source is in force for a frame. Speed applies to WALL only.
Unlocked is CYCLES with no frame cap (the pacing part stays in main/).
That is the rule 7bfe476ac patched in by hand: under this design a speed
cannot reach a cycle-clocked frame, because the source decides alone.

### Per frame

    struct GameClockFrame
    {
        uint64_t wall_ms;   /* PlatformWindow_Ticks64 at the frame's start: pacing,
                               profiling, telemetry ONLY -- never game logic */
        uint64_t game_ms;   /* the frame's game time: monotonic, never goes back */
        int cycles_due;     /* logic cycles this frame pays (k when frame-locked) */
    };

    struct GameClockFrame GameClock_BeginFrame(struct GameClock*, uint64_t wall_ms);
    void GameClock_NoteCyclesRun(struct GameClock*, int cycles);  /* the cycles that ran */
    uint64_t GameClock_CyclesRun(struct GameClock const*);        /* since boot */
    uint64_t GameClock_WorldMs(struct GameClock const*);          /* what a transport's
                                   world ticks on: cycles x 20 under CYCLES, game_ms otherwise */

Controls (each replaces the named static):

    GameClock_SetSpeed(clock, milli)            App_SpeedScaleSet
    GameClock_SetSource(clock, source)          App_SpeedUnlock/Relock, App_FrameLockEngage,
                                                g_torirs_max_frames' lock
    GameClock_SetCyclesPerFrame(clock, k)       app_logic_cycles_per_frame + App_SetLogicCyclesPerFrame
    GameClock_Hold(clock, held)                 App_LogicClockHold (content test)
    GameClock_SetRecordedNow(clock, ms)         host->cmd_replay_now
    GameClock_SetVirtualNow(clock, ms)          ContentTest_Begin's return

Switching source is continuous: game_ms carries on from where it stood
(today's App_SpeedScaleClock and main_frame_clock each do this separately).

### Readers

- `App_RunOnce(app, frame.game_ms, ...)`: the app's timers, the link watch,
  the ink, `app->host.client.now_ms`. The app gets a const pointer to the
  clock for cycles-per-frame and the source; it never writes it except
  through NoteCyclesRun.
- The embed transport: `NetTransport_WorldClock(t, GameClock_WorldMs(c))`
  replaces NetTransport_CycleClock / NetTransport_TestClock's `now` /
  embed_poll_clock_ms / the wall branch. Its four-way `embed_clock_step`
  becomes "did WorldMs cross the next 600 ms". The party's refusal of the
  wall clock stays (as an assert on the source).
- The replay transport: `NetTransport_ReplayClock(t, GameClock_WorldMs(c))`
  in place of cycles; play() keeps no wall/speed branch of its own.
- on_demand_world_clock: GameClock_WorldMs.
- FrameClockStep (perf/frame_clock.h) keeps paying cycles from game_ms; it
  is the accumulator, not a clock, and stays where it is.

Wall-clock reads that are NOT game time stay as they are: pacing waits,
profiling spans, telemetry stamps, IO deferral, JS5 pump deadlines, boot
stats. A reviewer can tell them apart by what they are subtracted from.

## As built (2026-12-09), where it refines the plan above

- **The lock is not a source.** `GameClock_Lock(clock, reason, on)` with three
  reasons released separately: BOUNDED (TORIRS_MAX_FRAMES, for the run), PARTY
  (never released), UNLOCKED (a replay's, comes and goes). A locked frame pays
  k cycles while its time stays the source's, so a quest run (VIRTUAL) or a
  recorded-input run (RECORDED) under TORIRS_MAX_FRAMES is both. `SetSource`
  takes WALL, VIRTUAL or RECORDED; CYCLES is WALL under any lock.
- **Two times a frame.** `frame_ms` (input and command-bus stamps: the frame
  clock, the test's or the recording's time) and `game_ms` (what App_RunOnce
  gets: under WALL the pacer's estimate x speed, `GameClock_SetPacedNow`,
  stretched by k).
- **Game time only adds steps**, so it never goes back: a relock from
  unlocked used to jump to the pacer's wall reading.
- **The world** (`GameClock_World`: ms, stepped, source) is what the
  transports tick on, by rules in order: VIRTUAL x k; a watched client
  (on-demand drive) by its step, the wall, or 20 ms a frame; a locked client
  or a replay at a speed other than 1x by cycles x 20; TORIRS_EMBED_CLOCK_MS
  by its step; otherwise the wall, capped per frame for a replay
  (`SetWorldStallCap`). `NetTransport_WorldClock` / `NetTransport_ReplayClock`
  take it; `NetTransport_EmbedServer` replaces NetTransport_TestClock's lookup.
- **A seek's 30 cycles a frame** is its own setting
  (`SetSeekCyclesPerFrame`) beside the env's k, which still stretches time.
- STEP never moved the client's own time, only the world's.
- **Time away** (added after the module landed): the host hands the clock
  `PlatformWindow_AsleepMs()` each frame (`GameClock_SetAsleepTotal`), the
  platform's running total of time the client was put away -- the machine
  asleep (a pair of monotonic clocks, one of which stops in sleep, on macOS,
  linux, android and Windows 7+), an Android activity in the background, a
  page hidden (web, which on a phone covers a locked screen). No game time is
  made from it. The link watch reads `GameClock_AsleepTotalMs`: a session that
  comes back after a second or more away sends its keepalive at once and is
  lost only if the server does not answer within 5 s
  (`NET_LINK_WAKE_ANSWER_MS`). It replaced the 30 s stall detector, which
  guessed a suspend from a frame's length and so also fired on slow frames.

## Rules

- No game logic reads PlatformWindow_Ticks64 directly. A `make -C src
  check-game-clock` gate (grep, like check-pt-switch) lists the files allowed
  to: platform/, main/main_pacing.c, perf/, telemetry/, and the IO/JS5
  pumps. Anything else fails.
- One assert per contract (CLAUDE.md): a source change while held, a speed
  of 0, k not dividing 30, a party on GAME_CLOCK_WALL.

## Proof

- test-game-clock: each source; speed only moves WALL; a switch of source
  or speed is continuous; hold; k.
- The 2026-12-09 repro: `--replay-from 298 --replay-speed 4 --unlocked`
  plays through tick 305's RECONNECT (build/replay_crash_private/tools/
  throttled_replay.py), and the full recording finishes.
- test-net-link-watch, test-logout-wait, test-rsprox-replay, the
  replay-seek-check on one recording, one quest test under scriptrun with
  TORIRS_MAX_FRAMES and TORIRS_LOGIC_CYCLES_PER_FRAME=3, check-scan-meter.
