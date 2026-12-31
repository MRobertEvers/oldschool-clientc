/* Finds web addresses and IP addresses. */
#include "chat/word_filter_internal.h"

#include <stddef.h>

/* Fewer than for bad words. */
static struct Lookalikes const k_domain_lookalikes[ASCII_COUNT] = {
    ['o'] = { "0",    { "()" } },
      ['c'] = { "(<[",  { NULL } },
      ['e'] = { "\x80", { NULL } },
    ['s'] = { "$",    { NULL } },
      ['l'] = { "i",    { NULL } },
};

/* A copy of `text` in which stars stand for a separator that is spelled out: "(a)", "dot",
 * "slash". */
static struct Text
copy_with_word_censored(
    struct WordFilter const* filter,
    struct Text const* text,
    char const* spelled_separator,
    char buffer[MAX_TEXT_SIZE])
{
    struct Text const copy = { buffer, text->length };
    struct Word const word = { .letters = (uint8_t const*)spelled_separator,
                               .length = (int)strlen(spelled_separator) };

    memcpy(buffer, text->at, (size_t)text->length);
    WordFilter_CensorWord(filter, &copy, &word);
    return copy;
}

/* Symbols may stand between its letters, and nothing else. */
static struct WordMatch
match_domain_name(
    struct Text const* text,
    int from,
    struct Word const* word)
{
    struct WordMatch match = { .end = from, .next_start_step = 1 };
    int matched_count = 0;

    while( match.end < text->length )
    {
        char const c = text->at[match.end];
        char const next = character_at(text, match.end + 1);
        int size;

        if( matched_count < word->length &&
            (size = WordFilter_MatchLetter(
                 k_domain_lookalikes, word->letters[matched_count], c, next)) > 0 )
        {
            match.end += size;
            matched_count++;
        }
        else if( matched_count == 0 )
            break;
        else if(
            (size = WordFilter_MatchLetter(
                 k_domain_lookalikes, word->letters[matched_count - 1], c, next)) > 0 )
        {
            match.end += size;
            match.next_start_step += matched_count == 1;
        }
        else if( matched_count >= word->length || !is_symbol(c) )
            break;
        else
            match.end++;
    }
    match.is_match = matched_count >= word->length;
    return match;
}

/* What stands beside a match, in the order of how much it speaks for an address. */
enum AdjacentText
{
    ADJACENT_LETTER,
    ADJACENT_SYMBOL,
    ADJACENT_TEXT_END,
    ADJACENT_SEPARATOR, /* "@", "." or "/" */
    ADJACENT_SPELLED_SEPARATOR
};

/* Looks from `at` on over the symbols there. `direction`: -1 or 1. */
static enum AdjacentText
classify_adjacent_text(
    struct Text const* text,
    struct Text const* censored_copy,
    int at,
    int direction,
    char const* separators,
    int min_stars)
{
    int stars = 0;

    if( at < 0 || at >= text->length )
        return ADJACENT_TEXT_END;
    for( int i = at; i >= 0 && i < text->length && is_symbol(text->at[i]); i += direction )
        if( contains_character(text->at[i], separators) )
            return ADJACENT_SEPARATOR;
    for( int i = at; i >= 0 && i < text->length && is_symbol(censored_copy->at[i]); i += direction )
        stars += censored_copy->at[i] == STAR;
    if( stars >= min_stars )
        return ADJACENT_SPELLED_SEPARATOR;
    return is_symbol(text->at[at]) ? ADJACENT_SYMBOL : ADJACENT_LETTER;
}

static void
censor_domain(
    struct Text const* text,
    struct Text const* at_censored,
    struct Text const* dot_censored,
    struct Word const* domain)
{
    struct WordMatch match;

    for( int at = 0; at <= text->length - domain->length; at += match.next_start_step )
    {
        match = match_domain_name(text, at, domain);
        if( match.is_match &&
            (classify_adjacent_text(text, at_censored, at - 1, -1, "@", 3) > ADJACENT_TEXT_END ||
             classify_adjacent_text(text, dot_censored, match.end, 1, ".,", 3) >
                 ADJACENT_TEXT_END) )
            replace_with_stars(text, at, match.end);
    }
}

void
WordFilter_CensorDomains(
    struct WordFilter const* filter,
    struct Text const* text)
{
    char buffers[2][MAX_TEXT_SIZE];
    struct Text const at_censored = copy_with_word_censored(filter, text, "(a)", buffers[0]);
    struct Text const dot_censored = copy_with_word_censored(filter, text, "dot", buffers[1]);
    struct LetterSet const possible = WordFilter_CollectPossibleLetters(text, k_domain_lookalikes);

