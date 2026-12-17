/*
 * The shop model, its two files and its prices (editor_shop.h). The emitter
 * is tools/gen_shop_scripts.py's render_rs2 / render_inv written again in C,
 * line for line, so a NEW shop is in the shape the tool first wrote the
 * tree's shops in (test-editor-shop compares the two); a save over a pair
 * changes only its changed lines (Editor_ShopSplice*).
 */
#include "editor_shop.h"

#include "editor_worldfile.h"

#include <assert.h>
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- names and keys ------------------------------------------------------ */

int
Editor_ShopKeyValid(const char* key)
{
    size_t length;

    assert(key);
    length = strlen(key);
    if( length == 0 || length >= EDITOR_SHOP_KEY_MAX )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        char const c = key[i];
        if( !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') )
            return 0;
    }
    return 1;
}

int
Editor_ShopNameValid(const char* name)
{
    size_t length;

    assert(name);
    length = strlen(name);
    if( length == 0 || length >= EDITOR_SHOP_NAME_MAX )
        return 0;
    for( size_t i = 0; i < length; i++ )
    {
        if( !isalnum((unsigned char)name[i]) && name[i] != '_' && name[i] != '+' )
            return 0;
    }
    return 1;
}

/** "rs2:" and the shop's file `ext` in world `root`'s place
 *  (editor_worldfile.h), from the content root. What snprintf returns (-1
 *  when it has no place). */
static int
shop_doc_key(
    const char* root,
    const char* key,
    const char* ext,
    char* out,
    size_t out_size)
{
    char path[512];

    if( !Editor_WorldFile(root, EDITOR_WORLDFILE_SHOP, key, ext, path, sizeof(path)) )
        return -1;
    assert(Editor_WorldFileDocKey(path));
    return snprintf(out, out_size, "rs2:%s", Editor_WorldFileDocKey(path));
}

void
Editor_ShopDocKeys(
    const char* root,
    const char* key,
    char* out_rs2,
    size_t rs2_size,
    char* out_inv,
    size_t inv_size)
{
    int written;

    assert(root);
    assert(root[0]);
    assert(key);
    assert(out_rs2);
    assert(out_inv);
    assert(Editor_ShopKeyValid(key));

    written = shop_doc_key(root, key, "rs2", out_rs2, rs2_size);
    assert(written > 0);
    assert((size_t)written < rs2_size);
    written = shop_doc_key(root, key, "inv", out_inv, inv_size);
    assert(written > 0);
    assert((size_t)written < inv_size);
    (void)written;
}

/* ---- the model ------------------------------------------------------------- */

void
Editor_ShopInit(
    struct Editor_Shop* shop,
    const char* key)
{
    assert(shop);
    assert(key);
    assert(Editor_ShopKeyValid(key));

    memset(shop, 0, sizeof(*shop));
    snprintf(shop->key, sizeof(shop->key), "%s", key);
    snprintf(shop->name, sizeof(shop->name), "%s", key);
    snprintf(shop->inv, sizeof(shop->inv), "%s", key);
    shop->op = 3;
    shop->sell = 1300;
    shop->buy = 400;
    shop->delta = 30;
    snprintf(shop->mark, sizeof(shop->mark), "%s", EDITOR_SHOP_MARK);
}

int
Editor_ShopIsGeneral(const struct Editor_Shop* shop)
{
    static const char k_general[] = "general store";

    assert(shop);
    if( strlen(shop->special) != sizeof(k_general) - 1 )
        return 0;
    for( size_t i = 0; i < sizeof(k_general) - 1; i++ )
    {
        if( tolower((unsigned char)shop->special[i]) != k_general[i] )
            return 0;
    }
    return 1;
}

int
Editor_ShopOwnerAdd(
    struct Editor_Shop* shop,
    const char* npc)
{
    assert(shop);
    assert(npc);

    if( shop->owner_count >= EDITOR_SHOP_OWNERS_MAX )
        return 0;
    for( int i = 0; i < shop->owner_count; i++ )
    {
        if( strcmp(shop->owners[i].npc, npc) == 0 )
            return 0;
    }
    snprintf(shop->owners[shop->owner_count].npc, sizeof(shop->owners[0].npc), "%s", npc);
    shop->owners[shop->owner_count].declared = 1;
    shop->owner_count++;
    return 1;
}

int
Editor_ShopStockAdd(
    struct Editor_Shop* shop,
    const char* obj,
    int count,
    int rate)
{
    struct Editor_ShopStock* row;

    assert(shop);
    assert(obj);

    if( shop->stock_count >= EDITOR_SHOP_STOCK_MAX )
        return -1;
    row = &shop->stock[shop->stock_count];
    snprintf(row->obj, sizeof(row->obj), "%s", obj);
    row->count = count;
    row->rate = rate;
    return shop->stock_count++;
}

void
Editor_ShopStockRemove(
    struct Editor_Shop* shop,
    int index)
{
    assert(shop);
    assert(index >= 0);
    assert(index < shop->stock_count);

    memmove(&shop->stock[index], &shop->stock[index + 1],
        (size_t)(shop->stock_count - index - 1) * sizeof(shop->stock[0]));
    shop->stock_count--;
}

/* ---- prices ----------------------------------------------------------------- */

int
Editor_ShopValue(
    int multiplier,
    int haggle,
    int stock,
    int base,
    int cost)
{
    long long moved = (long long)(stock - base) * (long long)haggle;
    long long rate;

    if( moved < -5000 )
        moved = -5000;
    if( moved > 1000 )
        moved = 1000;
    rate = (long long)multiplier - moved;
    if( rate < 100 )
        rate = 100;
    /* RuneScript's scale(a, b, c): c * a / b, truncated toward zero. */
    return (int)((long long)cost * rate / 1000);
}

int
Editor_ShopSellsAt(
    const struct Editor_Shop* shop,
    int index,
    int cost)
{
    int value;

    assert(shop);
    assert(index >= 0);
    assert(index < shop->stock_count);

    value = Editor_ShopValue(shop->sell, shop->delta, shop->stock[index].count, shop->stock[index].count, cost);
    return value < 1 ? 1 : value;
}

