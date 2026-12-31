#ifndef V4_WORLD_LOOKS_H
#define V4_WORLD_LOOKS_H

/*
 * How each entity looks: by its EntityId, the ids that it has in Scene. A part of World, which
 * knows no more of them than the numbers. An entity without a row is not drawn.
 *
 * THE OLD LOOK STAYS UNTIL THE NEW ONE IS THERE. Whoever changes a look says which asset is wanted
 * (Looks_SetWanted), and goes on. When an asset is filled, all who wait for it show it from then on
 * (Looks_ShowFilled). What is not needed any more is handed back (Looks_NextUnused).
 */
#include <stdbool.h>
#include <stdint.h>

enum LookOf
{
    LOOK_OF_LOC,
    LOOK_OF_ITEM,
    LOOK_OF_PLAYER,
    LOOK_OF_NPC,
    LOOK_OF_PROJECTILE,
    LOOK_OF_GRAPHIC,
    LOOK_OF_ARROW /* round the boat that he steers */
};

struct WorldLook
{
    int entity; /* 0: a free row */
    /* From 1 on, and used again: what the grid says of it, for v3's painter takes no number as
     * large as an EntityId becomes. */
    int number;
    /* Where the Painter met it last: World's pool of this kind, and its index there. A graphic that
     * an actor wears is met with him: `worn` is which of his it is, and -1 for all others. */
    enum LookOf of;
    int at;
    int worn;
    int view; /* the map it stands on: a boat's deck, or 0 */
    /* Locked assets. */
    int wanted; /* 0: nothing is to be seen of it */
    int shown;  /* 0: nothing yet */
    /* The one that is drawn: its own copy of what is shown, posed (a thing of a moving group). 0:
     * none yet. */
    int thing;
    /* Of what is shown, for the Painter: how high it is, and how far it reaches from its middle. */
    int height;
    int reach;
    /* A loc's, and an arrow's: it stands still, so this is known when it is placed. Fine units from
     * the world's corner; the sequence that it plays (-1: none), and since which cycle. */
    int x;
    int y;
    int z;
    int yaw;
    int sequence;
    uint64_t since;
    bool replaced; /* a loc: another one gave way to it then */
    bool told;     /* a loc: a packet said the sequence, not its type */
    bool waits;    /* it is in Looks::waiting */
};

struct Looks
{
    struct WorldLook* rows; /* by EntityId, open addressed */
    int row_count;          /* a power of two, or 0 */
    int used;
    int* entities; /* by number; of a free one: the next free one, less than 0, or 0 */
    int number_count;
    int free_number; /* 0: none */
    int* waiting;    /* entities whose wanted asset is not filled yet; some of them gone since */
    int waiting_count;
    int waiting_cap;
    struct LookUnused
    {
        int id;
        bool thing; /* to be removed; else an asset, to be unlocked */
    }* unused;
    int unused_count;
    int unused_cap;
};

/* All that was handed out goes, without Looks_NextUnused. NULL is not fine: it is a field of
 * World's. */
void
Looks_Free(struct Looks* l);
/* Good until the next Want or End. NULL: it has none. */
struct WorldLook*
Looks_Find(
    struct Looks const* l,
    int entity);
/* One that there is. */
struct WorldLook*
Looks_ByNumber(
    struct Looks const* l,
    int number);
/* Takes the lock of `asset` (0: none). If it is filled already, Looks_ShowFilled is due. */
void
Looks_SetWanted(
    struct Looks* l,
    int entity,
    int asset);
/* `asset` is filled: whoever waits for it shows it from now on. */
void
Looks_ShowFilled(
    struct Looks* l,
    int asset,
    int height,
    int reach);
/* `to` stands where `from` stood, and looks like it until its own look is there. `from` has none
 * now. */
void
Looks_Replace(
    struct Looks* l,
    int from,
    int to);
/* The entity is gone. One without a look is fine. */
void
Looks_Remove(
    struct Looks* l,
    int entity);
bool
Looks_NextUnused(
    struct Looks* l,
    struct LookUnused* out);

#endif
