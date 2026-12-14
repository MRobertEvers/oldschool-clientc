#include "cachepack.h"

/* `cp_asset`, for naming the asset pack a reference missed. */
#include "cp_assets.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * Three OldSchool config types the client added late: the ambient sound
 * (group 15, after rev 230), the two VarType groups (47 varclan, 54
 * varclansetting) and the world entity (72, sailing, rev 239+).
 *
 * Each read is the rev-239 deob's, and each was carried as raw bytes
 * (`configs/<rev>/config_<id>.bin`) until these codecs existed:
 *
 *   ambientsound   class410's constructor; played by class471
 *   varclan,       class517.method11416 (VarType), keys from class512
 *   varclansetting
 *   worldentity    class387's constructor (RuneLite's WorldEntityConfig);
 *                  field names follow src/world/wev.h
 *
 * The bytes are the contract, so a record moves through a struct that keeps
 * its opcodes in wire order: unpack decodes it, re-encodes the struct and
 * refuses the record unless that reproduces the input exactly. A record the
 * text cannot carry stops the run rather than repacking as something else.
 * Packing order varies between records (an ambient sound may state its loop
 * before or after its random sets), so the two types where it does carry an
 * `opcodeorder` line, written in their key names, as hitsplat does.
 */

/* ---- bytes ------------------------------------------------------------- */

struct late_in
{
    const uint8_t* data;
    int size;
    int pos;
    int bad;
};

static int
late_g1(struct late_in* in)
{
    if( in->pos + 1 > in->size )
    {
        in->bad = 1;
        return 0;
    }
    return in->data[in->pos++];
}

static int
late_g2(struct late_in* in)
{
    if( in->pos + 2 > in->size )
    {
        in->bad = 1;
        return 0;
    }
    int v = (in->data[in->pos] << 8) | in->data[in->pos + 1];
    in->pos += 2;
    return v;
}

static int
late_g2s(struct late_in* in)
{
    int v = late_g2(in);
    return v > 32767 ? v - 65536 : v;
}

/* class617.method13234: a g2, 32767 meaning -1, or (top bit set) a g4 & 0x7fffffff. */
static int
late_gbigsmart_null(struct late_in* in)
{
    if( in->pos >= in->size )
    {
        in->bad = 1;
        return 0;
    }
    if( in->data[in->pos] < 0x80 )
    {
        int v = late_g2(in);
        return v == 32767 ? -1 : v;
    }
    if( in->pos + 4 > in->size )
    {
        in->bad = 1;
        return 0;
    }
    uint32_t v = ((uint32_t)in->data[in->pos] << 24) | ((uint32_t)in->data[in->pos + 1] << 16) |
                 ((uint32_t)in->data[in->pos + 2] << 8) | in->data[in->pos + 3];
    in->pos += 4;
    return (int)(v & 0x7FFFFFFFu);
}

/* A 0-terminated string into `out`; the cache's windows-1252 bytes as they are. */
static void
late_gjstr(
    struct late_in* in,
    char* out,
    int cap)
{
    int n = 0;
    for( ;; )
    {
        if( in->pos >= in->size )
        {
            in->bad = 1;
            break;
        }
        uint8_t c = in->data[in->pos++];
        if( c == 0 )
            break;
        if( n + 1 >= cap )
        {
            in->bad = 1;
            break;
        }
        out[n++] = (char)c;
    }
    out[n] = '\0';
}

struct late_out
{
    uint8_t* data;
    uint32_t cap;
    uint32_t pos;
    int full;
};

static void
late_p1(
    struct late_out* out,
    int v)
{
    if( out->pos + 1 > out->cap )
    {
        out->full = 1;
        return;
    }
    out->data[out->pos++] = (uint8_t)v;
}

static void
late_p2(
    struct late_out* out,
    int v)
{
    late_p1(out, (v >> 8) & 0xFF);
    late_p1(out, v & 0xFF);
}

static void
late_pbigsmart_null(
    struct late_out* out,
    int v)
{
    if( v < 0 )
        late_p2(out, 32767);
    else if( v < 32767 )
        late_p2(out, v);
    else
    {
        uint32_t u = (uint32_t)v | 0x80000000u;
        late_p1(out, (int)(u >> 24));
        late_p1(out, (int)(u >> 16) & 0xFF);
        late_p1(out, (int)(u >> 8) & 0xFF);
        late_p1(out, (int)u & 0xFF);
    }
}

static void
late_pjstr(
    struct late_out* out,
    const char* s)
{
    for( ; *s; s++ )
        late_p1(out, (uint8_t)*s);
    late_p1(out, 0);
}

/* `encode(record)` must give back `record`; says so when it does not. */
static int
late_same_bytes(
    const char* type,
    int id,
    const uint8_t* record,
    int record_size,
    const uint8_t* again,
    uint32_t again_size)
{
    if( (int)again_size == record_size && memcmp(record, again, (size_t)record_size) == 0 )
        return 1;
    fprintf(stderr,
            "cachepack: %s %d: the text cannot carry this record exactly (%d bytes, re-encoded "
            "%u); refusing it rather than repacking something else\n",
            type, id, record_size, again_size);
    return 0;
}

/* ---- references --------------------------------------------------------- */