int
Editor_ShopBuysAt(
    const struct Editor_Shop* shop,
    int index,
    int cost)
{
    assert(shop);
    assert(index >= 0);
    assert(index < shop->stock_count);

    return Editor_ShopValue(shop->buy, shop->delta, shop->stock[index].count, shop->stock[index].count, cost);
}

/* ---- emitting ---------------------------------------------------------------- */

struct shop_out
{
    char* data;
    size_t capacity;
    size_t length;
};

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 2, 3)))
#endif
static void
shop_put(
    struct shop_out* out,
    const char* format,
    ...)
{
    va_list args;
    int written;
    size_t room = out->length < out->capacity ? out->capacity - out->length : 0;

    va_start(args, format);
    written = vsnprintf(room ? out->data + out->length : NULL, room, format, args);
    va_end(args);
    assert(written >= 0);
    out->length += (size_t)written;
}

static size_t
shop_out_end(struct shop_out* out)
{
    if( out->capacity > 0 )
        out->data[out->length < out->capacity ? out->length : out->capacity - 1] = '\0';
    return out->length;
}

/** The citation lines both files carry (render_rs2 / render_inv's second to
 *  fourth lines, or the authored line). */
static void
shop_put_citation(
    struct shop_out* out,
    const struct Editor_Shop* shop)
{
    shop_put(out, "// %s\n", shop->name);
    if( !shop->page_title[0] )
    {
        shop_put(out, "%s\n", EDITOR_SHOP_AUTHORED_LINE);
        return;
    }
    shop_put(out, "// https://oldschool.runescape.wiki/w/");
    for( const char* at = shop->page_title; *at; at++ )
        shop_put(out, "%c", *at == ' ' ? '_' : *at);
    shop_put(out, "\n// Wiki revision %s, scraped %s.\n", shop->revid, shop->fetch_date);
}

static int
shop_name_compare(
    const void* a,
    const void* b)
{
    return strcmp(*(const char* const*)a, *(const char* const*)b);
}

size_t
Editor_ShopEmitRs2(
    const struct Editor_Shop* shop,
    char* out,
    size_t out_capacity)
{
    struct shop_out o = { out, out_capacity, 0 };
    const char* patched[EDITOR_SHOP_OWNERS_MAX];
    int patched_count = 0;
    int declared_count = 0;

    assert(shop);
    assert(out || out_capacity == 0);

    shop_put(&o, "%s\n", shop->mark);
    shop_put_citation(&o, shop);
    /* f"// {owner_note} {'Members. ' if members}{special}." */
    if( shop->owner_count > 0 )
    {
        shop_put(&o, "// Owner: ");
        for( int i = 0; i < shop->owner_count; i++ )
            shop_put(&o, "%s%s", i ? ", " : "", shop->owners[i].npc);
        shop_put(&o, ".");
    }
    else
        shop_put(&o, "// Owner access: quest-gated by hand-authored dialogue.");
    shop_put(&o, " %s%s.\n", shop->members ? "Members. " : "", shop->special);

    /* The patched note: sorted(set(owners) - set(fresh)), or a blank line. */
    for( int i = 0; i < shop->owner_count; i++ )
    {
        if( shop->owners[i].declared )
            declared_count++;
        else
            patched[patched_count++] = shop->owners[i].npc;
    }
    if( patched_count > 0 )
    {
        qsort(patched, (size_t)patched_count, sizeof(patched[0]), shop_name_compare);
        shop_put(&o, "// ");
        for( int i = 0; i < patched_count; i++ )
            shop_put(&o, "%s%s", i ? ", " : "", patched[i]);
        shop_put(&o, " already had an [opnpc3] trade stub \xe2\x80\x94 that trigger now calls @%s_open in place.",
            shop->key);
    }
    shop_put(&o, "\n\n");

    /* The triggers, one element of the generator's list: a blank line when
     * no owner is declared here. */
    if( declared_count == 0 )
        shop_put(&o, "\n");
    for( int i = 0; i < shop->owner_count; i++ )
    {
        if( shop->owners[i].declared )
            shop_put(&o, "[opnpc%d,%s] @%s_open;\n", shop->op, shop->owners[i].npc, shop->key);
    }
    shop_put(&o, "\n[label,%s_open]\n~openshop(%s, %d, %d, %d, \"", shop->key, shop->inv, shop->buy, shop->sell,
        shop->delta);
    for( const char* at = shop->name; *at; at++ )
        shop_put(&o, "%c", *at == '"' ? '\'' : *at);
    shop_put(&o, "\");\n");
    return shop_out_end(&o);
}

size_t
Editor_ShopEmitInv(
    const struct Editor_Shop* shop,
    char* out,
    size_t out_capacity)
{
    struct shop_out o = { out, out_capacity, 0 };

    assert(shop);
    assert(out || out_capacity == 0);

    shop_put(&o, "%s\n", shop->mark);
    shop_put_citation(&o, shop);
    shop_put(&o, "[%s]\nscope=shared\nrestock=yes\nstackall=yes\n", shop->inv);
    if( Editor_ShopIsGeneral(shop) )
        shop_put(&o, "allstock=yes\n");
    for( int i = 0; i < shop->stock_count; i++ )
        shop_put(&o, "stock%d=%s,%d,%d\n", i + 1, shop->stock[i].obj, shop->stock[i].count, shop->stock[i].rate);
    return shop_out_end(&o);
}

/* ---- reading -------------------------------------------------------------------- */

/* The files are kept by hand: a pair is read by what it holds, not by the
 * order the generator wrote its lines in. What the panel edits is found
 * wherever it is (the open label and its ~openshop, each trigger that calls
 * the label, the inv's block and its stock rows); every other line -- a
 * comment, a blank, an inv's size= or param=, a trigger of something else --
 * is the hand's, read past, and kept by a save (Editor_ShopSplice). */

/** One line of a text: its bytes without the newline (or the "\r" before
 *  it), and its length with them. */
