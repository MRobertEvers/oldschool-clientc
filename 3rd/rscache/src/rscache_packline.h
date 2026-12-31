#ifndef RSCACHE_PACKLINE_H
#define RSCACHE_PACKLINE_H

/*
 * The fields after the name on a pack line: one grammar for a tree's
 * `pack/<rev>/<n>_<name>.pack` (tools/port_lostcity/lc_pack.c) and a pack
 * revconfig's group lines (rscache_packrevconfig.c).
 *
 *     <name> [hashname("<text>") | hashcode(<int>)] [file("<path>")]
 *
 * - `hashname("...")`: the reference-table name hash is the hash of <text>,
 *   not of <name>. `\"` and `\\` are its only escapes.
 * - `hashcode(N)`: the name hash itself, when the string is not known. N is a
 *   32-bit signed integer, decimal or 0x hex.
 * - `file("...")`: where the group's files are under its kind's folder, when
 *   that is not <name>. Relative, `/`-separated, no `..` component, no `\`.
 *   Always last.
 *
 * Each field is preceded by whitespace; at most one hash field; nothing may
 * follow the last field. Rendering is the reverse, one space before each
 * field (RSCache_PackLineFormat), so a parsed line renders back as written.
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum RSCache_PackLineHash
{
    RSCACHE_PACKLINE_HASH_ABSENT = 0,
    RSCACHE_PACKLINE_HASH_NAME,
    RSCACHE_PACKLINE_HASH_CODE,
};

enum RSCache_PackLineError
{
    RSCACHE_PACKLINE_OK = 0,
    /** `hashname(` and `hashcode(` on one line. */
    RSCACHE_PACKLINE_BOTH_HASHES,
    /** A hash field that does not parse, or text after it. */
    RSCACHE_PACKLINE_BAD_HASH,
    /** A `file(` field that does not parse, or text after it. */
    RSCACHE_PACKLINE_BAD_FILE,
    /** A `file("...")` path that is empty, absolute, has `\` or a `..`. */
    RSCACHE_PACKLINE_BAD_PATH,
    /** A field with no whitespace before it, or no name before the fields. */
    RSCACHE_PACKLINE_NO_NAME,
};

/** Spans into the parsed text; nothing is allocated. */
struct RSCache_PackLineFields
{
    /** The name is text[0..name_length), trailing whitespace cut. */
    size_t name_length;
    enum RSCache_PackLineHash hash;
    /** HASH_NAME: the payload between the quotes, still escaped
     *  (RSCache_PackLineUnescape). */
    const char* hashname;
    size_t hashname_length;
    /** HASH_CODE: the hash. */
    int32_t hashcode;
    /** NULL when the line has no file(). Not escaped (a path has no `"`). */
    const char* file;
    size_t file_length;
};

/*
 * Header-only, every function static inline: lc_pack.c is linked without the
 * cache library (the pack-file suite, entity_viewer), and one source for the
 * rule matters more than one object.
 */

static inline int
packline_blank(char c)
{
    return c == ' ' || c == '\t';
}

/* First `needle` in text[0..length) outside a quoted run, or NULL. Inside
 * quotes `\` escapes the next byte. */
static inline const char*
packline_find_unquoted(
    const char* text,
    size_t length,
    const char* needle)
{
    size_t needle_length = strlen(needle);
    int in_quote = 0;
    int escaped = 0;

    for( size_t i = 0; i < length; i++ )
    {
        char c = text[i];

        if( escaped )
        {
            escaped = 0;
            continue;
        }
        if( in_quote && c == '\\' )
        {
            escaped = 1;
            continue;
        }
        if( c == '"' )
        {
            in_quote = !in_quote;
            continue;
        }
        if( !in_quote && length - i >= needle_length &&
            memcmp(text + i, needle, needle_length) == 0 )
            return text + i;
    }
    return NULL;
}

/* Only blanks in text[from..length). */
static inline int
packline_rest_blank(
    const char* text,
    size_t from,
    size_t length)
{
    for( size_t i = from; i < length; i++ )
    {
        if( !packline_blank(text[i]) )
            return 0;
    }
    return 1;
}

/* The field at `at` must follow whitespace that follows a name; the length
 * the text has once the field and that whitespace are cut. */
