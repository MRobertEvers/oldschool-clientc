#ifndef V4_CHAT_CHAT_RULES_2004_H
#define V4_CHAT_CHAT_RULES_2004_H

/*
 * How each revision of 2004 treats what is said: what may stand before a line, who is shown as a
 * moderator, whose word filter it has. A table, without state.
 */
#include "chat/word_filter.h"

/* How the words over a head are shown. */
enum ChatEffect2004
{
    CHAT_EFFECT_NONE,
    CHAT_EFFECT_WAVE,
    CHAT_EFFECT_WAVE2,
    CHAT_EFFECT_SHAKE,
    CHAT_EFFECT_SCROLL,
    CHAT_EFFECT_SLIDE
};

struct ChatRules2004
{
    /* Typed before a line ("wave:"), and the effect of each. The server's number of one is its
     * place, from 1 on. */
    char const* prefixes[5];
    enum ChatEffect2004 effects[5];
    int count;
    char const* sentence_ends; /* behind these letters a sentence begins */
    int first_moderator_rank;  /* 225 shows the lines of rank 1 like anybody's */
    enum WordFilterRevision word_filter;
};

/* 225 to 254 have two effects; 289 and 377 have five. Of those between them nothing is known
 * here. */
struct ChatRules2004 const*
ChatRules2004_FindByRevision(int revision);
/* By the server's number. An unknown one is none. */
enum ChatEffect2004
ChatRules2004_FindEffect(
    struct ChatRules2004 const* rules,
    int number);

#endif