/* An asset id as its name (registering filler for an unnamed one), -1 as `null`. */
static void
late_asset_text(
    struct CP_Ctx* ctx,
    enum CP_AssetId asset,
    int id,
    char* out,
    size_t cap)
{
    if( id < 0 )
    {
        snprintf(out, cap, "null");
        return;
    }
    const char* name = cp_asset_name_ensure(ctx, asset, id);
    if( name )
        snprintf(out, cap, "%s", name);
    else
        snprintf(out, cap, "%d", id);
}

/* A name from the asset pack, `null`, or a bare id. */
static int
late_asset_id(
    struct CP_Ctx* ctx,
    enum CP_AssetId asset,
    const char* text,
    int* out_id)
{
    if( strcmp(text, "null") == 0 )
    {
        *out_id = -1;
        return 1;
    }
    int id = cp_asset_name_find(ctx, asset, text);
    if( id >= 0 )
    {
        *out_id = id;
        return 1;
    }
    if( cp_parse_int(text, out_id) )
        return 1;
    fprintf(stderr, "cachepack: unknown %s reference '%s'\n", cp_asset(asset)->pack, text);
    return 0;
}

/* `opcodeorder`: the record's opcodes in wire order, spelled in key names. */
static void
late_emit_order(
    struct CP_Lines* out,
    const uint8_t* ops,
    int op_count,
    const char* (*key_for)(int opcode))
{
    if( op_count == 0 )
    {
        cp_lines_add_default(out, "opcodeorder");
        return;
    }
    char order[1024];
    size_t used = 0;
    order[0] = '\0';
    for( int i = 0; i < op_count; i++ )
    {
        char number[16];
        const char* key = key_for(ops[i]);
        if( !key )
        {
            snprintf(number, sizeof(number), "%d", ops[i]);
            key = number;
        }
        int n = snprintf(order + used, sizeof(order) - used, "%s%s", used ? "," : "", key);
        assert(n > 0 && (size_t)n < sizeof(order) - used);
        used += (size_t)n;
    }
    cp_lines_addf(out, "opcodeorder=%s", order);
}

static int
late_parse_order(
    const char* value,
    uint8_t* ops,
    int max_ops,
    int* op_count,
    int (*opcode_for)(const char* key))
{
    char scratch[1024];
    char* fields[256];
    if( strlen(value) >= sizeof(scratch) )
        return 0;
    int n = cp_split(value, scratch, fields, max_ops < 256 ? max_ops : 256);
    *op_count = 0;
    for( int f = 0; f < n; f++ )
    {
        int op = opcode_for(fields[f]);
        if( op < 0 && !cp_parse_int(fields[f], &op) )
            return 0;
        if( op <= 0 || op > 255 )
            return 0;
        ops[(*op_count)++] = (uint8_t)op;
    }
    return 1;
}

/* ---- ambientsound (group 15, deob class410) ----------------------------- */

/*
 * A record is a list of sounds that loop for as long as it plays (opcode 1),
 * up to eight random sets that each fire one sound picked from their list
 * after a random gap (opcode 2, one per set), and the curve and length of its
 * fade in and out (3 and 4). The client keeps at most eight sets and drops a
 * set of more than 48 sounds; the bytes may hold more and are kept as they are.
 * Gaps and fades are client cycles on the wire and the client multiplies them
 * by 20 as it reads; the text states milliseconds, so a value must be a
 * multiple of 20.
 *
 *   loop=<synth>,<synth>,...      the looping sounds (LIST, see below)
 *   random=<min ms>,<max ms>,<synth>,...   one line per random set (LIST)
 *   fadein=<curve>,<ms>           curve: the class679 easing id, 0 = linear
 *   fadeout=<curve>,<ms>
 *   opcodeorder=loop,random,...   wire order, in these key names
 *
 * A sound listed more than once in a set is more likely to be picked; that is
 * the only weighting there is, and `silence` (2411) is how a set plays nothing.
 *
 * `loop` is one line per opcode 1, not per sound, because a record can state
 * opcode 1 more than once: osrs243's sugadinti_hideout_outer does (11623, then
 * 11611). The client keeps the last; the bytes keep both. `loop=empty` is an
 * opcode 1 with no sounds, and can only be the record's one opcode 1.
 */

#define LATE_AMBIENT_MAX_OPS 64
#define LATE_AMBIENT_MAX_SETS 32

struct late_ambient_set
{
    int min_ticks;
    int max_ticks;
    int count;
    int ids[255];
};

struct late_ambient_loop
{
    int count;
    int ids[255];
};

struct late_ambient
{
    uint8_t ops[LATE_AMBIENT_MAX_OPS];
    int op_count;
    struct late_ambient_loop loops[LATE_AMBIENT_MAX_SETS];
    int loop_count;
    struct late_ambient_set sets[LATE_AMBIENT_MAX_SETS];
    int set_count;
    int fade_in_curve;
    int fade_in_ticks;
    int fade_out_curve;
    int fade_out_ticks;
};

static const char*
ambient_key_for(int opcode)
{
    switch( opcode )
    {
    case 1: return "loop";
    case 2: return "random";
    case 3: return "fadein";
    case 4: return "fadeout";
    default: return NULL;
    }
}

static int
ambient_opcode_for(const char* key)
{
    for( int op = 1; op <= 4; op++ )
        if( strcmp(ambient_key_for(op), key) == 0 )
            return op;
    return -1;
}

static int
ambient_has(
    const struct late_ambient* a,
    int opcode)
{
    for( int i = 0; i < a->op_count; i++ )
        if( a->ops[i] == opcode )
            return 1;
    return 0;
}

