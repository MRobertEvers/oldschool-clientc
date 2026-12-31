#ifndef V4_CHAT_BOX_H
#define V4_CHAT_BOX_H

/*
 * The chat box of a client of 2004, which the client itself writes: the lines that were said, the
 * line that is typed, and what is asked for in its place: an amount, or a name for the list of
 * friends.
 *
 * It has what is typed, where it is scrolled to, and whether the keys are its own. They are when it
 * was clicked, or after Enter; until the line is sent, or Escape, or a click elsewhere. In between
 * the keys select tabs.
 *
 * What was said it has for every revision, also where the cache's scripts write the chat: they read
 * the lines in v3's struct RS_Chat, which also has the typed lines.
 *
 *     ChatBox_HandleInput(box, ...);              the frame's keys, wheel and presses
 *     while( ChatBox_TakeRequest(box, &said) )    a line is to be sent, an amount, a name
 *         ...
 *     ChatBox_BuildView(box, ...)                 what is drawn, when it is another
 */
#include "game/rs_chat.h"

#include <stdbool.h>
#include <stddef.h>

struct LibToriRS_Input;

/* Where it is, on the canvas. */
struct ChatBoxLayout
{
    int x;
    int y;
    int width;
    int height;
    int font;
    char const* prompt;         /* while nobody types. "": the usual one */
    bool is_covered;            /* something else is there: it is not seen */
    bool input_blocked;         /* a dialogue is: nothing is typed into it */
    char const* const* effects; /* "wave:": the first has the number 1 */
    int effect_count;
};

enum ChatRequestKind
{
    CHAT_PUBLIC,         /* text, colour, effect: in public */
    CHAT_COMMAND,        /* text: what is behind "::" */
    CHAT_AMOUNT,         /* text: digits */
    CHAT_NAME,           /* text, name_for: enum RS_ChatSocialInput */
    CHAT_PRIVATE_MESSAGE /* text, to: to a friend alone */
};

struct ChatRequest
{
    enum ChatRequestKind kind;
    char text[RS_CHAT_INPUT_LEN];
    int colour; /* the server's numbers, by "red:" and the like in front of the line */
    int effect;
    int name_for;
    char to[RS_CHAT_SENDER_LEN];
};

struct ChatBox
{
    struct RS_Chat lines; /* that were said. Others read it, and add by ChatBox_AddLine */
    bool has_focus;
    bool changed; /* since the last view */
    bool has_request;
    bool writes_message; /* what is asked for is a line to a friend */
    char message_to[RS_CHAT_SENDER_LEN];
    char message[RS_CHAT_INPUT_LEN];
    struct ChatRequest request;
    struct UIChatView view;
};

void
ChatBox_Init(
    struct ChatBox* box,
    char const* player_name); /* NULL: nobody has said it */
void
ChatBox_Free(struct ChatBox* box);
/* `type`: enum RS_ChatMessageType. `shplayer_name`: with a crown and the like. `sender`: whom the
 * line's menu is about. Both NULL: nobody. `cycle`: the client's, which scripts read. */
void
ChatBox_AddLine(
    struct ChatBox* box,
    int type,
    char const* shplayer_name,
    char const* sender,
    char const* text,
    int cycle);
/* Another player logs in. */
void
ChatBox_ForgetLines(struct ChatBox* box);
/* Before the line that is typed. */
void
ChatBox_SetPlayerName(
    struct ChatBox* box,
    char const* name);
/* A line was added, a filter was changed, or something covers the chat: ChatBox_BuildView has to
 * do its work again. */
void
ChatBox_MarkChanged(struct ChatBox* box);
/* "Enter amount": the server asks for a number. */
void
ChatBox_OpenAmountPrompt(struct ChatBox* box);
/* Asks for a player's name, for the friend and ignore lists. `words`: the line above it. */
void
ChatBox_OpenNamePrompt(
    struct ChatBox* box,
    enum RS_ChatSocialInput name_for,
    char const* words);
void
ChatBox_OpenMessagePrompt(
    struct ChatBox* box,
    char const* to);
/* The server closes the prompt it had opened. */
void
ChatBox_CloseAmountPrompt(struct ChatBox* box);

/* `pressed`: a click of this frame may be for the chat. True: the chat has used this frame's
 * keys. */
bool
ChatBox_HandleInput(
    struct ChatBox* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct LibToriRS_Input* input,
    bool pressed);
/* What the player has entered: at most one in a frame. False: nothing. */
bool
ChatBox_TakeRequest(
    struct ChatBox* box,
    struct ChatRequest* request);

/* Who said the line at this point; `type`: enum RS_ChatMessageType. False: no line, or one
 * without a name. */
bool
ChatBox_FindSpeaker(
    struct ChatBox const* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    int x,
    int y,
    char name[RS_CHAT_SENDER_LEN],
    int* type);

/* Public chat as everybody sees it in 2004: small letters, a capital at the start of each
 * sentence. `ends`: the characters that end one. */
void
Chat_FormatSentenceCase(
    char const* said,
    char const* ends,
    char* shown,
    size_t size);

/* The lines as they are drawn; the last ones if nothing changed. `measure`: v3's questions about
 * the width of a text. */
struct UIChatView const*
ChatBox_BuildView(
    struct ChatBox* box,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct UITreeHost const* measure);

#endif
