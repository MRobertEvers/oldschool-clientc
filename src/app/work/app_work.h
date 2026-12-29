#ifndef SRC_APP_WORK_APP_WORK_H
#define SRC_APP_WORK_APP_WORK_H

/*
 * WHAT THE PICTURE WAITS FOR, AND WHAT MAY RUN LATER.
 *
 * HOW WORK IS STARTED. The call says what the picture does about it:
 *
 *                           the picture     the game
 *   App_WorkBeforePicture   waits           waits: in the order it was started
 *   App_WorkWhenHere        goes ahead      goes on; the change lands between two
 *                                           turns, once what it needs is here
 *   App_WorkLater           goes ahead      goes on
 *   App_WorkLaterSave       goes ahead      goes on, but the client does not quit
 *                                           before it is done
 *
 * One other thing holds the picture: a client script (RS_CS2_Raise,
 * game/cs2_call.h). It is a call and no task, and has its turn between two
 * tasks of the main queue. And what work does while it runs:
 *
 *   Task_Spawn              a task starts another, goes on, and waits for it later;
 *                           TASK_AWAIT_TASK starts one and waits at once. Work that
 *                           may go to the worker thread is a task too
 *                           (CreateTask_Sealed, task/workers/task_workers.h)
 *   Assets_Want             a file is to be loaded; nobody waits for it
 *   TaskRunner_RunAlone     a task run here, to its end: a save as the client quits
 *
 * Nothing else puts work on a queue (make -C src check-work-door).
 *
 * WHERE IT RUNS. Four queues:
 *
 *   main_queue   one at a time, in the order it was started; the picture
 *                waits for it, and for whatever it waits for itself
 *   load_queue   reads, and what is made of them: everything that can run
 *                does, every frame
 *   landing_queue  what App_WorkWhenHere was given: each asks for what it needs as
 *                the turn that made it ends, and lands between two turns, oldest
 *                first, while the frame has room; what the interface draws lands
 *                before the interface is drawn, room or not
 *   later_queue  a piece at a time, for as many frames as it takes, while the
 *                frame has room (ledger/ledger.h)
 *
 * THE FRAME CONTRACT -- the one statement of it; task_runner.h enforces
 * the queue half by each runner's role, App_RunOnce the frame half, and
 * every platform loop is held to it (pm/PLATFORM_CONFORMANCE.md). Owner,
 * 2026-11-19, when the load queue was called parallel and the later queue
 * background: "the parallel queue is drained whenever possible, while the
 * background queue is timesliced. It's the distinction between IO heavy
 * tasks and CPU heavy tasks." "Neither blocks a frame. Only the
 * packet/command queue."
 *
 *   1. WHO WITHHOLDS A FRAME: the packet side, and nothing else. An
 *      unfinished task on the main queue (a packet, a mount, the boot,
 *      the tick latch, a client
 *      script -- its settle run to its fixed point before the frame is
 *      shown) or a script settle still owed (frame_settle_pending). No
 *      frame while the main queue has work, unless its head asked for one
 *      (RENDER). A withheld frame still runs its logic ticks, whatever
 *      kind of task the parked head is: nothing on the main queue pauses
 *      them (each holds its hooks back while the queue has work,
 *      app_turn_tick). A
 *      task on the load queue, or a job
 *      on the later queue, never withholds a frame however long it
 *      waits. Every reason App_RunOnce returns no commit is named and
 *      classed (SettleGate_WithholdPacketSide); one that is not packet
 *      side is a breach (TORIRS_QUEUE_CONTRACT_*).
 *   2. THE MAIN QUEUE (main_queue) is the main thread: strict FIFO,
 *      only its head runs. EVERYTHING the client must finish before it
 *      draws or goes on starts here (App_WorkBeforePicture): a packet, the
 *      boot, a follow-up a packet queues. A client script (a hook, a
 *      timer fire, a transmit handler) is a call that has its turn there
 *      (game/cs2_call.h): one raised behind a packet that waits on a read
 *      waits behind it. Every phase that needs that
 *      work done drains it through ONE function, App_MainQueueDrain (the
 *      packet pump, which alone decides when to pop the next packet; the
 *      script settle, which then pumps transmits, resolves layout and
 *      posts follow-ups to a fixed point; the boot), until a task asks
 *      for a frame (RENDER), its head waits, or it is empty, stepping the
 *      load queue while its head is parked on that queue's work. It
 *      alone may ask for a frame -- which is why the boot
 *      and its preload run here (app_open_tree): before login there are
 *      no packets. A frame it asked for is owed until App_RunOnce has
 *      run one to its end (TaskRunner_RenderOwed), so no pump -- between
 *      frames (the browser's, the native loop's naps) or at the top of
 *      the frame that pays it -- resumes the task that asked before that
 *      frame is drawn. Its tasks wait the way every task waits (3).
 *   3. THE LOAD QUEUE (load_queue) is IO-heavy work and is
 *      DRAINED: each pump steps every task that can run at least once,
 *      then keeps stepping until every task is DONE OR PARKED. A task
 *      waits by parking (task_trigger.h), on exactly one of four things,
 *      and is not stepped until that thing wakes it -- nothing is polled:
 *        - its own READ (its item is on the wire; the platform answers);
 *        - a TRIGGER that is primed: some owner (a task, a job, or a party
 *          outside the client) has committed to firing it -- the end of
 *          another task (a join's sibling), the rebuild of its view, the
 *          boot. An owner that ends without
 *          firing has it fired ABANDONED for it, so it always fires;
 *        - a COUNT (a join: its siblings, or the loads the assets table
 *          counts for it), made ready by the decrement that takes it to 0;
 *        - a CYCLE on a clock its owner advances in one place (the logic
 *          tick).
 *      A wait that would close a loop asserts when it is made, and a
 *      wait on an unprimed trigger asserts: a task that never ends is a
 *      crash, never a state (TORIRS_QUEUE_CONTRACT_TRACE prints what each
 *      parked task waits on, down to what it bottoms out in). Nothing else ends a pump: no clock,
 *      no step count a frame reaches, no task's request. A parked task
 *      costs a pump nothing. It is pumped every App_RunOnce
 *      (App_PumpAsync), between frames on the web when a batch of reads
 *      lands (torirs_web_io_pump), and by the main queue's drain
 *      (App_MainQueueDrain) while the main queue's head is parked on it. It
 *      keeps no order among its tasks, and no client script runs on it.
 *      Its processor time lands in the
 *      current frame, so a load-queue task waits, then does a little; a
 *      step that computes is named (TaskRunnerProf::compute_step_us,
 *      a TASK_PROFILING build).
 *   4. THE LATER QUEUE (later_queue) is for
 *      later work (App_WorkLater) and CPU-heavy work, and it is
 *      GIVEN TIME, by the frame's ledger (App::ledger): a pump at the
 *      end of every App_RunOnce, in which only small work may run
 *      (app_slice_early), and one once the picture is out, up to when the
 *      next frame is due (App_RunSliced). Each pump steps every task
 *      that can run at least once; a task names each unit of its work
 *      before it (TASK_YIELD_BEFORE), the pump asks the ledger, and one
 *      the frame has no room for waits while those behind it go on. A frame with no room
 *      at all still gives a floor, so the queue always makes progress. Neither the script
 *      settle nor the packet pump steps it; a job with a deadline is
 *      finished by its owner (App_WorldJobPoll), the one exception, and
 *      an explicit one.
 *   5. A PACKET HANDLER LEAVES A CONTINUATION where its work waits on an
 *      asset it does not need in order to continue (App_WorkWhenHere;
 *      app/app_continuation.h): a task of the landing queue, which lands
 *      between two turns (8 has the exception), and which the want table
 *      (app->pending) finds and cancels by what it is for. Work too long for a frame it puts on the
 *      later queue (the REBUILD's world job). What a
 *      later task asks the assets table for is a table load on the
 *      load queue, always pumped (by the frame's pumps, and by the
 *      later-queue pass for the loads its tasks asked for,
 *      app_later_queue_pass); the later task waits on it. What the
 *      handler needs in order to continue it AWAITS: inline, or with
 *      Task_Spawn, which puts a main-queue task's children on the
 *      load queue (the main queue's children queue, set in App_Init).
 *   6. ONE STATUS (enum ToriRS_TaskStep, asyncio.h) on every queue: a
 *      step could go on, waits, or ended. Waiting for a frame to be shown
 *      is a wait like another, legal on the main queue only, whose pump
 *      it ends. A task names a unit of work before it does it; only on
 *      the later and the landing queue, which are given time, may the unit
 *      not fit (ToriRS_Slice::sliced, set in one place,
 *      TaskRunner_StepUntil), so no task elsewhere stops for a slice.
 *   7. BETWEEN FRAMES a native loop waits by what is queued
 *      (ToriRS_Pacer_LoopWait, pacer.h): it never sleeps through work
 *      that can run now (a parked task a fire made ready included), and
 *      never goes straight round again for work that is only parked --
 *      it naps, pumping between
 *      naps (App_PumpAsync) and giving the later queue the slack,
 *      and goes back to its frames as soon as a pump moves anything.
 *
 *   8. WHAT IS IN MEMORY IS NOT LATE. The interface's draw list is made inside
 *      App_RunOnce, so what waits for "between two turns" misses it even when
 *      nothing has to be loaded: a chathead came a frame after its chatbox.
 *      What the interface draws (RS_ContinuationDef::interface_draws) lands
 *      just before that list is made (App_ContinuationsLandDrawn). Not every
 *      continuation: a change to the world may raise a client script (a
 *      LOC_ADD trigger), which would unsettle the frame about to be shown,
 *      and the world is drawn from the scene once App_RunOnce has ended.
 *
 * Exceptions, named where they live: the replay
 * seek holds the screen (RenderSkip_Held) -- a driver's mode, not a
 * queue's, left out of the strict abort.
 *
 * The files of this folder:
 *   app_main_queue.c     the main queue run, and a frame that shows no new picture
 *   app_load_queue.c     the load queue run
 *   app_landing_queue.c  the landing queue: asked, landed
 *   app_later_queue.c    the later queue: put on it, run
 *   app_between_turns.c  what has come is taken, between two turns of the game
 *   app_after_picture.c  what runs after the picture, in its order
 *   app_frame_room.c     how much room a frame has for it: the ledger opened
 *   app_waited.c         the mark on what the main queue waits for
 *   app_work_left.c      is there work left, and of what sort
 *   app_work_init.c      the queues made and freed
 *   app_workers.c        the worker thread
 *   app_priced_run.c     a run whose time is counted
 *   app_work_checks.c    the rule's checks while the client runs, and the reports
 */

