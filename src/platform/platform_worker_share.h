#ifndef PLATFORM_WORKER_SHARE_H
#define PLATFORM_WORKER_SHARE_H

/*
 * A HAND WITH THE FRAME: the worker thread helps the game thread draw.
 *
 * Not the mailbox (platform_worker.h), and against its rule: there a block changes
 * owner and nothing is shared; here both threads read one scene and write one picture
 * at the same time, and the game thread waits before it goes on. So it has a header
 * of its own and rules of its own:
 *
 *   - The game thread opens a share, does the work itself, and closes it. While it is
 *     open neither thread changes the scene, and the two never write one place
 *     (ToriDraw's frame kernels see to that; toridraw_frame_kernel.h).
 *   - The worker comes when it is free: between two turns, before its messages. In the
 *     middle of a turn it does not stop, and if the share has closed by the time it
 *     looks, it missed it. The game thread waits only for a worker that has come, so a
 *     frame is never held up by a load -- it is drawn by one thread.
 *   - The work allocates from groups any thread may use, outside the worker's cap.
 *
 * Only where the platform's chart says its worker takes renderer work
 * (TORIPLATFORM_WORKER_USE_RENDERER, platform_features.h). A browser's has a memory of
 * its own and does not; opening a share there aborts.
 */

struct Platform_Worker;

/** Offer `work(argument)` to the worker. Game thread; one share at a time. */
void
Platform_WorkerShare_Open(
    struct Platform_Worker* worker,
    void (*work)(void* argument),
    void* argument);

/** Take the offer back, and wait for the worker if it took it. */
void
Platform_WorkerShare_Close(struct Platform_Worker* worker);

/** Let another thread have this core, while waiting for one inside a share. */
void
Platform_WorkerShare_Yield(void);

#endif
