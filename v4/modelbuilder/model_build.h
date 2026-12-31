#ifndef V4_MODELBUILDER_MODEL_BUILD_H
#define V4_MODELBUILDER_MODEL_BUILD_H

/*
 * Builds one model, or one item icon, from several models of the cache by following a list of steps
 * (modelbuilder/model_build_steps.h). It loads nothing: it lists the models that it needs, and the
 * caller sets them.
 *
 *     b = ModelBuild_New(...)
 *     for each i:        ModelBuild_GetModelId(b, i), load it, ModelBuild_SetModel(b, i, model)
 *     for each texture:  ModelBuild_FindNextTexture; load it for an icon, or
 *                        ModelBuild_DisableTexture
 *     while( ModelBuild_RunSteps(b) ) yield;
 *     ModelBuild_TakeModel(b) or ModelBuild_TakeIcon(b)
 *     ModelBuild_Free(b)
 */
#include <stdbool.h>

struct ModelBuild;
struct ToriDraw_Model;
struct ToriDraw_Scene;
struct ToriDraw_Sprite;

/* `steps` must stay valid until ModelBuild_Free. `drawn` has the textures and the scratch buffers
 * with which an icon is drawn. */
struct ModelBuild*
ModelBuild_New(
    int const* steps,
    int count,
    struct ToriDraw_Scene* drawn);
void
ModelBuild_Free(struct ModelBuild* b); /* NULL is fine */

/* The cache id of the `i`th model that the steps add, from 0 on; -1: there are no more. The same id
 * may come more than once, and each needs its own copy. */
int
ModelBuild_GetModelId(
    struct ModelBuild const* b,
    int i);
/* Takes ownership of `model`. */
void
ModelBuild_SetModel(
    struct ModelBuild* b,
    int i,
    struct ToriDraw_Model* model);

/* The lowest texture id above `after` (-1 to begin) that one of the models uses or that a step
 * gives it. Returns -1 when there are no more. Call it when all models are set. */
int
ModelBuild_FindNextTexture(
    struct ModelBuild const* b,
    int after);
/* Faces with this texture lose it before the model is lit. For textures that only a high detail
 * client has. */
void
ModelBuild_DisableTexture(
    struct ModelBuild* b,
    int texture);

/* Does steps for about 1 ms on a slow phone. True: call it again. Before the first call all models
 * must be set, and the textures of an icon be in `drawn`. */
bool
ModelBuild_RunSteps(struct ModelBuild* b);
/* After the last step, once: the caller owns the result. With no steps at all it is an empty
 * model. */
struct ToriDraw_Model*
ModelBuild_TakeModel(struct ModelBuild* b);
/* The same, if the steps draw an icon (STEP_ICON). */
struct ToriDraw_Sprite*
ModelBuild_TakeIcon(struct ModelBuild* b);

#endif
