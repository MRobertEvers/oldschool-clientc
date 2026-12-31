#ifndef V4_GAME_CHAT_CHANGES_H
#define V4_GAME_CHAT_CHANGES_H

/* The chat box of 2004 (chat/chat_box.h) in the game: whose keys they are, and what is said goes to
 * the server. Nothing of it is there where the cache's own scripts write the chat. Included by
 * game/ alone. */
#include <stdbool.h>

struct GameCore;
struct RS_EntityNote;
struct RevPacket;
struct UIInteractOut;
struct UIMinimenuOption;
struct UITreeHostRequest;

/* A line was said, or a filter or a list of names is another. */
void
GameCore_TellChatBox(struct GameCore* core);
/* A server of 2004 sends a name as a number, which has only small letters. RS_ENTITY_NOTE_CHAT, and
 * RS_ENTITY_NOTE_PLAYER_APPEARANCE. */
void
GameCore_HearPlayer(
    struct GameCore* core,
    struct RS_EntityNote const* n);
/* What the player has chosen to see. */
struct RS_ChatFilters
GameCore_ChatFilters(struct GameCore const* core);
/* The server of 2004 makes him say it. `player`: his number; -1: he himself. */
void
GameCore_MakePlayerSay(
    struct GameCore* core,
    int player,
    char const* text);
/* The same packet; a private message has its name and its `text` as they are shown. */
struct RevPacket
GameCore_WriteLetter(
    struct GameCore const* core,
    struct RevPacket const* packet,
    char* text,
    int size);
/* "Bob has logged in.": after GameCore_SetFriends. */
void
GameCore_SayWhoCame(struct GameCore* core);
/* A server of 2004 says in a line of its own that somebody wants to trade: "name:tradereq:". False:
 * it is another line. */
bool
GameCore_HearRequest(
    struct GameCore* core,
    struct RevPacket const* packet);
void
GameCore_WritePlayerName(
    struct GameCore* core,
    struct RS_EntityNote const* n);
/* True: this frame's keys were its own. */
bool
GameCore_HandleChatBoxInput(
    struct GameCore* core,
    struct UIInteractOut const* out);
/* P_COUNTDIALOG. */
void
GameCore_AskAmount(struct GameCore* core);
/* One of the buttons below it, enum RS_UIChatFilter. */
void
GameCore_PressChatButton(
    struct GameCore* core,
    int button);
/* A row of its menu names the mode. False: it is another row. */
bool
GameCore_RunChatButtonRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row);
/* Who said the line there (chat/chat_box.h). */
bool
GameCore_FindSpeaker(
    struct GameCore* core,
    int x,
    int y,
    char* name,
    int* type);
/* Before the list is made. */
void
GameCore_ListChatBox(struct GameCore* core);
/* What v3's walk asks of it. False: not one of these. */
bool
GameCore_AnswerTreeChat(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer);

#endif
