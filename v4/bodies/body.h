#ifndef V4_BODIES_BODY_H
#define V4_BODIES_BODY_H

/*
 * Builds one model, or one item icon, from several models of the cache by following a list of steps
 * (bodies/steps.h). It loads nothing: it lists the models that it needs, and the caller sets them.
 *
 *     b = Body_New(...)
 *     for each i:        Body_GetModelId(b, i), load it, Body_SetModel(b, i, model)
 *     for each texture:  Body_FindNextTexture; load it for an icon, or Body_DisableTexture
 *     while( Body_RunSteps(b) ) yield;
 *     Body_TakeModel(b) or Body_TakeIcon(b)
 *     Body_Free(b)
 */
#include <stdbool.h>

struct Body;
struct ToriDraw_Model;
struct ToriDraw_Scene;
struct ToriDraw_Sprite;

/* `steps` must stay valid until Body_Free. `drawn` has the textures and the scratch buffers with
 * which an icon is drawn. */
struct Body*
Body_New(
    int const* steps,
    int count,
    struct ToriDraw_Scene* drawn);
void
Body_Free(struct Body* b); /* NULL is fine */

/* The cache id of the `i`th model that the steps add, from 0 on; -1: there are no more. The same id
 * may come more than once, and each needs its own copy. */
int
Body_GetModelId(
    struct Body const* b,
    int i);
/* Takes ownership of `model`. */
void
Body_SetModel(
    struct Body* b,
    int i,
    struct ToriDraw_Model* model);

/* The lowest texture id above `after` (-1 to begin) that one of the models uses or that a step
 * gives it. Returns -1 when there are no more. Call it when all models are set. */
int
Body_FindNextTexture(
    struct Body const* b,
    int after);
/* Faces with this texture lose it before the model is lit. For textures that only a high detail
 * client has. */
void
Body_DisableTexture(
    struct Body* b,
    int texture);

/* Does steps for about 1 ms on a slow phone. True: call it again. Before the first call all models
 * must be set, and the textures of an icon be in `drawn`. */
bool
Body_RunSteps(struct Body* b);
/* After the last step, once: the caller owns the result. With no steps at all it is an empty
 * model. */
struct ToriDraw_Model*
Body_TakeModel(struct Body* b);
/* The same, if the steps draw an icon (STEP_ICON). */
struct ToriDraw_Sprite*
Body_TakeIcon(struct Body* b);

#endif