/* Returns 0 with a message when the record is not one this struct can carry. */
static int
ambient_decode(
    int id,
    const uint8_t* record,
    int record_size,
    struct late_ambient* a)
{
    struct late_in in = { record, record_size, 0, 0 };
    memset(a, 0, sizeof(*a));
    for( ;; )
    {
        int op = late_g1(&in);
        if( in.bad || op == 0 )
            break;
        if( op < 1 || op > 4 )
        {
            fprintf(stderr, "cachepack: ambientsound %d: unknown opcode %d\n", id, op);
            return 0;
        }
        if( (op == 3 || op == 4) && ambient_has(a, op) )
        {
            fprintf(stderr, "cachepack: ambientsound %d: opcode %d twice\n", id, op);
            return 0;
        }
        if( a->op_count >= LATE_AMBIENT_MAX_OPS )
        {
            fprintf(stderr, "cachepack: ambientsound %d: more than %d opcodes\n", id,
                    LATE_AMBIENT_MAX_OPS);
            return 0;
        }
        a->ops[a->op_count++] = (uint8_t)op;
        if( op == 1 )
        {
            if( a->loop_count >= LATE_AMBIENT_MAX_SETS )
            {
                fprintf(stderr, "cachepack: ambientsound %d: more than %d loop lists\n", id,
                        LATE_AMBIENT_MAX_SETS);
                return 0;
            }
            struct late_ambient_loop* loop = &a->loops[a->loop_count++];
            loop->count = late_g1(&in);
            for( int i = 0; i < loop->count; i++ )
                loop->ids[i] = late_g2(&in);
        }
        else if( op == 2 )
        {
            if( a->set_count >= LATE_AMBIENT_MAX_SETS )
            {
                fprintf(stderr, "cachepack: ambientsound %d: more than %d random sets\n", id,
                        LATE_AMBIENT_MAX_SETS);
                return 0;
            }
            struct late_ambient_set* set = &a->sets[a->set_count++];
            set->min_ticks = late_g2(&in);
            set->max_ticks = late_g2(&in);
            set->count = late_g1(&in);
            for( int i = 0; i < set->count; i++ )
                set->ids[i] = late_g2(&in);
        }
        else if( op == 3 )
        {
            a->fade_in_curve = late_g1(&in);
            a->fade_in_ticks = late_g2(&in);
        }
        else
        {
            a->fade_out_curve = late_g1(&in);
            a->fade_out_ticks = late_g2(&in);
        }
    }
    if( in.bad || in.pos != record_size )
    {
        fprintf(stderr, "cachepack: ambientsound %d: record runs past its %d bytes or stops "
                "early\n", id, record_size);
        return 0;
    }
    return 1;
}

static uint32_t
ambient_encode(
    const struct late_ambient* a,
    uint8_t* data,
    uint32_t cap)
{
    struct late_out out = { data, cap, 0, 0 };
    int set = 0, loop = 0;
    for( int i = 0; i < a->op_count; i++ )
    {
        int op = a->ops[i];
        late_p1(&out, op);
        if( op == 1 )
        {
            const struct late_ambient_loop* l = &a->loops[loop++];
            late_p1(&out, l->count);
            for( int k = 0; k < l->count; k++ )
                late_p2(&out, l->ids[k]);
        }
        else if( op == 2 )
        {
            const struct late_ambient_set* s = &a->sets[set++];
            late_p2(&out, s->min_ticks);
            late_p2(&out, s->max_ticks);
            late_p1(&out, s->count);
            for( int k = 0; k < s->count; k++ )
                late_p2(&out, s->ids[k]);
        }
        else if( op == 3 )
        {
            late_p1(&out, a->fade_in_curve);
            late_p2(&out, a->fade_in_ticks);
        }
        else if( op == 4 )
        {
            late_p1(&out, a->fade_out_curve);
            late_p2(&out, a->fade_out_ticks);
        }
    }
    late_p1(&out, 0);
    return out.full ? 0 : out.pos;
}

int
cp_unpack_ambientsound(
    struct CP_Ctx* ctx,
    int id,
    const uint8_t* record,
    int record_size,
    struct CP_Lines* out)
{
    assert(ctx);
    assert(record);
    assert(out);
    struct late_ambient* a = malloc(sizeof(*a));
    assert(a);
    uint8_t again[4096];
    if( !ambient_decode(id, record, record_size, a) ||
        !late_same_bytes("ambientsound", id, record, record_size, again,
                         ambient_encode(a, again, sizeof(again))) )
    {
        free(a);
        return 0;
    }

    char name[256];
    if( a->loop_count == 0 )
        cp_lines_add_default(out, "loop");
    for( int l = 0; l < a->loop_count; l++ )
    {
        const struct late_ambient_loop* loop = &a->loops[l];
        if( loop->count == 0 )
        {
            if( a->loop_count != 1 )
            {
                fprintf(stderr, "cachepack: ambientsound %d: an empty opcode 1 beside "
                        "another; the text has no spelling for that\n", id);
                free(a);
                return 0;
            }
            cp_lines_add_empty(out, "loop");
            continue;
        }
        char line[32768];
        size_t used = 0;
        line[0] = '\0';
        for( int i = 0; i < loop->count; i++ )
        {
            late_asset_text(ctx, CP_ASSET_SYNTH, loop->ids[i], name, sizeof(name));
            int n = snprintf(line + used, sizeof(line) - used, "%s%s", used ? "," : "", name);
            assert(n > 0 && (size_t)n < sizeof(line) - used);
            used += (size_t)n;
        }
        cp_lines_addf(out, "loop=%s", line);
    }

