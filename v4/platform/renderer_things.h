#ifndef V4_PLATFORM_RENDERER_THINGS_H
#define V4_PLATFORM_RENDERER_THINGS_H

/*
 * What Scene has told a renderer of the things in groups: the model and the place by their id. With
 * it a picture's list of ids becomes v3's draw commands. Used by every renderer; it knows no GPU.
 */
#include "render/torirs_render.h"
#include "scene/scene_host.h"

#include <stdbool.h>
#include <stdint.h>

struct Picture;

/* A group or a thing. */
struct Told
{
    /* A group: which one of all that there ever were. A thing: its group's. 0: nothing. Ids are
     * used again, so a thing whose group has another number now is gone with its group. */
    uint32_t number;
    SceneId group; /* of a thing; a group: 0 */
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;
    /* Of a group. */
    enum SceneGroup kind;
    bool shown;
    /* A still group: its zone. */
    int zone_x;
    int zone_z;
    /* Of a thing: sent with each picture, though its group stands still. */
    bool loose;
    /* Of a thing: which of all the poses there ever were it has now. */
    uint32_t pose;
    void const*
        baked; /* of a thing: its vertices, until its group is shown. NULL: there are none */
};

struct RendererThings
{
    struct Told* told; /* by id */
    int count;
    uint32_t numbers;
};

void
RendererThings_Free(struct RendererThings* t);
struct Told*
RendererThings_Group(
    struct RendererThings* t,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
struct Told*
RendererThings_Add(
    struct RendererThings* t,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
/* A group, or a thing of one that is there. Things are not told of when their group goes, and an
 * asset may have the id since. */
bool
RendererThings_IsKnown(
    struct RendererThings const* t,
    SceneId id);
/* An id that was told of. */
struct Told*
RendererThings_Get(
    struct RendererThings const* t,
    SceneId id);
void
RendererThings_Remove(
    struct RendererThings* t,
    SceneId id); /* a group's things too */
void
RendererThings_RemoveWithGroup(struct RendererThings* t);

/* The draw of the picture's `at`-th in the world. False: nothing is drawn there. `deck`: that of
 * the one before it, 0 for the first: on which boat's deck it is. */
bool
RendererThings_MakeDraw(
    struct RendererThings const* t,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out);

#endif
