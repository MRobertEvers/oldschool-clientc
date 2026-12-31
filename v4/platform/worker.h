#ifndef V4_PLATFORM_WORKER_H
#define V4_PLATFORM_WORKER_H

/*
 * THE BACKGROUND THREAD: whether this run has one is decided here and nowhere else, once, at the
 * start. All who may use it share it: the game is given the door to it (GameHost.worker), and
 * the renderer is told if it may draw with it. Nobody else starts a thread. The sound device's own
 * is the device's.
 *
 * MAILBOXES (v3's platform/platform_worker_thread.h). What is sent is a block that changes owner;
 * nothing is shared and nobody waits. Every Task of the game uses it so, and in no other way: the
 * Task stays here as the one who says what is made, and in which order. One channel, for sealed
 * tasks (worker/kinds.h):
 *
 *     a Task starts a sealed one             its parcel is posted, and the Task that waits is
 *                                            parked
 *     the thread does it, a unit at a time   beside the others that it has
 *     the answer is posted back              the next frame, or a nap, takes it, and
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

/* Starts the background thread. NULL: this run has none: no spare core, no memory for it
 * ([memory] worker_heap_mb=0), switched off by the player, or a frame-locked run. `out`: what it
 * can do. */
struct ToriPlatform_WorkerThread*
Worker_Start(
    struct PlatformConfig const* config,
    struct WorkerFeatures* out);
/* After all that use it. NULL is fine. */
void
Worker_Stop(struct ToriPlatform_WorkerThread* worker);
/* Once a frame. True: the thread has died; `out` is emptied. */
bool
Worker_CheckDied(
    struct ToriPlatform_WorkerThread* worker,
    struct WorkerFeatures* out);

/* From now on this renderer draws with the thread too, whenever it is free when a frame begins. */
void
Worker_AttachRenderer(
    struct ToriPlatform_WorkerThread* worker,
    struct Renderer const* renderer,
    void* renderer_self);

#endif
