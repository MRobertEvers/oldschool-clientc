#ifndef V4_POINTER_PICK_H
#define V4_POINTER_PICK_H

/*
 * A part of Pointer: WHAT IS UNDER IT IN THE WORLD, which is what the player saw there: the list of
 * the last picture is walked once more, at the start of a frame, before a packet or a step changes
 * anything. Then the models still stand as they were drawn. What is found is kept by EntityId,
 * which is never used again: so what is gone by the time that the click has its turn is simply not
 * found.
 */
#include "render/torirs_pick.h"
#include "world/world_pickset.h"

#include <stdbool.h>

struct PainterMap;
struct GameWorld;
struct PaintersBuffer;
struct PictureDeck;
struct Pointer;
struct Scene;
struct ToriRS_RenderCommand_Begin3D;
struct UIMinimenu;
struct WorldEntity_Scenery;
struct WorldPainter;

struct PointerPicks
{
    /* From near the eye to far is from the last to the first. A loc is here by v3's number for it,
     * which has its place in World's pool; its EntityId is beside it. */
    struct World_PickSet set;
    int locs[WORLD_PICKSET_MAX];
    struct ToriRS_PickResult tile; /* the nearest ground */
    int notified_coord;            /* that scripts were told of last. -1: none */
};

/* The last picture, to test which of its models is under the pointer. */
struct PickView
{
    struct Scene* scene;
    struct ToriRS_RenderCommand_Begin3D* world; /* where it is on the canvas, and its camera */
    struct PaintersBuffer const* listed;
    struct WorldPainter const* painter; /* that has made this list */
    struct PainterMap* const* drawn;    /* by view */
    struct PictureDeck const* decks;    /* likewise */
    int eye_x;                          /* in fine units of the world */
    int eye_y;
    int eye_z;
    bool in_no_order; /* the renderer tests depth, and so nobody has sorted the list */
};

/* Nothing is under it. */
void
PointerPicks_Clear(struct PointerPicks* picked);
void
PointerPicks_HitTest(
    struct PointerPicks* picked,
    struct GameWorld* world,
    struct PickView const* view,
    int x,
    int y);
/* A loc by its EntityId: those under the pointer are known by their place, any other is looked for.
 * `view`: whose it is. NULL: it is gone. */
struct WorldEntity_Scenery const*
PointerPicks_FindLoc(
    struct PointerPicks const* picked,
    struct GameWorld* world,
    int entity,
    int* view);

/* v3 finds a loc by the number of its place in the pool: for as long as v3 looks, those that were
 * picked, and are there still, have such a number. Then the rows of the menu that it has made have
 * the EntityIds. */
void
PointerPicks_UseV3LocIds(
    struct PointerPicks const* picked,
    struct GameWorld* world);
void
PointerPicks_RestoreLocIds(
    struct PointerPicks const* picked,
    struct GameWorld* world);
void
PointerPicks_ReplaceMenuLocIds(
    struct PointerPicks const* picked,
    struct UIMinimenu* menu);

#endif
