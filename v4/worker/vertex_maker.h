#ifndef V4_WORKER_VERTEX_MAKER_H
#define V4_WORKER_VERTEX_MAKER_H

/*
 * A MODEL'S VERTICES, as a renderer sends them to its GPU, made where the zone is made: most of the
 * work that a zone is. What they look like is the renderer's affair and nobody else's. It names a
 * maker (RendererFeatures.vertex_maker), a number that goes with the message; the thread asks the
 * maker for so many bytes; and the bytes come back to the renderer through Scene (scene_host.h,
 * `baked`). Nobody in between knows a format.
 *
 * The makers are written in platform/ (platform/vertices.c), beside the renderers, and handed in
 * before the thread starts.
 */
#include "toridraw_types.h"

#include <stddef.h>

struct VertexMaker
{
    /* The most that a face takes. */
    size_t face_bytes;
    /* What this model takes. 0: the maker leaves it to the renderer (it is none, has no face, or
     * too many of them). */
    size_t (*bytes)(struct ToriDraw_ModelHandle model);
    /* `place`: from its zone's corner. On the background thread: it reads the model and nothing of
     * the client. */
    void (*make)(
        struct ToriDraw_ModelHandle model,
        struct ToriDraw_Position const* place,
        void* out);
};

/* By number; 0 is none. The table is constant, and outlives all. */
void
VertexMakers_Set(
    struct VertexMaker const* makers,
    int count);
struct VertexMaker const*
VertexMaker_Get(int number);

#endif
