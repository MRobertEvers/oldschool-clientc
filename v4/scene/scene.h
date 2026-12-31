#ifndef V4_SCENE_H
#define V4_SCENE_H

/*
 * Every asset under an id, which is there before the asset is. It calls nobody: what the renderer
 * and the mixer have to know it hands over as data (scene/commands.h).
 *
 * To show something, lock it and keep the id. A Load fills it later, and the next picture finds it
 * with Scene_Get; of models and sprites Scene says which ones are filled now
 * (Scene_NextFilledModel, Scene_NextFilledModelOrSprite). Until
 * then the old one is drawn, or nothing.
 *
 *     lock      an empty id, and a Load is wanted for it. Again: the same id.
 *     load      Scene_NextRequest says what is wanted. GameCore loads it and gives it with
 *               Scene_FillAsset; with a GPU it is uploaded then, and filled when that is done. What
 *               the cache does not have stays empty for good.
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
 * its own pose: for each picture in which it is seen, Scene_ShowBody.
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
struct SceneNeeds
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
    struct SceneNeeds needs,
    struct MixerCommands* to_mixer,
    int model_vertices,
    size_t keep_bytes);
/* After GameCoreScheduler_Clear, and after the renderer and the mixer have ended: what is unread in
 * the buffers names what is gone then. Between the two calls the
 * caller takes its songs back (Scene_TakeUnusedSong). */
void
Scene_FreeAssets(struct Scene* s);
void
Scene_Free(struct Scene* s); /* NULL is fine */

/* ---- assets ---- */

SceneId
Scene_Lock(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id);
/* A SCENE_MODEL (SceneData::body), or the SCENE_SPRITE of an icon. The recipe is copied. */
SceneId
Scene_LockBody(
    struct Scene* s,
    struct SceneRecipe const* recipe);
/* A SCENE_SPRITE that the caller has made and gives away: filled at once. Nobody can ask for it
 * again, so it goes when it is unlocked. */
SceneId
Scene_LockMade(
    struct Scene* s,
    struct ToriDraw_Sprite* sprite);
/* The same of a body. The model is lit, and as large as it is to be. */
SceneId
Scene_LockMadeBody(
    struct Scene* s,
    struct ToriDraw_Model* model);
void
Scene_Unlock(
    struct Scene* s,
    SceneId id);
/* NULL while it is empty. */
union SceneData const*
Scene_Get(
    struct Scene const* s,
    SceneId id);
/* A model or a body that has been filled since the last call; 0: no more. */
SceneId
Scene_NextFilledModel(struct Scene* s);
/* The same for somebody else, who shows sprites too. A sprite that stays empty for good
 * (Scene_IsMissing) is among them. */
SceneId
Scene_NextFilledModelOrSprite(struct Scene* s);
/* It stays empty for good: the cache has it not. So nothing is to be drawn, not even an old one. */
bool
Scene_IsMissing(
    struct Scene const* s,
    SceneId id);

