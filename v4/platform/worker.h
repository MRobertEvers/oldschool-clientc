#ifndef V4_PLATFORM_WORKER_H
#define V4_PLATFORM_WORKER_H

/*
 * THE BACKGROUND THREAD: whether this run has one is decided here and nowhere else, once, at the
 * start. All who may use it share it: the scheduler is given the door to it (GameHost.worker), and
 * the renderer is told if it may draw with it. Nobody else starts a thread. The sound device's own
 * is the device's.
 *
 * MAILBOXES (v3's platform/platform_worker_thread.h). What is sent is a block that changes owner;
 * nothing is shared and nobody waits. Every Task of the game uses it so, and in no other way: the
 * Task stays here as the one who says what is made, and in which order. One channel, for sealed
 * tasks (worker/kinds.h):
 *
 *     the scheduler starts a sealed task     its parcel is posted, and the Task that waits is
 *                                            parked
 *     the thread does it, a unit at a time   beside the others that it has
 *     the answer is posted back              GameCoreScheduler_BeginFrame, or a nap, takes it, and
 *                                            the Task goes on
 *
 * THE SIGNAL (Signal, Join; the same header) is for who needs help at once, in the middle of
 * something: the renderer, in a picture. When the thread has nothing to do it waits for either, a
 * message or a signal; and it looks for both before each turn at its parcels, the signal first
 * (v3's worker_main). It comes, or it is busy and does not: then the renderer draws alone and waits
 * for nobody. Scene and picture are both's until the Join.
 *
 * Its memory is its own: v3 counts what it allocates, and one that would hold more than its limit
 * is lost. A thread that has died is lost for the session, and what it had is done on the game's.
 */
#include "game/platform_features.h"

struct PlatformConfig;
struct Renderer;
struct ToriPlatform_WorkerThread;

/* NULL: this run has none, for the machine has no core to spare, the revision gives it no memory
 * ([memory] worker_heap_mb=0: the client of 64 MB), the player switched it off, or every frame is
 * to be the same (GameConfig.frame_locked). `out`: what it is good for. */
struct ToriPlatform_WorkerThread*
Worker_Start(
    struct PlatformConfig const* config,
    struct WorkerFeatures* out);
/* After all that use it. NULL is fine. */
void
Worker_Stop(struct ToriPlatform_WorkerThread* worker);
/* Once a frame: true when it is found to have died, and `out` is emptied. */
bool
Worker_TakeDied(
    struct ToriPlatform_WorkerThread* worker,
    struct WorkerFeatures* out);

/* `renderer` draws with it from now on, whenever it is free as a picture begins. */
void
Worker_AttachRenderer(
    struct ToriPlatform_WorkerThread* worker,
    struct Renderer const* renderer,
    void* renderer_self);

#endif
