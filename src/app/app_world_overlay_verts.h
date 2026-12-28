#ifndef APP_WORLD_OVERLAY_VERTS_H
#define APP_WORLD_OVERLAY_VERTS_H

/*
 * Triangles for a depth renderer's world overlay (struct ToriRS_WorldOverlayVertex), as
 * many as are drawn: the memory is there from the first one on, and is given back by the
 * frame that has none.
 */

#include "mem/torirs_mem.h"
#include "render/torirs_render.h"

#include <assert.h>
#include <stddef.h>

struct AppWorldOverlayVerts
{
    struct ToriRS_WorldOverlayVertex* at;
    int count;
    int capacity;
};

/* Room for `count` more behind the last: the first of them. */
static inline struct ToriRS_WorldOverlayVertex*
AppWorldOverlayVerts_Add(
    struct AppWorldOverlayVerts* verts,
    int count)
{
    enum
    {
        AT_FIRST = 384
    };

    assert(verts);
    assert(count > 0);
    if( verts->count + count > verts->capacity )
    {
        int capacity = verts->capacity ? verts->capacity : AT_FIRST;

        while( capacity < verts->count + count )
            capacity *= 2;
        verts->at = ToriMem_Realloc(ToriMem_Render(), verts->at, (size_t)capacity * sizeof(*verts->at));
        assert(verts->at);
        verts->capacity = capacity;
    }
    verts->count += count;
    return verts->at + verts->count - count;
}

static inline void
AppWorldOverlayVerts_Free(struct AppWorldOverlayVerts* verts)
{
    assert(verts);
    ToriMem_Free(ToriMem_Render(), verts->at);
    *verts = (struct AppWorldOverlayVerts){ 0 };
}

#endif