static inline int
packline_cut_before(
    const char* text,
    const char* at,
    size_t* out_length)
{
    size_t cut = (size_t)(at - text);

    if( cut == 0 || !packline_blank(text[cut - 1]) )
        return 0;
    while( cut > 0 && packline_blank(text[cut - 1]) )
        cut--;
    if( cut == 0 )
        return 0;
    *out_length = cut;
    return 1;
}

static inline enum RSCache_PackLineError
packline_file(
    const char* text,
    size_t* length,
    struct RSCache_PackLineFields* out)
{
    const char* at = packline_find_unquoted(text, *length, "file(\"");
    const char* path;
    const char* end;
    size_t path_length;

    if( !at )
        return RSCACHE_PACKLINE_OK;
    path = at + 6;
    end = memchr(path, '"', (size_t)(text + *length - path));
    if( !end || end + 1 >= text + *length || end[1] != ')' ||
        !packline_rest_blank(text, (size_t)(end + 2 - text), *length) )
        return RSCACHE_PACKLINE_BAD_FILE;
    path_length = (size_t)(end - path);
    if( path_length == 0 || path[0] == '/' || memchr(path, '\\', path_length) )
        return RSCACHE_PACKLINE_BAD_PATH;
    for( size_t i = 0; i + 1 < path_length; i++ )
    {
        if( (i == 0 || path[i - 1] == '/') && path[i] == '.' && path[i + 1] == '.' &&
            (i + 2 == path_length || path[i + 2] == '/') )
            return RSCACHE_PACKLINE_BAD_PATH;
    }
    if( !packline_cut_before(text, at, length) )
        return RSCACHE_PACKLINE_NO_NAME;
    out->file = path;
    out->file_length = path_length;
    return RSCACHE_PACKLINE_OK;
}

static inline enum RSCache_PackLineError
packline_hash(
    const char* text,
    size_t* length,
    struct RSCache_PackLineFields* out)
{
    const char* name_at = packline_find_unquoted(text, *length, "hashname(");
    const char* code_at = packline_find_unquoted(text, *length, "hashcode(");
    const char* at = name_at ? name_at : code_at;

    if( !name_at && !code_at )
        return RSCACHE_PACKLINE_OK;
    if( name_at && code_at )
        return RSCACHE_PACKLINE_BOTH_HASHES;

    if( name_at )
    {
        const char* p = at + 9;
        const char* end = NULL;
        int escaped = 0;

        if( p >= text + *length || *p != '"' )
            return RSCACHE_PACKLINE_BAD_HASH;
        for( p++; p < text + *length; p++ )
        {
            if( escaped )
            {
                escaped = 0;
                continue;
            }
            if( *p == '\\' )
            {
                escaped = 1;
                continue;
            }
            if( *p == '"' )
            {
                end = p;
                break;
            }
        }
        if( !end || end + 1 >= text + *length || end[1] != ')' ||
            !packline_rest_blank(text, (size_t)(end + 2 - text), *length) )
            return RSCACHE_PACKLINE_BAD_HASH;
        out->hash = RSCACHE_PACKLINE_HASH_NAME;
        out->hashname = at + 10;
        out->hashname_length = (size_t)(end - (at + 10));
    }
    else
    {
        char number[32];
        const char* close = memchr(at, ')', (size_t)(text + *length - at));
        size_t digits;
        char* parsed_end = NULL;
        long code;

        if( !close || !packline_rest_blank(text, (size_t)(close + 1 - text), *length) )
            return RSCACHE_PACKLINE_BAD_HASH;
        digits = (size_t)(close - (at + 9));
        if( digits == 0 || digits >= sizeof(number) )
            return RSCACHE_PACKLINE_BAD_HASH;
        memcpy(number, at + 9, digits);
        number[digits] = '\0';
        code = strtol(number, &parsed_end, 0);
        if( !parsed_end || *parsed_end != '\0' || code < (long)(-2147483647 - 1) ||
            code > 2147483647L )
            return RSCACHE_PACKLINE_BAD_HASH;
        out->hash = RSCACHE_PACKLINE_HASH_CODE;
        out->hashcode = (int32_t)code;
    }
    if( !packline_cut_before(text, at, length) )
        return RSCACHE_PACKLINE_NO_NAME;
    return RSCACHE_PACKLINE_OK;
}

/**
 * Parse `text[0..length)`: the value after `id=` (or the group part of a
 * revconfig line), any comment already removed. RSCACHE_PACKLINE_OK fills
 * `out`; an error leaves it zeroed.
 */
