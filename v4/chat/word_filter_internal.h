#ifndef V4_CHAT_WORD_FILTER_INTERNAL_H
#define V4_CHAT_WORD_FILTER_INTERNAL_H

/* Shared by the word filter's files alone. */
#include "chat/word_filter.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum
{
    STAR = '*',
    MAX_TEXT_SIZE = 256,
    ASCII_COUNT = 128
};

/* A set of ASCII characters. */
struct LetterSet
{
    uint64_t bits[2];
};

struct Word
{
    uint8_t const* letters;
    int length;
    struct LetterSet letters_needed;
    int strictness; /* of a top-level domain, 1 to 3: is_web_address */
    int8_t const (
        *harmless_neighbours)[2]; /* [i][0] before and [i][1] behind it: then it is no bad word */
    int harmless_neighbour_count;
};

struct WordList
{
    struct Word* words;
    int count;
};

/* What has more digits than letters is a price and no word. How the digits are counted: */
enum DigitCounting
{
    COUNT_ALL_DIGITS,
    COUNT_TWO_DIGITS_FEWER, /* than there are, and none behind the last letter */
    COUNT_DIGITS_BEFORE_LAST_LETTER
};

struct FilterRules
{
    int allowlist_count;
    bool has_newer_lookalikes; /* "q" for g, "i3" for b, "i)" for d */
    enum DigitCounting digit_counting;
};

struct WordFilter
{
    uint8_t* bytes; /* the four files, one after the other: the words point into it */
    struct WordList bad_words;
    struct WordList domains;
    struct WordList tlds;
    uint16_t* word_prefixes; /* ascending; three characters each, encoded as is_known_word_prefix
                                does it */
    int word_prefix_count;
    struct FilterRules rules;
};

struct Text
{
    char* at;
    int length;
};

/* Where a word was found in a text. */
struct WordMatch
{
    bool is_match;
    int end;             /* one past its last character */
    int next_start_step; /* characters from its start to where the search goes on */
    bool has_symbols_inside;
};

/* What players type in place of a letter. */
struct Lookalikes
{
    char const* single;   /* any of these characters; NULL: the letter has no lookalikes */
    char const* pairs[4]; /* or two of them together */
};

/* How many characters, beginning with `c` and `next`, stand for `wanted`: 0, 1 or 2. */
int
WordFilter_MatchLetter(
    struct Lookalikes const lookalikes[ASCII_COUNT],
    uint8_t wanted,
    char c,
    char next);
/* All letters that some character of the text may stand for. A word with another letter cannot be
 * in the text, and most words are skipped by that (can_contain_word). */
struct LetterSet
WordFilter_CollectPossibleLetters(
    struct Text const* text,
    struct Lookalikes const lookalikes[ASCII_COUNT]);

/* Each replaces with stars what it finds. */
void
WordFilter_CensorWord(
    struct WordFilter const* filter,
    struct Text const* text,
    struct Word const* word);
void
WordFilter_CensorBadWords(
    struct WordFilter const* filter,
    struct Text const* text);
/* A top-level domain, with the name before its dot and the path behind its slash. */
void
WordFilter_CensorWebAddresses(
    struct WordFilter const* filter,
    struct Text const* text);
void
WordFilter_CensorDomains(
    struct WordFilter const* filter,
    struct Text const* text);
void
WordFilter_CensorIpAddresses(struct Text const* text);

static inline bool
is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static inline bool
is_lowercase(char c)
{
    return c >= 'a' && c <= 'z';
}

static inline bool
is_uppercase(char c)
{
    return c >= 'A' && c <= 'Z';
}

static inline bool
is_letter(char c)
{
    return is_lowercase(c) || is_uppercase(c);
}

static inline bool
is_symbol(char c)
{
    return !is_letter(c) && !is_digit(c);
}

static inline bool
contains_character(
    char c,
    char const* these)
{
    return c != '\0' && strchr(these, c);
}

/* A bad word is found with such characters between its letters, too. */
static inline bool
is_ignorable_inside_word(char c)
{
    return !is_lowercase(c) || contains_character(c, "vxjqz");
}

/* "don't" is one word. */
static inline bool
is_word_character(char c)
{
    return !is_symbol(c) || c == '\'';
}

static inline char
character_at(
    struct Text const* text,
    int at)
{
    return at < text->length ? text->at[at] : '\0';
}

static inline void
replace_with_stars(
    struct Text const* text,
    int from,
    int end)
{
    memset(text->at + from, STAR, (size_t)(end - from));
}

static inline void
add_to_letter_set(
    struct LetterSet* set,
    uint8_t letter)
{
    set->bits[letter / 64 % 2] |= (uint64_t)1 << letter % 64;
}

static inline bool
can_contain_word(
    struct Word const* word,
    struct LetterSet const* possible)
{
    return !(word->letters_needed.bits[0] & ~possible->bits[0]) &&
           !(word->letters_needed.bits[1] & ~possible->bits[1]);
}

#endif
