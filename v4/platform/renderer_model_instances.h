#ifndef V4_PLATFORM_RENDERER_MODEL_INSTANCES_H
#define V4_PLATFORM_RENDERER_MODEL_INSTANCES_H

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
struct RendererModelInstance
{
    /* A group: which one of all that there ever were. A thing: its group's. 0: nothing. Ids are
     * used again, so a thing whose group has another number now is gone with its group. */
    uint32_t group_number;
    SceneId group; /* of a thing; a group: 0 */
    struct ToriDraw_ModelHandle model;
    struct ToriDraw_Position place;
    /* Of a group. */
    enum SceneGroup kind;
    bool is_shown;
    /* A still group: its zone. */
    int zone_x;
    int zone_z;
    uint32_t tag; /* what v3's store calls it: the number of the group for which it was sent */
    uint64_t content_hash; /* SceneUpload's */
    /* Of a thing: sent with each picture, though its group stands still. */
    bool is_dynamic;
    /* Of a thing: which of all the poses there ever were it has now. */
    uint32_t pose;
    /* Of a thing, while its group is on its way to the GPU: Scene's. NULL: there are none. */
    void const* vertices;
};

struct RendererModelInstances
{
    struct RendererModelInstance* rows; /* by id */
    int count;
    uint32_t group_count;
    uint32_t pose_count;
};

void
RendererModelInstances_Free(struct RendererModelInstances* t);
struct RendererModelInstance*
RendererModelInstances_AddGroup(
    struct RendererModelInstances* t,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
struct RendererModelInstance*
RendererModelInstances_AddInstance(
    struct RendererModelInstances* t,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
/* Applies a command that concerns groups or instances; ignores the others. */
void
RendererModelInstances_HandleCommand(
    struct RendererModelInstances* t,
    struct SceneCommand const* command);
/* A group or an instance whose group still exists. Instances are not removed one by one, and
 * their ids may be used again. */
bool
RendererModelInstances_HasId(
    struct RendererModelInstances const* t,
    SceneId id);
/* An id that is known. */
struct RendererModelInstance*
RendererModelInstances_GetInstance(
    struct RendererModelInstances const* t,
    SceneId id);
void
RendererModelInstances_RemoveInstance(
    struct RendererModelInstances* t,
    SceneId id); /* a group's things too */
void
RendererModelInstances_RemoveAll(struct RendererModelInstances* t);

/* The draw command for entry `at` of the picture's paint order. False: nothing is drawn there.
 * `deck`: on which boat's deck the last entry was; 0 at the start. */
bool
RendererModelInstances_MakeDrawCommand(
    struct RendererModelInstances const* t,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out);

#endif
