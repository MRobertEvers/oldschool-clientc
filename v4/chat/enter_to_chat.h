#ifndef V4_CHAT_ENTER_TO_CHAT_H
#define V4_CHAT_ENTER_TO_CHAT_H

/*
 * "Press Enter to chat", for a machine on which the keys F1 to F12 never reach the client. A
 * browser keeps them for itself: F5 loads the page again. There the digits 1 to 0, - and = are F1
 * to F12, with which a player opens the tabs. But the chat box of a newer revision, which is an
 * interface of the cache, takes each character that is typed. So its line is closed until the
 * player opens it, with Enter or a click on it, and closes again when the line is sent, and with
 * Escape. While it is closed a prompt covers what was typed (v3's ui/chat_line.h).
 */
#include "ui/chat_line.h"

#include <stdbool.h>
#include <stdint.h>

struct LibToriRS_Input;

struct EnterToChat
{
    struct UIChatLine line;
    /* What has the line's text now is the prompt, or what a script had written when so many had
     * run. Another one may have written it anew. 0: it is not known. */
    uint64_t covered_at_run;
};

/* Before anybody reads the keys of this frame. While the line is closed they become what they
 * stand for, and the others are taken out. Returns whether the line is to be open after them. */
bool
EnterToChat_TranslateKeys(
    struct EnterToChat const* chat,
    struct LibToriRS_Input* input);
/* Opens or closes it. What was covered is forgotten: ask for it first
 * (UIChatLine_CoveredText). */
void
EnterToChat_SetOpen(
    struct EnterToChat* chat,
    bool is_open);

#endif