    if( a->set_count == 0 )
        cp_lines_add_default(out, "random");
    for( int s = 0; s < a->set_count; s++ )
    {
        const struct late_ambient_set* set = &a->sets[s];
        char line[32768];
        size_t used = (size_t)snprintf(line, sizeof(line), "%d,%d", set->min_ticks * 20,
                                       set->max_ticks * 20);
        for( int i = 0; i < set->count; i++ )
        {
            late_asset_text(ctx, CP_ASSET_SYNTH, set->ids[i], name, sizeof(name));
            int n = snprintf(line + used, sizeof(line) - used, ",%s", name);
            assert(n > 0 && (size_t)n < sizeof(line) - used);
            used += (size_t)n;
        }
        cp_lines_addf(out, "random=%s", line);
    }

    if( ambient_has(a, 3) )
        cp_lines_addf(out, "fadein=%d,%d", a->fade_in_curve, a->fade_in_ticks * 20);
    else
        cp_lines_add_default(out, "fadein");
    if( ambient_has(a, 4) )
        cp_lines_addf(out, "fadeout=%d,%d", a->fade_out_curve, a->fade_out_ticks * 20);
    else
        cp_lines_add_default(out, "fadeout");

    late_emit_order(out, a->ops, a->op_count, ambient_key_for);
    free(a);
    return 1;
}

/* A millisecond figure as the client cycles the wire carries. */
static int
ambient_ms_to_ticks(
    const char* text,
    int* ticks)
{
    int ms;
    if( !cp_parse_int(text, &ms) || ms < 0 || ms % 20 != 0 || ms / 20 > 0xFFFF )
        return 0;
    *ticks = ms / 20;
    return 1;
}

/* `<curve>,<ms>` */
static int
ambient_parse_fade(
    const char* value,
    int* curve,
    int* ticks)
{
    char scratch[64];
    char* fields[3];
    if( strlen(value) >= sizeof(scratch) )
        return 0;
    if( cp_split(value, scratch, fields, 3) != 2 )
        return 0;
    return cp_parse_int(fields[0], curve) && *curve >= 0 && *curve <= 255 &&
           ambient_ms_to_ticks(fields[1], ticks);
}

uint32_t
cp_pack_ambientsound(
    struct CP_Ctx* ctx,
    int id,
    const struct CP_Config* config,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(ctx);
    assert(config);
    assert(out);
    struct late_ambient* a = malloc(sizeof(*a));
    assert(a);
    memset(a, 0, sizeof(*a));
    int fadein_stated = 0, fadeout_stated = 0, order_stated = 0, ok = 1;
    uint8_t order[LATE_AMBIENT_MAX_OPS];
    int order_count = 0;

    for( int i = 0; i < config->count && ok; i++ )
    {
        const char* key = config->lines[i].key;
        const char* value = config->lines[i].value;
        if( cp_value_is_default(value) )
            continue;
        if( strcmp(key, "loop") == 0 )
        {
            ok = a->loop_count < LATE_AMBIENT_MAX_SETS;
            if( !ok )
                break;
            struct late_ambient_loop* loop = &a->loops[a->loop_count++];
            if( cp_value_is_empty(value) )
                continue;
            char scratch[32768];
            char* fields[255];
            ok = strlen(value) < sizeof(scratch);
            int n = ok ? cp_split(value, scratch, fields, 255) : 0;
            for( int f = 0; f < n && ok; f++ )
                ok = late_asset_id(ctx, CP_ASSET_SYNTH, fields[f], &loop->ids[loop->count++]);
        }
        else if( strcmp(key, "random") == 0 )
        {
            char scratch[32768];
            char* fields[257];
            ok = strlen(value) < sizeof(scratch) && a->set_count < LATE_AMBIENT_MAX_SETS;
            int n = ok ? cp_split(value, scratch, fields, 257) : 0;
            struct late_ambient_set* set = &a->sets[a->set_count++];
            ok = ok && n >= 2 && ambient_ms_to_ticks(fields[0], &set->min_ticks) &&
                 ambient_ms_to_ticks(fields[1], &set->max_ticks);
            for( int f = 2; f < n && ok; f++ )
                ok = late_asset_id(ctx, CP_ASSET_SYNTH, fields[f], &set->ids[set->count++]);
        }
        else if( strcmp(key, "fadein") == 0 )
        {
            fadein_stated = 1;
            ok = ambient_parse_fade(value, &a->fade_in_curve, &a->fade_in_ticks);
        }
        else if( strcmp(key, "fadeout") == 0 )
        {
            fadeout_stated = 1;
            ok = ambient_parse_fade(value, &a->fade_out_curve, &a->fade_out_ticks);
        }
        else if( strcmp(key, "opcodeorder") == 0 )
        {
            order_stated = 1;
            ok = late_parse_order(value, order, LATE_AMBIENT_MAX_OPS, &order_count,
                                  ambient_opcode_for);
        }
        else
            cp_warn(ctx, &ctx->warn_unknown_key, "ambientsound [%s]: unknown key %s",
                    config->debugname, key);
        if( !ok )
            fprintf(stderr, "cachepack: ambientsound [%s]: bad value for %s: %s\n",
                    config->debugname, key, value);
    }
    if( !ok )
    {
        free(a);
        return 0;
    }

    /* The order states which opcodes the record has; the lines must agree. */
    if( !order_stated )
    {
        for( int l = 0; l < a->loop_count; l++ )
            a->ops[a->op_count++] = 1;
        for( int s = 0; s < a->set_count; s++ )
            a->ops[a->op_count++] = 2;
        if( fadein_stated )
            a->ops[a->op_count++] = 3;
        if( fadeout_stated )
            a->ops[a->op_count++] = 4;
    }
    else
    {
        int count[5] = { 0 };
        for( int i = 0; i < order_count; i++ )
            count[order[i]]++;
        if( count[1] != a->loop_count || count[2] != a->set_count || count[3] != fadein_stated ||
            count[4] != fadeout_stated )
        {
            fprintf(stderr, "cachepack: ambientsound [%s]: opcodeorder does not name the "
                    "fields the block states (one per loop line, random set and fade)\n",
                    config->debugname);
            free(a);
            return 0;
        }
        memcpy(a->ops, order, (size_t)order_count);
        a->op_count = order_count;
    }
    (void)id;
    uint32_t written = ambient_encode(a, out, out_capacity);
    free(a);
    return written;
}