#include "game/rs_pending.h"
#include "task/task_runner.h"

#include <stdbool.h>
#include <stdint.h>

struct App;
struct RS_ContinuationDef;

/* ---- work is started ---- */

/** Before the next picture, and before whatever is started this way after it: a
 *  packet, the boot, a follow-up one of them leaves. The game waits too. A task
 *  here may ask for a picture itself, as the boot does for its loading bar
 *  (TASK_AWAIT_FRAME); nowhere else may one. */
void
App_WorkBeforePicture(
    struct App* app,
    struct ToriRS_Task* task);

/**
 * A change that waits for something of its own (game/rs_continuation.h has its
 * shape): it lands between two turns of the game once that is here, and nothing
 * waits for it. Returns at once.
 *
 * `cont` goes into app->pending as `kind` for `key`, to do what `def` says, with
 * `view` (-1: none) and that view's scene serial (its World.load_seq now; 0 when
 * the view has no world), arriving on this cycle. Cancelled by key or by scope.
 */
void
App_WorkWhenHere(
    struct App* app,
    struct RS_Continuation* cont,
    struct RS_ContinuationDef const* def,
    int kind,
    struct RS_PendingKey key,
    int view);

/** Some time: a sign-in, a plugin's read, a thumbnail. Nothing may wait for it; it
 *  ends on its own. */
