#ifndef V4_WORLD_PLAYER_INFO_CURSOR_H
#define V4_WORLD_PLAYER_INFO_CURSOR_H

/*
 * Whom each entry of a PLAYER_INFO of 2004 is about, before anybody applies the packet. The list
 * names a player by the place in another list, which it changes itself as it goes on (v3's
 * RS_EntityApply_PlayerInfo): so it is read from its first entry to its last.
 */
struct RsprotInfoOp;

enum
{
    PLAYER_INFO_MAX_PLAYERS = 2048
};

struct PlayerInfoCursor
{
    int const* players; /* who was in view before, in the server's order; the caller's */
    int player_count;
    int in_view[PLAYER_INFO_MAX_PLAYERS]; /* and who is now, as far as it was read */
    int in_view_count;
    int player; /* the last answer */
};
void
PlayerInfoCursor_Init(
    struct PlayerInfoCursor* c,
    int const* players,
    int player_count);
/* The server's number of the player that this next entry is about; -1: the local one. */
int
PlayerInfoCursor_ReadEntry(
    struct PlayerInfoCursor* c,
    struct RsprotInfoOp const* entry);

#endif
