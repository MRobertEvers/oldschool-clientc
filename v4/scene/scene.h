#ifndef V4_SCENE_H
#define V4_SCENE_H

/*
 * Every asset under an id, which is there before the asset is. It calls nobody: what the renderer
 * and the mixer have to know it hands over as data (scene/commands.h).
 *
 * To show something, lock it and keep the id. A Load fills it later, and the next picture finds it
 * with Scene_GetAsset; of models and sprites Scene says which ones are filled now
 * (Scene_TakeReadyModel, Scene_TakeReadyModelOrSprite). Until
 * then the old one is drawn, or nothing.
 *
 *     lock      an empty id, and a Load is wanted for it. Again: the same id.
 *     load      Scene_NextRequest says what is wanted. GameCore loads it and gives it with
 *               Scene_SetAssetData; with a GPU it is uploaded then, and filled when that is done.
 *               What the cache does not have stays empty for good.
 *     unlock    by all: it stays until the unlocked ones together are over `keep_bytes`; then the
 *               one unlocked the longest ago goes. One that is loading is loaded first.
 *
 * A GROUP is what is drawn together: a zone that stands still, or what moves. Its things have ids
 * too.
 *
 * THE VERTICES of a zone are made once, before it is uploaded: by the background thread, which
 * sends them with the zone, or here, by the Task that uploads it, a piece at a time. How they look
 * is the renderer's affair (worker/vertex_maker.h).
 *
 * The textures that a model names are locked here, once, and stay, as in v3.
 *
 * A BODY is what is put together: an npc, a dressed player, a loc, an icon. It is an asset too,
 * named by its recipe (scene/recipe.h) and not by an id of the cache. Whoever moves shows a body in
 * its own pose: for each picture in which it is seen, Scene_ShowPosedModel.
 */

#include "scene/commands.h"

#include <stddef.h>

struct Scene;
struct SceneRecipe;
struct ToriDraw_Model;
struct ToriDraw_Scene;
struct ToriDraw_Sprite;
struct ToriRS_MusicPlayer;
struct ToriRS_Task;
struct ToriRS_Trigger;

/* What the renderer that runs wants of Scene (RendererFeatures). All 0, as for the software one: an
 * asset is filled when it is in memory, no vertices are made, and nothing is asked for. */
struct SceneRendererNeeds
{
    bool uploads;     /* sprites, fonts, textures and zones are to go onto a GPU */
    int vertex_maker; /* of a zone's vertices. 0: none */
};

/* The buffers outlive it. `to_renderer` NULL: nobody draws;
 * `to_mixer` NULL: nobody plays. Then nothing is written, and what goes is freed at once.
 * `model_vertices`: of the largest model that the software renderer can draw (the revision's
 * [memory] model_scratch). */
struct Scene*
Scene_New(
    struct SceneCommands* to_renderer,
    struct SceneRendererNeeds needs,
    struct MixerCommands* to_mixer,
    int model_vertices,
    size_t keep_bytes);
/* After GameCoreScheduler_FreeTasks, and after the renderer and the mixer have ended: what is
 * unread in the buffers names what is gone then. Between the two calls the
 * caller takes its songs back (Scene_TakeUnusedSong). */
void
Scene_FreeAssets(struct Scene* s);
void
Scene_Free(struct Scene* s); /* NULL is fine */

/* ---- assets ---- */

SceneId
Scene_LockAsset(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id);
/* A model or an icon that is built by a recipe, which is copied. Locked like any other asset. */
SceneId
Scene_LockRecipe(
    struct Scene* s,
    struct SceneRecipe const* recipe);
/* A sprite that the caller has made and hands over: ready at once, and freed when it is
 * unlocked. */
SceneId
Scene_AddLockedSprite(
    struct Scene* s,
    struct ToriDraw_Sprite* sprite);
/* The same of one with several frames; the array stays the caller's. */
SceneId
Scene_AddLockedSpriteFrames(
    struct Scene* s,
    struct ToriDraw_Sprite* const* frames,
    int count);
/* The same for a model, which is lit and has its final size. */
SceneId
Scene_AddLockedModel(
    struct Scene* s,
    struct ToriDraw_Model* model);
void
Scene_UnlockAsset(
    struct Scene* s,
    SceneId id);
/* The asset's data. NULL: it is not ready. */
union SceneData const*
Scene_GetAsset(
    struct Scene const* s,
    SceneId id);
/* A model that became ready since the last call. 0: no more. */
SceneId
Scene_TakeReadyModel(struct Scene* s);
/* The same for a second reader who shows sprites too. A sprite that the cache does not have is
 * among them. */