static inline enum RSCache_PackLineError
RSCache_PackLineParse(
    const char* text,
    size_t length,
    struct RSCache_PackLineFields* out)
{
    enum RSCache_PackLineError error;

    assert(text);
    assert(out);
    memset(out, 0, sizeof(*out));
    while( length > 0 && packline_blank(text[length - 1]) )
        length--;
    /* file() is last: peeled first, then the hash field before it. */
    error = packline_file(text, &length, out);
    if( error == RSCACHE_PACKLINE_OK )
        error = packline_hash(text, &length, out);
    if( error != RSCACHE_PACKLINE_OK )
    {
        memset(out, 0, sizeof(*out));
        return error;
    }
    out->name_length = length;
    return RSCACHE_PACKLINE_OK;
}

/** One sentence for an error, for a caller's message. */
static inline const char*
RSCache_PackLineErrorText(enum RSCache_PackLineError error)
{
    switch( error )
    {
    case RSCACHE_PACKLINE_OK:
        return "no error";
    case RSCACHE_PACKLINE_BOTH_HASHES:
        return "a line takes hashname(\"...\") or hashcode(N), not both";
    case RSCACHE_PACKLINE_BAD_HASH:
        return "hashname(\"...\") / hashcode(N) does not parse, or something follows it "
               "other than file(\"...\")";
    case RSCACHE_PACKLINE_BAD_FILE:
        return "file(\"...\") does not parse, or something follows it (it is last)";
    case RSCACHE_PACKLINE_BAD_PATH:
        return "file(\"...\") wants a relative path: not empty, no leading `/`, no `\\`, "
               "no `..`";
    case RSCACHE_PACKLINE_NO_NAME:
        return "a field needs a name and whitespace before it";
    }
    return "unknown error";
}

/** A hashname payload without its escapes into `out` (at least `length + 1`
 *  bytes, NUL-terminated); returns the unescaped length. */
static inline size_t
RSCache_PackLineUnescape(
    const char* quoted,
    size_t length,
    char* out)
{
    size_t written = 0;
    int escaped = 0;

    assert(quoted);
    assert(out);
    for( size_t i = 0; i < length; i++ )
    {
        if( !escaped && quoted[i] == '\\' )
        {
            escaped = 1;
            continue;
        }
        escaped = 0;
        out[written++] = quoted[i];
    }
    out[written] = '\0';
    return written;
}

/* Append `text` to out[*at], counting what does not fit. */
static inline void
packline_put(
    char* out,
    size_t cap,
    size_t* at,
    const char* text,
    size_t length)
{
    for( size_t i = 0; i < length; i++ )
    {
        if( *at + 1 < cap )
            out[*at] = text[i];
        (*at)++;
    }
}

/**
 * The fields as a line carries them: ` hashname("...")` or ` hashcode(N)`,
 * then ` file("...")`, each only when present. Writes at most `cap` bytes with
 * the NUL and returns the length the whole rendering needs, as snprintf does.
 */
static inline size_t
RSCache_PackLineFormat(
    enum RSCache_PackLineHash hash,
    const char* hashname,
    int32_t hashcode,
    const char* file,
    char* out,
    size_t cap)
{
    size_t at = 0;

    assert(out || cap == 0);
    if( hash == RSCACHE_PACKLINE_HASH_NAME )
    {
        assert(hashname);
        packline_put(out, cap, &at, " hashname(\"", 11);
        for( const char* p = hashname; *p; p++ )
        {
            if( *p == '"' || *p == '\\' )
                packline_put(out, cap, &at, "\\", 1);
            packline_put(out, cap, &at, p, 1);
        }
        packline_put(out, cap, &at, "\")", 2);
    }
    else if( hash == RSCACHE_PACKLINE_HASH_CODE )
    {
        char code[32];
        int n = snprintf(code, sizeof(code), " hashcode(%d)", (int)hashcode);

        packline_put(out, cap, &at, code, (size_t)n);
    }
    if( file )
    {
        packline_put(out, cap, &at, " file(\"", 7);
        packline_put(out, cap, &at, file, strlen(file));
        packline_put(out, cap, &at, "\")", 2);
    }
    if( cap > 0 )
        out[at < cap ? at : cap - 1] = '\0';
    return at;
}

#endif