/* ---- varclan / varclansetting (groups 47, 54, deob class517) ------------ */

/*
 * A VarType: what kind of value one clan var holds.
 *
 *   type=<id>       opcode 1: the value's ScriptVarType id (class650's table)
 *   opcode2=<n>     opcode 2: a byte the client reads and drops
 *   name=<text>     opcode 10: a string the client reads and drops
 *
 * Opcode 3 is refused by the client ("Unrecognised VarTypeEncodingKey"), and
 * so here. Every record in osrs239..243 is opcode 1 alone. The ids are written
 * as numbers: 105, 112, 99 and 118 are int-backed in the 239 client's table,
 * and 251 is past its 220 entries.
 */

struct late_vartype
{
    uint8_t ops[8];
    int op_count;
    int type;
    int opcode2;
    char name[512];
};

static int
vartype_decode(
    const char* tname,
    int id,
    const uint8_t* record,
    int record_size,
    struct late_vartype* v)
{
    struct late_in in = { record, record_size, 0, 0 };
    memset(v, 0, sizeof(*v));
    for( ;; )
    {
        int op = late_g1(&in);
        if( in.bad || op == 0 )
            break;
        if( op != 1 && op != 2 && op != 10 )
        {
            fprintf(stderr, "cachepack: %s %d: unknown opcode %d\n", tname, id, op);
            return 0;
        }
        for( int i = 0; i < v->op_count; i++ )
            if( v->ops[i] == op )
            {
                fprintf(stderr, "cachepack: %s %d: opcode %d twice\n", tname, id, op);
                return 0;
            }
        v->ops[v->op_count++] = (uint8_t)op;
        if( op == 1 )
            v->type = late_g1(&in);
        else if( op == 2 )
            v->opcode2 = late_g1(&in);
        else
            late_gjstr(&in, v->name, sizeof(v->name));
    }
    if( in.bad || in.pos != record_size )
    {
        fprintf(stderr, "cachepack: %s %d: record runs past its %d bytes or stops early\n",
                tname, id, record_size);
        return 0;
    }
    return 1;
}

/* Ascending opcode order: a record in any other order fails unpack's check. */
static uint32_t
vartype_encode(
    const struct late_vartype* v,
    uint8_t* data,
    uint32_t cap)
{
    struct late_out out = { data, cap, 0, 0 };
    int has[11] = { 0 };
    for( int i = 0; i < v->op_count; i++ )
        has[v->ops[i]] = 1;
    if( has[1] )
    {
        late_p1(&out, 1);
        late_p1(&out, v->type);
    }
    if( has[2] )
    {
        late_p1(&out, 2);
        late_p1(&out, v->opcode2);
    }
    if( has[10] )
    {
        late_p1(&out, 10);
        late_pjstr(&out, v->name);
    }
    late_p1(&out, 0);
    return out.full ? 0 : out.pos;
}

/* The two groups share the codec; the context's current type names the message. */
int
cp_unpack_vartype(
    struct CP_Ctx* ctx,
    int id,
    const uint8_t* record,
    int record_size,
    struct CP_Lines* out)
{
    assert(ctx);
    assert(record);
    assert(out);
    struct late_vartype v;
    uint8_t again[1024];
    if( !vartype_decode("vartype", id, record, record_size, &v) ||
        !late_same_bytes("vartype", id, record, record_size, again,
                         vartype_encode(&v, again, sizeof(again))) )
        return 0;
    int has[11] = { 0 };
    for( int i = 0; i < v.op_count; i++ )
        has[v.ops[i]] = 1;
    if( has[1] )
        cp_lines_addf(out, "type=%d", v.type);
    else
        cp_lines_add_default(out, "type");
    if( has[2] )
        cp_lines_addf(out, "opcode2=%d", v.opcode2);
    else
        cp_lines_add_default(out, "opcode2");
    if( has[10] )
        cp_lines_add_str(out, "name", v.name);
    else
        cp_lines_add_default(out, "name");
    return 1;
}

