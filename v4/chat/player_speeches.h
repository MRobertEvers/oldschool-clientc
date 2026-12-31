#ifndef V4_CHAT_PLAYER_SPEECHES_H
#define V4_CHAT_PLAYER_SPEECHES_H

/*
 * What players say in a PLAYER_INFO of 2004, as the packet has it: it waits here until all of the
 * packet is applied, for only then is it known who each of them is. Then it goes through the
 * client's own word filter, and over the heads and into the chat (game/chat_lines_2004.c). A newer
 * server filters it itself.
 *
 * The texts lie in the bytes of the packet and are gone with it.
 */
#include <stdint.h>

struct PlayerSpeech
{
    int player;                 /* the server's number of who says it; -1: the local player */
    char const* forced_text;    /* the server made him say it. NULL: he said it himself, and: */
    uint8_t const* packed_text; /* net/wordpack.h */
    int packed_size;
    int rank; /* 0: an ordinary player, 1: a player moderator, from 2 on: staff */
    int colour;
    int effect; /* the server's number of it (chat_rules_2004.h) */
};

struct PlayerSpeeches
{
    struct PlayerSpeech* items;
    int count;
    int capacity;
};

void
PlayerSpeeches_Free(struct PlayerSpeeches* s);
/* Before the next packet. */
void
PlayerSpeeches_Clear(struct PlayerSpeeches* s);
void
PlayerSpeeches_AddSpeech(
    struct PlayerSpeeches* s,
    struct PlayerSpeech const* speech);

#endif
