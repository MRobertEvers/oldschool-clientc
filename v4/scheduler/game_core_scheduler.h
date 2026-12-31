#ifndef V4_SCHEDULER_GAME_CORE_SCHEDULER_H
#define V4_SCHEDULER_GAME_CORE_SCHEDULER_H

/*
 * GameCoreScheduler: runs every Task of the game. A Task is v3's struct ToriRS_Task, written with
 * PT_* and the TASK_* macros of task/asyncio.h, so v3's loaders run here as they are.
 *
 * A STRAND is a line of Tasks that begin in the order they were posted, never two at once.
 *
 *   STRAND_BEFORE_FRAME   the main strand: packets, scripts, "put the new map in". What is on it is
 *                         done before the picture. So a Task on it may not wait, or the client
 *                         stops and names it. It may have several steps (TORIRS_STEP_MORE): between
 *                         two of them Strand_RunUntil may stop.
 *   STRAND_NO_GUARANTEE   startup. A Task on it may wait, and has its turns in the slices, as one
 *                         that is on no strand. While it waits, the next one on the strand may
 *                         begin.
 *
 * No guarantee does not mean late: such a Task may well end before the next picture.
 *
 * SLICES. GameCore says until when Tasks may run. A Task cannot be interrupted, so it says what its
 * next piece is (TASK_YIELD_BEFORE: a kind and an amount, ledger/ledger_kinds.h). The scheduler
 * learns what each kind costs and starts a piece only if it fits.
 *
 * EVERY TASK THAT CAN GO ON IS VISITED IN EVERY FRAME: it has at least one turn, one piece, whether
 * that fits or not. Those that had none before the picture have it when the last slice begins, the
 * longest waiting first; only then is what is left of the slice given out. So no Task ever waits
 * for another. The strands' rule stays: one that may not begin yet is not visited. The price: a
 * frame is as long as one piece of each together. So pieces are small, and the frame tier counts
 * the visits (timing/frame_tier.h).
 *
 * A frame:
 *     GameCoreScheduler_BeginFrame(s);
 *     ... Strand_Post(main, ...), Strand_Run(main), as often as there is something new ...
 *     GameCoreScheduler_RunSlice(s, soon, false);          small, before the picture
 *     ... the picture is made and drawn ...
 *     GameCoreScheduler_RunSlice(s, next_frame, true);     the last of this frame
 *
 * One thread. From inside a Task only Start, Strand_Post and the TASK_* macros are called.
 */

#include "scheduler/scheduler_host.h"
#include "task/asyncio.h"

#include <stdbool.h>
#include <stdint.h>

struct GameCoreScheduler;
struct Strand;
struct TaskWorkers;

/* `frame_locked`: a replay or a test. No clock is read; a slice ends when no Task can go on. */
struct GameCoreScheduler*
GameCoreScheduler_New(
    struct SchedulerHost host,
    bool frame_locked);
/* Frees every Task, on strands too. Before the modules that the Tasks use; nothing is posted
 * after. */
void
GameCoreScheduler_Clear(struct GameCoreScheduler* s);
void
GameCoreScheduler_Free(struct GameCoreScheduler* s); /* NULL is fine */

/* A Task on no strand. Takes it; does not run it. */
void
GameCoreScheduler_Start(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task);
/* Frees one that was started and has not ended. Also from a Task on the main strand, but not from
 * one that has its turn in a slice. */
void
GameCoreScheduler_Cancel(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task);

/* ---- strands ---- */

enum StrandGuarantee
{
    STRAND_BEFORE_FRAME,
    STRAND_NO_GUARANTEE
};

struct Strand*
Strand_New(
    struct GameCoreScheduler* s,
    char const* name,
    enum StrandGuarantee guarantee);
void
Strand_Free(struct Strand* strand); /* with what is on it; NULL is fine */
/* Behind all that is on it. Also from inside one of its own Tasks. */
void
Strand_Post(
    struct Strand* strand,
    struct ToriRS_Task* task);
