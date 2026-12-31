#ifndef V4_GAME_CHAT_CHANGES_H
#define V4_GAME_CHAT_CHANGES_H

/* The chat box of 2004 (chat/chat_box.h) in the game: whose keys they are, and what is said goes to
 * the server. Nothing of it is there where the cache's own scripts write the chat. Included by
 * game/ alone. */
#include <stdbool.h>

/* As the server counts them. */
enum ChatFilterMode
{
    CHAT_FILTER_ON,
    CHAT_FILTER_FRIENDS,
    CHAT_FILTER_OFF,
    CHAT_FILTER_HIDE /* public chat alone: the player does not see it, and can still speak */
};

struct GameCore;
struct RS_EntityNote;
struct RevPacket;
struct UIInteractOut;
struct UIMinimenuOption;
struct UITreeHostRequest;

/* A line was said, or a filter or a list of names is another. */
void
GameCore_TellChatBox(struct GameCore* core);
/* RS_ENTITY_NOTE_CHAT, of a newer server. For one of 2004: old_chat_lines.h. */
void
GameCore_HearPlayer(
    struct GameCore* core,
    struct RS_EntityNote const* n);
/* What the player has chosen to see. */
struct RS_ChatFilters
GameCore_ChatFilters(struct GameCore const* core);
/* "Bob has logged in.": after GameCore_SetFriends. */
void
GameCore_SayWhoCame(struct GameCore* core);
/* RS_ENTITY_NOTE_PLAYER_APPEARANCE. A server of 2004 sends a name as a number, which has only small
 * letters. */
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
/* Changes what the player sees of the public, private or trade lines, and tells the server.
 * `filter`: enum RS_UIChatFilter. `mode`: enum ChatFilterMode. */
void
GameCore_SetChatFilter(
    struct GameCore* core,
    int filter,
    int mode);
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