struct shop_line
{
    const char* at;
    size_t length;
    size_t full;
    int number;
};

struct shop_cursor
{
    const char* text;
    size_t length;
    size_t at;
    int number;
};

static int
shop_line_next(
    struct shop_cursor* cursor,
    struct shop_line* out)
{
    size_t const start = cursor->at;
    size_t stop = start;

    if( start >= cursor->length )
        return 0;
    while( stop < cursor->length && cursor->text[stop] != '\n' )
        stop++;
    out->at = cursor->text + start;
    out->full = (stop < cursor->length ? stop + 1 : stop) - start;
    out->length = stop - start;
    if( out->length > 0 && out->at[out->length - 1] == '\r' )
        out->length--;
    out->number = ++cursor->number;
    cursor->at = start + out->full;
    return 1;
}

/** The line into `out` with its leading and trailing blanks dropped; 0
 *  when it does not fit (such a line is none of the panel's). */
static int
shop_line_text(
    const struct shop_line* line,
    char* out,
    size_t out_size)
{
    size_t start = 0;
    size_t stop = line->length;

    while( start < stop && (line->at[start] == ' ' || line->at[start] == '\t') )
        start++;
    while( stop > start && (line->at[stop - 1] == ' ' || line->at[stop - 1] == '\t') )
        stop--;
    if( stop - start >= out_size )
        return 0;
    memcpy(out, line->at + start, stop - start);
    out[stop - start] = '\0';
    return 1;
}

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 3, 4)))
#endif
static int
shop_refuse(
    char* why,
    size_t why_size,
    const char* format,
    ...)
{
    va_list args;

    va_start(args, format);
    vsnprintf(why, why_size, format, args);
    va_end(args);
    return 0;
}

static int
shop_starts(
    const char* text,
    const char* prefix)
{
    return strncmp(text, prefix, strlen(prefix)) == 0;
}

/** "<text>" ending in `suffix`: the part before it into `out`. */
static int
shop_strip_suffix(
    const char* text,
    const char* suffix,
    char* out,
    size_t out_size)
{
    size_t const length = strlen(text);
    size_t const suffix_length = strlen(suffix);

    if( length < suffix_length || strcmp(text + length - suffix_length, suffix) != 0 )
        return 0;
    if( length - suffix_length >= out_size )
        return 0;
    memcpy(out, text, length - suffix_length);
    out[length - suffix_length] = '\0';
    return 1;
}

static int
shop_parse_int(
    const char* text,
    int* out)
{
    char* end;
    long value;

    while( *text == ' ' )
        text++;
    if( !text[0] )
        return 0;
    value = strtol(text, &end, 10);
    while( *end == ' ' )
        end++;
    if( *end != '\0' || value < -1000000000L || value > 1000000000L )
        return 0;
    *out = (int)value;
    return 1;
}

static int
shop_owner_index(
    const struct Editor_Shop* shop,
    const char* npc)
{
    for( int i = 0; i < shop->owner_count; i++ )
    {
        if( strcmp(shop->owners[i].npc, npc) == 0 )
            return i;
    }
    return -1;
}

/** `[label,<key>_open]`: the key into `out`. */
static int
shop_label_line(
    const char* text,
    char* out,
    size_t out_size)
{
    return shop_starts(text, "[label,") && shop_strip_suffix(text + 7, "_open]", out, out_size)
           && Editor_ShopKeyValid(out);
}

/** A trigger that opens the shop: `[opnpc<op>,<npc>] @<key>_open;`. 1 with
 *  its op (any digit; the caller judges it) and npc; 0 when the line is
 *  not one of `key`'s triggers. */
static int
shop_trigger_line(
    const char* text,
    const char* key,
    int* out_op,
    char* out_npc,
    size_t npc_size)
{
    char want[EDITOR_SHOP_KEY_MAX + 16];
    const char* close;
    size_t npc_length;

    if( !shop_starts(text, "[opnpc") || text[6] < '0' || text[6] > '9' || text[7] != ',' )
        return 0;
    close = strstr(text, "] @");
    if( !close )
        return 0;
    snprintf(want, sizeof(want), "%s_open;", key);
    if( strcmp(close + 3, want) != 0 )
        return 0;
    npc_length = (size_t)(close - (text + 8));
    if( npc_length == 0 || npc_length >= npc_size )
        return 0;
    memcpy(out_npc, text + 8, npc_length);
    out_npc[npc_length] = '\0';
    *out_op = text[6] - '0';
    return 1;
}

/** `~openshop(<inv>, <buy>, <sell>, <delta>, "<title>");` into the shop. */
static int
shop_open_line(
    struct Editor_Shop* shop,
    const char* text,
    int number,
    char* why,
    size_t why_size)
{
    char copy[1024];
    char* fields[4];
    char* at;
    char* inv;

    if( strlen(text) >= sizeof(copy) )
        return shop_refuse(why, why_size, ".rs2 line %d: ~openshop is too long", number);
    snprintf(copy, sizeof(copy), "%s", text + 10);
    at = copy;
    for( int f = 0; f < 4; f++ )
    {
        char* comma = strchr(at, ',');
        if( !comma )
            return shop_refuse(why, why_size, ".rs2 line %d: ~openshop takes five arguments", number);
        *comma = '\0';
        fields[f] = at;
        at = comma + 1;
        while( *at == ' ' )
            at++;
    }
    inv = fields[0];
    while( *inv == ' ' )
        inv++;
    for( char* end = inv + strlen(inv); end > inv && end[-1] == ' '; end-- )
        end[-1] = '\0';
    if( !Editor_ShopNameValid(inv) )
        return shop_refuse(why, why_size, ".rs2 line %d: the inv is not a name", number);
    snprintf(shop->inv, sizeof(shop->inv), "%s", inv);
    if( !shop_parse_int(fields[1], &shop->buy) || !shop_parse_int(fields[2], &shop->sell)
        || !shop_parse_int(fields[3], &shop->delta) )
        return shop_refuse(why, why_size, ".rs2 line %d: a multiplier is not a number", number);
    if( at[0] != '"' || !shop_strip_suffix(at + 1, "\");", shop->name, sizeof(shop->name))
        || strchr(shop->name, '"') )
        return shop_refuse(why, why_size, ".rs2 line %d: the title is not a \"string\"", number);
    return 1;
}