uint32_t
cp_pack_vartype(
    struct CP_Ctx* ctx,
    int id,
    const struct CP_Config* config,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(ctx);
    assert(config);
    assert(out);
    struct late_vartype v;
    memset(&v, 0, sizeof(v));
    for( int i = 0; i < config->count; i++ )
    {
        const char* key = config->lines[i].key;
        const char* value = config->lines[i].value;
        int ok = 1;
        if( cp_value_is_default(value) )
            continue;
        if( strcmp(key, "type") == 0 )
        {
            ok = cp_parse_int(value, &v.type) && v.type >= 0 && v.type <= 255;
            v.ops[v.op_count++] = 1;
        }
        else if( strcmp(key, "opcode2") == 0 )
        {
            ok = cp_parse_int(value, &v.opcode2) && v.opcode2 >= 0 && v.opcode2 <= 255;
            v.ops[v.op_count++] = 2;
        }
        else if( strcmp(key, "name") == 0 )
        {
            cp_unescape(value, v.name, (int)sizeof(v.name));
            v.ops[v.op_count++] = 10;
        }
        else
            cp_warn(ctx, &ctx->warn_unknown_key, "vartype [%s]: unknown key %s",
                    config->debugname, key);
        if( !ok || v.op_count > 3 )
        {
            fprintf(stderr, "cachepack: [%s]: bad value for %s: %s\n", config->debugname, key,
                    value);
            return 0;
        }
    }
    (void)id;
    return vartype_encode(&v, out, out_capacity);
}

/* ---- worldentity (group 72, deob class387) ------------------------------ */

/*
 * A sailing hull, or any other world entity: src/world/wev.h has what each
 * field does in the client. Units are fine units (128 a tile).
 *
 *   plane           2   u8
 *   pivotx/pivotz   4/5 s16, the rotation pivot
 *   boundsoffsetx   6   s16 \  the footprint box (class575): offset, then size
 *   boundsoffsetz   7   s16  |
 *   boundswidth     8   u16  |
 *   boundslength    9   u16 /
 *   name            12  string
 *   flag14          14  no payload (the named hulls carry it)
 *   op1..op5        15..19 right-click option strings
 *   category        20  u16 (written as the id, like every config category)
 *   clickmode       23  u8 (class291)
 *   opcode24        24  u8 (class252)
 *   anim            25  u16 seq
 *   minimapsprite   26  sprite, a bigsmart with 32767 as null
 *   flathsl         27  u16 (default 39188)
 *   ignored         1 3 10 11 13 21 22: no payload, read and ignored (LIST)
 */

#define LATE_WEV_MAX_OPS 64

struct late_wev
{
    uint8_t ops[LATE_WEV_MAX_OPS];
    int op_count;
    int plane, pivot_x, pivot_z, off_x, off_z, width, length;
    char name[512];
    char option[5][512];
    int category, click_mode, opcode24, anim, minimap_sprite, flat_hsl;
};

static int
wev_is_ignored(int op)
{
    return op == 1 || op == 3 || op == 10 || op == 11 || op == 13 || op == 21 || op == 22;
}

static const char*
wev_key_for(int opcode)
{
    static const char* const ops[] = { "op1", "op2", "op3", "op4", "op5" };
    switch( opcode )
    {
    case 2: return "plane";
    case 4: return "pivotx";
    case 5: return "pivotz";
    case 6: return "boundsoffsetx";
    case 7: return "boundsoffsetz";
    case 8: return "boundswidth";
    case 9: return "boundslength";
    case 12: return "name";
    case 14: return "flag14";
    case 20: return "category";
    case 23: return "clickmode";
    case 24: return "opcode24";
    case 25: return "anim";
    case 26: return "minimapsprite";
    case 27: return "flathsl";
    default:
        if( opcode >= 15 && opcode <= 19 )
            return ops[opcode - 15];
        return NULL;
    }
}

static int
wev_opcode_for(const char* key)
{
    for( int op = 1; op <= 27; op++ )
    {
        const char* k = wev_key_for(op);
        if( k && strcmp(k, key) == 0 )
            return op;
    }
    return -1;
}

static int
wev_decode(
    int id,
    const uint8_t* record,
    int record_size,
    struct late_wev* w)
{
    struct late_in in = { record, record_size, 0, 0 };
    memset(w, 0, sizeof(*w));
    for( ;; )
    {
        int op = late_g1(&in);
        if( in.bad || op == 0 )
            break;
        if( !wev_is_ignored(op) && !wev_key_for(op) )
        {
            fprintf(stderr, "cachepack: worldentity %d: unknown opcode %d\n", id, op);
            return 0;
        }
        for( int i = 0; i < w->op_count; i++ )
            if( w->ops[i] == op )
            {
                fprintf(stderr, "cachepack: worldentity %d: opcode %d twice\n", id, op);
                return 0;
            }
        if( w->op_count >= LATE_WEV_MAX_OPS )
            return 0;
        w->ops[w->op_count++] = (uint8_t)op;
        switch( op )
        {
        case 2: w->plane = late_g1(&in); break;
        case 4: w->pivot_x = late_g2s(&in); break;
        case 5: w->pivot_z = late_g2s(&in); break;
        case 6: w->off_x = late_g2s(&in); break;
        case 7: w->off_z = late_g2s(&in); break;
        case 8: w->width = late_g2(&in); break;
        case 9: w->length = late_g2(&in); break;
        case 12: late_gjstr(&in, w->name, sizeof(w->name)); break;
        case 20: w->category = late_g2(&in); break;
        case 23: w->click_mode = late_g1(&in); break;
        case 24: w->opcode24 = late_g1(&in); break;
        case 25: w->anim = late_g2(&in); break;
        case 26: w->minimap_sprite = late_gbigsmart_null(&in); break;
        case 27: w->flat_hsl = late_g2(&in); break;
        default:
            if( op >= 15 && op <= 19 )
                late_gjstr(&in, w->option[op - 15], sizeof(w->option[0]));
            break;
        }
    }
    if( in.bad || in.pos != record_size )
    {
        fprintf(stderr, "cachepack: worldentity %d: record runs past its %d bytes or stops "
                "early\n", id, record_size);
        return 0;
    }
    return 1;
}