SceneId
Scene_TakeReadyModelOrSprite(struct Scene* s);
/* The cache does not have this asset: it will never be ready, so nothing is drawn for it. */
bool
Scene_IsMissing(
    struct Scene const* s,
    SceneId id);

/* A sprite's number in the cache. -1: the client has made it. */
int
Scene_FindSpriteCacheId(
    struct Scene const* s,
    SceneId id);

/* Those that run have a turn each in every frame, and a bank that is opened wants eight hundred. */
#define SCENE_LOADS_AT_ONCE 12
/* An asset that is to be loaded. */
struct SceneRequest
{
    SceneId id;
    enum SceneKind kind;
    int cache_id;                     /* not for a body */
    struct SceneRecipe const* recipe; /* of a body, else NULL. Valid until Scene_EndRequest */
};
/* The next asset to load, the most urgent first. False: there is none, or SCENE_LOADS_AT_ONCE are
 * open already; ask again when one has ended, or was filled, for a model may want textures. For
 * each request GameCore loads the asset, calls Scene_SetAssetData if the cache has it, runs a
 * CreateTask_SceneUpload to its end if that returns false, and always calls Scene_EndRequest. If
 * the asset is unlocked meanwhile it is released only after that. */
bool
Scene_NextRequest(
    struct Scene* s,
    struct SceneRequest* out);
/* The loaded data of an asset. False: it is not ready before CreateTask_SceneUpload has uploaded
 * it. */
bool
Scene_SetAssetData(
    struct Scene* s,
    SceneId id,
    union SceneData const* data);
/* Without a Scene_SetAssetData before it the asset is missing for good (Scene_IsMissing). */
void
Scene_EndRequest(
    struct Scene* s,
    SceneId id);
/* A Task that frees what the renderer and the mixer have finished reading, or one that sends
 * everything again to a renderer that had stopped reading. NULL: neither is needed now. */
struct ToriRS_Task*
Scene_NextMaintenanceTask(struct Scene* s);
/* A song that nobody plays any more: whoever filled the asset with it frees it. NULL: no more. */
struct ToriRS_MusicPlayer*
Scene_TakeUnusedSong(struct Scene* s);

/* The player's brightness, 0..100, for all models: the palette, the textures' pixels, and the icons
 * that were drawn with them, which are loaded again. An icon that is shown stays as it is until its
 * new one is there. False: it was this one already. */
bool
Scene_SetBrightness(
    struct Scene* s,
    int percent);

/* Loads the texture and keeps it for good. */
void
Scene_LockTextureOnce(
    struct Scene* s,
    int name);
/* Fires when all textures that were asked for are loaded. NULL: they are. */
struct ToriRS_Trigger*
Scene_PendingTexturesTrigger(struct Scene* s);

/* ---- groups ---- */

/* A new group. `corner`: the south-west corner of a static group's zone, counted from the
 * world's; NULL for a dynamic group. */
