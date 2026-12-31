#ifndef GLOBALRASTER_POOL_H
#define GLOBALRASTER_POOL_H

#include "toridraw_frame_kernel.h"

/** Threads for a frame kernel. They spin between frames: a benchmark draws one after
 *  another, and a sleeping thread takes longer to wake than a phase lasts. */
struct GrPool;

struct GrPool*
gr_pool_new(int count);

void
gr_pool_free(struct GrPool* pool);

struct ToriDraw_FrameWorkers
gr_pool_workers(struct GrPool* pool);

#endif
