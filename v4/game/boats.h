#ifndef V4_GAME_BOATS_H
#define V4_GAME_BOATS_H

/*
 * GameCore's work for boats. World has them and their decks (world/boats.c), a WorldWindow Task
 * brings a deck's map like any other, and the Painter goes down into it (painter/boat_decks.c).
 * Here (boats.c) they come, move and go; how they rock; which of them lie flat; and, for whoever
 * draws, where each deck is. Who steers one is in sailing_changes.h.
 *
 * Included by game/ alone.
 */
#include "game/rs_sailing_hud.h"
#include "scene/commands.h"
#include "world/worldview.h"

#include <stdbool.h>

struct GameCore;
struct PktWorldEntityInfo;

struct Boats
{
    /* By the view of the deck. */
    SceneId idle_animations[WORLDVIEW_MAX];   /* the sequence by which it rocks. Locked; 0: none */
    SceneId single_animations[WORLDVIEW_MAX]; /* that the server asked for */
    /* One that lies flat is drawn as this thing: the water that its deck covers. */
    SceneId footprints[WORLDVIEW_MAX];
    bool footprint_is_valid[WORLDVIEW_MAX]; /* as its deck is now; there may be nothing on it */
    int arrows[RS_SAILING_HUD_ARROWS]; /* round his own (sailing_changes.c): EntityIds. 0: not made
                                        */
};

void
GameCore_ApplyBoatInfo(
    struct GameCore* core,
    struct PktWorldEntityInfo const* info);
void
GameCore_RemoveBoat(
    struct GameCore* core,
    int view);
/* The session has ended: unlocks everything of all boats. */
void
GameCore_ReleaseBoatAssets(struct GameCore* core);
/* A loc on this deck has changed: the boat's flat patch is made again when it is needed. */
void
GameCore_InvalidateBoatFootprint(
    struct GameCore* core,
    int view);
/* 20 ms, after World's. */
void
GameCore_StepBoats(struct GameCore* core);
/* Before a picture: which are drawn, and which of them flat. */
void
GameCore_SelectVisibleBoats(struct GameCore* core);
/* After GameCore_SelectVisibleBoats: where each deck is drawn. */
void
GameCore_UpdateDeckPositions(struct GameCore* core);

#endif
