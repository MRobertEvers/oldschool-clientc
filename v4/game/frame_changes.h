#ifndef V4_GAME_FRAME_CHANGES_H
#define V4_GAME_FRAME_CHANGES_H

/*
 * The client's own frame round the game (interface/frame.h), as a server of 2004 opens interfaces
 * into it. There is none where the cache brings the frame. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct RevPacket;
struct UITreeHostRequest;

/* The cache is of 2004: its interfaces have conditions and no scripts, and the client draws the
 * frame, the chat and what else there is itself. Known once the revision is read. */
bool
GameCore_HasOldInterfaces(struct GameCore const* core);
/* A login has been accepted: the frame is there before the first packet. Nothing if this revision
 * has none. */
void
GameCore_OpenFrame(struct GameCore* core);
/* A step of 20 ms: the conditions, and what blinks. */
void
GameCore_StepFrame(struct GameCore* core);

/* The components in it get the numbers that they have here (Configs_ComponentNumber). First of
 * all. */
void
GameCore_NumberComponents(
    struct GameCore* core,
    struct RevPacket* packet);
/* IF_OPENMAIN, IF_SETTAB, TUT_OPEN and the like. False: not one of these. */
bool
GameCore_HandleFramePacket(
    struct GameCore* core,
    struct RevPacket const* packet);

/* The tutorial is told when it is the one that it points at. */
void
GameCore_SelectTab(
    struct GameCore* core,
    int tab);
/* The player closes what is open, and the server is told. */
void
GameCore_CloseFrameModals(struct GameCore* core);
/* An interface lies over the world: no click goes there. */
bool
GameCore_IsWorldCovered(struct GameCore const* core);

#endif
