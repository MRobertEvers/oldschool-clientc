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

/* A graphic that an actor carries. `id` -1: clears the slot. */
struct AttachedGraphic
{
    int slot;
    int id;
    int height;
    int delay;
};

/* A loc that moves with a player, between two cycles counted from now. */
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
/* `type`: the type that is shown; `outer`: the type that the server named, or -1 if it is the
 * same. */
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
/* The npc stays in the world but is not drawn. */
void
GameWorld_SetNpcHidden(
    struct GameWorld* w,
    int index,
    bool hidden);

/* ---- what they do ---- */

/* `sequence` -1 stops the one that is playing. */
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
/* All actors of the view stop their animations and only stand or walk. */
void
GameWorld_StopSequencesInView(
    struct GameWorld* w,
    int view);
/* `colour` and `effect` are the server's numbers; 0, 0: plain yellow text. */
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
/* The icons over the npc's head, from now on instead of its type's. */
void
GameWorld_SetNpcHeadIcons(
    struct GameWorld* w,
    int slot,
    int const group[NPC_HEAD_ICONS],
    int const sprite[NPC_HEAD_ICONS]);
/* Removes all npcs of the view. */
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
/* A graphic that an actor carries is drawn as an entity of its own and needs an EntityId. This
 * gives the next one of the actor at pool index `at` that has none: its position among the actor's
 * graphics, and its type. An older graphic in the same slot is no longer drawn. Each is returned
 * once. False: no more. */
bool
GameWorld_NextGraphicWithoutEntityId(
    struct GameWorld* w,
    bool npc,
    int index,
    int* worn,
    int* graphic);
/* Gives such a graphic an EntityId, and returns it. */
int
GameWorld_AssignGraphicEntityId(
    struct GameWorld* w,
    bool npc,
    int index,
    int worn);

#endif