void
App_WorkLater(
    struct App* app,
    struct ToriRS_Task* task);

/** The same for a SAVE, a file write the player's state depends on: App_Shutdown
 *  finishes it before the queues go (ToriRS_Task::finish_at_exit). */
void
App_WorkLaterSave(
    struct App* app,
    struct ToriRS_Task* task);

/* ---- it is run ---- */

/**
 * THE MAIN QUEUE'S DRAIN -- the one way it is run (the packet pump, the
 * script settle, the boot; the cs2 harness): step it until it is empty
 * (IDLE), its head asks for a frame (RENDER, or a frame it asked for is still
 * owed), or its head waits on its own read (WAITING). The client scripts run
 * here too, each in its turn among the tasks (App_MainQueueStep). While its head is parked on awaited work -- a join, a
 * count, a trigger the load queue's loads fire -- the load queue is
 * stepped a pass at a time so that work can land, and the main queue again,
 * for as long as a pass moves anything. Pops no packet (when to pop one is
 * the packet pump's). Sets the main queue's latch (TaskRunner_SetHadWork) on
 * anything but IDLE and clears it on IDLE; `app->main_queue.progressed`
 * says whether either queue ran anything.
 */
enum TaskRunnerStat
App_MainQueueDrain(struct App* app);

/** One step of it: the client scripts raised ahead of the head, then the head.
 *  For a harness that steps the queues itself (App_BootWait). */