/* STRAND_BEFORE_FRAME only: all that is on it, and what is posted meanwhile, to the end. */
void
Strand_Run(struct Strand* strand);
/* The same, but it stops when it is `until_us`, after one step at least. False: something is
 * left. */
bool
Strand_RunUntil(
    struct Strand* strand,
    uint64_t until_us);
int
Strand_Count(struct Strand const* strand); /* not ended */

/* ---- a frame ---- */

/* The answers of the platform to reads are given out, and TASK_AWAIT_NEXT_FRAME has come. */
void
GameCoreScheduler_BeginFrame(struct GameCoreScheduler* s);
/* Turns until `until_us` (the host's clock), or until no Task can go on. `last`: no other slice
 * comes in this frame, so whoever was not visited yet is, first. Returns the number of turns. */
int
GameCoreScheduler_RunSlice(
    struct GameCoreScheduler* s,
    uint64_t until_us,
    bool last);

/* Somebody else is at work for a Task: the platform reads, or the background thread decodes. What
 * they have finished meanwhile, _TakeResults takes, and who waited for it can go on. Between two
 * frames. */
bool
GameCoreScheduler_HasOutsideWork(struct GameCoreScheduler const* s);
void
GameCoreScheduler_TakeResults(struct GameCoreScheduler* s);

/* In a Task: go on in the next frame. Startup yields for its loading bar with it. */
#define TASK_AWAIT_NEXT_FRAME(self, scheduler)                                                     \
    TASK_AWAIT_TRIGGER(self, TORIRS_TASK_WAIT_TRIGGER, GameCoreScheduler_NextFrame(scheduler))
struct ToriRS_Trigger*
GameCoreScheduler_NextFrame(struct GameCoreScheduler* s);

/* ---- for the frame tier (timing/frame_tier.h) ---- */

/* What this frame's visits took: the first turn of each Task in it. */
uint32_t
GameCoreScheduler_FirstTurnsUs(struct GameCoreScheduler const* s);
/* The longest turn of this frame: whose, and of what kind (ledger/ledger_kinds.h). For the
 * telemetry. */
struct SchedulerTurn
{
    char const* name; /* "": there was none */
    int kind;
    uint32_t amount;
    uint32_t us;
};
struct SchedulerTurn
GameCoreScheduler_LongestTurn(struct GameCoreScheduler const* s);
/* Had a Task a turn in this frame, or could one go on now? */
bool
GameCoreScheduler_HadWork(struct GameCoreScheduler const* s);

/* ---- for v3's loaders ---- */

/* For v3's constructors that take a queue (Assets_New, CacheProvider_SetAssetQueue, ...). What is
 * put on it is as if started. */
struct ToriRS_TaskQueue*
GameCoreScheduler_Queue(struct GameCoreScheduler* s);
/* v3's sealed tasks (task/workers/task_workers.h), done on the background thread if there is one
 * (SchedulerHost.worker), else here in turns like any other. NULL after GameCoreScheduler_Clear. */
struct TaskWorkers*
GameCoreScheduler_Workers(struct GameCoreScheduler* s);
/* The player lets the background thread be used, or not: from the next frame on. What it has at
 * that moment is begun again here, and what it says of it later is not heard. */
void
GameCoreScheduler_AllowWorker(
    struct GameCoreScheduler* s,
    bool allowed);
/* From here on what SchedulerHost.read_waits says of is brought into memory by the background
 * thread first, and no Task's read waits for the disk: SHELF_CACHE is on the shelf
 * (worker/kinds.h). */
void
GameCoreScheduler_ReadOnWorker(struct GameCoreScheduler* s);

/* ---- looking ---- */

int
GameCoreScheduler_Count(struct GameCoreScheduler const* s); /* not ended, strands included */
void
GameCoreScheduler_Print(struct GameCoreScheduler const* s); /* who waits for what */
void
GameCoreScheduler_PrintPieces(struct GameCoreScheduler const* s); /* by kind, since the start */

#endif
