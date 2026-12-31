/*
 * Config records' stored opcode order: see cp_order.h.
 */
#include "cp_order.h"

#include "cp_text.h"
#include "tool_posix_compat.h"
#include "datatypes/dat2_config_flo.h"
#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_config_sequence.h"
#include "datatypes/dat2_config_spotanim.h"
#include "forms/parts/opstream.h"
#include "rscache_rev.h"

#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define ORDER_MAX_TOKENS 4096
#define ORDER_BUFFER (64 * 1024)

struct OrderTok
{
    int code;
    int at;
    int len; /* code byte included */
};

/*
 * The params opcode of a full row (cp_order_full_rows) names the param ids the
 * cache stored, in stored order: `249[14,436]`. A param line of a block whose
 * id is not there is the server's alone (cp_order_params).
 */
#define ORDER_PARAMS_CODE 249

/* Skip a `[...]` after a token's code: the params list, read by
 * cp_order_params, not by the rearrange. */
static const char*
skip_params(const char* p)
{
    if( *p != '[' )
        return p;
    while( *p && *p != ']' )
        p++;
    return *p == ']' ? p + 1 : NULL;
}

static const struct RSCache_OpForm*
order_form(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    const struct RSCache_Rev* rev = RSCache_ProfileRev(&ctx->profile);

    if( type_id == CP_TYPE_LOC )
        return rev->loc.loc;
    if( type_id == CP_TYPE_NPC )
        return rev->npc.npc;
    if( type_id == CP_TYPE_OBJ )
        return rev->obj.obj;
    if( type_id == CP_TYPE_SEQ )
        return rev->seq.seq;
    if( type_id == CP_TYPE_OVERLAY )
        return rev->misc.overlay;
    if( type_id == CP_TYPE_SPOTANIM )
        return rev->misc.spotanim;
    return NULL;
}

int
cp_order_type_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    assert(ctx);
    return order_form(ctx, type_id) != NULL && cp_codec_roundtrip(type_id) != NULL;
}

int
cp_order_full_rows(enum CP_TypeId type_id)
{
    return type_id == CP_TYPE_LOC || type_id == CP_TYPE_NPC || type_id == CP_TYPE_OBJ;
}

int
cp_order_full_rows_named(const char* type)
{
    int type_id;

    assert(type);
    type_id = cp_type_by_name(type);
    return type_id >= 0 && cp_order_full_rows((enum CP_TypeId)type_id);
}

static void
order_record_free(
    enum CP_TypeId type_id,
    void* record)
{
    if( type_id == CP_TYPE_LOC )
        RSCache_Dat2ConfigLocFreeInplace(record);
    else if( type_id == CP_TYPE_NPC )
        RSCache_Dat2ConfigNpcFreeInplace(record);
    else if( type_id == CP_TYPE_OBJ )
        RSCache_Dat2ConfigObjFreeInplace(record);
    else if( type_id == CP_TYPE_SEQ )
        RSCache_Dat2ConfigSequenceFreeInplace(record);
    else if( type_id == CP_TYPE_OVERLAY )
        RSCache_Dat2ConfigOverlayFreeInplace(record);
    else if( type_id == CP_TYPE_SPOTANIM )
        RSCache_Dat2ConfigSpotanimFreeInplace(record);
    else
        assert(!"order_record_free: not an ordered type");
    free(record);
}

static size_t
order_record_size(enum CP_TypeId type_id)
{
    if( type_id == CP_TYPE_LOC )
        return sizeof(struct RSCache_Dat2ConfigLoc);
    if( type_id == CP_TYPE_NPC )
        return sizeof(struct RSCache_Dat2ConfigNpc);
    if( type_id == CP_TYPE_OBJ )
        return sizeof(struct RSCache_Dat2ConfigObj);
    if( type_id == CP_TYPE_SEQ )
        return sizeof(struct RSCache_Dat2ConfigSequence);
    if( type_id == CP_TYPE_OVERLAY )
        return sizeof(struct RSCache_Dat2ConfigOverlay);
    if( type_id == CP_TYPE_SPOTANIM )
        return sizeof(struct RSCache_Dat2ConfigSpotanim);
    return 0;
}

