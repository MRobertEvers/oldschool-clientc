#ifndef V4_WORLD_ACTOR_CHANGES_H
#define V4_WORLD_ACTOR_CHANGES_H

/*
 * A part of GameWorld: WHAT ONE PLAYER OR NPC DOES that is said of him alone. (What is said of all
 * of them each tick: actors/.)
 *
 * They are named by the server's number: `pid`, `slot`. One who is not here is fine: a packet may
 * be of somebody who has just gone.
 */
#include <stdbool.h>

struct GameWorld;
struct WorldEntityFacet_IdleAnimations;

/* What an actor plays, for each of its slots (v3: WORLD_NPC_HEADICON_SLOTS). */
enum
{
    NPC_HEAD_ICONS = 8
};

/* A graphic that he wears. `id` -1: that slot is empty. */
struct AttachedGraphic
{
    int slot;
    int id;
    int height;
    int delay;
};

/* A loc that rides with him, from cycle to cycle, counted from now. */
struct AttachedLoc
{
    int loc;
    int shape;
    int angle;
    int from;
    int until;
};

/* ---- they come: their place (add_entities.h). Tiles of the map in use; the server's number is
 * still to be said ---- */

int
GameWorld_AddPlayer(
    struct GameWorld* w,
    int x,
    int z,
    int level,
    struct WorldEntityFacet_IdleAnimations const* walks);
/* `type`: as he is shown; `outer`: as the server calls him, or -1. */
int
GameWorld_AddNpc(
    struct GameWorld* w,
    int type,
    int outer,
    int x,
    int z,
    int level,
    int size,
    struct WorldEntityFacet_IdleAnimations const* walks);
/* He is there, and is not to be seen. */
void
GameWorld_SetNpcHidden(
    struct GameWorld* w,
    int index,
    bool hidden);

/* ---- what they do ---- */

/* `sequence` -1: what he does ends. */
void
GameWorld_PlayPlayerSequence(
    struct GameWorld* w,
    int pid,
    int sequence,
    int delay);
void
GameWorld_PlayNpcSequence(
    struct GameWorld* w,
    int slot,
    int sequence,
    int delay);
/* Of a view: they stand and walk, and do nothing else. */
void
GameWorld_StopSequencesInView(
    struct GameWorld* w,
    int view);
/* Colour and effect: the server's numbers of them; 0, 0 is plain. */
void
GameWorld_SetPlayerOverheadText(
    struct GameWorld* w,
    int pid,
    char const* text,
    int colour,
    int effect);
void
GameWorld_SetPlayerName(
    struct GameWorld* w,
    int pid,
    char const* name);
void
GameWorld_AttachLocToPlayer(
    struct GameWorld* w,
    int pid,
    struct AttachedLoc const* loc);
/* Over his head: from now on these, and not his type's. */
void
GameWorld_SetNpcHeadIcons(
    struct GameWorld* w,
    int slot,
    int const group[NPC_HEAD_ICONS],
    int const sprite[NPC_HEAD_ICONS]);
/* All of a view. */
void
GameWorld_RemoveNpcsInView(
    struct GameWorld* w,
    int view);

/* ---- graphics that are worn ---- */

void
GameWorld_AttachGraphicToPlayer(
    struct GameWorld* w,
    int pid,
    struct AttachedGraphic const* graphic);
void
GameWorld_AttachGraphicToNpc(
    struct GameWorld* w,
    int slot,
    struct AttachedGraphic const* graphic);
/* A graphic is an entity of its own. The next one that he (`index`: his place) has got and that is
 * none yet: which it is of those he wears, and its type. What he had there before is not to be seen
 * any more. Each is said once. False: there is no other. */
bool
GameWorld_NextGraphicWithoutEntityId(
    struct GameWorld* w,
    bool npc,
    int index,
    int* worn,
    int* graphic);
/* It is to be seen: its EntityId. */
int
GameWorld_AssignGraphicEntityId(
    struct GameWorld* w,
    bool npc,
    int index,
    int worn);

#endif
