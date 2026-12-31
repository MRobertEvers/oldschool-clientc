#ifndef V4_CHAT_BOX_H
#define V4_CHAT_BOX_H

/*
 * The chat box of a client of 2004, which the client itself writes: the lines that were said, the
 * line that is typed, and what is asked for in its place: an amount, or a name for the list of
 * friends.
 *
 * It has what is typed, where it is scrolled to, and whether the keys are its own. They are when it
 * was clicked, or after Enter; until the line is sent, or Escape, or a click elsewhere. In between
 * the keys select tabs. What was said is a list of its own, for others add to it too: it is handed
 * over (v3's struct RS_Chat, which also has the typed lines).
 *
 *     ChatBox_HandleInput(box, chat, ...);        the frame's keys, wheel and presses
 *     while( ChatBox_TakeRequest(box, &said) )    a line is to be sent, an amount, a name
 *         ...
 *     ChatBox_BuildView(box, chat, ...)            what is drawn, when it is another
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
    bool has_focus;
    bool changed; /* since the last view */
    bool has_request;
    bool writes_message; /* what is asked for is a line to a friend */
    char message_to[RS_CHAT_SENDER_LEN];
    char message[RS_CHAT_INPUT_LEN];
    struct ChatRequest request;
    struct UIChatView view;
};

/* Closes any prompt and forgets what was typed. */
void
ChatBox_Reset(struct ChatBox* box);
/* A line was added, a filter was changed, or something covers the chat: ChatBox_BuildView has to
 * do its work again. */
void
ChatBox_MarkChanged(struct ChatBox* box);
/* "Enter amount": the server asks for a number. */
void
ChatBox_OpenAmountPrompt(
    struct ChatBox* box,
    struct RS_Chat* chat);
/* Asks for a player's name, for the friend and ignore lists. `words`: the line above it. */
void
ChatBox_OpenNamePrompt(
    struct ChatBox* box,
    struct RS_Chat* chat,
    enum RS_ChatSocialInput name_for,
    char const* words);
void
ChatBox_OpenMessagePrompt(
    struct ChatBox* box,
    struct RS_Chat* chat,
    char const* to);
/* The server closes the prompt it had opened. */
void
ChatBox_CloseAmountPrompt(
    struct ChatBox* box,
    struct RS_Chat* chat);

/* `pressed`: a click of this frame may be for the chat. True: the chat has used this frame's
 * keys. */
bool
ChatBox_HandleInput(
    struct ChatBox* box,
    struct RS_Chat* chat,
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
    struct RS_Chat const* chat,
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
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct ChatBoxLayout const* place,
    struct UITreeHost const* measure);

#endif