enum TaskRunnerStat
App_MainQueueStep(struct App* app);

/**
 * Take what has come, between two turns: the worker's answers, the load
 * queue to a standstill -- every task done or parked (on its read, a trigger, a
 * count, a cycle) -- the continuations that were waiting, and the main queue's
 * head. No tick, no packet popped, no settle. `from_frame` is 1 from
 * App_RunOnce, and 0 from the platform when reads land between frames.
 */
void
App_PumpAsync(
    struct App* app,
    int from_frame);

/**
 * THE SLICED WORK OF A FRAME: what nobody waits for, as the frame's ledger
 * allows it (App::ledger).
 *
 *     App_FrameOpen     the frame begins: when, how long frames are, whether
 *                       their starts are a display's
 *     App_RunOnce       ... its own work; the small kinds may run (a sound, a
 *                       cache read, a continuation), at most a floor's worth
 *     (the host draws and presents)
 *     Ledger_Drawn      ... the rest of the frame is the sliced work's
 *     App_RunSliced     the App's share: cache reads held, continuations, one
 *                       pump of the later queue, a swapped-out scene's frees. May be
 *                       called again before the next frame.
 *
 * A host that calls App_RunOnce alone gets all of it from there, a floor's
 * worth. A frame-locked run (App_FrameLocked) does every bit of it inside
 * App_RunOnce, by count and not by time, and App_RunSliced does nothing.
 * Never from inside the script settle, a logic tick or a task of a queue (the
 * frame contract, above).
 */
void
App_FrameOpen(
    struct App* app,
    uint64_t start_us,
    uint32_t period_us,
    bool display_paced);

/** Does this run slice its work: is what is left of a frame shared out, and
 *  something put off to the next? Not one that is frame-locked, unless its time is
 *  priced (app_priced_run.c). */
int
App_SlicesWork(struct App const* app);

/** Is this run's time priced, and that time in milliseconds: whatever the wall clock
 *  would decide in such a run is to be asked of this one. */
int
App_TimeCounted(struct App const* app);
uint64_t
App_CountedMs(struct App const* app);

/** The frame's own work is done: when its sliced work is to end. `next_frame_us`,
 *  when the next one is due, unless the run's time is priced. */
