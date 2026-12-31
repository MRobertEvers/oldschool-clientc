#ifndef V4_GAME_BOATS_PART_H
#define V4_GAME_BOATS_PART_H

/*
 * GameCore's part for boats. World has them and their decks (world/boats.c), a WorldWindow Task
 * brings a deck's map like any other, and the Painter goes down into it (painter/decks.c). Here:
 *
 *   boats.c     they come, move and go; how they rock; which of them lie flat; and, for whoever
 *               draws, where each deck is
 *   sailing.c   the helm: where the player may steer to, and the arrows round his boat
 *
 * Included by game/ alone.
 */
#include "game/rs_sailing_hud.h"
#include "scene/scene_host.h"
#include "world/worldview.h"

#include <stdbool.h>

struct GameCore;
struct PktWorldEntityInfo;
struct WorldPainterView;

struct BoatsPart
{
    /* By the view of the deck. */
    SceneId idle[WORLDVIEW_MAX]; /* the sequence by which it rocks. Locked; 0: none */
    SceneId once[WORLDVIEW_MAX]; /* that the server asked for */
    /* One that lies flat is drawn as this thing: the water that its deck covers. */
    SceneId patch[WORLDVIEW_MAX];
    bool has_patch[WORLDVIEW_MAX]; /* as its deck is now; there may be nothing on it */
    /* sailing.c */
    struct RS_SailingHud helm; /* v3's: its numbers in the cache, and what was chosen last */
    int arrows[RS_SAILING_HUD_ARROWS]; /* EntityIds. 0: not made */
    int pointed_heading;               /* the one under the mouse, 0..15. -1: none */
};

void
GameCore_ApplyBoats(
    struct GameCore* core,
    struct PktWorldEntityInfo const* info);
void
GameCore_RemoveBoat(
    struct GameCore* core,
    int view);
/* What Scene has of all of them goes: the session has ended. */
void
GameCore_ForgetBoats(struct GameCore* core);
/* Something else stands on this deck. */
void
GameCore_MarkDeckChanged(
    struct GameCore* core,
    int view);
/* 20 ms, after World's. */
void
GameCore_StepBoats(struct GameCore* core);
/* Before a picture: which are drawn, and which of them flat. */
void
GameCore_SelectVisibleBoats(struct GameCore* core);
/* After it: core->picture.decks. */
void
GameCore_PlaceDecks(struct GameCore* core);

/* ---- sailing.c ---- */

void
GameCore_OpenSailing(struct GameCore* core);
/* May he say where the boat goes? */
bool
GameCore_CanSteer(struct GameCore* core);
/* He holds the helm himself, and not one of his crew. */
bool
GameCore_IsAtHelm(struct GameCore* core);
/* Which way from his boat a point of the canvas is, 0..15. */
bool
GameCore_HeadingAt(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading);
/* The server is told, and an arrow shows it for a while. */
void
GameCore_SetHeading(
    struct GameCore* core,
    int heading);
/* The arrows of this picture. */
void
GameCore_PutArrows(
    struct GameCore* core,
    struct WorldPainterView* view);

#endif
