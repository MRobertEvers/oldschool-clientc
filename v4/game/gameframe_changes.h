#ifndef V4_GAME_GAMEFRAME_CHANGES_H
#define V4_GAME_GAMEFRAME_CHANGES_H

/*
 * The client's own frame round the game (interface/gameframe.h), as a server of 2004 opens
 * interfaces into it. There is none where the cache brings the frame. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct RevPacket;
struct UITreeHostRequest;

/* The cache is of 2004: its interfaces have conditions and no scripts, and the client itself
 * makes the gameframe, the chat and other parts. */
bool
GameCore_Is2004Interface(struct GameCore const* core);
/* From now on components can be found by the names of their roles (interface/component_roles.h),
 * as plugins do. */
void
GameCore_InitGameframeRoles(struct GameCore* core);
/* At a login, before the first packet: makes the gameframe of a 2004 revision. Does nothing in
 * others. */
void
GameCore_CreateGameframe(struct GameCore* core);
/* One step of 20 ms for a 2004 interface: conditions, and the flashing tab. */
void
GameCore_StepGameframe(struct GameCore* core);

/* Replaces component numbers of a 2004 server in the packet by ours
 * (Configs_TranslateComponentId). Before the packet is handled. */
void
GameCore_TranslatePacketComponents(
    struct GameCore* core,
    struct RevPacket* packet);
/* IF_OPENMAIN, IF_SETTAB, TUT_OPEN and the like. False: not one of these. */
bool
GameCore_HandleGameframePacket(
    struct GameCore* core,
    struct RevPacket const* packet);

/* The tutorial is told when it is the one that it points at. */
void
GameCore_SelectTab(
    struct GameCore* core,
    int tab);
/* The player closes what is open over the game; the server is told. */
void
GameCore_CloseGameframeModals(struct GameCore* core);
/* A modal of the 2004 gameframe lies over the world: clicks do not reach it. */
bool
GameCore_IsWorldCovered(struct GameCore const* core);

#endif
