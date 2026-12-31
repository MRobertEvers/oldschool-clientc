#ifndef V4_GAME_PAINT_H
#define V4_GAME_PAINT_H

/* GameCore's work for the picture (paint.c). Included by game/ alone. */

#include "scene/scene.h"

struct GameCore;
struct ToriDraw_Model;
struct WorldEntityFacet_Animation;
struct PaintedEntity;
struct EntityModel;

/* What the renderer that runs wants of Scene. */
struct SceneRendererNeeds
GameCore_GetSceneNeeds(struct GameCore const* core);
/* Once Revision and Configs have started. */
void
GameCore_CreateScene(struct GameCore* core);
/* Before the Tasks run: unlocks assets that no entity shows any more, and starts the loads that
 * Scene wants. Returns how many. */
int
GameCore_StartSceneTasks(struct GameCore* core); /* how many */
/* `entity` is to look like `asset`, of which it takes the lock (0: like nothing). It does as soon
 * as that is filled. */
void
GameCore_SetEntityModel(
    struct GameCore* core,
    int entity,
    int asset);
/* The model that is behind everything. -1: none. */
void
GameCore_SetSky(
    struct GameCore* core,
    int model);
/* One that moves, where it was met last (EntityModel::pool_index), as it stands and what it does
 * now. NULL: there is nothing to be drawn of it yet. */
struct ToriDraw_Model const*
GameCore_PoseEntity(
    struct GameCore* core,
    struct EntityModel* look,
    struct PaintedEntity const* where);
/* How high the current animation lifts an actor. */
int
GameCore_GetSequenceHeight(
    struct GameCore* core,
    struct WorldEntityFacet_Animation const* anim);
/* Makes the picture, if anything visible has changed. */
void
GameCore_PaintPicture(struct GameCore* core);
/* One more picture of the old map has to be painted and kept before the new map is installed. */
bool
GameCore_NeedsPictureBeforeMap(struct GameCore const* core);

#endif