/*
 * Split a record into its opcodes. Returns the count, or -1 when the record is
 * not `<opcode>... 0` filling exactly `size` bytes.
 */
static int
order_tokenize(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const uint8_t* data,
    int size,
    struct OrderTok* toks,
    int capacity)
{
    const struct RSCache_OpForm* form = order_form(ctx, type_id);
    struct RSCache_Buffer buffer;
    struct RSCache_OpState state;
    void* record;
    int count = 0;
    int ended = 0;

    assert(form);
    assert(form->record_size == order_record_size(type_id));
    record = calloc(1, form->record_size);
    assert(record);
    if( form->record_init )
        form->record_init(record);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)size);
    RSCache_OpStateInit(&state, form);
    while( buffer.position < (uint32_t)size )
    {
        int at = (int)buffer.position;
        int code = data[buffer.position++];

        if( code == 0 )
        {
            ended = 1;
            break;
        }
        if( count == capacity || !RSCache_OpStreamDecodeOp(form, record, code, &buffer, &state) ||
            buffer.position > (uint32_t)size )
        {
            count = -1;
            break;
        }
        state.prev_code = code;
        toks[count].code = code;
        toks[count].at = at;
        toks[count].len = (int)buffer.position - at;
        count++;
    }
    if( count >= 0 && (!ended || buffer.position != (uint32_t)size) )
        count = -1;
    order_record_free(type_id, record);
    return count;
}

static int
hex_digit(int c)
{
    if( c >= '0' && c <= '9' )
        return c - '0';
    if( c >= 'a' && c <= 'f' )
        return c - 'a' + 10;
    if( c >= 'A' && c <= 'F' )
        return c - 'A' + 10;
    return -1;
}

static const char*
parse_int(
    const char* s,
    int* out)
{
    char* end = NULL;
    long v;

    errno = 0;
    v = strtol(s, &end, 10);
    if( end == s || errno != 0 || v < 0 || v > 0xffff )
        return NULL;
    *out = (int)v;
    return end;
}

/*
 * Rearrange `in` (pack's bytes, `in_size` of them) by the order tokens in
 * `line`. Returns the size written to `out`, or 0 when `line` does not parse.
 * A token naming an opcode `in` does not have is passed over.
 *
 * `drop_unnamed` 0: an opcode of `in` the line does not name (a field added
 * since) follows the named ones. 1: a labelled revision's pure client, whose
 * row is every opcode the cache stated: an unnamed one is refused (0, said),
 * never left out -- the caller has refused it by name first
 * (cp_order_unnamed); `filtered` then receives `in`'s opcodes in pack's order,
 * terminator included (`*filtered_size`), for the caller's meaning check.
 */