uint64_t
App_FrameWorkDone(
    struct App* app,
    uint64_t next_frame_us);

void
App_RunSliced(struct App* app);

/** Has App_RunSliced anything to do? */
bool
App_SlicedWaits(struct App const* app);

/** Has the worker thread work of ours: what it sends is worth taking before the next
 *  frame, and what that makes wanted worth sending it (App_RunSliced). */
bool
App_WorkerBusy(struct App const* app);

/* ---- is there any left ---- */

/** Whether the last App_RunOnce left async work queued: what its pump
 *  reported, plus later work on the later queue that waits on work,
 *  not on game time; never a world job's (App_WorldSettled). */
int
App_AsyncPending(const struct App* app);

/**
 * Has the client work it will finish without the server or the clock, read
 * off the queues themselves rather than off a pump's report: a task with a
 * read out, parked on a join or count, or on a trigger primed by a task or a
 * job; on the load and later queues (pumped every frame) a ready
 * task too. Not: a task parked on a CYCLE (game time), on a trigger an
 * outside party owns (a view awaiting the server's first
 * REBUILD_WORLDENTITY), or a ready task on the main queue (it runs in a
 * logic cycle). App_AsyncPending describes the frame-start
 * pump, so it misses what the frame's packets queued after it and what the
 * main queue waits on; the content test's strict hold asks this
 * (TORIRS_CONTENT_TEST_HOLD, content_test.c).
 */
int
App_ClientBusy(const struct App* app);

/** The main queue's half of App_ClientBusy: a packet task (or the boot)
 *  waiting on a read, a join, a count or a task's trigger. */
int
App_MainQueueWaitsOnWork(const struct App* app);

/** ...and whether some of it can run at once, without a read landing or
 *  another queue moving (the boot asked for its next frame). Work that is
 *  pending but not runnable only waits: a native loop waits for it in naps
 *  instead of spinning on it (ToriRS_Pacer_LoopWait, pacer.h). */
int
App_AsyncRunnable(const struct App* app);

/** Whether the last pump ran any task at all: a loop napping through a
 *  wait (main.c) goes back to its frames the moment one did. */
int
App_AsyncMoved(const struct App* app);

/** Whether the main queue's head waits on a read the platform has not
 *  answered: the frame loop naps through such a wait rather than sleeping
 *  it out, and goes back to its frames the moment the answer lands. */
int
App_MainQueueWaitsOnRead(const struct App* app);

/* ---- the worker thread ---- */

/** May work go to the platform's worker thread now: not frame-locked, and the
 *  Client Settings "Worker thread" toggle on (RS_CS2_DEVICEOPTION_WORKER_THREAD_OFF
 *  is 0). Read every pump; when it turns 0 a sealed task already on the thread
 *  starts again on this one (TaskWorkers_Pump) and the IO executor decompresses
 *  here. */
int
App_WorkerThreadAllowed(struct App const* app);

/** This device has a worker thread to give (its budget's workers > 0): the
 *  Worker thread toggle is offered only then. */
int
App_WorkerThreadOffered(struct App* app);

/* ---- reports ---- */

/** WHAT IS PARKED ON WHAT: one stderr line per task on any of the three
 *  queues that waits -- on its read, a trigger, a count or a cycle -- with
 *  its chain down to what it bottoms out in (ToriRS_TaskChainFormat).
 *  Returns how many. */
int
App_QueueParkedPrint(struct App const* app);

/** TORIRS_QUEUE_CONTRACT_TRACE: one line of what the frame side of the
 *  contract did since the last call -- withheld frames by named reason,
 *  load-queue pumps and how they ended, later-queue floor pumps, the longest
 *  later-queue step -- then the tally restarts; the parked tasks are printed
 *  first (App_QueueParkedPrint). Returns the length. */
int
App_QueueContractTraceLine(
    struct App const* app,
    char* out,
    int out_size);

#endif