/** Where the panel's lines are in an `.rs2` (1-based; 0: none). */
struct shop_rs2_lines
{
    /** The generator's owner line, "// Owner: <npc>, ... [Members. ]<special>."
     *  (or the quest-gated one): rewritten when the owners change. */
    int owner;
    int label;
    int open;
    int last_trigger;
};

/** The generator's owner line into the shop; 0 when the line is not one
 *  (it stays the hand's comment). */
static int
shop_owner_comment(
    struct Editor_Shop* shop,
    const char* text)
{
    static const char k_gated[] = "// Owner access: quest-gated by hand-authored dialogue. ";
    char copy[1024];
    char* rest;
    struct Editor_Shop owners = *shop;

    if( strlen(text) >= sizeof(copy) )
        return 0;
    snprintf(copy, sizeof(copy), "%s", text);
    owners.owner_count = 0;
    if( shop_starts(copy, k_gated) )
        rest = copy + sizeof(k_gated) - 1;
    else if( shop_starts(copy, "// Owner: ") || shop_starts(copy, "// Owners: ") )
    {
        /* "Owners:" is a hand's spelling of the generator's line. */
        char* at = copy + (copy[8] == 's' ? 11 : 10);
        char* stop = strstr(at, ". ");
        if( !stop )
            return 0;
        *stop = '\0';
        for( ;; )
        {
            char* comma = strstr(at, ", ");
            if( comma )
                *comma = '\0';
            if( !Editor_ShopNameValid(at) || !Editor_ShopOwnerAdd(&owners, at) )
                return 0;
            owners.owners[owners.owner_count - 1].declared = 0;
            if( !comma )
                break;
            at = comma + 2;
        }
        rest = stop + 2;
    }
    else
        return 0;
    owners.members = 0;
    owners.special[0] = '\0';
    if( strcmp(rest, "Members.") == 0 )
    {
        /* The early generator's members' shop with no special. */
        owners.members = 1;
        *shop = owners;
        return 1;
    }
    if( shop_starts(rest, "Members. ") )
    {
        owners.members = 1;
        rest += 9;
    }
    if( !rest[0] || rest[strlen(rest) - 1] != '.' || strlen(rest) > sizeof(shop->special) )
        return 0;
    rest[strlen(rest) - 1] = '\0';
    snprintf(owners.special, sizeof(owners.special), "%s", rest);
    *shop = owners;
    return 1;
}

static int
shop_read_rs2(
    struct Editor_Shop* shop,
    const char* rs2,
    size_t rs2_length,
    struct shop_rs2_lines* where,
    char* why,
    size_t why_size)
{
    struct shop_cursor cursor = { rs2, rs2_length, 0, 0 };
    struct shop_line line;
    char text[1024];
    char header_name[EDITOR_SHOP_TEXT_MAX] = "";
    int in_head = 1;
    int in_open_label = 0;
    int op = 0;

    memset(where, 0, sizeof(*where));
    if( rs2_length == 0 )
        return shop_refuse(why, why_size, ".rs2: empty");

    /* The head: the comments before the first other line. Line 1 is kept
     * as the shop's first line; the citation the generator wrote is read
     * when it is there; the owner line when it has the generator's shape. */
    while( shop_line_next(&cursor, &line) )
    {
        if( !shop_line_text(&line, text, sizeof(text)) )
        {
            in_head = 0;
            continue;
        }
        if( in_head && !shop_starts(text, "//") )
            in_head = 0;
        if( in_head )
        {
            if( line.number == 1 )
            {
                if( strlen(text) < sizeof(shop->mark) )
                    snprintf(shop->mark, sizeof(shop->mark), "%s", text);
            }
            else if( line.number == 2 && shop_starts(text, "// ") && strlen(text + 3) < sizeof(header_name) )
                snprintf(header_name, sizeof(header_name), "%s", text + 3);
            else if( shop_starts(text, "// https://oldschool.runescape.wiki/w/") )
            {
                const char* title = text + strlen("// https://oldschool.runescape.wiki/w/");
                if( strlen(title) < sizeof(shop->page_title) )
                    snprintf(shop->page_title, sizeof(shop->page_title), "%s", title);
            }
            else if( shop_starts(text, "// Wiki revision ") )
            {
                char* comma = strstr(text, ", scraped ");
                size_t const length = strlen(text);
                if( comma && text[length - 1] == '.' )
                {
                    text[length - 1] = '\0';
                    *comma = '\0';
                    if( strlen(text + 17) < sizeof(shop->revid) && strlen(comma + 10) < sizeof(shop->fetch_date) )
                    {
                        snprintf(shop->revid, sizeof(shop->revid), "%s", text + 17);
                        snprintf(shop->fetch_date, sizeof(shop->fetch_date), "%s", comma + 10);
                    }
                }
            }
            else if( !where->owner && shop_owner_comment(shop, text) )
                where->owner = line.number;
            continue;
        }

        if( text[0] == '[' )
            in_open_label = 0;
        else if( in_open_label && shop_starts(text, "~openshop") )
            return shop_refuse(why, why_size,
                ".rs2 line %d: a second ~openshop in [label,%s_open] (it opens another inv on a condition); the "
                "builder edits a label with one", line.number, shop->key);
        if( shop_starts(text, "[label,") )
        {
            char key[EDITOR_SHOP_KEY_MAX];
            if( !shop_label_line(text, key, sizeof(key)) )
                continue;
            if( where->label )
                return shop_refuse(why, why_size, ".rs2 line %d: a second open label; one file is one shop",
                    line.number);
            where->label = line.number;
            snprintf(shop->key, sizeof(shop->key), "%s", key);
            /* Its ~openshop: the label's first, after whatever the hand
             * put before it (a quest gate, a comment). */
            while( shop_line_next(&cursor, &line) )
            {
                if( !shop_line_text(&line, text, sizeof(text)) )
                    continue;
                if( text[0] == '[' || shop_starts(text, "~openshop") )
                    break;
            }
            if( shop_starts(text, "~openshop_currency(") )
                return shop_refuse(why, why_size,
                    ".rs2 line %d: ~openshop_currency: a shop paid in another currency, which the builder does "
                    "not edit", line.number);
            if( !shop_starts(text, "~openshop(") || line.number == where->label )
                return shop_refuse(why, why_size, ".rs2: [label,%s_open] calls no ~openshop(...)", key);
            if( !shop_open_line(shop, text, line.number, why, why_size) )
                return 0;
            where->open = line.number;
            in_open_label = 1;
        }
    }
    if( !where->label )
        return shop_refuse(why, why_size, ".rs2: no [label,<key>_open] with its ~openshop(...)");
    /* A name with '"' is written with '\'' in the title. */
    if( header_name[0] )
    {
        char mapped[EDITOR_SHOP_TEXT_MAX];
        snprintf(mapped, sizeof(mapped), "%s", header_name);
        for( char* p = mapped; *p; p++ )
        {
            if( *p == '"' )
                *p = '\'';
        }
        if( strcmp(mapped, shop->name) == 0 )
            snprintf(shop->name, sizeof(shop->name), "%s", header_name);
    }

    /* The triggers that call the label, wherever they are. */
    cursor.at = 0;
    cursor.number = 0;
    while( shop_line_next(&cursor, &line) )
    {
        char npc[EDITOR_SHOP_NAME_MAX];
        int this_op;
        int index;

        if( !shop_line_text(&line, text, sizeof(text)) || !shop_trigger_line(text, shop->key, &this_op, npc, sizeof(npc)) )
            continue;
        if( this_op < 1 || this_op > 5 )
            return shop_refuse(why, why_size, ".rs2 line %d: op%d: an npc has ops 1-5", line.number, this_op);
        if( op && this_op != op )
            return shop_refuse(why, why_size, ".rs2 line %d: the owners open the shop on different ops",
                line.number);
        if( !Editor_ShopNameValid(npc) )
            return shop_refuse(why, why_size, ".rs2 line %d: the npc is not a name", line.number);
        op = this_op;
        index = shop_owner_index(shop, npc);
        if( index >= 0 && shop->owners[index].declared )
            return shop_refuse(why, why_size, ".rs2 line %d: a second trigger of %s", line.number, npc);
        if( index < 0 )
        {
            if( !Editor_ShopOwnerAdd(shop, npc) )
                return shop_refuse(why, why_size, ".rs2 line %d: more than %d owners", line.number,
                    EDITOR_SHOP_OWNERS_MAX);
            index = shop->owner_count - 1;
        }
        shop->owners[index].declared = 1;
        where->last_trigger = line.number;
    }
    shop->op = op ? op : 3;
    return 1;
}

