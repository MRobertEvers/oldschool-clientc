#ifndef V4_GAME_CHAT_LINES_2004_H
#define V4_GAME_CHAT_LINES_2004_H

/*
 * The chat lines of a client of 2004. The client writes them itself, where a newer one has scripts
 * for it: it drops those of ignored players, puts the text in sentence case, runs the word filter
 * over it (chat/word_filter.h), and puts the crown before the name. Included by game/ alone.
 */
#include <stdbool.h>

struct ChatRequest;
struct GameCore;
struct RevPacket;
struct ToriRS_Task;

/* At startup: reads the word filter's lists from the cache into GameCore.word_filter. */
struct ToriRS_Task*
CreateTask_LoadWordFilter(struct GameCore* core);

/* Shows what the players said in the PLAYER_INFO that was applied last (world/appearance_cache.h):
 * over their heads and in the chat. */
void
GameCore_ShowPublicChat(struct GameCore* core);
/* Adds the line for MESSAGE_GAME (a trade or duel request, too) or MESSAGE_PRIVATE. False: this is
 * no client of 2004, or another packet, and nothing is done. */
bool
GameCore_AddChatLine2004(
    struct GameCore* core,
    struct RevPacket const* packet);

/* Send what was typed, and show it: the server does not send it back. */
void
GameCore_SendPublicChat(
    struct GameCore* core,
    struct ChatRequest const* request);
void
GameCore_SendPrivateMessage(
    struct GameCore* core,
    struct ChatRequest const* request);

#endif
