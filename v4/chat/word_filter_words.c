/* Finds the list's words, also when they are written with lookalikes, repeated letters, or
 * characters in between. */
#include "chat/word_filter_internal.h"

#include <stddef.h>

enum
{
    WORD_PREFIX_LENGTH = 3
};

static struct Lookalikes const k_word_lookalikes[ASCII_COUNT] = {
    ['a'] = { "4@^",      { "/\\" }                  },
    ['b'] = { "68",       { "13", "i3" }             },
    ['c'] = { "(<{[",     { NULL }                   },
    ['d'] = { "",         { "[)", "i)" }             },
    ['e'] = { "3\x80",    { NULL }                   },
    ['f'] = { "\xa3",     { "ph" }                   },
    ['g'] = { "96q",      { NULL }                   },
    ['h'] = { "#",        { NULL }                   },
    ['i'] = { "ylj1!:;|", { NULL }                   },
    ['l'] = { "1|i",      { NULL }                   },
    ['o'] = { "0*",       { "()", "[]", "{}", "<>" } },
    ['s'] = { "5z$2",     { NULL }                   },
    ['t'] = { "7+",       { NULL }                   },
    ['u'] = { "v",        { "\\/", "\\|", "|/" }     },
    ['v'] = { "",         { "\\/", "\\|", "|/" }     },
    ['w'] = { "",         { "vv" }                   },
    ['x'] = { "",         { ")(", "}{", "][", "><" } },
    ['0'] = { "oO",       { "()", "{}", "[]" }       },
    ['1'] = { "l",        { NULL }                   },
    [','] = { ".",        { NULL }                   },
    ['.'] = { ",",        { NULL }                   },
    ['!'] = { "i",        { NULL }                   },
};

int
WordFilter_MatchLetter(
    struct Lookalikes const all[ASCII_COUNT],
    uint8_t wanted,
    char c,
    char next)
{
    struct Lookalikes const* const lookalikes = &all[wanted % ASCII_COUNT];

    if( (char)wanted == c )
        return 1;
    if( !lookalikes->single )
        return 0;
    if( contains_character(c, lookalikes->single) )
        return 1;
    for( int i = 0; i < 4 && lookalikes->pairs[i]; i++ )
        if( lookalikes->pairs[i][0] == c && lookalikes->pairs[i][1] == next )
            return 2;
    return 0;
}

struct LetterSet
WordFilter_CollectPossibleLetters(
    struct Text const* text,
    struct Lookalikes const lookalikes[ASCII_COUNT])
{
    struct LetterSet set = { { 0 } };

    for( int i = 0; i < text->length; i++ )
    {
        char const c = text->at[i];

        add_to_letter_set(&set, (uint8_t)c);
        for( int k = 0; k < ASCII_COUNT; k++ )
            if( lookalikes[k].single &&
                WordFilter_MatchLetter(lookalikes, (uint8_t)k, c, character_at(text, i + 1)) )
                add_to_letter_set(&set, (uint8_t)k);
    }
    return set;
}

static int
match_letter_in_word(
    struct WordFilter const* filter,
    uint8_t wanted,
    char c,
    char next)
{
    bool const is_newer =
        (wanted == 'g' && c == 'q') || (wanted == 'b' && c == 'i') || (wanted == 'd' && c == 'i');

    return is_newer && !filter->rules.has_newer_lookalikes
               ? 0
               : WordFilter_MatchLetter(k_word_lookalikes, wanted, c, next);
}

static struct WordMatch
match_bad_word(
    struct WordFilter const* filter,
    struct Text const* text,
    int from,
    struct Word const* word)
{
    struct WordMatch match = { .end = from, .next_start_step = 1 };
    bool digit_as_letter = false;
    bool digit_between = false;
    int ignored_count = 0;
    int matched_count = 0;

    while( match.end < text->length && !(digit_as_letter && digit_between) )
    {
        char const c = text->at[match.end];
        char const next = character_at(text, match.end + 1);
        int size;

        if( matched_count < word->length &&
            (size = match_letter_in_word(filter, word->letters[matched_count], c, next)) > 0 )
        {
            digit_as_letter |= is_digit(c) || (size == 2 && is_digit(next));
            match.end += size;
            matched_count++;
        }
        else if( matched_count == 0 )
            break;
        else if(
            (size = match_letter_in_word(filter, word->letters[matched_count - 1], c, next)) > 0 )
        {
            match.end += size;
            match.next_start_step += matched_count == 1;
        }
        else if( matched_count >= word->length || !is_ignorable_inside_word(c) )
            break;
        else
        {
            match.has_symbols_inside |= !is_word_character(c);
            digit_between |= is_digit(c);
            match.end++;
            ignored_count++;
            if( ignored_count * 100 / (match.end - from) > 90 )
                break;
        }
    }
    match.is_match = matched_count >= word->length && !(digit_as_letter && digit_between);
    return match;
}

/* As Word.harmless_neighbours has it: a..z are 1 to 26, 27 is anything else, 28 an apostrophe, and
 * 0..9 are 29 to 38. */