static uint32_t
order_rearrange(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* line,
    const uint8_t* in,
    int in_size,
    uint8_t* out,
    uint32_t capacity,
    int drop_unnamed,
    uint8_t* filtered,
    uint32_t* filtered_size)
{
    struct OrderTok* toks = malloc(ORDER_MAX_TOKENS * sizeof(*toks));
    uint8_t* used;
    uint32_t w = 0;
    int count;
    const char* p = line;
    int ok = 1;

    assert(toks);
    count = order_tokenize(ctx, type_id, in, in_size, toks, ORDER_MAX_TOKENS);
    if( count < 0 )
    {
        free(toks);
        return 0;
    }
    used = calloc((size_t)count + 1, 1);
    assert(used);

    while( ok )
    {
        int written_code;
        int code;
        int nth = -1;
        int pick = -1;

        while( *p == ' ' )
            p++;
        if( *p == '\0' )
            break;
        p = parse_int(p, &written_code);
        if( !p || written_code == 0 || written_code > 255 )
        {
            ok = 0;
            break;
        }
        if( *p == ':' )
        {
            /* A raw statement: code then payload bytes. */
            p++;
            if( w + 1 > capacity )
            {
                ok = 0;
                break;
            }
            out[w++] = (uint8_t)written_code;
            while( hex_digit(p[0]) >= 0 )
            {
                if( hex_digit(p[1]) < 0 || w + 1 > capacity )
                {
                    ok = 0;
                    break;
                }
                out[w++] = (uint8_t)(hex_digit(p[0]) * 16 + hex_digit(p[1]));
                p += 2;
            }
            if( ok && *p != ' ' && *p != '\0' )
                ok = 0;
            continue;
        }
        code = written_code;
        if( *p == '<' )
        {
            p = parse_int(p + 1, &code);
            if( !p || code == 0 || code > 255 )
            {
                ok = 0;
                break;
            }
        }
        if( *p == '@' )
        {
            p = parse_int(p + 1, &nth);
            if( !p )
            {
                ok = 0;
                break;
            }
        }
        p = skip_params(p);
        if( !p || (*p != ' ' && *p != '\0') )
        {
            ok = 0;
            break;
        }
        for( int i = 0, k = 0; i < count && pick < 0; i++ )
        {
            if( toks[i].code != code )
                continue;
            if( nth < 0 ? !used[i] : k == nth )
                pick = i;
            k++;
        }
        if( pick < 0 || used[pick] )
            continue; /* a field removed since */
        used[pick] = 1;
        if( w + (uint32_t)toks[pick].len > capacity )
        {
            ok = 0;
            break;
        }
        out[w] = (uint8_t)written_code;
        memcpy(out + w + 1, in + toks[pick].at + 1, (size_t)toks[pick].len - 1);
        w += (uint32_t)toks[pick].len;
    }
    if( ok && drop_unnamed )
    {
        uint32_t f = 0;

        assert(filtered);
        assert(filtered_size);
        for( int i = 0; i < count; i++ )
        {
            if( !used[i] )
            {
                fprintf(stderr, "cachepack: %s: opcode %d is not one its order row names\n",
                        cp_type(type_id)->name, toks[i].code);
                ok = 0;
                break;
            }
            if( f + (uint32_t)toks[i].len + 1 > capacity )
            {
                ok = 0;
                break;
            }
            memcpy(filtered + f, in + toks[i].at, (size_t)toks[i].len);
            f += (uint32_t)toks[i].len;
        }
        filtered[f++] = 0;
        *filtered_size = f;
    }
    /* Fields added since: in pack's order, then the terminator. */
    for( int i = 0; ok && i < count && !drop_unnamed; i++ )
    {
        if( used[i] )
            continue;
        if( w + (uint32_t)toks[i].len > capacity )
        {
            ok = 0;
            break;
        }
        memcpy(out + w, in + toks[i].at, (size_t)toks[i].len);
        w += (uint32_t)toks[i].len;
    }
    if( ok && w + 1 <= capacity )
        out[w++] = 0;
    else
        ok = 0;
    free(used);
    free(toks);
    return ok ? w : 0;
}

/* ---- unpack ------------------------------------------------------------- */


struct OrderLine
{
    char* text;
    size_t len;
    size_t cap;
};

static void
line_append(
    struct OrderLine* line,
    const char* s)
{
    size_t n = strlen(s);

    if( line->len + n + 1 > line->cap )
    {
        line->cap = (line->len + n + 1) * 2;
        line->text = realloc(line->text, line->cap);
        assert(line->text);
    }
    memcpy(line->text + line->len, s, n + 1);
    line->len += n;
}

/* The ids in a stored params payload (`u8 count`, then per entry `u8 is_string`,
 * `u24 key`, a string or an s32), appended as `[k,k,...]`. */
static void
order_params_append(
    struct OrderLine* line,
    const uint8_t* payload,
    int size)
{
    int at = 1;
    int count;
    char token[32];

    assert(size >= 1);
    count = payload[0];
    line_append(line, "[");
    for( int e = 0; e < count; e++ )
    {
        int is_string;
        int key;

        assert(at + 4 <= size);
        is_string = payload[at];
        key = (payload[at + 1] << 16) | (payload[at + 2] << 8) | payload[at + 3];
        at += 4;
        if( is_string )
        {
            while( at < size && payload[at] != 0 )
                at++;
            at++;
        }
        else
            at += 4;
        assert(at <= size);
        snprintf(token, sizeof(token), "%s%d", e ? "," : "", key);
        line_append(line, token);
    }
    line_append(line, "]");
}

