#ifndef V4_GAME_CHAT_CHANGES_H
#define V4_GAME_CHAT_CHANGES_H

/* The chat box of 2004 (chat/chat_box.h) in the game: whose keys they are, and what is said goes to
 * the server. Where the cache's own scripts write the chat nothing of it is there, but for whose
 * keys they are. Included by game/ alone. */
#include <stdbool.h>

struct GameCore;
struct ActorNote;
struct RevPacket;
struct UIInteractOut;
struct UIMinimenuOption;
struct UITreeHostRequest;

/* Something is said, by whomever: enum RS_ChatMessageType, and as ChatBox_AddLine has it. */
void
GameCore_AddChatLine(
    struct GameCore* core,
    int type,
    char const* shown_name,
    char const* sender,
    char const* text);
/* A line was said, or a filter or a list of names is another. */
void
GameCore_InvalidateChatBox(struct GameCore* core);
/* Public chat of another player: a line in the chat, and above the head. A 2004 server sends the
 * name as a number, which has only small letters. */
void
GameCore_AddPlayerChat(
    struct GameCore* core,
    struct ActorNote const* n);
/* What the player has chosen to see. */
struct RS_ChatFilters
GameCore_GetChatFilters(struct GameCore const* core);
/* "Bob has logged in.": after GameCore_SetFriends. */
void
GameCore_AddFriendLoginNotices(struct GameCore* core);
/* RS_ENTITY_NOTE_PLAYER_APPEARANCE. A server of 2004 sends a name as a number, which has only small
 * letters. */
void
GameCore_SetPlayerName(
    struct GameCore* core,
    struct ActorNote const* n);
/* True: this frame's keys were its own. */
bool
GameCore_HandleChatBoxInput(
    struct GameCore* core,
    struct UIInteractOut const* out);
/* Whether the player types into a field: of an interface or of a plugin's window. Then the keys
 * that turn the camera are the field's. The chat box is none: there they are not. */
bool
GameCore_IsTextFieldFocused(struct GameCore const* core);
/* "Press Enter to chat", in a browser: before anybody reads this frame's keys. */
void
GameCore_TranslateKeysBesideChat(struct GameCore* core);
/* The same, before the draw list is made: the prompt over a line that is closed. */
void
GameCore_CoverClosedChatLine(struct GameCore* core);
/* Packet P_COUNTDIALOG. */
void
GameCore_OpenAmountPrompt(struct GameCore* core);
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
/* An option of the chat buttons' menu. False: it is another option. */
bool
GameCore_RunChatFilterOption(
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
/* Before the draw list is made: the lines of the chat. */
void
GameCore_UpdateChatBox(struct GameCore* core);
/* What v3's walk asks of it. False: not one of these. */
bool
GameCore_AnswerTreeChatRequest(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer);

#endif
