#ifndef V4_PLATFORM_RENDERER_THINGS_H
#define V4_PLATFORM_RENDERER_THINGS_H

/*
 * What a renderer has read of the things in groups: the model and the place by their id. With it a
 * picture's list of ids becomes v3's draw commands. Used by every renderer; it knows no GPU.
 */
#include "render/torirs_render.h"
#include "scene/commands.h"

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
    uint32_t tag;     /* what v3's store calls it: the number of the group for which it was sent */
    uint64_t content; /* SceneUpload's */
    /* Of a thing: sent with each picture, though its group stands still. */
    bool loose;
    /* Of a thing: which of all the poses there ever were it has now. */
    uint32_t pose;
    /* Of a thing, while its group is on its way to the GPU: Scene's. NULL: there are none. */
    void const* vertices;
};

struct RendererThings
{
    struct Told* told; /* by id */
    int count;
    uint32_t numbers;
    uint32_t poses;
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
/* All that a command says of groups and things. Of the others: nothing. */
void
RendererThings_Handle(
    struct RendererThings* t,
    struct SceneCommand const* command);
/* A group, or a thing of one that is there. No command says that a thing goes with its group, and
 * an asset may have the id since. */
bool
RendererThings_IsKnown(
    struct RendererThings const* t,
    SceneId id);
/* An id that is known. */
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
