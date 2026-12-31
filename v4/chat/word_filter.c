/* Reads the word lists, and runs the passes over a text in the original's order. */
#include "chat/word_filter.h"

#include "chat/word_filter_internal.h"
#include "mem/torirs_mem.h"

#include <assert.h>

enum
{
    POUND = 0xa3, /* windows-1252 */
    EURO = 0x80
};

/* Never censored. Each revision has the first `allowlist_count` of them. */
static char const* const k_allowlist[] = { "cook", "cook's", "cooks", "seeks", "sheet",
                                           "woop", "woops",  "faq",   "noob",  "noobs" };

static struct FilterRules const k_rules_by_revision[] = {
    [WORD_FILTER_REV_225] = { 5,  false, COUNT_ALL_DIGITS                },
    [WORD_FILTER_REV_245] = { 7,  true,  COUNT_TWO_DIGITS_FEWER          },
    [WORD_FILTER_REV_254] = { 8,  true,  COUNT_TWO_DIGITS_FEWER          },
    [WORD_FILTER_REV_289] = { 10, true,  COUNT_DIGITS_BEFORE_LAST_LETTER },
};

/* ---- the files ---- */

struct FileReader
{
    uint8_t const* at;
    int left;
    bool is_truncated; /* before all was read */
};

static uint8_t const*
read_bytes(
    struct FileReader* r,
    int size)
{
    uint8_t const* const bytes = r->at;

    if( r->left < size )
    {
        r->is_truncated = true;
        return NULL;
    }
    r->at += size;
    r->left -= size;
    return bytes;
}

static int
read_number(
    struct FileReader* r,
    int size)
{
    uint8_t const* const bytes = read_bytes(r, size);
    uint32_t number = 0;

    for( int i = 0; bytes && i < size; i++ )
        number = number << 8 | bytes[i];
    return (int)number;
}

/* The number of records. More than the file has free_bytes for: it is truncated. */
static int
read_count(
    struct FileReader* r,
    int min_record_size)
{
    int const count = read_number(r, 4);

    if( count < 0 || count > r->left / min_record_size )
        r->is_truncated = true;
    return r->is_truncated ? 0 : count;
}

static bool
read_words(
    struct WordList* list,
    struct FileReader r,
    bool has_strictness,
    bool has_harmless_neighbours)
{
    list->count = read_count(&r, 1);
    list->words = ToriMem_Calloc(ToriMem_Session(), (size_t)list->count + 1, sizeof(*list->words));
    assert(list->words);
    for( int i = 0; i < list->count; i++ )
    {
        struct Word* const word = &list->words[i];

        word->strictness = has_strictness ? read_number(&r, 1) : 0;
        word->length = read_number(&r, 1);
        word->letters = read_bytes(&r, word->length);
        word->harmless_neighbour_count = has_harmless_neighbours ? read_number(&r, 1) : 0;
        if( word->harmless_neighbour_count > 0 )
            word->harmless_neighbours =
                (int8_t const(*)[2])read_bytes(&r, word->harmless_neighbour_count * 2);
        r.is_truncated |= word->length == 0;
        for( int k = 0; !r.is_truncated && k < word->length; k++ )
            add_to_letter_set(&word->letters_needed, word->letters[k]);
    }
    return !r.is_truncated;
}

static bool
read_word_prefixes(
    struct WordFilter* filter,
    struct FileReader r)
{
    filter->word_prefix_count = read_count(&r, 2);
    filter->word_prefixes = ToriMem_Calloc(
        ToriMem_Session(), (size_t)filter->word_prefix_count + 1, sizeof(*filter->word_prefixes));
    assert(filter->word_prefixes);
    for( int i = 0; i < filter->word_prefix_count; i++ )
        filter->word_prefixes[i] = (uint16_t)read_number(&r, 2);
    return !r.is_truncated;
}

static struct FileReader
copy_file_into_filter(
    uint8_t** free_bytes,
    struct WordFilterFile const* file)
{
    struct FileReader const reader = { .at = *free_bytes, .left = file->size };

    memcpy(*free_bytes, file->bytes, (size_t)file->size);
    *free_bytes += file->size;
    return reader;
}

struct WordFilter*
WordFilter_New(
    struct WordFilterFiles const* files,
    enum WordFilterRevision revision)
{
    struct WordFilter* const filter = ToriMem_Calloc(ToriMem_Session(), 1, sizeof(*filter));
    uint8_t* free_bytes;
    bool is_complete;