    for( int i = filter->domains.count - 1; i >= 0; i-- )
        if( can_contain_word(&filter->domains.words[i], &possible) )
            censor_domain(text, &at_censored, &dot_censored, &filter->domains.words[i]);
}

/* From `at` over the separator to the far end of the word behind it. Returns the word's last
 * character. */
static int
find_end_of_adjacent_word(
    struct Text const* text,
    struct Text const* censored_copy,
    int at,
    int direction,
    enum AdjacentText adjacent)
{
    bool is_inside = false;
    int end = at;

    for( int i = at + direction;
         adjacent == ADJACENT_SPELLED_SEPARATOR && i >= 0 && i < text->length;
         i += direction )
        if( censored_copy->at[i] == STAR )
        {
            end = i;
            is_inside = true;
        }
        else if( is_inside )
            break;
    is_inside = false;
    for( int i = end + direction; i >= 0 && i < text->length; i += direction )
        if( !is_symbol(text->at[i]) )
        {
            end = i;
            is_inside = true;
        }
        else if( is_inside )
            break;
    return end;
}

/* `strictness`: "com" (1) is censored wherever it stands alone, but others are ordinary words, too,
 * and need a separator. */
static bool
is_web_address(
    int strictness,
    enum AdjacentText before,
    enum AdjacentText behind)
{
    if( before == ADJACENT_LETTER || behind == ADJACENT_LETTER )
        return false;
    return strictness == 1 ||
           (strictness == 2 && (before > ADJACENT_TEXT_END || behind > ADJACENT_TEXT_END)) ||
           (strictness == 3 && behind > ADJACENT_TEXT_END);
}

static void
censor_tld(
    struct Text const* text,
    struct Text const* dot_censored,
    struct Text const* slash_censored,
    struct Word const* word)
{
    struct WordMatch match;

    for( int at = 0; at <= text->length - word->length; at += match.next_start_step )
    {
        enum AdjacentText before;
        enum AdjacentText behind;
        int first = at;
        int last;

        match = match_domain_name(text, at, word);
        if( !match.is_match )
            continue;
        before = classify_adjacent_text(text, dot_censored, at - 1, -1, ",.", 3);
        behind = classify_adjacent_text(text, slash_censored, match.end, 1, "\\/", 5);
        if( !is_web_address(word->strictness, before, behind) )
            continue;
        last = match.end - 1;
        if( before > ADJACENT_TEXT_END )
            first = find_end_of_adjacent_word(text, dot_censored, first, -1, before);
        if( behind > ADJACENT_TEXT_END )
            last = find_end_of_adjacent_word(text, slash_censored, last, 1, behind);
        replace_with_stars(text, first, last + 1);
    }
}

void
WordFilter_CensorWebAddresses(
    struct WordFilter const* filter,
    struct Text const* text)
{
    char buffers[2][MAX_TEXT_SIZE];
    struct Text const dot_censored = copy_with_word_censored(filter, text, "dot", buffers[0]);
    struct Text const slash_censored = copy_with_word_censored(filter, text, "slash", buffers[1]);
    struct LetterSet const possible = WordFilter_CollectPossibleLetters(text, k_domain_lookalikes);

    for( int i = 0; i < filter->tlds.count; i++ )
        if( can_contain_word(&filter->tlds.words[i], &possible) )
            censor_tld(text, &dot_censored, &slash_censored, &filter->tlds.words[i]);
}

/* Four numbers up to 255 in a row, with no word between them. */
void
WordFilter_CensorIpAddresses(struct Text const* text)
{
    enum
    {
        NUMBERS_IN_ADDRESS = 4,
        MAX_NUMBER = 255,
        MAX_DIGITS = 8
    };
    int count = 0;
    int first = 0;
    int end = 0;

    for( ;; )
    {
        int from = end;
        int number = 0;

        for( ; from < text->length && !is_digit(text->at[from]); from++ )
            count = is_ignorable_inside_word(text->at[from]) ? count : 0;
        if( from >= text->length )
            return;
        first = count == 0 ? from : first;
        for( end = from; end < text->length && is_digit(text->at[end]); end++ )
            number = end - from < MAX_DIGITS ? number * 10 + text->at[end] - '0' : number;
        count = number <= MAX_NUMBER && end - from <= MAX_DIGITS ? count + 1 : 0;
        if( count < NUMBERS_IN_ADDRESS )
            continue;
        replace_with_stars(text, first, end);
        count = 0;
    }
}
