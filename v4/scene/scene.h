#ifndef V4_SCENE_H
#define V4_SCENE_H

/*
 * Every asset under an id, which is there before the asset is.
 *
 * To show something, lock it and keep the id. A Load fills it later, and the next picture finds it
 * with Scene_Get; of models and sprites Scene says which ones are filled now
 * (Scene_NextFilledModel, Scene_NextFilledModelOrSprite). Until
 * then the old one is drawn, or nothing.
 *
 *     lock      an empty id, and a Load is wanted for it. Again: the same id.
 *     load      Scene_NextLoad gives the Task, GameCore starts it: the bytes, decode, tell the
 *               renderer, upload. Then the id is filled. What the cache has not stays empty for
 *               good.
 *     unlock    by all: it stays until the unlocked ones together are over `keep_bytes`; then the
 *               one unlocked the longest ago goes. One that is loading is loaded first.
 *
 * A GROUP is what is drawn together: a zone that stands still, or what moves. Its things have ids
 * too.
 *
 * The textures that a model names are locked here, once, and stay, as in v3.
 *
 * A BODY is what is put together: an npc, a dressed player, a loc, an icon. It is an asset too,
 * named by its recipe (scene/recipe.h) and not by an id of the cache. Whoever moves shows a body in
 * its own pose: for each picture in which it is seen, Scene_ShowBody.
 */

#include "scene/scene_host.h"

#include <stddef.h>

struct CacheProvider;
struct Scene;
struct SceneRecipe;
struct ToriDraw_Model;
struct ToriDraw_Scene;
struct ToriDraw_Sprite;
struct ToriRS_Task;

/* `provider` (Configs_Provider) outlives it. The tables are copied. `model_vertices`: of the
 * largest model that the software renderer can draw (the revision's [memory] model_scratch). */
struct Scene*
Scene_New(
    struct CacheProvider* provider,
    struct SceneRenderer const* renderer,
    struct SceneMixer const* mixer,
    int model_vertices,
    size_t keep_bytes);
/* After GameCoreScheduler_Clear. NULL is fine. */
void
Scene_Free(struct Scene* s);

/* ---- assets ---- */

SceneId
Scene_Lock(
    struct Scene* s,
    enum SceneKind kind,
    int cache_id);
/* A SCENE_MODEL (SceneData::body), or the SCENE_SPRITE of an icon. The recipe is copied. The
 * renderer is not told of such a model: it is drawn only as something shows it. */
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
/* A Load that is wanted, to be started; NULL: no more, or so many run. GameCore asks again when a
 * slice has ended some; and a Load may want others (a model's textures). */
struct ToriRS_Task*
Scene_NextLoad(struct Scene* s);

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
/* The thing's vertices are made already (scene_host.h, `baked`). Before the group's end; good until
 * it is up or dropped. */
void
Scene_SetVertices(
    struct Scene* s,
    SceneId id,
    void const* vertices);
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

/* Sends an ended still group to the GPU, a piece at a time, once the textures that are on their way
 * are there. */
struct ToriRS_Task*
CreateTask_SceneUpload(
    struct Scene* s,
    SceneId id);

/* The renderer lost its GPU, or is another one: it is told cleared() here and now, and by the Task
 * everything again, each followed by its upload. What was not uploaded again is empty. */
struct ToriRS_Task*
CreateTask_SceneResend(struct Scene* s);
/* Another one from here on; the one before is told nothing any more. Then
 * CreateTask_SceneResend.
 */
void
Scene_SetRenderer(
    struct Scene* s,
    struct SceneRenderer const* renderer);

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
