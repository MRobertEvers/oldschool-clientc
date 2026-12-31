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
 *   STRAND_NO_GUARANTEE   startup. A Task on it may wait, and has its turns among all others, as
 *                         one that is on no strand. While it waits, the next one on the strand may
 *                         begin.
 *
 * No guarantee does not mean late: such a Task may well end before the next picture.
 *
 * NOTHING HERE WAITS, AND NOTHING CALLS THE PLATFORM. GameCoreScheduler_RunUntil gives turns to
 * Tasks and then returns, and says why. IO is asked for in a queue (scheduler/io_queue.h): the
 * platform does what is in it, and it is called again at once: the time until then is what those
 * requests cost. It asks once for each request, so whoever
 * calls it for as long as it asks comes to an end, with an answer or without: in a browser none is
 * here before the game has returned.
 *
 * TIME. GameCore says until when Tasks may run. A Task cannot be interrupted, so it says what its
 * next piece is (TASK_YIELD_BEFORE: a kind and an amount, ledger/ledger_kinds.h). The scheduler
 * learns what each kind costs and starts a piece only if it fits.
 *
 * EVERY TASK THAT CAN GO ON IS VISITED IN EVERY FRAME: it has at least one turn, one piece, whether
 * that fits or not. Those that had none before the picture have it after
 * GameCoreScheduler_BeginGuaranteedTurns, the longest waiting first; only then is what is left of
 * the time given out. So no Task ever waits for another. The strands' rule stays: one that may not
 * begin yet is not visited. The price: a frame is as long as one piece of each together. So pieces
 * are small, and the frame tier counts the visits (timing/frame_tier.h).
 *
 * A frame:
 *     GameCoreScheduler_BeginFrame(s, io);
 *     ... Strand_PostTask(main, ...), Strand_RunAll(main), as often as there is something new ...
 *     GameCoreScheduler_RunUntil(s, io, soon);             and the platform, in turns
 *     ... the picture is made and drawn ...
 *     GameCoreScheduler_BeginGuaranteedTurns(s);
 *     GameCoreScheduler_RunUntil(s, io, next_frame);       and the platform, in turns
 *
 * SEALED TASKS (v3's task/task_sealed.h: decode this, given its bytes) have their turns here among
 * all others, by how long they wait. What they do, and on which thread, is not known here: whose
 * turn it is, is said to GameCore, which gives it (game/worker_and_library.h).
 *
 * One thread. From inside a Task only Start, Strand_PostTask and the TASK_* macros are called.
 */

#include "scheduler/io_queue.h"
#include "scheduler/scheduler_host.h"
#include "task/asyncio.h"

#include <stdbool.h>
#include <stdint.h>

struct GameCoreScheduler;
struct Strand;
struct TaskReady;

/* `frame_locked`: a replay or a test. No clock is read; Tasks run until none can go on. */
struct GameCoreScheduler*
GameCoreScheduler_New(
    struct SchedulerHost host,
    bool frame_locked);
/* Frees every Task, on strands too. Called before the modules that the Tasks use are freed;
 * nothing may be posted after it. */
void
GameCoreScheduler_FreeTasks(struct GameCoreScheduler* s);
void
GameCoreScheduler_Free(struct GameCoreScheduler* s); /* NULL is fine */

/* A Task on no strand. Takes it; does not run it. */
void
GameCoreScheduler_StartTask(
    struct GameCoreScheduler* s,
    struct ToriRS_Task* task);
/* Frees a Task that was started and has not ended. May be called from a Task on the main strand,
 * but not from an ordinary Task during its turn. */
void
GameCoreScheduler_CancelTask(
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
Strand_PostTask(
    struct Strand* strand,
    struct ToriRS_Task* task);
/* STRAND_BEFORE_FRAME only: runs everything on the strand, and what is posted meanwhile, to the
 * end. */
void
Strand_RunAll(struct Strand* strand);
/* Like Strand_RunAll, but stops at `until_us`, after one Task's turn at least. False: something
 * is left. */
bool
Strand_RunUntil(
    struct Strand* strand,
    uint64_t until_us);
int
Strand_CountTasks(struct Strand const* strand); /* not ended */

/* ---- a frame ---- */

/* The answers that are here are given out, and TASK_AWAIT_NEXT_FRAME has come. */
void
GameCoreScheduler_BeginFrame(
    struct GameCoreScheduler* s,
    struct IoQueue* io); /* the main loop's one queue, always the same */
/* From now on until every Task that can run has had one turn, only those that had none in this
 * frame run. Called once a frame, after drawing. */
void
GameCoreScheduler_BeginGuaranteedTurns(struct GameCoreScheduler* s);

/* Takes the platform's answers, and gives turns until `until_us` (the host's clock), until the
 * platform is to look at the queue, or until no Task can go on. */
enum TasksStopReason
GameCoreScheduler_RunUntil(
    struct GameCoreScheduler* s,
    struct IoQueue* io,
    uint64_t until_us);

/* TASKS_HAVE_SEALED_TURN: one unit of this one is to be done now, or if frame_locked all that it
 * can. It may be gone then. */
struct TaskReady*
GameCoreScheduler_GetSealedTurn(struct GameCoreScheduler* s);

/* A request of a Task is in the queue, and not answered yet. */
bool
GameCoreScheduler_HasPendingIo(struct GameCoreScheduler const* s);
/* What the platform has answered: who waited for it can go on. GameCoreScheduler_BeginFrame and
 * GameCoreScheduler_RunUntil do it too. */
void
GameCoreScheduler_CollectIoAnswers(struct GameCoreScheduler* s);

/* ---- reads that would wait for the disk ---- */

/* From here on the platform is asked to say so (IO_REQUESTED_IF_FAST), and not to wait. */
void
GameCoreScheduler_SetNonBlockingReads(
    struct GameCoreScheduler* s,
    bool on);
/* One of which it has said so: these groups of the cache. Who asked for it waits until
 * GameCoreScheduler_RetryRead. False: there is no more. Taken before GameCoreScheduler_RunUntil,
 * _CollectIoAnswers and _BeginFrame. */
struct BlockedRead
{
    int number;
    int table;
    int first;
    int count;
};
bool
GameCoreScheduler_NextBlockedRead(
    struct GameCoreScheduler* s,
    struct BlockedRead* out);
/* It waits for no disk now. It may be that nobody wants it any more. */
void
GameCoreScheduler_RetryRead(
    struct GameCoreScheduler* s,
    int number);

/* In a Task: go on in the next frame. Startup yields for its loading bar with it. */
#define TASK_AWAIT_NEXT_FRAME(self, scheduler)                                                     \
    TASK_AWAIT_TRIGGER(                                                                            \
        self, TORIRS_TASK_WAIT_TRIGGER, GameCoreScheduler_GetNextFrameTrigger(scheduler))

/* The trigger that fires when the next frame begins. */
struct ToriRS_Trigger*
GameCoreScheduler_GetNextFrameTrigger(struct GameCoreScheduler* s);

/* ---- for the frame tier (timing/frame_tier.h) ---- */

/* How long the guaranteed turns of this frame took: the first turn of each Task. */
uint32_t
GameCoreScheduler_GuaranteedTurnsUs(struct GameCoreScheduler const* s);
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
GameCoreScheduler_GetLongestTurn(struct GameCoreScheduler const* s);
/* Whether a Task had a turn in this frame or could run now. The frame rate drops only while
 * there is work. */
bool
GameCoreScheduler_HadWork(struct GameCoreScheduler const* s);

/* ---- for v3's loaders ---- */

/* For v3's constructors that take a task queue (Assets_New, CacheProvider_SetAssetQueue, ...). A
 * Task put on it runs as if started with GameCoreScheduler_StartTask. */
struct ToriRS_TaskQueue*
GameCoreScheduler_GetTaskQueue(struct GameCoreScheduler* s);

/* ---- looking ---- */

uint32_t
GameCoreScheduler_GetTurnCount(struct GameCoreScheduler const* s); /* since the start */

int
GameCoreScheduler_CountTasks(struct GameCoreScheduler const* s); /* not ended, strands included */
void
GameCoreScheduler_PrintTasks(struct GameCoreScheduler const* s); /* who waits for what */
void
GameCoreScheduler_PrintWorkCosts(struct GameCoreScheduler const* s); /* by kind, since the start */

#endif
