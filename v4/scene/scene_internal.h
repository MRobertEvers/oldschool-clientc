#ifndef V4_SCENE_INTERNAL_H
#define V4_SCENE_INTERNAL_H

/* scene/ alone. */
#include "scene/recipe.h"
#include "scene/scene.h"
#include "task/asyncio.h"

struct Task_SceneUpload;

enum
{
    SLOTS_PER_PAGE = 1024,
    ASSET_HASH_ROWS = 1024,
    /* Vertices: about 1 ms on a slow phone. */
    MAX_VERTICES_PER_STEP = 8192
};

struct SceneList
{
    SceneId first;
    SceneId last;
};

enum SlotUse
{
    SLOT_FREE,
    SLOT_ASSET,
    SLOT_GROUP,
    SLOT_INSTANCE,
    SLOT_FREE_PENDING /* nobody's any more: it waits to be freed (struct SceneDeferredFree) */
};

enum LoadState
{
    LOAD_QUEUED, /* in Scene::queued */
    LOAD_RUNNING,
    LOAD_ENDED /* without data: the cache has it not */
};

/* What an id stands for. It stays where it is. A map has some 26,000 of them, most of them
 * instances: so the small fields are a byte each, and the union is no larger than `instance`. */
struct SceneSlot
{
    enum SlotUse use : 8;
    /* An asset or a group. */
    bool is_sent;  /* the renderer or the mixer may know it: it has to hear when it goes */
    bool is_ready; /* filled; of a group: may be shown */
    /* In the one list it can be in: the free, the wanted, the unlocked, or its group's things. */
    SceneId next;
    SceneId prev;
    struct Task_SceneUpload* upload_task; /* that is at it. NULL: none */
    union
    {
        struct
        {
            enum SceneKind kind : 8;
            enum LoadState load : 8;
            bool is_loaded;             /* `data` */
            bool is_outdated;           /* an icon that loads: once more, when that has ended */
            bool texture_pending;       /* a texture that is counted in Scene::textures_pending */
            int cache_id;               /* of a body: a number made of its recipe */
            struct SceneRecipe* recipe; /* a body's own copy, only its words; else NULL */
            SceneId next_in_row;        /* of its key */
            int locks;
            size_t bytes;
            union SceneData data;
        } asset;
        struct
        {
            enum SceneGroup kind : 8;
            bool is_complete;
            bool is_shown; /* asked for */
            int corner_x;  /* of a still one */
            int corner_z;
            struct SceneList instances;
            int vertex_maker;      /* of the vertices that came with its things */
            uint64_t content_hash; /* 0: not known, or a thing of it is gone since */
        } group;
        struct
        {
            SceneId group;
            struct ToriDraw_ModelHandle
                model; /* kind NONE: one that shows a body, and none is here yet */
            struct ToriDraw_Position place;
            struct ModelInstancePose* is_shown; /* NULL: `model` is its own */
            void const* vertices; /* that came with it, until its group is up. NULL: none */
        } instance;
    } u;
};

/* A thing that shows a body. */
struct ModelInstancePose
{
    SceneId shared_model; /* locked */
    struct ScenePose pose;
    /* Its own vertices, and its own transparency when the body has any; all else is the body's. One
     * block, made when it is first posed. NULL: it shows the body's model itself. */
    struct ToriDraw_Model* posed;
    hsl16_t* colours; /* `posed`'s own, while it is tinted. NULL: the body's */
    /* The sequences that were asked for last, and are locked: the action's, the move's. */
    int sequences[2];
    SceneId animations[2];
    uint32_t pose_number; /* of all poses that there ever were: a new one with each change */
    struct MergedPosedModel* merged; /* NULL: it is not drawn as one with others */
};

/* An instance that shows several others as one model (Scene_MergePosedInstances). The first of them
 * has this. */
struct MergedPosedModel
{
    SceneId id;
    int count;
    struct MergedModelSource
    {
        uint32_t pose_number;
        int height; /* above the first one */
    } sources[];
};

/* What a reader may still read: it is freed when he has gone past the command `after`. */
struct SceneDeferredFree
{
    uint64_t after;
    int models; /* about so many are freed with it: counted by deferred_free.c */
    SceneId id; /* a slot, with all that it has. 0: none */
    enum SlotUse slot_use;
    struct ToriDraw_ModelHandle model; /* kind NONE: none */
    void* block;                       /* NULL: none */
    /* What a thing showed before: the body, which is locked, and how it was posed and coloured. */
    SceneId shared_model; /* 0: none */
    struct ToriDraw_Model* posed;
    hsl16_t* colours;
};

/* The oldest first. */
struct SceneDeferredFreeList
{
    struct SceneDeferredFree* entries;
    int first;
    int end;
    int capacity;
    int models; /* of all of them */
};

struct Scene
{
    struct SceneCommands* to_renderer; /* NULL: nobody draws */
    struct MixerCommands* to_mixer;    /* NULL: nobody plays */
    struct SceneRendererNeeds needs;
    uint32_t reset_count; /* SCENE_RESET, counted */
    /* The reader has stopped (commands.h): nothing is written until he has read SCENE_RESET. */
    bool commands_suspended;
    struct SceneDeferredFreeList renderer_frees;
    struct SceneDeferredFreeList mixer_frees;
    bool free_task_runs; /* the Task that frees them is there */
    struct SceneUnusedSongs
    {
        struct ToriRS_MusicPlayer** all;
        int count;
        int cap;
    } unused_songs; /* until they are taken */
    struct SceneCounts counts;
    uint32_t pose_count; /* poses that were made since the start */
    struct ToriDraw_Scene* toridraw_scene;

