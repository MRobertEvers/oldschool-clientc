#ifndef V4_WORLD_APPEARANCE_CACHE_H
#define V4_WORLD_APPEARANCE_CACHE_H

/*
 * What a PLAYER_INFO of 2004 leaves to the client, and a newer one does not.
 *
 * HOW A PLAYER LOOKS is said once. When he goes out of sight and comes back nothing is said, for
 * the client has kept it (Client.java, playerAppearanceBuffer). So it is kept here, by his number,
 * as long as the session lasts, and over a link that was lost.
 *
 * WHAT PLAYERS SAY goes through the client's own word filter before anybody sees it. What the
 * server makes a player say is seen over his head; of others it is no line of the chat, but for
 * those that begin with `~`.
 *
 * It works on the list that the packet was read into, before anybody applies it:
 *
 *     count = AppearanceCache_CompletePacket(old, players, player_count, &ops, count);
 *
 * Behind each player who is new is then what the server said of him before; and what is said is in
 * `speeches` and not in the list.
 */
#include <stdbool.h>
#include <stdint.h>

struct RsprotInfoOp;

enum
{
    APPEARANCE_CACHE_PLAYERS = 2048,
    APPEARANCE_CACHE_LOCAL_PLAYER = 2047 /* no player has this number: it is the local one here */
};

struct AppearanceCache
{
    /* How he looks. The first is their number. NULL: nothing was said of him. */
    uint8_t* appearances[APPEARANCE_CACHE_PLAYERS];
    uint64_t first_packet[APPEARANCE_CACHE_PLAYERS]; /* the packet in which it was said first */
    uint64_t packet;
    bool local_player_is_new; /* the next packet makes the local player anew, without a look */
    struct RsprotInfoOp* ops; /* the list, where it is longer than the one that came */
    int capacity;
    /* In the packet that was read last: the texts are in its bytes. */
    struct PlayerSpeech
    {
        int player;                 /* his number; -1: the local player */
        char const* forced_text;    /* the server made him say it. NULL: he said it himself, and: */
        uint8_t const* packed_text; /* net/wordpack.h */
        int packed_size;
        int rank; /* 0: an ordinary player, 1: a player moderator, from 2 on: staff */
        int colour;
        int effect;
    }* speeches;
    int speech_count;
    int speech_capacity;
};

/* One for each session with a 2004 server. */
struct AppearanceCache*
AppearanceCache_New(void);
/* The session is over. */
void
AppearanceCache_Free(struct AppearanceCache* old);
/* Everybody has gone from the world, and the session goes on (a lost link was resumed): the server
 * thinks that the client still knows the local player, and says nothing of how he looks. */
void
AppearanceCache_HandleWorldReset(struct AppearanceCache* old);
/* Remembers the appearances in this player packet, and adds the remembered one of each player
 * who comes into view without one. `players`: who was in view before, in the server's order.
 * `ops`: the packet's list; replaced by a longer one if something was added, valid until the next
 * call. Returns how many there are. */
int
AppearanceCache_CompletePacket(
    struct AppearanceCache* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp** ops,
    int count);

#endif
