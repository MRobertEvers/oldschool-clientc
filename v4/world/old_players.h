#ifndef V4_WORLD_OLD_PLAYERS_H
#define V4_WORLD_OLD_PLAYERS_H

/*
 * What a PLAYER_INFO of 2004 leaves to the client, and a newer one does not.
 *
 * HOW A PLAYER LOOKS is said once. When he goes out of sight and comes back nothing is said, for
 * the client has kept it (Client.java, playerAppearanceBuffer). So it is kept here, by his number,
 * as long as the session lasts, and over a link that was lost.
 *
 * WHAT THE SERVER MAKES A PLAYER SAY is seen over his head; of others it is no line of the chat,
 * but for those that begin with `~`.
 *
 * It works on the list that the packet was read into, before anybody applies it:
 *
 *     count = OldPlayers_Read(old, players, player_count, &ops, count);
 *
 * Behind each player who is new is then what the server said of him before; and what is said is in
 * `said` and not in the list.
 */
#include <stdint.h>

struct RsprotInfoOp;

enum
{
    OLD_PLAYERS_MOST = 2048
};

struct OldPlayers
{
    /* How he looks. The first is their number. NULL: nothing was said of him. */
    uint8_t* bytes[OLD_PLAYERS_MOST];
    uint64_t since[OLD_PLAYERS_MOST]; /* the packet in which it was said first */
    uint64_t packet;
    struct RsprotInfoOp* ops; /* the list, where it is longer than the one that came */
    int capacity;
    struct OldPlayerSaid
    {
        int player; /* -1: he himself */
        char const* text;
    }* said; /* in this packet: its bytes */
    int said_count;
    int said_capacity;
};

struct OldPlayers*
OldPlayers_New(void);
/* The session is over, or it is another. */
void
OldPlayers_Free(struct OldPlayers* old);
/* `players`: who was in sight before this packet, in the server's order. `ops`: the list; another
 * one afterwards if somebody was added to it, which is good until the next call. The bytes in it
 * are good until then, too. */
int
OldPlayers_Read(
    struct OldPlayers* old,
    int const* players,
    int player_count,
    struct RsprotInfoOp** ops,
    int count);

#endif