SceneId
Scene_BeginGroup(
    struct Scene* s,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
/* A new instance. Takes the model. `place` is counted from the world's corner. A static group
 * takes no more after Scene_EndGroup. */
SceneId
Scene_AddToGroup(
    struct Scene* s,
    SceneId group,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
/* The instance's vertices, made already by this maker. If the renderer was changed since, they
 * are made again. Before Scene_EndGroup; they have to stay valid until the group's upload has
 * ended or the group is removed. */
void
Scene_SetInstanceVertices(
    struct Scene* s,
    SceneId id,
    int vertex_maker,
    void const* vertices);
/* A number for everything in a static group: two groups with the same number are the same.
 * Before Scene_EndGroup. 0, or never called: unknown. */
void
Scene_SetGroupHash(
    struct Scene* s,
    SceneId group,
    uint64_t content);
void
Scene_EndGroup(
    struct Scene* s,
    SceneId group);
/* Draws the group from now on, or as soon as it is ready. */
void
Scene_ShowGroup(
    struct Scene* s,
    SceneId group);
void
Scene_RemoveGroup(
    struct Scene* s,
    SceneId group);
/* Removes a static group that may come back unchanged: the renderer may keep its buffers. A
 * group from which an instance was removed is removed for good. */
void
Scene_ReleaseGroup(
    struct Scene* s,
    SceneId group);
/* Another model or position for an instance of a dynamic group; or the same model after its
 * vertices were changed. Takes the model. */
void
Scene_SetInstanceModel(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
void
Scene_RemoveInstance(
    struct Scene* s,
    SceneId id); /* a thing */
/* What the pointer is asked against: the thing's model as it stands, and its place. False: it is no
 * thing any more, or it has no model yet. */
bool
Scene_FindInstance(
    struct Scene const* s,
    SceneId id,
    struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Position* place);

/* A new instance in the dynamic group: the ground that these instances cover, as one flat patch
 * of this colour at the height of the lowest of them. 0: they cover nothing. */
SceneId
Scene_AddFootprint(
    struct Scene* s,
    SceneId group,
    SceneId const* things,
    int count,
    int colour);

/* ---- a body, posed ---- */

/* So far toward this colour, of 128; 0: none. -1 leaves a part of it as it is. */
struct SceneTint
{
    int8_t hue;
    int8_t saturation;
    int8_t lightness;
    int8_t weight;
};

/* Sequences are the cache's, and their frames. */
struct ScenePose
{
    int action_sequence; /* -1 (and 0, as in v3): none */
    int action_frame;
    int base_sequence; /* how it stands or walks, or all that a loc or a graphic plays */
    int base_frame;
    bool base_is_walk; /* `move` is no mere standing: it goes on under an action that leaves room
                          for it */
    struct SceneTint tint;
    int fade; /* how much one sees through it, 0..254 */
    /* For what follows the ground (a loc whose type says so); NULL: it is as it is. The same at
     * each call. */
    struct SceneGround const* ground;
};

struct SceneGround
{
    /* At the south-west corner of each tile, x + z * size_x; less is up. */
    int16_t const* heights;
    int16_t const* above; /* of the floor over it; NULL: there is none */
    int size_x;
    int size_z;
    int type; /* contour_ground_type and _param of its type */
    int param;
    int x; /* where it stands, in fine units: a tile has 128 */
    int y;
    int z;
};

/* Instance `*thing` of the dynamic group (0: it is made now) shows the model `body`, which has
 * to be ready, in this pose and position. Locks the model and its animations. While an animation
 * is loading the old pose stays, at the new position. Returns the posed model, valid until the
 * next call for this instance. NULL: nothing can be drawn yet. */
struct ToriDraw_Model const*
Scene_ShowPosedModel(
    struct Scene* s,
    SceneId group,
    SceneId* thing,
    SceneId body,
    struct ScenePose const* pose,
    struct ToriDraw_Position const* place);
/* For who draws from back to front: an actor and the graphics around them are one model, whose
 * faces are sorted together. Else each graphic would be drawn wholly over the actor.
 *
 * Instances of Scene_ShowPosedModel: `body`, and `others`, which stand where it stands and may only
 * be higher. Returns the instance that shows them all as they are posed now; it is the same one at
 * each call, and its model is only made anew after one of them was posed anew. It is removed with
 * `body`, or by a call with a count of 0, which returns `body`. */
SceneId
Scene_MergePosedInstances(
    struct Scene* s,
    SceneId body,
    SceneId const* others,
    int count);

/* Of an ended still group, once the textures that are on their way are there: makes the vertices
 * that it lacks, asks for the upload of its parts, a few at a time, and ends when it is on the GPU.
 * It may be dropped meanwhile. With SceneRendererNeeds.uploads false there is nothing to be
 * done. */
struct ToriRS_Task*
CreateTask_SceneUpload(
    struct Scene* s,
    SceneId id);

/* The renderer lost its GPU, or is another one: SCENE_RESET is written here and now, and by the
 * Task everything again. What has to be uploaded again is empty until then. */
struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s);
/* Another renderer runs. CreateTask_SceneResend has to follow. */
void
Scene_SetRendererNeeds(
    struct Scene* s,
    struct SceneRendererNeeds needs);

/* Since the start. */
struct SceneCounts
{
    uint32_t vertex_steps; /* pieces of vertices that were made here */
    uint32_t uploads;      /* requests */
    uint32_t
        cached_groups;  /* groups that the renderer had still: nothing was made or sent for them */
    uint32_t merges;    /* models that Scene_MergePosedInstances has made */
    int deferred_frees; /* now: what is freed when the reader has gone past it */
};
struct SceneCounts
Scene_GetCounts(struct Scene const* s);

/* ---- sound ---- */

void
Scene_SetVolume(
    struct Scene* s,
    enum ToriRS_AudioBus bus,
    int volume);
void
Scene_PlayVoice(
    struct Scene* s,
    int voice,
    struct SceneVoiceSettings const* how); /* its sound is filled */
void
Scene_ChangeVoice(
    struct Scene* s,
    int voice,
    struct SceneVoiceSettings const* how);
void
Scene_StopVoice(
    struct Scene* s,
    int voice);

/* ---- for the software renderer, which reads as it draws ---- */

/* v3's scene: sprites and fonts by their id here, textures and animations by the cache's, and
 * the scratch memory for drawing models. Its list of events is always empty. */
struct ToriDraw_Scene*
Scene_GetToriDrawScene(struct Scene* s);

#endif
