#ifndef V4_GAME_SAILING_CHANGES_H
#define V4_GAME_SAILING_CHANGES_H

/*
 * GameCore's work for boats: what the server sends of them, the assets that they are drawn with,
 * and what the server is told by the helm. World has them and their decks (world/boats.h), a
 * WorldWindow Task brings a deck's map like any other, the Painter goes down into it
 * (painter/boat_decks.c), and sailing/ calculates how they look and where they may be steered.
 *
 * Included by game/ alone.
 */
#include "game/rs_sailing_hud.h"
#include "scene/commands.h"
#include "world/worldview.h"

#include <stdbool.h>

struct GameCore;
struct PktWorldEntityInfo;
struct WorldPainterView;

struct Boats
{
    /* By the view of the deck. */
    SceneId idle_animations[WORLDVIEW_MAX];   /* the sequence by which it rocks. Locked; 0: none */
    SceneId single_animations[WORLDVIEW_MAX]; /* that the server asked for */
    /* One that lies flat is drawn as this thing: the water that its deck covers. */
    SceneId footprints[WORLDVIEW_MAX];
    bool footprint_is_valid[WORLDVIEW_MAX]; /* as its deck is now; there may be nothing on it */
    int arrows[RS_SAILING_HUD_ARROWS]; /* round the player's own boat: EntityIds. 0: not made */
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

/* ---- the helm ---- */

/* The heading from the boat to a point of the canvas, 0..15. False: none, or the player may not
 * steer. */
bool
GameCore_FindHeadingAtPoint(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading);
/* The server is told, and an arrow shows it for a while. */
void
GameCore_SendHeading(
    struct GameCore* core,
    int heading);
/* The arrows of this picture. */
void
GameCore_AddHelmArrows(
    struct GameCore* core,
    struct WorldPainterView* view);

#endif