int
cp_order_unpack_record(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* stored,
    int stored_size,
    const uint8_t* packed,
    int packed_size,
    FILE* out,
    struct CP_OrderStats* stats)
{
    struct OrderTok* ta;
    struct OrderTok* tb;
    int* claim_of; /* packed token j -> stored token */
    int* claimed;  /* stored token i -> packed token, or -1 */
    uint8_t* sim_used;
    uint8_t* check;
    struct OrderLine line = { 0 };
    int na, nb;
    int ok = 1;
    int aliases = 0, raw = 0;

    assert(ctx);
    assert(stored);
    assert(packed);
    assert(out);
    assert(stats);
    if( !cp_order_full_rows(type_id) && stored_size == packed_size &&
        memcmp(stored, packed, (size_t)stored_size) == 0 )
        return 1;

    ta = malloc(ORDER_MAX_TOKENS * sizeof(*ta));
    tb = malloc(ORDER_MAX_TOKENS * sizeof(*tb));
    assert(ta);
    assert(tb);
    na = order_tokenize(ctx, type_id, stored, stored_size, ta, ORDER_MAX_TOKENS);
    nb = order_tokenize(ctx, type_id, packed, packed_size, tb, ORDER_MAX_TOKENS);
    if( na < 0 || nb < 0 )
    {
        fprintf(stderr, "cachepack: %s %d: the %s record is not an opcode stream\n",
                cp_type(type_id)->name, id, na < 0 ? "stored" : "packed");
        free(ta);
        free(tb);
        stats->failed++;
        return 0;
    }
    claim_of = malloc(((size_t)nb + 1) * sizeof(int));
    claimed = malloc(((size_t)na + 1) * sizeof(int));
    sim_used = calloc((size_t)nb + 1, 1);
    assert(claim_of);
    assert(claimed);
    assert(sim_used);
    for( int i = 0; i < na; i++ )
        claimed[i] = -1;

    /* Each of pack's opcodes claims the first unclaimed stored opcode with the
     * same bytes; failing that, one with the same payload under another code. */
    for( int j = 0; j < nb && ok; j++ )
    {
        int hit = -1;

        for( int i = 0; i < na && hit < 0; i++ )
        {
            if( claimed[i] < 0 && ta[i].len == tb[j].len &&
                memcmp(stored + ta[i].at, packed + tb[j].at, (size_t)ta[i].len) == 0 )
                hit = i;
        }
        for( int i = 0; i < na && hit < 0; i++ )
        {
            if( claimed[i] < 0 && ta[i].len == tb[j].len &&
                memcmp(stored + ta[i].at + 1, packed + tb[j].at + 1, (size_t)ta[i].len - 1) == 0 )
                hit = i;
        }
        if( hit < 0 )
        {
            fprintf(stderr,
                    "cachepack: %s %d: pack's opcode %d is not in the stored record\n",
                    cp_type(type_id)->name, id, tb[j].code);
            ok = 0;
            break;
        }
        claimed[hit] = j;
        claim_of[j] = hit;
    }

    for( int i = 0; ok && i < na; i++ )
    {
        char token[64];
        int j = claimed[i];

        if( i > 0 )
            line_append(&line, " ");
        if( j < 0 )
        {
            /* A statement pack does not write: its bytes, as stored. */
            snprintf(token, sizeof(token), "%d:", ta[i].code);
            line_append(&line, token);
            for( int b = 1; b < ta[i].len; b++ )
            {
                snprintf(token, sizeof(token), "%02x", stored[ta[i].at + b]);
                line_append(&line, token);
            }
            raw++;
            continue;
        }
        {
            int code = tb[j].code;
            int next = -1;
            int nth = 0;

            for( int k = 0; k < nb; k++ )
            {
                if( tb[k].code != code )
                    continue;
                if( next < 0 && !sim_used[k] )
                    next = k;
                if( k < j )
                    nth++;
            }
            sim_used[j] = 1;
            if( ta[i].code != code )
            {
                aliases++;
                if( next == j )
                    snprintf(token, sizeof(token), "%d<%d", ta[i].code, code);
                else
                    snprintf(token, sizeof(token), "%d<%d@%d", ta[i].code, code, nth);
            }
            else if( next == j )
                snprintf(token, sizeof(token), "%d", code);
            else
                snprintf(token, sizeof(token), "%d@%d", code, nth);
            line_append(&line, token);
            if( cp_order_full_rows(type_id) && code == ORDER_PARAMS_CODE )
                order_params_append(&line, stored + ta[i].at + 1, ta[i].len - 1);
        }
    }
    if( ok && !line.text )
        line_append(&line, "");

