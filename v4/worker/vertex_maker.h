#ifndef V4_WORKER_VERTEX_MAKER_H
#define V4_WORKER_VERTEX_MAKER_H

/*
 * A MODEL'S VERTICES, as a renderer sends them to its GPU: a pure calculation, and most of the work
 * that a zone is. It is done where the zone is made, on the background thread, or by Scene, in
 * pieces (scene/upload.c). What they look like is the renderer's affair and nobody else's. It names
 * a maker (RendererFeatures.vertex_maker), a number; whoever makes a zone asks the maker for so
 * many bytes; and the renderer gets the bytes with the zone's upload (scene/commands.h, struct
 * ModelInstance). Nobody in between knows a format.
 *
 * The makers are written in platform/ (platform/vertex_makers.c), beside the renderers, and handed
 * in before the thread starts.
 */
#include "toridraw_types.h"

#include <stddef.h>

struct VertexMaker
{
    /* The most that a face takes. */
    size_t face_bytes;
    /* What this model takes. 0: the renderer draws it with each picture (it is none, has no face,
     * or too many of them). */
    size_t (*measure_bytes)(struct ToriDraw_ModelHandle model);
    /* `place`: from its zone's corner. On the background thread: it reads the model and nothing of
     * the client. */
    void (*make_vertices)(
        struct ToriDraw_ModelHandle model,
        struct ToriDraw_Position const* place,
        void* out);
};

/* By number; 0 is none. The table is constant, and outlives all. */
void
VertexMakers_SetTable(
    struct VertexMaker const* makers,
    int count);
struct VertexMaker const*
VertexMaker_GetByNumber(int number);

#endif
