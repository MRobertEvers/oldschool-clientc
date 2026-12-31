#ifndef V4_GAME_PAINT_PART_H
#define V4_GAME_PAINT_PART_H

/* GameCore's part for the picture (paint.c). Included by game/ alone. */

#include "scene/scene.h"

struct GameCore;
struct ToriDraw_Model;
struct WorldEntityFacet_Animation;
struct WorldLook;

/* What the renderer that runs wants of Scene. */
struct SceneNeeds
GameCore_SceneNeeds(struct GameCore const* core);
/* Once Revision and Configs have started. */
void
GameCore_OpenScene(struct GameCore* core);
/* Before every slice: the assets that are wanted. What nothing shows any more is let go. */
int
GameCore_StartLoads(struct GameCore* core); /* how many */
/* `entity` is to look like `asset`, of which it takes the lock (0: like nothing). It does as soon
 * as that is filled. */
void
GameCore_SetLook(
    struct GameCore* core,
    int entity,
    int asset);
/* The model that is behind everything. -1: none. */
void
GameCore_SetSky(
    struct GameCore* core,
    int model);
/* One that moves, where it was met last (WorldLook::at), as it stands and what it does now. NULL:
 * there is nothing to be drawn of it yet. */
struct ToriDraw_Model const*
GameCore_PoseEntity(
    struct GameCore* core,
    struct WorldLook* look);
/* How high its sequence lifts an actor. */
int
GameCore_SequenceHeight(
    struct GameCore* core,
    struct WorldEntityFacet_Animation const* anim);
/* The picture, if anything that is seen has changed. */
void
GameCore_Paint(struct GameCore* core);
/* The old map goes, nothing of the new one will be there at first, and no picture has been kept of
 * it: one is to be painted before the new one is put in. */
bool
GameCore_IsLastPictureOwed(struct GameCore const* core);

#endif