/** Where the panel's lines are in an `.inv`: the block of the shop's inv. */
struct shop_inv_lines
{
    int header;
    /** The block's last line that is not blank. */
    int last;
    int allstock;
    int first_stock;
};

static int
shop_read_inv(
    struct Editor_Shop* shop,
    const char* inv,
    size_t inv_length,
    struct shop_inv_lines* where,
    char* why,
    size_t why_size)
{
    struct shop_cursor cursor = { inv, inv_length, 0, 0 };
    struct shop_line line;
    char text[512];
    char want[EDITOR_SHOP_NAME_MAX + 4];
    int general = 0;

    memset(where, 0, sizeof(*where));
    shop->stock_count = 0;
    snprintf(want, sizeof(want), "[%s]", shop->inv);
    while( shop_line_next(&cursor, &line) )
    {
        char* equals;
        char* first;
        char* second;
        int n = 0;

        if( !shop_line_text(&line, text, sizeof(text)) )
        {
            if( where->header )
                where->last = line.number;
            continue;
        }
        if( !where->header )
        {
            if( strcmp(text, want) == 0 )
                where->header = where->last = line.number;
            continue;
        }
        if( text[0] == '[' )
            break;
        if( !text[0] || shop_starts(text, "//") )
        {
            if( text[0] )
                where->last = line.number;
            continue;
        }
        where->last = line.number;
        if( shop_starts(text, "allstock=") )
        {
            if( where->allstock )
                return shop_refuse(why, why_size, ".inv line %d: a second allstock=", line.number);
            where->allstock = line.number;
            general = strcmp(text, "allstock=yes") == 0;
            continue;
        }
        equals = strchr(text, '=');
        if( !shop_starts(text, "stock") || !equals || !isdigit((unsigned char)text[5]) )
            continue;
        *equals = '\0';
        if( !shop_parse_int(text + 5, &n) || n != shop->stock_count + 1 )
            return shop_refuse(why, why_size, ".inv line %d: stock%d where stock%d comes next", line.number,
                n, shop->stock_count + 1);
        if( !where->first_stock )
            where->first_stock = line.number;
        first = strchr(equals + 1, ',');
        second = first ? strchr(first + 1, ',') : NULL;
        if( !second )
            return shop_refuse(why, why_size, ".inv line %d: not <obj>,<count>,<rate>", line.number);
        *first = '\0';
        *second = '\0';
        if( !Editor_ShopNameValid(equals + 1) )
            return shop_refuse(why, why_size, ".inv line %d: the obj is not a name", line.number);
        if( shop->stock_count >= EDITOR_SHOP_STOCK_MAX )
            return shop_refuse(why, why_size, ".inv line %d: more than %d stock rows", line.number,
                EDITOR_SHOP_STOCK_MAX);
        {
            struct Editor_ShopStock* row = &shop->stock[shop->stock_count];
            snprintf(row->obj, sizeof(row->obj), "%s", equals + 1);
            if( !shop_parse_int(first + 1, &row->count) || !shop_parse_int(second + 1, &row->rate) )
                return shop_refuse(why, why_size, ".inv line %d: the count or the rate is not a number",
                    line.number);
        }
        shop->stock_count++;
    }
    if( !where->header )
        return shop_refuse(why, why_size, ".inv: no %s block, the inv ~openshop names", want);
    /* The inv says whether it takes every obj; the owner line's word follows
     * it, so the general-store box shows what the server does. */
    if( general != Editor_ShopIsGeneral(shop) )
        snprintf(shop->special, sizeof(shop->special), "%s", general ? "General store" : "");
    return 1;
}

