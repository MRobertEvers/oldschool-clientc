#ifndef V4_PLATFORM_RENDERER_MODELS_H
#define V4_PLATFORM_RENDERER_MODELS_H

/*
 * The groups and models that a renderer has received (scene/commands.h), by SceneId. With them
 * a picture's list of ids becomes v3's draw commands. Every renderer uses it; it knows no GPU.
 *
 * A map has some 13,000 models, so a model's record is small, what only a group needs is beside it,
 * and the records are in pages: a page is allocated for the first id in it.
 */
#include "render/torirs_render.h"
#include "scene/commands.h"

#include <stdbool.h>
#include <stdint.h>

struct Picture;

struct RendererGroup
{
    uint32_t number; /* which one of all groups that there ever were */
    enum SceneGroup kind;
    bool shown;
    /* Of a still group: its zone. */
    int zone_x;
    int zone_z;
    uint32_t tag;     /* v3's zone store calls it so: the number of the group it was sent for */
    uint64_t content; /* SceneUpload's */
};

struct RendererModel
{
    struct ToriDraw_ModelHandle model;
    int x;
    int y;
    int z;
    /* 2048 is once round. */
    int16_t pitch;
    int16_t yaw;
    int16_t roll;
    /* It is sent with each picture, though its group stands still. */
    bool drawn_loose;
};

/* Of a model, for a renderer that has a GPU. */
struct RendererModelUpload
{
    /* While its group is uploaded: Scene's. NULL: none. */
    void const* vertices;
    uint32_t pose; /* which one of all poses that there ever were */
};

struct RendererRecord;

struct RendererModels
{
    bool
        has_gpu; /* then every page of records has one of uploads beside it. Set before the first */
    struct RendererRecord** pages;             /* by id. NULL: no id of it is known */
    struct RendererModelUpload** upload_pages; /* the same */
    int page_count;
    uint32_t group_numbers; /* given so far */
    uint32_t poses;
};

void
RendererModels_Free(struct RendererModels* m);

/* What is returned stays where it is until the group is removed. */
struct RendererGroup*
RendererModels_AddGroup(
    struct RendererModels* m,
    SceneId group,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
/* Stays where it is until its id is used again. */
struct RendererModel*
RendererModels_AddModel(
    struct RendererModels* m,
    SceneId group,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
/* Applies what a command says of groups and models. A command about an asset changes nothing. */
void
RendererModels_ApplyCommand(
    struct RendererModels* m,
    struct SceneCommand const* command);

/* A group, or a model whose group is there. No command says that a model goes with its group, and
 * an asset may have the id since. */
bool
RendererModels_IsKnown(
    struct RendererModels const* m,
    SceneId id);
/* NULL: the id is not a group's. */
struct RendererGroup*
RendererModels_FindGroup(
    struct RendererModels const* m,
    SceneId id);
/* The id is a known model's. */
struct RendererModel*
RendererModels_GetModel(
    struct RendererModels const* m,
    SceneId id);
/* Of the same, if `has_gpu`. */
struct RendererModelUpload*
RendererModels_GetUpload(
    struct RendererModels const* m,
    SceneId id);
/* A known id. With a group its models go too. */
void
RendererModels_RemoveRecord(
    struct RendererModels* m,
    SceneId id);

/* The draw command for entry `at` of the picture's world list. False: nothing is drawn there.
 * `deck`: the boat's deck that the entry before it was on, 0 for the first entry. */
bool
RendererModels_MakeDrawCommand(
    struct RendererModels const* m,
    struct Picture const* picture,
    int* deck,
    int at,
    struct ToriRS_RenderCommand* out);

#endif
