#ifndef V4_GAME_OLD_LETTERS_H
#define V4_GAME_OLD_LETTERS_H

/*
 * Private messages over the world, at its lower edge: a player of 2004 may have them there instead
 * of in the chat box (Client.java, drawPrivateMessages). Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;

/* While it is so, the chat box shows none of them. */
bool
GameCore_SplitsLetters(struct GameCore const* core);
/* Behind the overlays of the world. */
void
GameCore_PaintLetters(struct GameCore* core);
/* Who wrote the one there. `name`: RS_CHAT_SENDER_LEN bytes. */
bool
GameCore_FindWriter(
    struct GameCore* core,
    int x,
    int y,
    char* name);

#endif
