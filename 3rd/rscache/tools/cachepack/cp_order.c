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
 */
static uint32_t
order_rearrange(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    const char* line,
    const uint8_t* in,
    int in_size,
    uint8_t* out,
    uint32_t capacity)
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
        if( *p != ' ' && *p != '\0' )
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
    /* Fields added since: in pack's order, then the terminator. */
    for( int i = 0; ok && i < count; i++ )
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
    if( stored_size == packed_size && memcmp(stored, packed, (size_t)stored_size) == 0 )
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
        n = order_rearrange(ctx, type_id, line.text, packed, packed_size, check, ORDER_BUFFER);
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

uint32_t
cp_order_apply(
    struct CP_Ctx* ctx,
    enum CP_TypeId type_id,
    int id,
    uint8_t* buffer,
    uint32_t size,
    uint32_t capacity)
{
    struct OrderFile* file = &g_order[type_id];
    cp_codec_fn codec;
    uint8_t* ordered;
    uint8_t* meaning_a;
    uint8_t* meaning_b;
    uint32_t n, a, b;

    assert(ctx);
    assert(buffer);
    if( !cp_order_type_has(ctx, type_id) )
        return size;
    if( !file->loaded )
        order_load(ctx, type_id);
    if( id < 0 || id >= file->capacity || !file->lines[id] )
        return size;

    codec = cp_codec_roundtrip(type_id);
    ordered = malloc(ORDER_BUFFER);
    meaning_a = malloc(ORDER_BUFFER);
    meaning_b = malloc(ORDER_BUFFER);
    assert(ordered);
    assert(meaning_a);
    assert(meaning_b);
    n = order_rearrange(ctx, type_id, file->lines[id], buffer, (int)size, ordered, ORDER_BUFFER);
    if( n == 0 )
    {
        fprintf(stderr, "cachepack: %s %d: its order line does not parse; pack's order kept\n",
                cp_type(type_id)->name, id);
    }
    else
    {
        /* The order may move and repeat statements, never change what decodes. */
        a = codec(ctx, buffer, (int)size, meaning_a, ORDER_BUFFER);
        b = codec(ctx, ordered, (int)n, meaning_b, ORDER_BUFFER);
        if( a != b || memcmp(meaning_a, meaning_b, a) != 0 )
            fprintf(stderr,
                    "cachepack: %s %d: its stored order decodes differently from its text "
                    "(a field it repeats was edited); pack's order kept\n",
                    cp_type(type_id)->name, id);
        else
        {
            /* Every record buffer is the 64 KB the order is built in. */
            assert(n <= capacity);
            memcpy(buffer, ordered, n);
            size = n;
        }
    }
    free(meaning_b);
    free(meaning_a);
    free(ordered);
    return size;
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
    /* The revision's records are its own: configs/<rev>/. */
    assert(ctx->rev_name[0]);
    snprintf(out, cap, "%s/configs/%s/all.%s.order", ctx->srcdir, ctx->rev_name, type);
}