int
Editor_ShopParse(
    struct Editor_Shop* shop,
    const char* rs2,
    size_t rs2_length,
    const char* inv,
    size_t inv_length,
    char* why,
    size_t why_size)
{
    struct shop_rs2_lines rs2_lines;
    struct shop_inv_lines inv_lines;

    assert(shop);
    assert(rs2 || rs2_length == 0);
    assert(inv || inv_length == 0);
    assert(why);
    assert(why_size > 0);

    memset(shop, 0, sizeof(*shop));
    why[0] = '\0';
    if( !shop_read_rs2(shop, rs2 ? rs2 : "", rs2_length, &rs2_lines, why, why_size) )
        return 0;
    if( !shop_read_inv(shop, inv ? inv : "", inv_length, &inv_lines, why, why_size) )
        return 0;
    return 1;
}

/* ---- saving over a pair ---------------------------------------------------------- */

static void
shop_put_owner_line(
    struct shop_out* o,
    const struct Editor_Shop* shop)
{
    if( shop->owner_count > 0 )
    {
        shop_put(o, "// Owner: ");
        for( int i = 0; i < shop->owner_count; i++ )
            shop_put(o, "%s%s", i ? ", " : "", shop->owners[i].npc);
        shop_put(o, ".");
    }
    else
        shop_put(o, "// Owner access: quest-gated by hand-authored dialogue.");
    if( shop->members && !shop->special[0] )
        shop_put(o, " Members.\n");
    else
        shop_put(o, " %s%s.\n", shop->members ? "Members. " : "", shop->special);
}

static void
shop_put_open_line(
    struct shop_out* o,
    const struct Editor_Shop* shop,
    const struct shop_line* was)
{
    size_t indent = 0;

    while( indent < was->length && (was->at[indent] == ' ' || was->at[indent] == '\t') )
        indent++;
    shop_put(o, "%.*s~openshop(%s, %d, %d, %d, \"", (int)indent, was->at, shop->inv, shop->buy, shop->sell,
        shop->delta);
    for( const char* at = shop->name; *at; at++ )
        shop_put(o, "%c", *at == '"' ? '\'' : *at);
    shop_put(o, "\");\n");
}

static int
shop_owners_differ(
    const struct Editor_Shop* a,
    const struct Editor_Shop* b)
{
    if( a->owner_count != b->owner_count || a->members != b->members || strcmp(a->special, b->special) != 0 )
        return 1;
    for( int i = 0; i < a->owner_count; i++ )
    {
        if( strcmp(a->owners[i].npc, b->owners[i].npc) != 0 )
            return 1;
    }
    return 0;
}

static int
shop_stock_differs(
    const struct Editor_Shop* a,
    const struct Editor_Shop* b)
{
    if( a->stock_count != b->stock_count )
        return 1;
    for( int i = 0; i < a->stock_count; i++ )
    {
        if( strcmp(a->stock[i].obj, b->stock[i].obj) != 0 || a->stock[i].count != b->stock[i].count
            || a->stock[i].rate != b->stock[i].rate )
            return 1;
    }
    return 0;
}

static void
shop_put_line(
    struct shop_out* o,
    const struct shop_line* line)
{
    shop_put(o, "%.*s", (int)line->full, line->at);
    /* The last line had no newline: a line put after it starts its own. */
    if( line->full == line->length )
        shop_put(o, "\n");
}

size_t
Editor_ShopSpliceRs2(
    const struct Editor_Shop* shop,
    const char* old,
    size_t old_length,
    const char* old_inv,
    size_t old_inv_length,
    char* out,
    size_t out_capacity,
    char* why,
    size_t why_size)
{
    struct shop_out o = { out, out_capacity, 0 };
    static struct Editor_Shop was;
    struct shop_rs2_lines where;
    struct shop_inv_lines inv_where;
    struct shop_cursor cursor;
    struct shop_line line;
    char text[1024];
    int put[EDITOR_SHOP_OWNERS_MAX] = { 0 };

    assert(shop);
    assert(old || old_length == 0);
    assert(old_inv || old_inv_length == 0);
    assert(out || out_capacity == 0);
    assert(why);

    if( old_length == 0 )
        return Editor_ShopEmitRs2(shop, out, out_capacity);
    /* The pair as it is, read as the panel read it (the inv's allstock=
     * says what the owner line's special reads as). */
    memset(&was, 0, sizeof(was));
    if( !shop_read_rs2(&was, old, old_length, &where, why, why_size)
        || !shop_read_inv(&was, old_inv ? old_inv : "", old_inv_length, &inv_where, why, why_size) )
        return 0;
    cursor = (struct shop_cursor){ old, old_length, 0, 0 };
    while( shop_line_next(&cursor, &line) )
    {
        char npc[EDITOR_SHOP_NAME_MAX];
        int op;

        if( line.number == where.label )
        {
            /* With no trigger in the file, a declared owner's goes above
             * the label. */
            int any = 0;
            for( int i = 0; i < shop->owner_count && !where.last_trigger; i++ )
            {
                if( shop->owners[i].declared )
                {
                    shop_put(&o, "[opnpc%d,%s] @%s_open;\n", shop->op, shop->owners[i].npc, shop->key);
                    any = 1;
                }
            }
            if( any )
                shop_put(&o, "\n");
            if( strcmp(shop->key, was.key) != 0 )
                shop_put(&o, "[label,%s_open]\n", shop->key);
            else
                shop_put_line(&o, &line);
            continue;
        }
        if( line.number == where.owner && shop_owners_differ(shop, &was) )
        {
            shop_put_owner_line(&o, shop);
            continue;
        }
        if( line.number == where.open )
        {
            if( strcmp(shop->inv, was.inv) != 0 || shop->buy != was.buy || shop->sell != was.sell
                || shop->delta != was.delta || strcmp(shop->name, was.name) != 0 )
                shop_put_open_line(&o, shop, &line);
            else
                shop_put_line(&o, &line);
            continue;
        }
        if( shop_line_text(&line, text, sizeof(text)) && shop_trigger_line(text, was.key, &op, npc, sizeof(npc)) )
        {
            int const index = shop_owner_index(shop, npc);
            if( index >= 0 && shop->owners[index].declared )
            {
                put[index] = 1;
                if( op != shop->op || strcmp(shop->key, was.key) != 0 )
                    shop_put(&o, "[opnpc%d,%s] @%s_open;\n", shop->op, npc, shop->key);
                else
                    shop_put_line(&o, &line);
            }
            /* An owner taken off: its trigger goes. */
        }
        else
            shop_put_line(&o, &line);
        /* A declared owner with no trigger yet: after the last one. */
        if( line.number == where.last_trigger )
        {
            for( int i = 0; i < shop->owner_count; i++ )
            {
                if( shop->owners[i].declared && !put[i] )
                    shop_put(&o, "[opnpc%d,%s] @%s_open;\n", shop->op, shop->owners[i].npc, shop->key);
            }
        }
    }
    return shop_out_end(&o);
}

