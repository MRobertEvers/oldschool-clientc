#ifndef V4_GAME_WORKER_AND_LIBRARY_H
#define V4_GAME_WORKER_AND_LIBRARY_H

/*
 * GameCore's work for what is done beside it: the sealed tasks (worker/kinds.h) and the one
 * background thread that does them; the platform's facts (platform_features.h); and what sealed
 * tasks are to find: the words of the cache on the shelf, and the records of this thread's own
 * library, for those that run here and for what the background thread's has not. Included by game/
 * alone.
 */
#include "scheduler/io_queue.h"

#include <stdbool.h>

struct Background;
struct GameCore;
struct GameCoreScheduler;
struct TaskWorkers;
struct ToriPlatform_WorkerThread;

/* ---- sealed tasks and the thread ---- */

/* They have their turns among the scheduler's Tasks: on the thread, if there is one, else here.
 * `thread` NULL: this run has none. `frame_locked`: it is the renderer's alone. */
struct Background*
Background_New(
    struct GameCoreScheduler* scheduler,
    struct ToriPlatform_WorkerThread* thread,
    bool frame_locked);
/* After GameCoreScheduler_FreeTasks, and before GameCoreScheduler_Free. NULL is fine. */
void
Background_Free(struct Background* b);
/* False too when the renderer alone has it. */
bool
Background_HasThread(struct Background const* b);
/* v3's, to start one (CreateTask_Sealed), and to put onto the shelf what they are to find. */
struct TaskWorkers*
Background_Workers(struct Background* b);

/* GameCoreScheduler_RunUntil, with the turns of the sealed ones, and with the thread for the reads
 * that would wait for the disk. TASKS_HAVE_SEALED_TURN is never answered. */
enum TasksStopReason
Background_RunTasks(
    struct Background* b,
    struct IoQueue* io,
    uint64_t until_us);
/* What the platform and the thread have finished: who waited for it can go on. Also before each
 * GameCoreScheduler_BeginFrame. */
void
Background_CollectResults(struct Background* b);
/* The platform or the thread is at work for a Task. */
bool
Background_HasPendingWork(struct Background const* b);
/* The player lets the thread be used, or not. What it has at that moment is begun again here, and
 * what it says of it later is not heard. */
void
Background_SetThreadAllowed(
    struct Background* b,
    bool allowed);
/* From here on what the platform says of that it would wait for the disk is brought into memory by
 * the thread first: SHELF_CACHE is on the shelf (worker/kinds.h). */
void
Background_EnableCachePrefetch(struct Background* b);
/* What was done where, for the telemetry. */
void
Background_PrintJobCounts(struct Background const* b);

/* ---- the game's ---- */

/* There is a background thread, and the player has not switched it off. */
bool
GameCore_HasWorker(struct GameCore const* core);
/* At the start of each GameCore_Step: applies the player's switch for the background thread. Off
 * works at once; on, if there is no thread, only at the next start. */
void
GameCore_CheckWorkerSetting(struct GameCore* core);

/* In the startup, once the revision is known: from here on reads can go away. */
void
GameCore_ShareCacheWithWorker(struct GameCore* core);
/* v3's library for building maps, once Configs has its provider. */
void
GameCore_CreateMapLibrary(struct GameCore* core);
/* Before GameCoreScheduler_FreeTasks, and after it. */
void
GameCore_StopMapLibrary(struct GameCore* core);
void
GameCore_FreeMapLibrary(struct GameCore* core);

#endif