    /* The line must give back the stored bytes, by the same code pack runs. */
    if( ok )
    {
        uint32_t n;

        check = malloc(ORDER_BUFFER);
        assert(check);
        n = order_rearrange(ctx, type_id, line.text, packed, packed_size, check, ORDER_BUFFER, 0,
                            NULL, NULL);
        if( n != (uint32_t)stored_size || memcmp(check, stored, (size_t)stored_size) != 0 )
        {
            fprintf(stderr, "cachepack: %s %d: the order line does not give back the record\n",
                    cp_type(type_id)->name, id);
            ok = 0;
        }
        free(check);
    }

    if( ok )
    {
        fprintf(out, "%d=%s\n", id, line.text);
        stats->records++;
        stats->aliases += aliases;
        stats->raw += raw;
        stats->raw_records += raw > 0;
    }
    else
        stats->failed++;
    free(line.text);
    free(sim_used);
    free(claimed);
    free(claim_of);
    free(ta);
    free(tb);
    return ok;
}

/* ---- pack --------------------------------------------------------------- */

struct OrderFile
{
    int loaded;
    int capacity;
    char** lines; /* by id */
};

static struct OrderFile g_order[CP_TYPE_COUNT];

static void
order_load(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id)
{
    struct OrderFile* file = &g_order[type_id];
    char path[1400];
    char* buf = NULL;
    size_t cap = 0;
    ssize_t len;
    int lineno = 0;
    FILE* in;

    file->loaded = 1;
    cp_order_path(ctx, cp_type(type_id)->name, path, sizeof(path));
    if( !path[0] )
        return; /* the world states none: no record has an order of its own */
    in = fopen(path, "rb");
    if( !in )
        return; /* no record has an order of its own */
    while( (len = getline(&buf, &cap, in)) >= 0 )
    {
        int id;
        const char* rest;

        lineno++;
        while( len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r') )
            buf[--len] = '\0';
        if( len == 0 || strncmp(buf, "//", 2) == 0 )
            continue;
        rest = parse_int(buf, &id);
        if( !rest || *rest != '=' )
        {
            fprintf(stderr, "cachepack: %s:%d: expected <id>=<order>\n", path, lineno);
            exit(1);
        }
        if( id >= file->capacity )
        {
            int grown = (id + 1) * 2;

            file->lines = realloc(file->lines, (size_t)grown * sizeof(char*));
            assert(file->lines);
            memset(file->lines + file->capacity, 0,
                   (size_t)(grown - file->capacity) * sizeof(char*));
            file->capacity = grown;
        }
        if( file->lines[id] )
        {
            fprintf(stderr, "cachepack: %s:%d: id %d has two orders\n", path, lineno, id);
            exit(1);
        }
        file->lines[id] = strdup(rest + 1);
        assert(file->lines[id]);
    }
    free(buf);
    fclose(in);
}

/*
 * Is `line` pack's own order for `in`: plain codes only, each naming the next
 * opcode of `in` after the one before it? A full row (cp_order_full_rows) of a
 * record the cache stored in pack's order is such a line; applied, it would
 * only move an opcode it does not name to the end, so it is not applied: the
 * record keeps pack's order, as a record with no row does.
 */
static int
order_trivial(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* line,
    const uint8_t* in,
    int in_size)
{
    struct OrderTok* toks = malloc(ORDER_MAX_TOKENS * sizeof(*toks));
    uint8_t* used;
    const char* p = line;
    int count;
    int last = -1;
    int trivial = 1;

    assert(toks);
    count = order_tokenize(ctx, type_id, in, in_size, toks, ORDER_MAX_TOKENS);
    if( count < 0 )
    {
        free(toks);
        return 0;
    }
    used = calloc((size_t)count + 1, 1);
    assert(used);
    while( trivial )
    {
        int code;
        int pick = -1;

        while( *p == ' ' )
            p++;
        if( *p == '\0' )
            break;
        p = parse_int(p, &code);
        if( p )
            p = skip_params(p);
        if( !p || (*p != ' ' && *p != '\0') )
        {
            trivial = 0;
            break;
        }
        for( int i = 0; i < count && pick < 0; i++ )
        {
            if( toks[i].code == code && !used[i] )
                pick = i;
        }
        if( pick < 0 )
            continue;
        used[pick] = 1;
        if( pick < last )
            trivial = 0;
        last = pick;
    }
    free(used);
    free(toks);
    return trivial;
}

uint32_t
cp_order_apply(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    uint8_t* buffer,
    uint32_t size,
    uint32_t capacity,
    int stated_only)
{
    struct OrderFile* file = &g_order[type_id];
    cp_codec_fn codec;
    uint8_t* ordered;
    uint8_t* filtered = NULL;
    uint8_t* meaning_a;
    uint8_t* meaning_b;
    uint32_t n, a, b;
    uint32_t filtered_size = 0;
    const uint8_t* reference = buffer;
    uint32_t reference_size = size;

    assert(ctx);
    assert(buffer);
    if( !cp_order_type_has(ctx, type_id) )
        return size;
    if( !file->loaded )
        order_load(ctx, type_id);
    stated_only = stated_only && cp_order_full_rows(type_id);
    if( id < 0 || id >= file->capacity || !file->lines[id] )
    {
        if( stated_only )
        {
            fprintf(stderr,
                    "cachepack: %s %d: a labelled revision's record with no row in %s's order "
                    "file: which keys the cache states is unknown (re-run `cachepack unpack`)\n",
                    cp_type(type_id)->name, id, ctx->rev_name);
            return 0;
        }
        return size;
    }
    if( !stated_only && order_trivial(ctx, type_id, file->lines[id], buffer, (int)size) )
        return size;

    codec = cp_codec_roundtrip(type_id);
    ordered = malloc(ORDER_BUFFER);
    meaning_a = malloc(ORDER_BUFFER);
    meaning_b = malloc(ORDER_BUFFER);
    assert(ordered);
    assert(meaning_a);
    assert(meaning_b);
    if( stated_only )
    {
        filtered = malloc(ORDER_BUFFER);
        assert(filtered);
    }
    n = order_rearrange(ctx, type_id, file->lines[id], buffer, (int)size, ordered, ORDER_BUFFER,
                        stated_only, filtered, &filtered_size);
    if( stated_only )
    {
        reference = filtered;
        reference_size = filtered_size;
    }
    if( n == 0 )
    {
        fprintf(stderr, "cachepack: %s %d: its order line does not parse; %s\n",
                cp_type(type_id)->name, id,
                stated_only ? "the record is refused" : "pack's order kept");
        if( stated_only )
            size = 0;
    }
    else
    {
        /* The order may move and repeat statements, never change what decodes. */
        a = codec(ctx, reference, (int)reference_size, meaning_a, ORDER_BUFFER);
        b = codec(ctx, ordered, (int)n, meaning_b, ORDER_BUFFER);
        if( a != b || memcmp(meaning_a, meaning_b, a) != 0 )
        {
            fprintf(stderr,
                    "cachepack: %s %d: its stored order decodes differently from its text "
                    "(a field it repeats was edited); %s\n",
                    cp_type(type_id)->name, id,
                    stated_only ? "the record is refused" : "pack's order kept");
            if( stated_only )
                size = 0;
        }
        else
        {
            /* Every record buffer is the 64 KB the order is built in. */
            assert(n <= capacity);
            memcpy(buffer, ordered, n);
            size = n;
        }
    }
    free(filtered);
    free(meaning_b);
    free(meaning_a);
    free(ordered);
    return size;
}

/* The codes `line` names: each token's, and the one it was stored as (`<n>`).
 * 1 when `code` is one, 0 when it is not, -1 when `line` does not parse. */
static int
line_names(const char* line, int code)
{
    for( const char* p = line; *p; )
    {
        int written;

        while( *p == ' ' )
            p++;
        if( !*p )
            break;
        p = parse_int(p, &written);
        if( !p )
            return -1;
        if( written == code )
            return 1;
        if( *p == '<' )
        {
            p = parse_int(p + 1, &written);
            if( !p )
                return -1;
            if( written == code )
                return 1;
        }
        while( *p && *p != ' ' )
            p++;
    }
    return 0;
}

static const char*
order_line(struct CP_Ctx* ctx, enum CP_TypeId type_id, int id)
{
    struct OrderFile* file = &g_order[type_id];

    if( !cp_order_full_rows(type_id) || !cp_order_type_has(ctx, type_id) )
        return NULL;
    if( !file->loaded )
        order_load(ctx, type_id);
    return id >= 0 && id < file->capacity ? file->lines[id] : NULL;
}

int
cp_order_row_has(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    int code)
{
    const char* line;

    assert(ctx);
    line = order_line(ctx, type_id, id);
    return line ? line_names(line, code) : -1;
}

int
cp_order_unnamed(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    const uint8_t* buffer,
    uint32_t size,
    int* codes,
    int max)
{
    const char* line;
    struct OrderTok* toks;
    int count;
    int n = 0;

    assert(ctx);
    assert(buffer);
    assert(codes);
    if( size == 0 )
        return -1;
    line = order_line(ctx, type_id, id);
    if( !line )
        return 0;
    toks = malloc(ORDER_MAX_TOKENS * sizeof(*toks));
    assert(toks);
    count = order_tokenize(ctx, type_id, buffer, (int)size, toks, ORDER_MAX_TOKENS);
    for( int i = 0; i < count && n < max; i++ )
    {
        int dup = 0;

        for( int k = 0; k < n; k++ )
            dup |= codes[k] == toks[i].code;
        if( !dup && line_names(line, toks[i].code) == 0 )
            codes[n++] = toks[i].code;
    }
    free(toks);
    return count < 0 ? -1 : n;
}

int
cp_order_params(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    int* out,
    int max)
{
    struct OrderFile* file = &g_order[type_id];
    const char* p;
    int count = 0;

    assert(ctx);
    assert(out);
    if( !cp_order_full_rows(type_id) || !cp_order_type_has(ctx, type_id) )
        return -1;
    if( !file->loaded )
        order_load(ctx, type_id);
    if( id < 0 || id >= file->capacity || !file->lines[id] )
        return -1;
    for( p = file->lines[id]; *p; )
    {
        int code;

        while( *p == ' ' )
            p++;
        if( !*p )
            break;
        p = parse_int(p, &code);
        if( !p )
            return -1;
        while( *p && *p != ' ' && *p != '[' )
            p++;
        if( code != ORDER_PARAMS_CODE || *p != '[' )
        {
            while( *p && *p != ' ' )
                p++;
            continue;
        }
        p++;
        while( *p && *p != ']' )
        {
            char* end = NULL;
            long key = strtol(p, &end, 10);

            if( end == p )
                return -1;
            if( count < max )
                out[count] = (int)key;
            count++;
            p = end;
            if( *p == ',' )
                p++;
        }
        break;
    }
    return count;
}

void
cp_order_release(void)
{
    for( int t = 0; t < CP_TYPE_COUNT; t++ )
    {
        for( int i = 0; i < g_order[t].capacity; i++ )
            free(g_order[t].lines[i]);
        free(g_order[t].lines);
        memset(&g_order[t], 0, sizeof(g_order[t]));
    }
}

void
cp_order_path(
    const struct CP_Ctx* ctx,
    const char* type,
    char* out,
    size_t cap)
{
    assert(ctx);
    assert(type);
    assert(out);
    char name[96];
    char at[300];

    snprintf(name, sizeof(name), "all.%s.order", type);
    if( ctx->statements_stated )
    {
        /* The world's revconfig names it; no folder is searched. */
        cp_state_path(ctx, name, out, cap);
        return;
    }
    /* An unpack writes its revision's order table into configs/<rev>/ and
     * states the file in its world's revconfig (cp_unpack_statements_state). */
    assert(ctx->rev_name[0]);
    snprintf(out, cap, "%s/configs/%s/%s", ctx->srcdir, ctx->rev_name, name);
    snprintf(at, sizeof(at), "../../configs/%s/%s", ctx->rev_name, name);
    cp_unpack_state_at(ctx, name, at);
}
