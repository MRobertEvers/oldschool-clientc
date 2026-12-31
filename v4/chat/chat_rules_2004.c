#include "chat/chat_rules_2004.h"

#include <assert.h>

/* 225 to 254 */
#define TWO_CHAT_EFFECTS                                                                           \
    .prefixes = { "wave:", "scroll:" }, .effects = { CHAT_EFFECT_WAVE, CHAT_EFFECT_SCROLL },       \
    .count = 2, .sentence_ends = ".!"

struct ChatRules2004 const*
ChatRules2004_FindByRevision(int revision)
{
    static struct ChatRules2004 const k_225 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 2,
        .word_filter = WORD_FILTER_REV_225,
    };
    static struct ChatRules2004 const k_245 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_245,
    };
    static struct ChatRules2004 const k_254 = {
        TWO_CHAT_EFFECTS,
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_254,
    };
    static struct ChatRules2004 const k_289 = {
        .prefixes = { "wave:",          "wave2:", "shake:",          "scroll:", "slide:"          },
        .effects = { CHAT_EFFECT_WAVE,
                     CHAT_EFFECT_WAVE2,           CHAT_EFFECT_SHAKE,
                     CHAT_EFFECT_SCROLL,                                        CHAT_EFFECT_SLIDE },
        .count = 5,
        .sentence_ends = ".!?",
        .first_moderator_rank = 1,
        .word_filter = WORD_FILTER_REV_289,
    };

    return revision <= 225 ? &k_225 : revision <= 245 ? &k_245 : revision <= 254 ? &k_254 : &k_289;
}

enum ChatEffect2004
ChatRules2004_FindEffect(
    struct ChatRules2004 const* rules,
    int number)
{
    assert(rules);
    return number > 0 && number <= rules->count ? rules->effects[number - 1] : CHAT_EFFECT_NONE;
}
