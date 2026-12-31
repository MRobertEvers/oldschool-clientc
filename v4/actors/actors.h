#ifndef V4_ACTORS_H
#define V4_ACTORS_H

/*
 * PLAYER_INFO AND NPC_INFO: what the server says each tick of the players and npcs that can be
 * seen. The rules are v3's (game/rs_entity_apply.h, one copy for all its clients); World is what
 * they write.
 *
 * It asks before it writes, and tells afterwards, in the order in which it happened:
 *
 *     Actors_BeginNpcs(a, w, rules, view, ops, count);
 *     while( Actors_NextQuestion(a, &question) )     what the cache and the varps say of a type
 *         Actors_SetAnswer(a, &answer);
 *     Actors_ApplyPacket(a);                               World is as the packet says
 *     while( Actors_NextNote(a, &note) )             what somebody else may want to know
 *         ...
 *
 * A NOTE names an actor by the server's number: when it is read he may be gone again. Where the
 * packet may have gone on to change him, the note has him as he was at that moment.
 */
#include "game/rs_entity_apply.h"

#include <stdbool.h>
#include <stdint.h>

struct Actors;
struct GameProtoRevTable;
struct GameWorld;
struct RS_Social;
struct RsprotInfoOp;
struct WorldEntity_NPC;

/* What depends on the revision, the manifest and the player's friends. */
struct ActorsRules
{
    struct GameProtoRevTable const* rev; /* how it writes a look and a line of chat */
    /* Whom he does not hear. */
    struct RS_Social const* friends;
    int staff_mod_level;
    /* A name is shown as `Some Body`: the server says `some_body`. */
    bool formats_display_names;
};

/* What Actors has to know from the cache before it can apply a packet. GameCore answers it. */
enum ActorQuestionKind
{
    /* Npc `type`, as the server names it: which one is he by the varps? */
    QUESTION_SHOWN_NPC,
    /* Npc `type`, whom the server calls `outer`: his size, name, options and how he walks. `type`
     * -1: one of whom there is no type. */
    QUESTION_NPC_TYPE,
    QUESTION_HITSPLAT,  /* how long it is there, and what it does if all places are taken */
    QUESTION_HEALTH_BAR /* how long it stays when it has nothing more to show */
};

/* One question: about which npc, hitsplat or health bar. */
struct ActorQuestion
{
    enum ActorQuestionKind kind;
    int type;
    int outer;
};
/* Only the fields of the question's kind are read. */
struct ActorAnswer
{
    int shown;                   /* -1: he is not to be seen */
    struct RS_EntityNpcType npc; /* its strings are read by Actors_ApplyPacket */
    int duration;
    int policy; /* v3's WORLD_HITMARK_POLICY_* */
};

/* What has changed, for those outside World who have to know it. */
enum ActorNoteKind
{
    PLAYER_APPEARANCE_CHANGED, /* `text`: the name that the server says */
    PLAYER_SEQUENCE_STARTED,   /* `sequence`: what he plays; -1: nothing */
    PLAYER_CHAT_LINE,
    PLAYER_GRAPHIC_ATTACHED,
    NPC_CREATED,
    NPC_ADDED,        /* and stands on his tile: `npc`, as he was then */
    NPC_TYPE_CHANGED, /* the server says another type: `npc`, as he was then */
    NPC_GRAPHIC_ATTACHED,
    NPC_BODY_OVERRIDE_CHANGED, /* the server wants him to look otherwise than his type */
    NPC_HEAD_OVERRIDE_CHANGED,
    NPC_REMOVED
};

/* One change. Which fields are set depends on `kind`. */
struct ActorNote
{
    enum ActorNoteKind kind;
    int number; /* the player's pid, the npc's slot */
    int sequence;
    /* A line of the chat: its type, who speaks as it is written and as he is called (NULL: he has
     * no name yet), and what he says. */
    int chat_type;
    char const* sender;
    char const* sender_name;
    char const* text;
    struct WorldEntity_NPC const* npc;
};

struct Actors*
Actors_New(void);
void
Actors_Free(struct Actors* a); /* NULL is fine */

/* Starts a PLAYER_INFO. `ops`: the packet, decoded; it has to stay until Actors_ApplyPacket has
 * returned. */
void
Actors_BeginPlayers(
    struct Actors* a,
    struct GameWorld* w,
    struct ActorsRules const* rules,
    struct RsprotInfoOp const* ops,
    int count);

/* The same for an NPC_INFO of this view. */
void
Actors_BeginNpcs(
    struct Actors* a,
    struct GameWorld* w,
    struct ActorsRules const* rules,
    int view,
    struct RsprotInfoOp const* ops,
    int count);

/* The next question; answer it with Actors_SetAnswer. False: no more, and the packet can be
 * applied. */
bool
Actors_NextQuestion(
    struct Actors* a,
    struct ActorQuestion* out);
/* The answer to the question that Actors_NextQuestion returned last. It may lead to further
 * questions. */
void
Actors_SetAnswer(
    struct Actors* a,
    struct ActorAnswer const* answer);

/* Changes World as the packet says. All questions have to be answered. Afterwards read the
 * notes. */
void
Actors_ApplyPacket(struct Actors* a);
/* The next change that the packet has made. Its pointers are valid until the next call. False:
 * no more. */
bool
Actors_NextNote(
    struct Actors* a,
    struct ActorNote* out);

/* A varp has changed which type the npc at pool index `at` is shown as. `hidden`: it is not
 * shown at all. `facts`: the facts of `type`; may be NULL if the npc has that type already. */
void
Actors_ChangeNpcType(
    struct GameWorld* w,
    int at,
    int type,
    bool hidden,
    struct RS_EntityNpcType const* facts);

#endif