/* A sprite's number in the cache. -1: it was made. */
int
Scene_GraphicId(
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
 * each request GameCore loads the asset, calls Scene_FillAsset if the cache has it, runs a
 * CreateTask_SceneUpload to its end if that returns false, and always calls Scene_EndRequest. If
 * the asset is unlocked meanwhile it is released only after that. */
bool
Scene_NextRequest(
    struct Scene* s,
    struct SceneRequest* out);
/* Takes ownership of `data`, but for the pixels of a texture, which must outlive Scene. False: the
 * asset has to be uploaded first (CreateTask_SceneUpload), and is not to be seen until then. */
bool
Scene_FillAsset(
    struct Scene* s,
    SceneId id,
    union SceneData const* data);
/* Without a Scene_FillAsset before it the asset is missing for good (Scene_IsMissing). */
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

/* Loads the texture that a model's face names (its cache id; -1: none) and keeps it for good. */
void
Scene_LockTexture(
    struct Scene* s,
    int name);
/* Fires when all textures that were asked for are loaded. NULL: they are. */
struct ToriRS_Trigger*
Scene_PendingTexturesTrigger(struct Scene* s);

/* ---- groups ---- */

/* `corner`: the south-west corner of a still group's zone, counted from the world's; NULL for a
 * moving one. */
SceneId
Scene_GroupBegin(
    struct Scene* s,
    enum SceneGroup kind,
    struct ToriDraw_Position const* corner);
/* Takes the model. `place` is counted from the world's corner. To a still group only before its
 * end. */
SceneId
Scene_GroupAdd(
    struct Scene* s,
    SceneId group,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
/* The thing's vertices are made already, by this maker. (If the renderer is another one since, they
 * are made again.) Before the group's end; good until the end of the group's
 * CreateTask_SceneUpload, or until the group is dropped. */
void
Scene_SetVertices(
    struct Scene* s,
    SceneId id,
    int vertex_maker,
    void const* vertices);
/* A number for all that is drawn of a still group: another zone with the same one is the same,
 * thing by thing. Before its end. 0, or never called: nobody knows. */
void
Scene_SetContent(
    struct Scene* s,
    SceneId group,
    uint64_t content);
void
Scene_GroupEnd(
    struct Scene* s,
    SceneId group);
/* A still group is shown when it is asked for and all of it is up. */
void
Scene_GroupShow(
    struct Scene* s,
    SceneId group);
void
Scene_GroupDrop(
    struct Scene* s,
    SceneId group);
/* The same of a still group that may come again as it is: a renderer may hold it (commands.h). One
 * of which a thing was removed is not what comes again. */
void
Scene_GroupLetGo(
    struct Scene* s,
    SceneId group);
/* A thing of a moving group: its model was posed where it is, or is another one, which is taken. */
void
Scene_SetPosed(
    struct Scene* s,
    SceneId id,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place);
void
Scene_Remove(
    struct Scene* s,
    SceneId id); /* a thing */
/* What the pointer is asked against: the thing's model as it stands, and its place. False: it is no
 * thing any more, or it has no model yet. */
bool
Scene_FindThing(
    struct Scene const* s,
    SceneId id,
    struct ToriDraw_ModelHandle* model,
    struct ToriDraw_Position* place);

/* A new thing of the moving group: what these things cover of the ground, as one flat patch of this
 * colour, as low as the lowest of them. 0: they cover nothing. */
SceneId
Scene_AddGroundPatch(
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
    int action; /* -1 (and 0, as in v3): none */
    int action_frame;
    int move; /* how it stands or walks, or all that a loc or a graphic plays */
    int move_frame;
    bool walks; /* `move` is no mere standing: it goes on under an action that leaves room for it */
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

/* `*thing` (0: not yet) of the moving group shows `body`, which is filled, in this pose. It locks
 * the body, and the sequences. While they are loading it stays as it is, in its new place; at first
 * there is nothing. Returns its model, good until the next call for it; NULL: there is nothing to
 * be drawn yet. */
struct ToriDraw_Model const*
Scene_ShowBody(
    struct Scene* s,
    SceneId group,
    SceneId* thing,
    SceneId body,
    struct ScenePose const* pose,
    struct ToriDraw_Position const* place);

/* Of an ended still group, once the textures that are on their way are there: makes the vertices
 * that it lacks, asks for the upload of its parts, a few at a time, and ends when it is on the GPU.
 * It may be dropped meanwhile. With SceneNeeds.uploads false there is nothing to be done. */
struct ToriRS_Task*
CreateTask_SceneUpload(
    struct Scene* s,
    SceneId id);

/* The renderer lost its GPU, or is another one: SCENE_BEGIN is written here and now, and by the
 * Task everything again. What has to be uploaded again is empty until then. */
struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s);
/* Of another renderer. Then CreateTask_SceneResend. */
void
Scene_SetNeeds(
    struct Scene* s,
    struct SceneNeeds needs);

/* Since the start. */
struct SceneCounts
{
    uint32_t bakes;   /* pieces of vertices that were made here */
    uint32_t uploads; /* requests */
    uint32_t held;    /* groups that the renderer had still: nothing was made or sent for them */
    int waiting;      /* now: what is freed when the reader has gone past it */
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
    struct SceneHow const* how); /* its sound is filled */
void
Scene_ChangeVoice(
    struct Scene* s,
    int voice,
    struct SceneHow const* how);
void
Scene_StopVoice(
    struct Scene* s,
    int voice);

/* ---- for the software renderer, which reads as it draws ---- */

/* v3's scene: sprites and fonts by their id here, textures and animations by the cache's, and the
 * scratch for drawing models. Its list of events is always empty. */
struct ToriDraw_Scene*
Scene_ToriDraw(struct Scene* s);

#endif