static uint32_t
wev_encode(
    const struct late_wev* w,
    uint8_t* data,
    uint32_t cap)
{
    struct late_out out = { data, cap, 0, 0 };
    for( int i = 0; i < w->op_count; i++ )
    {
        int op = w->ops[i];
        late_p1(&out, op);
        switch( op )
        {
        case 2: late_p1(&out, w->plane); break;
        case 4: late_p2(&out, w->pivot_x); break;
        case 5: late_p2(&out, w->pivot_z); break;
        case 6: late_p2(&out, w->off_x); break;
        case 7: late_p2(&out, w->off_z); break;
        case 8: late_p2(&out, w->width); break;
        case 9: late_p2(&out, w->length); break;
        case 12: late_pjstr(&out, w->name); break;
        case 20: late_p2(&out, w->category); break;
        case 23: late_p1(&out, w->click_mode); break;
        case 24: late_p1(&out, w->opcode24); break;
        case 25: late_p2(&out, w->anim); break;
        case 26: late_pbigsmart_null(&out, w->minimap_sprite); break;
        case 27: late_p2(&out, w->flat_hsl); break;
        default:
            if( op >= 15 && op <= 19 )
                late_pjstr(&out, w->option[op - 15]);
            break;
        }
    }
    late_p1(&out, 0);
    return out.full ? 0 : out.pos;
}

static int
wev_has(
    const struct late_wev* w,
    int op)
{
    for( int i = 0; i < w->op_count; i++ )
        if( w->ops[i] == op )
            return 1;
    return 0;
}

int
cp_unpack_worldentity(
    struct CP_Ctx* ctx,
    int id,
    const uint8_t* record,
    int record_size,
    struct CP_Lines* out)
{
    assert(ctx);
    assert(record);
    assert(out);
    struct late_wev w;
    uint8_t again[4096];
    if( !wev_decode(id, record, record_size, &w) ||
        !late_same_bytes("worldentity", id, record, record_size, again,
                         wev_encode(&w, again, sizeof(again))) )
        return 0;

#define WEV_INT(op, key, value)                                                                \
    do                                                                                         \
    {                                                                                          \
        if( wev_has(&w, op) )                                                                  \
            cp_lines_addf(out, "%s=%d", key, value);                                           \
        else                                                                                   \
            cp_lines_add_default(out, key);                                                    \
    } while( 0 )

    WEV_INT(2, "plane", w.plane);
    WEV_INT(4, "pivotx", w.pivot_x);
    WEV_INT(5, "pivotz", w.pivot_z);
    WEV_INT(6, "boundsoffsetx", w.off_x);
    WEV_INT(7, "boundsoffsetz", w.off_z);
    WEV_INT(8, "boundswidth", w.width);
    WEV_INT(9, "boundslength", w.length);
    if( wev_has(&w, 12) )
        cp_lines_add_str(out, "name", w.name);
    else
        cp_lines_add_default(out, "name");
    if( wev_has(&w, 14) )
        cp_lines_addf(out, "flag14=yes");
    else
        cp_lines_add_default(out, "flag14");
    for( int k = 0; k < 5; k++ )
    {
        char key[8];
        snprintf(key, sizeof(key), "op%d", k + 1);
        if( wev_has(&w, 15 + k) )
            cp_lines_add_str(out, key, w.option[k]);
        else
            cp_lines_add_default(out, key);
    }
    WEV_INT(20, "category", w.category);
    WEV_INT(23, "clickmode", w.click_mode);
    WEV_INT(24, "opcode24", w.opcode24);
    if( wev_has(&w, 25) )
        cp_emit_name(ctx, out, "anim", CP_TYPE_SEQ, w.anim);
    else
        cp_lines_add_default(out, "anim");
    if( wev_has(&w, 26) )
    {
        char name[256];
        late_asset_text(ctx, CP_ASSET_SPRITE, w.minimap_sprite, name, sizeof(name));
        cp_lines_addf(out, "minimapsprite=%s", name);
    }
    else
        cp_lines_add_default(out, "minimapsprite");
    WEV_INT(27, "flathsl", w.flat_hsl);
#undef WEV_INT

    int ignored = 0;
    for( int i = 0; i < w.op_count; i++ )
        if( wev_is_ignored(w.ops[i]) )
        {
            cp_lines_addf(out, "ignored=%d", w.ops[i]);
            ignored++;
        }
    if( !ignored )
        cp_lines_add_default(out, "ignored");

    late_emit_order(out, w.ops, w.op_count, wev_key_for);
    return 1;
}