size_t
Editor_ShopSpliceInv(
    const struct Editor_Shop* shop,
    const char* old_rs2,
    size_t old_rs2_length,
    const char* old,
    size_t old_length,
    char* out,
    size_t out_capacity,
    char* why,
    size_t why_size)
{
    struct shop_out o = { out, out_capacity, 0 };
    static struct Editor_Shop was;
    struct shop_rs2_lines rs2_where;
    struct shop_inv_lines where;
    struct shop_cursor cursor;
    struct shop_line line;
    int stock_changed;
    int general_changed;
    int put_general = 0;

    assert(shop);
    assert(old_rs2 || old_rs2_length == 0);
    assert(old || old_length == 0);
    assert(out || out_capacity == 0);
    assert(why);

    if( old_length == 0 || old_rs2_length == 0 )
        return Editor_ShopEmitInv(shop, out, out_capacity);
    memset(&was, 0, sizeof(was));
    if( !shop_read_rs2(&was, old_rs2, old_rs2_length, &rs2_where, why, why_size)
        || !shop_read_inv(&was, old, old_length, &where, why, why_size) )
        return 0;
    stock_changed = shop_stock_differs(shop, &was);
    general_changed = Editor_ShopIsGeneral(shop) != Editor_ShopIsGeneral(&was);
    cursor = (struct shop_cursor){ old, old_length, 0, 0 };
    while( shop_line_next(&cursor, &line) )
    {
        char text[512];
        int const in_block = where.header && line.number > where.header && line.number <= where.last;

        if( line.number == where.header && strcmp(shop->inv, was.inv) != 0 )
        {
            shop_put(&o, "[%s]\n", shop->inv);
            continue;
        }
        if( in_block && line.number == where.allstock && general_changed )
        {
            shop_put(&o, "allstock=%s\n", Editor_ShopIsGeneral(shop) ? "yes" : "no");
            continue;
        }
        if( in_block && !where.allstock && general_changed && Editor_ShopIsGeneral(shop) && !put_general
            && line.number == where.first_stock )
        {
            shop_put(&o, "allstock=yes\n");
            put_general = 1;
        }
        if( in_block && stock_changed && shop_line_text(&line, text, sizeof(text)) && shop_starts(text, "stock")
            && isdigit((unsigned char)text[5]) && strchr(text, '=') )
        {
            if( line.number == where.first_stock )
            {
                for( int i = 0; i < shop->stock_count; i++ )
                    shop_put(&o, "stock%d=%s,%d,%d\n", i + 1, shop->stock[i].obj, shop->stock[i].count,
                        shop->stock[i].rate);
            }
            continue;
        }
        shop_put_line(&o, &line);
        if( line.number == where.last )
        {
            if( !where.allstock && general_changed && Editor_ShopIsGeneral(shop) && !put_general )
            {
                shop_put(&o, "allstock=yes\n");
                put_general = 1;
            }
            if( stock_changed && !where.first_stock )
            {
                for( int i = 0; i < shop->stock_count; i++ )
                    shop_put(&o, "stock%d=%s,%d,%d\n", i + 1, shop->stock[i].obj, shop->stock[i].count,
                        shop->stock[i].rate);
            }
        }
    }
    return shop_out_end(&o);
}

/* ---- checking ---------------------------------------------------------------- */

#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 4, 5)))
#endif
static void
shop_issue(
    char (*out)[EDITOR_SHOP_TEXT_MAX],
    int max,
    int* count,
    const char* format,
    ...)
{
    va_list args;

    if( *count >= max )
        return;
    va_start(args, format);
    vsnprintf(out[*count], EDITOR_SHOP_TEXT_MAX, format, args);
    va_end(args);
    (*count)++;
}