    assert(filter);
    assert(files);
    assert(files->bad_words.bytes);
    assert(files->domains.bytes);
    assert(files->tlds.bytes);
    assert(files->word_prefixes.bytes);
    filter->rules = k_rules_by_revision[revision];
    filter->bytes = ToriMem_Alloc(
        ToriMem_Session(),
        (size_t)files->bad_words.size + (size_t)files->domains.size + (size_t)files->tlds.size +
            (size_t)files->word_prefixes.size + 1);
    assert(filter->bytes);
    free_bytes = filter->bytes;
    is_complete = read_words(
        &filter->bad_words, copy_file_into_filter(&free_bytes, &files->bad_words), false, true);
    is_complete &= read_words(
        &filter->domains, copy_file_into_filter(&free_bytes, &files->domains), false, false);
    is_complete &=
        read_words(&filter->tlds, copy_file_into_filter(&free_bytes, &files->tlds), true, false);
    is_complete &=
        read_word_prefixes(filter, copy_file_into_filter(&free_bytes, &files->word_prefixes));
    if( is_complete )
        return filter;
    WordFilter_Free(filter);
    return NULL;
}

void
WordFilter_Free(struct WordFilter* filter)
{
    if( !filter )
        return;
    ToriMem_Free(ToriMem_Session(), filter->bad_words.words);
    ToriMem_Free(ToriMem_Session(), filter->domains.words);
    ToriMem_Free(ToriMem_Session(), filter->tlds.words);
    ToriMem_Free(ToriMem_Session(), filter->word_prefixes);
    ToriMem_Free(ToriMem_Session(), filter->bytes);
    ToriMem_Free(ToriMem_Session(), filter);
}

/* ---- the passes ---- */

/* Characters that nobody can type become spaces, runs of spaces one, and the ends are trimmed.
 * Returns the new length. */
static int
normalize_whitespace(char* text)
{
    int const count = (int)strnlen(text, MAX_TEXT_SIZE - 1);
    int length = 0;
    int first = 0;

    for( int i = 0; i < count; i++ )
    {
        unsigned char const c = (unsigned char)text[i];
        bool const is_typable =
            (c >= ' ' && c <= 127) || c == '\n' || c == '\t' || c == POUND || c == EURO;

        text[length] = is_typable ? (char)c : ' ';
        length += length == 0 || text[length] != ' ' || text[length - 1] != ' ';
    }
    while( length > 0 && (unsigned char)text[length - 1] <= ' ' )
        length--;
    while( first < length && (unsigned char)text[first] <= ' ' )
        first++;
    memmove(text, text + first, (size_t)(length - first));
    text[length - first] = '\0';
    return length - first;
}

static void
restore_allowlisted_words(
    struct WordFilter const* filter,
    char const* lowercase,
    struct Text const* text)
{
    for( int i = 0; i < filter->rules.allowlist_count; i++ )
        for( char const* at = lowercase; (at = strstr(at, k_allowlist[i])); at++ )
            memcpy(text->at + (at - lowercase), k_allowlist[i], strlen(k_allowlist[i]));
}

/* The passes work in lower case. A capital comes back if the letters of the word before it are
 * capitals, too: "HELLO" stays, "heLLO" becomes "hello". */
static void
restore_capitals(
    char const* original,
    struct Text const* text)
{
    bool may_be_capital = true;

    for( int i = 0; i < text->length; i++ )
    {
        if( may_be_capital && is_uppercase(original[i]) && text->at[i] != STAR )
            text->at[i] = original[i];
        may_be_capital = !is_letter(text->at[i]) || (may_be_capital && is_uppercase(text->at[i]));
    }
}

void
WordFilter_CensorText(
    struct WordFilter const* filter,
    char* text)
{
    char lowercase[MAX_TEXT_SIZE];
    char out[MAX_TEXT_SIZE];
    struct Text censored = { .at = out };

    assert(filter);
    assert(text);
    censored.length = normalize_whitespace(text);
    for( int i = 0; i <= censored.length; i++ )
        out[i] = lowercase[i] = is_uppercase(text[i]) ? (char)(text[i] - 'A' + 'a') : text[i];
    WordFilter_CensorWebAddresses(filter, &censored);
    WordFilter_CensorBadWords(filter, &censored);
    WordFilter_CensorDomains(filter, &censored);
    WordFilter_CensorIpAddresses(&censored);
    restore_allowlisted_words(filter, lowercase, &censored);
    restore_capitals(text, &censored);
    memcpy(text, out, (size_t)censored.length);
}