static int
encode_neighbour(char c)
{
    if( is_lowercase(c) )
        return c - 'a' + 1;
    if( c == '\'' )
        return 28;
    return is_digit(c) ? c - '0' + 29 : 27;
}

static bool
is_harmless_between_neighbours(
    struct Text const* text,
    struct Word const* word,
    int from,
    int end)
{
    int const before = encode_neighbour(from > 0 ? text->at[from - 1] : ' ');
    int const behind = encode_neighbour(end < text->length ? text->at[end] : ' ');

    for( int i = 0; i < word->harmless_neighbour_count; i++ )
        if( word->harmless_neighbours[i][0] == before && word->harmless_neighbours[i][1] == behind )
            return true;
    return false;
}

/* `prefix` is filled up with '\0'. Digits alone are harmless, too. */
static bool
is_known_word_prefix(
    struct WordFilter const* filter,
    char const prefix[WORD_PREFIX_LENGTH])
{
    bool only_digits = true;
    int code = 0;
    int low = 0;
    int high = filter->word_prefix_count;

    for( int i = WORD_PREFIX_LENGTH - 1; i >= 0; i-- )
    {
        char const c = prefix[i];

        only_digits &= is_digit(c) || c == '\0';
        if( is_lowercase(c) )
            code = code * 38 + c - 'a' + 1;
        else if( c == '\'' )
            code = code * 38 + 27;
        else if( is_digit(c) )
            code = code * 38 + c - '0' + 28;
    }
    while( !only_digits && low < high )
    {
        int const middle = (low + high) / 2;

        if( filter->word_prefixes[middle] == code )
            return true;
        if( filter->word_prefixes[middle] < code )
            low = middle + 1;
        else
            high = middle;
    }
    return only_digits;
}

/* A match with symbols inside may be the end of one word and the start of the next. It is, if every
 * word that begins inside the match begins like a harmless one. */
static bool
spans_several_good_words(
    struct WordFilter const* filter,
    struct Text const* text,
    int from,
    int end)
{
    bool const starts_at_word_start = from == 0 || !is_word_character(text->at[from - 1]);
    bool const ends_at_word_end = end >= text->length || !is_word_character(text->at[end]);

    if( starts_at_word_start && ends_at_word_end )
        return false;
    for( int i = starts_at_word_start ? from : from - 2; i < end; i++ )
    {
        char prefix[WORD_PREFIX_LENGTH] = { 0 };
        int size = 0;

        if( i < 0 || !is_word_character(text->at[i]) )
            continue;
        for( ; size < WORD_PREFIX_LENGTH && is_word_character(character_at(text, i + size)) &&
               i + size < text->length;
             size++ )
            prefix[size] = text->at[i + size];
        if( size < WORD_PREFIX_LENGTH && i > 0 && is_word_character(text->at[i - 1]) )
            continue; /* the rest of a word that began before */
        if( !is_known_word_prefix(filter, prefix) )
            return false;
    }
    return true;
}

static bool
is_mostly_digits(
    struct WordFilter const* filter,
    struct Text const* text,
    int from,
    int end)
{
    int digits = 0;
    int letters = 0;
    int last_letter = -1;

    for( int i = from; i < end; i++ )
        if( is_digit(text->at[i]) )
            digits++;
        else if( is_letter(text->at[i]) )
        {
            letters++;
            last_letter = i;
        }
    if( last_letter >= 0 && filter->rules.digit_counting == COUNT_TWO_DIGITS_FEWER )
        digits -= end - last_letter + 1;
    else if( last_letter >= 0 && filter->rules.digit_counting == COUNT_DIGITS_BEFORE_LAST_LETTER )
        digits -= end - last_letter - 1;
    return digits > letters;
}

void
WordFilter_CensorWord(
    struct WordFilter const* filter,
    struct Text const* text,
    struct Word const* word)
{
    struct WordMatch match;

    for( int at = 0; at <= text->length - word->length; at += match.next_start_step )
    {
        match = match_bad_word(filter, text, at, word);
        if( !match.is_match )
            continue;
        if( match.has_symbols_inside ? spans_several_good_words(filter, text, at, match.end)
                                     : is_harmless_between_neighbours(text, word, at, match.end) )
            continue;
        if( !is_mostly_digits(filter, text, at, match.end) )
            replace_with_stars(text, at, match.end);
        else if( filter->rules.digit_counting == COUNT_DIGITS_BEFORE_LAST_LETTER )
            match.next_start_step = 1;
    }
}

void
WordFilter_CensorBadWords(
    struct WordFilter const* filter,
    struct Text const* text)
{
    struct LetterSet possible = WordFilter_CollectPossibleLetters(text, k_word_lookalikes);

    add_to_letter_set(&possible, 'o'); /* for a star, which the passes write */
    for( int round = 0; round < 2; round++ )
        for( int i = filter->bad_words.count - 1; i >= 0; i-- )
            if( can_contain_word(&filter->bad_words.words[i], &possible) )
                WordFilter_CensorWord(filter, text, &filter->bad_words.words[i]);
}