    struct SceneSlot** pages;
    int page_count;
    int slot_count; /* ever used, and slot 0 */
    SceneId free_slot;
    SceneId asset_rows[ASSET_HASH_ROWS]; /* assets, by key */

    /* Textures apart: others wait for them, and they for nobody. So they are not among those that
     * may run at once. */
    struct SceneList queued_textures;
    /* What is of use at one moment only, sequences and sounds, waits for no bank full of icons
     * either: an attack is over in a second. */
    struct SceneList queued_urgent;
    int loads_running;  /* of the others */
    int urgent_running; /* of queued_urgent: as many again */
    struct SceneList queued;
    struct SceneList cached; /* the longest first */
    size_t cached_bytes;
    size_t cache_limit_bytes;

    bool texture_locked[TORIDRAW_TEXTURE_ID_CAPACITY]; /* locked by Scene itself */
    /* How many are not up yet, and not known to be missing. The trigger is primed while there are
     * any. */
    int textures_pending;
    struct ToriRS_Trigger textures_ready;
    struct ToriRS_TriggerOwner textures_owner;

    struct SceneReadyList
    {
        SceneId* ids;
        int count;
        int cap;
    } ready_models, ready_models_and_sprites; /* since they were asked for */
};

struct SceneSlot*
SceneSlot_GetById(
    struct Scene const* s,
    SceneId id);
/* Goes onto the GPU, if there is one. Interface models do not: their vertices are made with
 * every frame. */
static inline bool
SceneKind_IsUploaded(enum SceneKind kind)
{
    return kind == SCENE_SPRITE || kind == SCENE_FONT || kind == SCENE_TEXTURE;
}
/* Belongs to the mixer; the renderer never sees it. */
static inline bool
SceneKind_IsSound(enum SceneKind kind)
{
    return kind == SCENE_SOUND || kind == SCENE_SONG || kind == SCENE_JINGLE;
}
void
Scene_LockModelTextures(
    struct Scene* s,
    struct ToriDraw_Model const* model);
/* A renderer writes facts about the textures into the vertices: so a static group, and with a
 * GPU a cache model, waits until all textures are ready (`textures_ready`). */
bool
Scene_MustWaitForTextures(
    struct Scene const* s,
    SceneId id);
/* The asset is loaded and uploaded. A group is shown now, if it is to be. */
void
Scene_MarkReady(
    struct Scene* s,
    SceneId id);
/* Hands a complete group to the renderer by a command. It is ready with that. */
void
Scene_SendGroup(
    struct Scene* s,
    SceneId id);
/* The group's instances that have a model, with the vertices that came with them if they suit
 * the renderer. The caller frees the list (ToriMem_Scene). */
struct ModelInstance*
Scene_ListInstances(
    struct Scene const* s,
    SceneId group,
    int* count);
/* The renderer has not read for a long time: drops all commands and writes none until it has
 * read SCENE_RESET. */
void
Scene_SuspendCommands(struct Scene* s);
/* deferred_free.c. Of `gone` all but `after` and `models` is said. It is freed when the renderer
 * has gone past the last command that was written; or now, if he has. */
void
Scene_FreeWhenDrawn(
    struct Scene* s,
    struct SceneDeferredFree gone);
/* The same for a sound or song, which the mixer may still read. */
void
Scene_FreeSoundWhenPlayed(
    struct Scene* s,
    SceneId id);

/* Something can be freed now: CreateTask_SceneDeferredFree has work. */
bool
Scene_HasFreeable(struct Scene const* s);
/* Frees everything that waits, read or not. When Scene is freed. */
void
Scene_FreeAllDeferred(struct Scene* s);
struct ToriRS_Task*
CreateTask_SceneDeferredFree(struct Scene* s);
/* scene.c, for deferred_free.c: a slot and all that it has. */
void
SceneSlot_FreeContents(
    struct Scene* s,
    SceneId id,
    enum SlotUse was);
/* The asset or group is being removed: the Task goes on with the next one. */
void
SceneUpload_CancelTask(struct Task_SceneUpload* sender);
/* An instance of the group was removed during the upload. */
void
SceneUpload_RemoveInstance(
    struct Task_SceneUpload* sender,
    SceneId thing);
/* All that is not up, the textures first. */
struct ToriRS_Task*
CreateTask_SceneUploadAll(struct Scene* s);
/* For model_instance_pose.c: a thing of a moving group that has nothing to show yet; and what it
 * shows from now on, `model`, which is the caller's (NULL: what it showed, unchanged), at `place`.
 * Returns what it shows. */
SceneId
ModelInstance_New(
    struct Scene* s,
    SceneId group);

/* The instance shows this model, which stays the caller's (NULL: the same as before), at
 * `place`. Returns what it shows. */
struct ToriDraw_Model const*
ModelInstance_SetModel(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_Model const* model,
    struct ToriDraw_Position const* place);
/* model_instance_pose.c. What a thing showed before: the body is unlocked. */
void
ScenePosedModel_Free(
    struct Scene* s,
    SceneId body,
    struct ToriDraw_Model* posed,
    hsl16_t* colours);

/* merged_instance.c. The instance is not drawn as one with others any more. Does nothing if it was
 * not. */
void
ModelInstance_RemoveMerged(
    struct Scene* s,
    SceneId id);

/* Frees the pose of an instance that is removed. */
void
ModelInstancePose_Free(
    struct Scene* s,
    struct ModelInstancePose* shown);

#endif
