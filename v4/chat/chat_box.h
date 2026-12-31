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
 *     while( ChatBox_NextRequest(box, &said) )    a line is to be sent, an amount, a name
 *         ...
 *     ChatBox_MakeView(box, chat, ...)            what is drawn, when it is another
 */
#include "game/rs_chat.h"

#include <stdbool.h>
#include <stddef.h>

struct LibToriRS_Input;

/* Where it is, on the canvas. */
struct ChatPlace
{
    int x;
    int y;
    int width;
    int height;
    int font;
    char const* prompt;         /* while nobody types. "": the usual one */
    bool covered;               /* something else is there: it is not seen */
    bool takes_no_line;         /* a dialogue is: nothing is typed into it */
    char const* const* effects; /* "wave:": the first has the number 1 */
    int effect_count;
};

enum ChatRequestKind
{
    CHAT_SAYS,    /* text, colour, effect: in public */
    CHAT_COMMAND, /* text: what is behind "::" */
    CHAT_AMOUNT,  /* text: digits */
    CHAT_NAMES,   /* text, name_for: enum RS_ChatSocialInput */
    CHAT_LETTER   /* text, to: to a friend alone */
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
    bool has_keys;
    bool changed; /* since the last view */
    bool asks;
    bool writes_letter; /* what is asked for is a line to a friend */
    char letter_to[RS_CHAT_SENDER_LEN];
    char letter[RS_CHAT_INPUT_LEN];
    struct ChatRequest request;
    struct UIChatView view;
};

void
ChatBox_Clear(struct ChatBox* box);
/* A line was said, a filter is another, or what covers it. */
void
ChatBox_Changed(struct ChatBox* box);
/* The server asks for an amount. */
void
ChatBox_AskAmount(
    struct ChatBox* box,
    struct RS_Chat* chat);
/* For the lists of friends and of those who are not heard; `words`: what stands over the line. */
void
ChatBox_AskName(
    struct ChatBox* box,
    struct RS_Chat* chat,
    enum RS_ChatSocialInput name_for,
    char const* words);
void
ChatBox_WriteLetter(
    struct ChatBox* box,
    struct RS_Chat* chat,
    char const* to);
/* The server closed what it had asked for. */
void
ChatBox_StopAsking(
    struct ChatBox* box,
    struct RS_Chat* chat);

/* `pressed`: a click of this frame may be for it. True: this frame's keys were its own. */
bool
ChatBox_HandleInput(
    struct ChatBox* box,
    struct RS_Chat* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    struct LibToriRS_Input* input,
    bool pressed);
/* One a frame. False: nothing. */
bool
ChatBox_NextRequest(
    struct ChatBox* box,
    struct ChatRequest* request);

/* Who said what is there, of those lines that have a name; `type`: enum RS_ChatMessageType. False:
 * none. */
bool
ChatBox_FindSpeaker(
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    int x,
    int y,
    char name[RS_CHAT_SENDER_LEN],
    int* type);

/* A line as all see it in 2004: in small letters, but for the first one of each sentence. `ends`:
 * the letters behind which another one begins. */
void
Chat_WriteSentence(
    char const* said,
    char const* ends,
    char* shown,
    size_t size);

/* `<` begins a tag for whoever draws a text; in 2004 it is a letter like the others. */
void
Chat_WritePlain(
    char const* text,
    char* shown,
    size_t size);

/* `measure`: v3's questions about the width of a text. */
struct UIChatView const*
ChatBox_MakeView(
    struct ChatBox* box,
    struct RS_Chat const* chat,
    struct RS_ChatFilters const* filters,
    struct ChatPlace const* place,
    struct UITreeHost const* measure);

#endif