int
Editor_ShopCheck(
    const struct Editor_Shop* shop,
    char (*out)[EDITOR_SHOP_TEXT_MAX],
    int max)
{
    int count = 0;

    assert(shop);
    assert(out || max == 0);

    if( !Editor_ShopKeyValid(shop->key) )
        shop_issue(out, max, &count, "The shop key '%s' is not 1-%d of a-z, 0-9 and _.", shop->key,
            EDITOR_SHOP_KEY_MAX - 1);
    if( shop->owner_count == 0 )
        shop_issue(out, max, &count, "No owner npc: nobody opens the shop (pick one).");
    for( int i = 0; i < shop->owner_count; i++ )
    {
        if( !Editor_ShopNameValid(shop->owners[i].npc) )
            shop_issue(out, max, &count, "Owner '%s' is not an npc name.", shop->owners[i].npc);
    }
    if( shop->op < 1 || shop->op > 5 )
        shop_issue(out, max, &count, "op%d is not an npc op (1 to 5).", shop->op);
    if( !Editor_ShopNameValid(shop->inv) )
        shop_issue(out, max, &count, "The inv '%s' is not a name.", shop->inv);
    if( shop->sell < 1 || shop->sell > 100000 )
        shop_issue(out, max, &count, "Sell %d per mille is outside 1 to 100000.", shop->sell);
    if( shop->buy < 0 || shop->buy > 100000 )
        shop_issue(out, max, &count, "Buy %d per mille is outside 0 to 100000.", shop->buy);
    if( shop->delta < 0 || shop->delta > 1000 )
        shop_issue(out, max, &count, "Delta %d per mille is outside 0 to 1000.", shop->delta);
    if( shop->buy > shop->sell )
        shop_issue(out, max, &count, "Buy %d is above sell %d: a player could sell back for profit.", shop->buy,
            shop->sell);
    if( !shop->name[0] || strchr(shop->name, '\n') )
        shop_issue(out, max, &count, "The shop needs a one-line title.");
    if( shop->stock_count == 0 )
        shop_issue(out, max, &count, "No stock: add a row (+ stock) or read the wiki catalogue.");
    for( int i = 0; i < shop->stock_count; i++ )
    {
        const struct Editor_ShopStock* row = &shop->stock[i];
        if( !Editor_ShopNameValid(row->obj) )
            shop_issue(out, max, &count, "stock%d: '%s' is not an obj name.", i + 1, row->obj);
        if( row->count < 1 )
            shop_issue(out, max, &count, "stock%d (%s): count %d; a shop line holds at least 1.", i + 1, row->obj,
                row->count);
        if( row->rate < 1 )
            shop_issue(out, max, &count, "stock%d (%s): rate %d; the restock tick needs at least 1.", i + 1,
                row->obj, row->rate);
        for( int j = 0; j < i; j++ )
        {
            if( strcmp(shop->stock[j].obj, row->obj) == 0 )
                shop_issue(out, max, &count, "stock%d repeats %s (stock%d).", i + 1, row->obj, j + 1);
        }
    }
    return count;
}

/* ---- the wiki catalogue -------------------------------------------------------- */

/** One CSV record's fields (RFC 4180) into `fields` as offsets into a
 *  scratch copy; returns the field count, the record's end in *inout_at. */
static int
shop_csv_record(
    const char* csv,
    size_t length,
    size_t* inout_at,
    char* scratch,
    size_t scratch_size,
    const char** fields,
    int max_fields)
{
    size_t at = *inout_at;
    size_t used = 0;
    int count = 0;
    int quoted = 0;

    if( max_fields <= 0 || scratch_size == 0 )
        return 0;
    fields[count++] = scratch;
    while( at < length )
    {
        char const c = csv[at];
        if( quoted )
        {
            if( c == '"' && at + 1 < length && csv[at + 1] == '"' )
            {
                if( used + 1 < scratch_size )
                    scratch[used++] = '"';
                at += 2;
                continue;
            }
            if( c == '"' )
            {
                quoted = 0;
                at++;
                continue;
            }
            if( used + 1 < scratch_size )
                scratch[used++] = c;
            at++;
            continue;
        }
        if( c == '"' )
        {
            quoted = 1;
            at++;
            continue;
        }
        if( c == ',' )
        {
            if( used + 1 < scratch_size )
                scratch[used++] = '\0';
            if( count < max_fields )
                fields[count++] = scratch + used;
            at++;
            continue;
        }
        if( c == '\r' )
        {
            at++;
            continue;
        }
        if( c == '\n' )
        {
            at++;
            break;
        }
        if( used + 1 < scratch_size )
            scratch[used++] = c;
        at++;
    }
    scratch[used < scratch_size ? used : scratch_size - 1] = '\0';
    *inout_at = at;
    return count;
}

int
Editor_ShopWikiStock(
    const char* csv,
    size_t length,
    const char* key,
    struct Editor_ShopStock* out,
    int max,
    int* out_skipped)
{
    enum
    {
        CSV_FIELDS = 32
    };
    char scratch[2048];
    const char* fields[CSV_FIELDS];
    size_t at = 0;
    int field_count;
    int col_key = -1;
    int col_obj = -1;
    int col_stock = -1;
    int col_restock = -1;
    int col_review = -1;
    int count = 0;

    assert(csv || length == 0);
    assert(key);
    assert(out || max == 0);
    assert(out_skipped);

    *out_skipped = 0;
    field_count = shop_csv_record(csv, length, &at, scratch, sizeof(scratch), fields, CSV_FIELDS);
    for( int f = 0; f < field_count; f++ )
    {
        if( strcmp(fields[f], "shop_key") == 0 )
            col_key = f;
        else if( strcmp(fields[f], "obj_gameval") == 0 )
            col_obj = f;
        else if( strcmp(fields[f], "stock") == 0 )
            col_stock = f;
        else if( strcmp(fields[f], "restock") == 0 )
            col_restock = f;
        else if( strcmp(fields[f], "review") == 0 )
            col_review = f;
    }
    if( col_key < 0 || col_obj < 0 || col_stock < 0 || col_restock < 0 )
        return -1;
    while( at < length )
    {
        int number;
        int rate;
        field_count = shop_csv_record(csv, length, &at, scratch, sizeof(scratch), fields, CSV_FIELDS);
        if( field_count <= col_key || strcmp(fields[col_key], key) != 0 )
            continue;
        if( field_count <= col_restock || field_count <= col_obj || field_count <= col_stock || !fields[col_obj][0]
            || (col_review >= 0 && field_count > col_review && fields[col_review][0])
            || !Editor_ShopNameValid(fields[col_obj]) || !shop_parse_int(fields[col_stock], &number)
            || !shop_parse_int(fields[col_restock], &rate) )
        {
            (*out_skipped)++;
            continue;
        }
        if( count >= max )
        {
            (*out_skipped)++;
            continue;
        }
        snprintf(out[count].obj, sizeof(out[count].obj), "%s", fields[col_obj]);
        out[count].count = number;
        out[count].rate = rate;
        count++;
    }
    return count;
}
