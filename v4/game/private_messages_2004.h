#ifndef V4_GAME_PRIVATE_MESSAGES_2004_H
#define V4_GAME_PRIVATE_MESSAGES_2004_H

/*
 * Private messages over the world, at its lower edge: a player of 2004 may have them there instead
 * of in the chat box (Client.java, drawPrivateMessages). Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;

/* The player's setting: private messages stand over the world, not in the chat box. */
bool
GameCore_HasSplitPrivateChat(struct GameCore const* core);
/* After the overlays: private messages over the world, if the player has split them from the
 * chat. */
void
GameCore_PaintPrivateMessages(struct GameCore* core);
/* Who wrote the private message at this point. `name`: RS_CHAT_SENDER_LEN bytes. */
bool
GameCore_FindMessageSender(
    struct GameCore* core,
    int x,
    int y,
    char* name);

#endif