uint32_t
cp_pack_worldentity(
    struct CP_Ctx* ctx,
    int id,
    const struct CP_Config* config,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(ctx);
    assert(config);
    assert(out);
    struct late_wev w;
    memset(&w, 0, sizeof(w));
    int stated[256] = { 0 };
    uint8_t order[LATE_WEV_MAX_OPS];
    int order_count = 0, order_stated = 0;

    for( int i = 0; i < config->count; i++ )
    {
        const char* key = config->lines[i].key;
        const char* value = config->lines[i].value;
        int ok = 1;
        if( cp_value_is_default(value) )
            continue;
        if( strcmp(key, "opcodeorder") == 0 )
        {
            order_stated = 1;
            ok = late_parse_order(value, order, LATE_WEV_MAX_OPS, &order_count, wev_opcode_for);
        }
        else if( strcmp(key, "ignored") == 0 )
        {
            int op;
            ok = cp_parse_int(value, &op) && wev_is_ignored(op);
            if( ok )
                stated[op] = 1;
        }
        else
        {
            int op = wev_opcode_for(key);
            if( op < 0 )
            {
                cp_warn(ctx, &ctx->warn_unknown_key, "worldentity [%s]: unknown key %s",
                        config->debugname, key);
                continue;
            }
            stated[op] = 1;
            switch( op )
            {
            case 2: ok = cp_parse_int(value, &w.plane); break;
            case 4: ok = cp_parse_int(value, &w.pivot_x); break;
            case 5: ok = cp_parse_int(value, &w.pivot_z); break;
            case 6: ok = cp_parse_int(value, &w.off_x); break;
            case 7: ok = cp_parse_int(value, &w.off_z); break;
            case 8: ok = cp_parse_int(value, &w.width); break;
            case 9: ok = cp_parse_int(value, &w.length); break;
            case 12: cp_unescape(value, w.name, (int)sizeof(w.name)); break;
            case 14: ok = strcmp(value, "yes") == 0; break;
            case 20: ok = cp_parse_int(value, &w.category); break;
            case 23: ok = cp_parse_int(value, &w.click_mode); break;
            case 24: ok = cp_parse_int(value, &w.opcode24); break;
            case 25: ok = cp_resolve_ref(ctx, CP_TYPE_SEQ, value, &w.anim); break;
            case 26: ok = late_asset_id(ctx, CP_ASSET_SPRITE, value, &w.minimap_sprite); break;
            case 27: ok = cp_parse_int(value, &w.flat_hsl); break;
            default:
                cp_unescape(value, w.option[op - 15], (int)sizeof(w.option[0]));
                break;
            }
        }
        if( !ok )
        {
            fprintf(stderr, "cachepack: worldentity [%s]: bad value for %s: %s\n",
                    config->debugname, key, value);
            return 0;
        }
    }

    if( order_stated )
    {
        int named[256] = { 0 };
        for( int i = 0; i < order_count; i++ )
            named[order[i]] = 1;
        if( memcmp(named, stated, sizeof(named)) != 0 )
        {
            fprintf(stderr, "cachepack: worldentity [%s]: opcodeorder does not name exactly "
                    "the fields the block states\n", config->debugname);
            return 0;
        }
        memcpy(w.ops, order, (size_t)order_count);
        w.op_count = order_count;
    }
    else
    {
        for( int op = 1; op < 256; op++ )
            if( stated[op] )
                w.ops[w.op_count++] = (uint8_t)op;
    }
    (void)id;
    return wev_encode(&w, out, out_capacity);
}

/* ---- key tables ---------------------------------------------------------- */

const struct CP_KeySpec cp_ambientsound_keys[] = {
    { "loop", CP_KEY_LIST, NULL, NULL },
    { "random", CP_KEY_LIST, NULL, NULL },
    { "fadein", 0, NULL, NULL },
    { "fadeout", 0, NULL, NULL },
    { "opcodeorder", 0, NULL, NULL },
    { NULL, 0, NULL, NULL },
};

const struct CP_KeySpec cp_vartype_keys[] = {
    { "type", 0, NULL, NULL },
    { "opcode2", 0, NULL, NULL },
    { "name", 0, NULL, NULL },
    { NULL, 0, NULL, NULL },
};

const struct CP_KeySpec cp_worldentity_keys[] = {
    { "plane", 0, NULL, NULL },
    { "pivotx", 0, NULL, NULL },
    { "pivotz", 0, NULL, NULL },
    { "boundsoffsetx", 0, NULL, NULL },
    { "boundsoffsetz", 0, NULL, NULL },
    { "boundswidth", 0, NULL, NULL },
    { "boundslength", 0, NULL, NULL },
    { "name", 0, NULL, NULL },
    { "flag14", 0, NULL, NULL },
    { "op1", 0, NULL, NULL },
    { "op2", 0, NULL, NULL },
    { "op3", 0, NULL, NULL },
    { "op4", 0, NULL, NULL },
    { "op5", 0, NULL, NULL },
    { "category", 0, NULL, NULL },
    { "clickmode", 0, NULL, NULL },
    { "opcode24", 0, NULL, NULL },
    { "anim", 0, NULL, NULL },
    { "minimapsprite", 0, NULL, NULL },
    { "flathsl", 0, NULL, NULL },
    { "ignored", CP_KEY_LIST, NULL, NULL },
    { "opcodeorder", 0, NULL, NULL },
    { NULL, 0, NULL, NULL },
};
