/*
 * CfgStore numbers: bytes per kind, build time, lookup time per lookup type
 * against the client's resident path today (CacheProvider getters + the
 * script host's scans), and the layout alternatives the design weighed.
 *
 *   make -C src bench-cfgstore [CFGSTORE_CACHE=<dat2 dir>] [CFGSTORE_TRACE=<cfgprobe trace>]
 *
 * The trace is the lookup stream a probe build logged (one line per
 * value-returning script op: "seq thread KIND args"); without one, each
 * lookup type is timed on keys drawn uniformly from the cache. Also prints,
 * per field, how many ids today's client answers differently from the store
 * (the store answers the reference's way): what converting the ops changes.
 */
#include "cfgstore/cfgstore.h"
#include "cfgstore/cfgstore_build.h"
#include "cfgstore/cfgstore_disk.h"
#include "mem/torirs_mem.h"

#include "engine/cache_provider.h"
#include "engine/torirs_db.h"
#include "engine/torirs_enum_from_rscache.h"
#include "engine/torirs_npctype_from_rscache.h"
#include "engine/torirs_objtype_from_rscache.h"
#include "engine/torirs_paramtype_from_rscache.h"
#include "engine/torirs_struct_from_rscache.h"
#include "engine/torirs_types.h"
#include "engine/torirs_worldmap_from_rscache.h"

#include <rscache.h>
#include "archive.h"
#include "dat2disk.h"
#include "datatypes/dat2_config_db.h"
#include "datatypes/dat2_config_enum.h"
#include "datatypes/dat2_config_inv.h"
#include "datatypes/dat2_config_mapelement.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_config_param.h"
#include "datatypes/dat2_config_struct.h"
#include "revisions/revisions.h"
#include "rscache_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static double
now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static int
cmp_double(
    const void* a,
    const void* b)
{
    double x = *(const double*)a, y = *(const double*)b;
    return x < y ? -1 : x > y;
}

static const struct CfgStore* S;
static struct CfgStore_Input* IN;
static struct CacheProvider P;
static volatile uint64_t g_sink;
static long g_examples = 2; /* CFGSTORE_BENCH_EXAMPLES */

/* ------------------------------------------------- today's resident path --- */

/* The host's own scans, as rs_cs2_host.c has them (static there). */
static int
today_enum_int(
    struct ToriRS_Enum const* e,
    int key)
{
    assert(e);
    if( e->output_is_string )
        return -1;
    if( !e->keys || e->count <= 0 )
        return e->default_int;
    for( int i = 0; i < e->count; i++ )
        if( e->keys[i] == key )
            return e->int_values ? e->int_values[i] : e->default_int;
    return e->default_int;
}

static const char*
today_enum_string(
    struct ToriRS_Enum const* e,
    int key)
{
    /* null-sentinel: NULL names no enum */
    if( !e || !e->output_is_string || !e->keys )
        return "null";
    for( int i = 0; i < e->count; i++ )
        if( e->keys[i] == key )
            return e->string_values ? e->string_values[i] : e->default_string;
    return e->default_string;
}

static int
today_params_int(
    const struct ToriRS_Param* params,
    int count,
    int param_id)
{
    for( int i = 0; i < count; i++ )
        if( params[i].key == param_id && !params[i].string_value )
            return params[i].int_value;
    {
        struct ToriRS_ParamType* t = CacheProvider_ParamGet(&P, param_id);
        return t ? t->default_int : 0;
    }
}

static const char*
today_params_string(
    const struct ToriRS_Param* params,
    int count,
    int param_id)
{
    for( int i = 0; i < count; i++ )
        if( params[i].key == param_id && params[i].string_value )
            return params[i].string_value;
    {
        struct ToriRS_ParamType* t = CacheProvider_ParamGet(&P, param_id);
        return t ? t->default_string : NULL;
    }
}

static int
today_db_field_first(
    int row_id,
    int column_ref)
{
    struct RSCache_Dat2ConfigDbRow* row = CacheProvider_DbRowGet(&P, row_id);
    int column = (column_ref >> 4) & 0xFF;
    if( row && column < row->column_count && row->columns[column].present && row->columns[column].values )
        return row->columns[column].values[0].int_value;
    {
        struct RSCache_Dat2ConfigDbTable* t = CacheProvider_DbTableGet(&P, column_ref >> 12);
        if( t && column < t->column_count && t->columns[column].values )
            return t->columns[column].values[0].int_value;
    }
    return -1;
}

static int
today_db_find(
    int column_ref,
    int value)
{
    struct ToriRS_DbTableIndex* idx = CacheProvider_DbTableIndexGet(&P, column_ref >> 12);
    struct RSCache_DbIndexFile* f;
    int tuple = (column_ref & 0xF) - 1;
    if( !idx )
        return 0;
    f = ToriRS_DbTableIndex_Column(idx, (column_ref >> 4) & 0xFF);
    if( !f || f->tuple_size <= 0 )
        return 0;
    if( tuple < 0 )
        tuple = 0;
    for( int e = 0; e < f->tuples[tuple].entry_count; e++ )
        if( f->tuples[tuple].entries[e].int_value == value )
            return f->tuples[tuple].entries[e].row_count;
    return 0;
}

/* ------------------------------------------------------------ the trace --- */

enum lt
{
    LT_ENUM_INT,
    LT_ENUM_STR,
    LT_ENUM_COUNT,
    LT_STRUCT,
    LT_OBJ_PARAM,
    LT_OBJ_NAME,
    LT_OBJ_IOP,
    LT_OBJ_ISUBOP,
    LT_OBJ_UNPLACEHOLDER,
    LT_OBJ_POSE,
    LT_OBJ_MEMBERS,
    LT_OBJ_SHIFTCLICK,
    LT_NPC_PARAM,
    LT_DB_FIELD,
    LT_DB_COUNT,
    LT_DB_ROWTABLE,
    LT_DB_FIND,
    LT_INV,
    LT_COUNT,
};

static const char* k_lt_names[LT_COUNT] = {
    "enum int (ENUM)", "enum string (ENUM 's')", "enum count", "struct param", "obj param", "obj name",
    "obj iop", "obj iop subop", "obj unplaceholder", "obj pose (SETOBJECT)", "obj members", "obj shiftclick",
    "npc param", "db getfield", "db getfieldcount", "db getrowtable", "db find", "inv size",
};

struct stream
{
    int32_t* a; /* 3 ints per lookup */
    uint32_t n, cap;
};

static struct stream g_streams[LT_COUNT];

static void
stream_push(
    enum lt t,
    int32_t x,
    int32_t y,
    int32_t z)
{
    struct stream* s = &g_streams[t];
    if( s->n == s->cap )
    {
        s->cap = s->cap ? s->cap * 2 : 4096;
        s->a = realloc(s->a, (size_t)s->cap * 12);
        assert(s->a);
    }
    s->a[3 * s->n] = x;
    s->a[3 * s->n + 1] = y;
    s->a[3 * s->n + 2] = z;
    s->n++;
}

static void
read_trace(const char* path)
{
    FILE* f = fopen(path, "r");
    char line[512], kind[64];
    unsigned long seq;
    unsigned th;
    int a, b, c, d;
    assert(f);
    while( fgets(line, sizeof(line), f) )
    {
        int n = sscanf(line, "%lu %x %63s %d %d %d %d", &seq, &th, kind, &a, &b, &c, &d);
        if( n < 4 )
            continue;
        if( !strcmp(kind, "ENUM") || !strcmp(kind, "ENUM_STRING") )
            stream_push(n >= 7 && d == 's' ? LT_ENUM_STR : LT_ENUM_INT, a, b, 0);
        else if( !strcmp(kind, "ENUM_GETOUTPUTCOUNT") )
            stream_push(LT_ENUM_COUNT, a, 0, 0);
        else if( !strcmp(kind, "STRUCT_PARAM") )
            stream_push(LT_STRUCT, a, b, 0);
        else if( !strcmp(kind, "OC_PARAM") )
            stream_push(LT_OBJ_PARAM, a, b, 0);
        else if( !strcmp(kind, "OC_NAME") )
            stream_push(LT_OBJ_NAME, a, 0, 0);
        else if( !strcmp(kind, "OC_IOP") )
            stream_push(LT_OBJ_IOP, a, b - 1, 0);
        else if( !strcmp(kind, "OC_ISUBOP") )
            stream_push(LT_OBJ_ISUBOP, a, b - 1, 0);
        else if( !strcmp(kind, "OC_UNPLACEHOLDER") )
            stream_push(LT_OBJ_UNPLACEHOLDER, a, 0, 0);
        else if( !strcmp(kind, "CC_SETOBJECT") || !strcmp(kind, "IF_SETOBJECT") )
            stream_push(LT_OBJ_POSE, a, 0, 0);
        else if( !strcmp(kind, "OC_MEMBERS") )
            stream_push(LT_OBJ_MEMBERS, a, 0, 0);
        else if( !strcmp(kind, "OC_SHIFTCLICKIOP") )
            stream_push(LT_OBJ_SHIFTCLICK, a, 0, 0);
        else if( !strcmp(kind, "NC_PARAM") )
            stream_push(LT_NPC_PARAM, a, b, 0);
        else if( !strcmp(kind, "DB_GETFIELD") )
            stream_push(LT_DB_FIELD, a, b, n >= 6 ? c : 0);
        else if( !strcmp(kind, "DB_GETFIELDCOUNT") )
            stream_push(LT_DB_COUNT, a, b, 0);
        else if( !strcmp(kind, "DB_GETROWTABLE") )
            stream_push(LT_DB_ROWTABLE, a, 0, 0);
        else if( !strcmp(kind, "DB_FIND") || !strcmp(kind, "DB_FIND_REFINE") )
            stream_push(LT_DB_FIND, a, c, 0);
        else if( !strcmp(kind, "INV_SIZE") )
            stream_push(LT_INV, a, 0, 0);
    }
    fclose(f);
}

static uint32_t g_rng = 2463534242u;
static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

/* Keys drawn from the cache for a type the trace did not cover. */
static void
synthetic(void)
{
    int n = 200000;
    if( !g_streams[LT_ENUM_INT].n )
        for( int k = 0; k < n; k++ )
        {
            const struct CfgStore_Group* g = &IN->enums;
            int i = (int)(rnd() % (unsigned)g->count);
            stream_push(LT_ENUM_INT, g->ids[i], (int)(rnd() % 512), 0);
        }
    if( !g_streams[LT_STRUCT].n )
        for( int k = 0; k < n; k++ )
            stream_push(LT_STRUCT, IN->structs.ids[rnd() % (unsigned)IN->structs.count], 1275, 0);
    if( !g_streams[LT_OBJ_NAME].n )
        for( int k = 0; k < n; k++ )
            stream_push(LT_OBJ_NAME, (int)(rnd() % (unsigned)IN->obj.count), 0, 0);
    if( !g_streams[LT_OBJ_PARAM].n )
        for( int k = 0; k < n; k++ )
            stream_push(LT_OBJ_PARAM, (int)(rnd() % (unsigned)IN->obj.count), 596, 0);
}

/* ---------------------------------------------------------------- timing --- */

#define TIME_LOOP(label_ns, stream, body)                                       \
    do                                                                          \
    {                                                                           \
        const int32_t* A = (stream)->a;                                         \
        uint32_t N = (stream)->n;                                               \
        uint64_t acc = 0;                                                       \
        double t0 = now_ms(), t1;                                               \
        uint32_t reps = 0;                                                      \
        do                                                                      \
        {                                                                       \
            for( uint32_t q = 0; q < N; q++ )                                   \
            {                                                                   \
                int32_t x = A[3 * q], y = A[3 * q + 1], z = A[3 * q + 2];       \
                (void)y;                                                        \
                (void)z;                                                        \
                body;                                                           \
            }                                                                   \
            reps++;                                                             \
            t1 = now_ms();                                                      \
        } while( t1 - t0 < 60.0 );                                              \
        g_sink += acc;                                                          \
        label_ns = (t1 - t0) * 1e6 / ((double)reps * (double)N);                \
    } while( 0 )

static uint64_t
hash_str(const char* s)
{
    return s ? (uint64_t)(unsigned char)s[0] + (uint64_t)(uintptr_t)s : 7;
}

static void
time_lookups(void)
{
    printf("\nlookup time per lookup type (%s stream), ns per lookup:\n", g_streams[LT_ENUM_INT].n > 200000 ? "trace" : "synthetic");
    printf("  %-26s %10s %10s %10s\n", "lookup type", "lookups", "store", "today");
    for( int t = 0; t < LT_COUNT; t++ )
    {
        struct stream* st = &g_streams[t];
        double ns_store = 0, ns_today = -1;
        if( !st->n )
            continue;
        switch( t )
        {
        case LT_ENUM_INT:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_EnumInt(S, x, y));
            TIME_LOOP(ns_today, st, acc += (uint32_t)today_enum_int(CacheProvider_EnumGet(&P, x), y));
            break;
        case LT_ENUM_STR:
            TIME_LOOP(ns_store, st, acc += hash_str(CfgStore_EnumString(S, x, y)));
            TIME_LOOP(ns_today, st, acc += hash_str(today_enum_string(CacheProvider_EnumGet(&P, x), y)));
            break;
        case LT_ENUM_COUNT:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_EnumCount(S, x));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Enum* e = CacheProvider_EnumGet(&P, x);
                acc += e ? (uint32_t)e->count : 0;
            });
            break;
        case LT_STRUCT:
            TIME_LOOP(ns_store, st, {
                if( CfgStore_ParamType(S, y)->base == CFGSTORE_PARAM_STRING )
                    acc += hash_str(CfgStore_StructParamString(S, x, y));
                else
                    acc += (uint32_t)CfgStore_StructParamInt(S, x, y);
            });
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Struct* sv = CacheProvider_StructGet(&P, x);
                struct ToriRS_ParamType* pt = CacheProvider_ParamGet(&P, y);
                if( pt && pt->is_string )
                    acc += hash_str(sv ? today_params_string(sv->params, sv->param_count, y) : pt->default_string);
                else
                    acc += (uint32_t)(sv ? today_params_int(sv->params, sv->param_count, y) : 0);
            });
            break;
        case LT_OBJ_PARAM:
            TIME_LOOP(ns_store, st, {
                if( CfgStore_ParamType(S, y)->base == CFGSTORE_PARAM_STRING )
                    acc += hash_str(CfgStore_ObjParamString(S, x, y));
                else
                    acc += (uint32_t)CfgStore_ObjParamInt(S, x, y);
            });
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                struct ToriRS_ParamType* pt = CacheProvider_ParamGet(&P, y);
                if( pt && pt->is_string )
                    acc += hash_str(o ? today_params_string(o->params, o->param_count, y) : NULL);
                else
                    acc += (uint32_t)(o ? today_params_int(o->params, o->param_count, y) : 0);
            });
            break;
        case LT_OBJ_NAME:
            TIME_LOOP(ns_store, st, acc += hash_str(CfgStore_ObjName(S, x)));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += hash_str(o ? o->name : "null");
            });
            break;
        case LT_OBJ_IOP:
            TIME_LOOP(ns_store, st, acc += hash_str(CfgStore_ObjIop(S, x, y)));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += hash_str(o && y >= 0 && y < 5 ? o->inv_actions[y] : "");
            });
            break;
        case LT_OBJ_ISUBOP:
            TIME_LOOP(ns_store, st, acc += hash_str(CfgStore_ObjIopSubop(S, x, y, 0)));
            break; /* today: not implemented (pushes "") */
        case LT_OBJ_UNPLACEHOLDER:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_ObjUnplaceholder(S, x));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += (uint32_t)(o && o->placeholder_template >= 0 ? o->placeholder_link : x);
            });
            break;
        case LT_OBJ_POSE:
            TIME_LOOP(ns_store, st, {
                const struct CfgStore_ObjCold* c = CfgStore_ObjCold(S, CfgStore_ObjCountVariant(S, x, 1));
                acc += (uint32_t)(c->xan2d + c->yan2d + c->zoom2d + c->offset_x2d + c->offset_y2d);
            });
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += o ? (uint32_t)(o->xan2d + o->yan2d + o->zoom2d + o->offset_x2d + o->offset_y2d) : 0;
            });
            break;
        case LT_OBJ_MEMBERS:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_ObjMembers(S, x));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += o ? (uint32_t)o->members : 0;
            });
            break;
        case LT_OBJ_SHIFTCLICK:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_ObjShiftClickIop(S, x));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, x);
                acc += o ? (uint32_t)o->shift_click_drop_index : 0;
            });
            break;
        case LT_NPC_PARAM:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_NpcParamInt(S, x, y));
            TIME_LOOP(ns_today, st, {
                struct ToriRS_Npctype* n = CacheProvider_NpctypeGet(&P, x);
                acc += (uint32_t)(n ? today_params_int(n->params, n->param_count, y) : 0);
            });
            break;
        case LT_DB_FIELD:
            TIME_LOOP(ns_store, st, {
                struct CfgStore_DbField f;
                if( CfgStore_DbFieldOf(S, x, y, &f) && f.tuple_count > 0 )
                    acc += f.values[0];
            });
            TIME_LOOP(ns_today, st, acc += (uint32_t)today_db_field_first(x, y));
            break;
        case LT_DB_COUNT:
            TIME_LOOP(ns_store, st, {
                struct CfgStore_DbField f;
                CfgStore_DbFieldOf(S, x, y, &f);
                acc += (uint32_t)f.tuple_count;
            });
            TIME_LOOP(ns_today, st, {
                struct RSCache_Dat2ConfigDbRow* row = CacheProvider_DbRowGet(&P, x);
                int col = (y >> 4) & 0xFF;
                acc += row && col < row->column_count ? (uint32_t)row->columns[col].tuple_count : 0;
            });
            break;
        case LT_DB_ROWTABLE:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_DbRowTable(S, x));
            TIME_LOOP(ns_today, st, {
                struct RSCache_Dat2ConfigDbRow* row = CacheProvider_DbRowGet(&P, x);
                acc += row ? (uint32_t)row->table_id : 0;
            });
            break;
        case LT_DB_FIND:
            TIME_LOOP(ns_store, st, {
                const uint16_t* rows;
                acc += (uint32_t)CfgStore_DbFindInt(S, x, y, &rows);
            });
            TIME_LOOP(ns_today, st, acc += (uint32_t)today_db_find(x, y));
            break;
        case LT_INV:
            TIME_LOOP(ns_store, st, acc += (uint32_t)CfgStore_InvSize(S, x));
            TIME_LOOP(ns_today, st, {
                int size = 0;
                CacheProvider_InvtypeGet(&P, x, &size);
                acc += (uint32_t)size;
            });
            break;
        }
        if( ns_today >= 0 )
            printf("  %-26s %10u %10.2f %10.2f\n", k_lt_names[t], st->n, ns_store, ns_today);
        else
            printf("  %-26s %10u %10.2f %10s\n", k_lt_names[t], st->n, ns_store, "n/a");
    }
}

/* ------------------------------------------------------ layout options --- */

/* The enum layouts weighed, each built here from the decoded enums and timed
 * on the enum stream: the store's per-enum choice, every enum SORTED, every
 * enum DIRECT, and today's linear scan. */
struct alt_enum
{
    int32_t min, span, count, def;
    int32_t* keys;
    int32_t* vals;
};

static uint32_t
alt_sorted_find(
    const struct alt_enum* e,
    int32_t key)
{
    uint32_t lo = 0, n = (uint32_t)e->count;
    while( n > 1 )
    {
        uint32_t half = n >> 1;
        lo = e->keys[lo + half - 1] < key ? lo + half : lo;
        n -= half;
    }
    return n && e->keys[lo] == key ? (uint32_t)e->vals[lo] : (uint32_t)e->def;
}

static int
cmp_pair(
    const void* a,
    const void* b)
{
    int64_t x = *(const int64_t*)a, y = *(const int64_t*)b;
    return x < y ? -1 : x > y;
}

static void
compare_enum_layouts(void)
{
    const struct CfgStore_Group* g = &IN->enums;
    int n = g->ids[g->count - 1] + 1;
    struct alt_enum* sorted = calloc((size_t)n + 1, sizeof(*sorted));
    struct alt_enum* direct = calloc((size_t)n + 1, sizeof(*direct));
    uint64_t bytes_sorted = 0, bytes_direct = 0;
    struct stream* st = &g_streams[LT_ENUM_INT];
    double ns_sorted, ns_direct;
    for( int i = 0; i < g->count; i++ )
    {
        struct RSCache_Dat2ConfigEnum e;
        int id = g->ids[i];
        int64_t* pairs;
        memset(&e, 0, sizeof(e));
        RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        sorted[id].def = direct[id].def = e.default_int;
        if( e.count && e.int_values )
        {
            int m = 0;
            pairs = calloc((size_t)e.count, 8);
            for( int k = 0; k < e.count; k++ )
                pairs[k] = ((int64_t)e.keys[k] << 32) | (uint32_t)k;
            qsort(pairs, (size_t)e.count, 8, cmp_pair);
            sorted[id].keys = calloc((size_t)e.count, 4);
            sorted[id].vals = calloc((size_t)e.count, 4);
            for( int k = 0; k < e.count; k++ )
            {
                int32_t key = (int32_t)(pairs[k] >> 32);
                if( m && sorted[id].keys[m - 1] == key )
                    continue;
                sorted[id].keys[m] = key;
                sorted[id].vals[m] = e.int_values[(uint32_t)pairs[k]];
                m++;
            }
            sorted[id].count = m;
            bytes_sorted += 8u * (uint64_t)m + 16;
            direct[id].min = sorted[id].keys[0];
            direct[id].span = sorted[id].keys[m - 1] - sorted[id].keys[0] + 1;
            bytes_direct += 4u * (uint64_t)direct[id].span + 16;
            if( direct[id].span <= (1 << 24) )
            {
                direct[id].vals = malloc((size_t)direct[id].span * 4);
                for( int s = 0; s < direct[id].span; s++ )
                    direct[id].vals[s] = e.default_int;
                for( int k = m - 1; k >= 0; k-- )
                    direct[id].vals[sorted[id].keys[k] - direct[id].min] = sorted[id].vals[k];
            }
            free(pairs);
        }
        RSCache_Dat2ConfigEnumFreeInplace(&e);
    }
    printf("\nenum layouts (int enums only for the alternatives; ns on the enum-int stream):\n");
    TIME_LOOP(ns_sorted, st, {
        const struct alt_enum* e = (uint32_t)x < (uint32_t)n ? &sorted[x] : &sorted[n];
        acc += alt_sorted_find(e, y);
    });
    TIME_LOOP(ns_direct, st, {
        const struct alt_enum* e = (uint32_t)x < (uint32_t)n ? &direct[x] : &direct[n];
        uint32_t slot = (uint32_t)y - (uint32_t)e->min;
        acc += e->vals && slot < (uint32_t)e->span ? (uint32_t)e->vals[slot] : (uint32_t)e->def;
    });
    printf("  every enum SORTED (binary search): %8.1f KB  %6.2f ns\n", (double)bytes_sorted / 1024, ns_sorted);
    printf("  every enum DIRECT (span array):    %8.1f KB  %6.2f ns\n", (double)bytes_direct / 1024, ns_direct);
    for( int i = 0; i <= n; i++ )
    {
        free(sorted[i].keys);
        free(sorted[i].vals);
        free(direct[i].vals);
    }
    free(sorted);
    free(direct);
}

/* Loc params: the rank map the store keeps, against a direct array of run
 * offsets, on every loc id. */
static void
compare_loc_layouts(void)
{
    uint32_t n = S->loc_count;
    uint32_t* direct = calloc(n + 1, 4);
    struct stream st = { 0 };
    double ns_rank, ns_direct;
    for( uint32_t id = 0; id < n; id++ )
        direct[id] = cfgstore_loc_run(S, (int32_t)id);
    st.n = st.cap = 400000;
    st.a = calloc((size_t)st.n * 3, 4);
    for( uint32_t k = 0; k < st.n; k++ )
        st.a[3 * k] = (int32_t)(rnd() % n);
    TIME_LOOP(ns_rank, &st, acc += cfgstore_loc_run(S, x));
    TIME_LOOP(ns_direct, &st, acc += direct[x]);
    printf("\nloc params (random loc ids): rank map %u bytes %.2f ns; direct array %u bytes %.2f ns\n",
        (unsigned)((S->loc_count + 63) / 64 * 12), ns_rank, n * 4u, ns_direct);
    free(direct);
    free(st.a);
}

/* -------------------------------------------------------------- bytes --- */

struct kind_bytes
{
    const char* name;
    int table, archive;
    uint64_t compressed, raw;
};

static void
group_bytes(
    const struct CfgStore_Containers* c,
    struct kind_bytes* kb)
{
    kb->compressed = kb->raw = 0;
    for( int i = 0; i < c->count; i++ )
    {
        const struct CfgStore_Container* it = &c->items[i];
        struct RSCache_Dat2DiskArchive a;
        if( it->table != kb->table || (kb->archive >= 0 && it->archive != kb->archive) )
            continue;
        memset(&a, 0, sizeof(a));
        a.data = RSCACHE_MALLOC((size_t)it->size);
        memcpy(a.data, it->bytes, (size_t)it->size);
        a.data_size = it->size;
        RSCache_ArchiveDecryptDecompress(&a, NULL);
        kb->compressed += (uint64_t)it->size;
        kb->raw += (uint64_t)a.data_size;
        RSCACHE_FREE(a.data);
    }
}

/* Today's decoded tables: what the provider holds once every record of a
 * kind is loaded through the same converters the load tasks use. */
static intptr_t
assets_live(void)
{
    return ToriMem_Assets()->live_bytes;
}

static intptr_t g_today_bytes[16];

static void
load_today(void)
{
    intptr_t before;
    memset(&P, 0, sizeof(P));
    CacheProvider_InitEngineCaches(&P);
    before = assets_live();
    for( int i = 0; i < IN->params.count; i++ )
    {
        struct RSCache_Dat2ConfigParam p;
        memset(&p, 0, sizeof(p));
        RSCache_Dat2ConfigParamInit(&p);
        RSCache_Dat2ConfigParamDecodeInplace(&p, CfgStore_GroupMember(&IN->params, i), CfgStore_GroupSize(&IN->params, i));
        CacheProvider_ParamAdd(&P, IN->params.ids[i], ToriRS_ParamTypeFromRSCacheDat2(IN->params.ids[i], &p));
    }
    g_today_bytes[0] = assets_live() - before;
    before = assets_live();
    for( int i = 0; i < IN->obj.count; i++ )
    {
        struct RSCache_Dat2ConfigObj* r =
            RSCache_Dat2ConfigObjNewDecodeProfile(IN->profile, CfgStore_GroupMember(&IN->obj, i), CfgStore_GroupSize(&IN->obj, i));
        r->_id = IN->obj.ids[i];
        CacheProvider_ObjtypeAdd(&P, IN->obj.ids[i], ToriRS_ObjtypeFromRSCacheDat2(IN->obj.ids[i], r));
        RSCache_Dat2ConfigObjFree(r);
    }
    g_today_bytes[1] = assets_live() - before;
    before = assets_live();
    for( int i = 0; i < IN->npc.count; i++ )
    {
        struct RSCache_Dat2ConfigNpc* r =
            RSCache_Dat2ConfigNpcNewDecodeProfile(IN->profile, CfgStore_GroupMember(&IN->npc, i), CfgStore_GroupSize(&IN->npc, i));
        CacheProvider_NpctypeAdd(&P, IN->npc.ids[i], ToriRS_NpctypeFromRSCacheDat2(IN->npc.ids[i], r));
        RSCache_Dat2ConfigNpcFree(r);
    }
    g_today_bytes[2] = assets_live() - before;
    before = assets_live();
    for( int i = 0; i < IN->enums.count; i++ )
    {
        struct RSCache_Dat2ConfigEnum e;
        memset(&e, 0, sizeof(e));
        e.id = IN->enums.ids[i];
        RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(&IN->enums, i), CfgStore_GroupSize(&IN->enums, i));
        CacheProvider_EnumAdd(&P, IN->enums.ids[i], ToriRS_EnumFromRSCacheDat2(IN->enums.ids[i], &e));
        RSCache_Dat2ConfigEnumFreeInplace(&e);
    }
    g_today_bytes[3] = assets_live() - before;
    before = assets_live();
    for( int i = 0; i < IN->structs.count; i++ )
    {
        struct RSCache_Dat2ConfigStruct r;
        memset(&r, 0, sizeof(r));
        RSCache_Dat2ConfigStructDecodeInplace(&r, CfgStore_GroupMember(&IN->structs, i), CfgStore_GroupSize(&IN->structs, i));
        CacheProvider_StructAdd(&P, IN->structs.ids[i], ToriRS_StructFromRSCacheDat2(IN->structs.ids[i], &r));
    }
    g_today_bytes[4] = assets_live() - before;
    before = assets_live();
    for( int i = 0; i < IN->inv.count; i++ )
    {
        struct RSCache_Dat2ConfigInv r;
        memset(&r, 0, sizeof(r));
        RSCache_Dat2ConfigInvDecodeInplace(&r, CfgStore_GroupMember(&IN->inv, i), CfgStore_GroupSize(&IN->inv, i));
        CacheProvider_InvtypeAdd(&P, IN->inv.ids[i], r.size);
        RSCache_Dat2ConfigInvFreeInplace(&r);
    }
    for( int i = 0; i < IN->mapelement.count; i++ )
    {
        struct RSCache_MapElement r;
        memset(&r, 0, sizeof(r));
        RSCache_MapElementInit(&r);
        RSCache_MapElementDecodeInplace(&r, CfgStore_GroupMember(&IN->mapelement, i), CfgStore_GroupSize(&IN->mapelement, i));
        CacheProvider_MapElementAdd(&P, IN->mapelement.ids[i],
            ToriRS_MapElementFromRSCacheDat2(IN->mapelement.ids[i], &r));
    }
    g_today_bytes[5] = assets_live() - before;
    /* Db rows, tables and the index are held as rscache's own structs, which
     * rscache allocates outside the ToriMem groups in this build: count them
     * by what they hold instead. */
    {
        uint64_t bytes = 0;
        for( int i = 0; i < IN->dbrow.count; i++ )
        {
            struct RSCache_Dat2ConfigDbRow* r = calloc(1, sizeof(*r));
            RSCache_Dat2ConfigDbRowDecodeInplace(r, CfgStore_GroupMember(&IN->dbrow, i), CfgStore_GroupSize(&IN->dbrow, i));
            bytes += sizeof(*r) + (uint64_t)r->column_count * sizeof(struct RSCache_DbColumn);
            for( int c = 0; c < r->column_count; c++ )
            {
                bytes += (uint64_t)r->columns[c].type_count * 4 +
                         (uint64_t)r->columns[c].tuple_count * (uint64_t)r->columns[c].type_count *
                             sizeof(struct RSCache_DbValue);
                for( int v = 0; v < r->columns[c].tuple_count * r->columns[c].type_count; v++ )
                    if( r->columns[c].values[v].string_value )
                        bytes += strlen(r->columns[c].values[v].string_value) + 1;
            }
            CacheProvider_DbRowAdd(&P, IN->dbrow.ids[i], r);
        }
        for( int i = 0; i < IN->dbtable.count; i++ )
        {
            struct RSCache_Dat2ConfigDbTable* t = calloc(1, sizeof(*t));
            RSCache_Dat2ConfigDbTableDecodeInplace(t, CfgStore_GroupMember(&IN->dbtable, i), CfgStore_GroupSize(&IN->dbtable, i));
            CacheProvider_DbTableAdd(&P, IN->dbtable.ids[i], t);
        }
        for( int k = 0; k < IN->dbindex_count; k++ )
        {
            const struct CfgStore_Group* ig = &IN->dbindex[k];
            struct ToriRS_DbTableIndex* idx = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*idx));
            idx->table_id = IN->dbindex_tables[k];
            idx->file_count = ig->count;
            idx->files = ToriMem_Calloc(ToriMem_Assets(), (size_t)ig->count, sizeof(*idx->files));
            idx->file_ids = ToriMem_Alloc(ToriMem_Assets(), (size_t)ig->count * sizeof(int));
            for( int f = 0; f < ig->count; f++ )
            {
                idx->file_ids[f] = ig->ids[f];
                RSCache_Dat2DbIndexFileDecodeInplace(&idx->files[f], ig->ids[f], CfgStore_GroupMember(ig, f), CfgStore_GroupSize(ig, f));
                for( int t = 0; t < idx->files[f].tuple_size; t++ )
                    for( int e = 0; e < idx->files[f].tuples[t].entry_count; e++ )
                        bytes += sizeof(struct RSCache_DbIndexEntry) + 4u * (uint64_t)idx->files[f].tuples[t].entries[e].row_count;
            }
            CacheProvider_DbTableIndexAdd(&P, IN->dbindex_tables[k], idx);
        }
        g_today_bytes[6] = (intptr_t)bytes;
    }
}

/* ---------------------------------------------------------- divergence --- */

/* Fields where today's client answers differently from the store (which
 * answers the reference's way), counted over every id. */
static void
divergence(void)
{
    long name = 0, desc = 0, stack = 0, members = 0, cost = 0, iop = 0, cert = 0, enum_missing = 0, enum_val = 0,
         enum_str = 0, struct_val = 0;
    for( int id = 0; id < (int)S->obj_count; id++ )
    {
        struct ToriRS_Objtype* o = CacheProvider_ObjtypeGet(&P, id);
        if( !o )
            continue;
#define EXAMPLE(counter, fmt, ...)                                              \
    do                                                                          \
    {                                                                           \
        if( counter++ < g_examples )                                            \
            printf("  e.g. obj %d " fmt "\n", id, __VA_ARGS__);                 \
    } while( 0 )
        if( strcmp(o->name, CfgStore_ObjName(S, id)) != 0 )
            EXAMPLE(name, "name today '%s' store '%s'", o->name, CfgStore_ObjName(S, id));
        if( strcmp(o->desc, CfgStore_ObjDesc(S, id) ? CfgStore_ObjDesc(S, id) : "") != 0 )
            EXAMPLE(desc, "examine today '%s' store '%s'", o->desc, CfgStore_ObjDesc(S, id));
        if( (o->stackable != 0) != (CfgStore_ObjStackable(S, id) == 1) )
            EXAMPLE(stack, "stackable today %d store %d", o->stackable, CfgStore_ObjStackable(S, id));
        if( (o->members != 0) != (CfgStore_ObjMembers(S, id) != 0) )
            EXAMPLE(members, "members today %d store %d", o->members, CfgStore_ObjMembers(S, id));
        if( o->cost != CfgStore_ObjCost(S, id) )
            EXAMPLE(cost, "cost today %d store %d", o->cost, CfgStore_ObjCost(S, id));
        for( int k = 0; k < 5; k++ )
            if( strcmp(o->inv_actions[k], CfgStore_ObjIop(S, id, k) ? CfgStore_ObjIop(S, id, k) : "") != 0 )
                EXAMPLE(iop, "iop %d today '%s' store '%s'", k, o->inv_actions[k],
                    CfgStore_ObjIop(S, id, k) ? CfgStore_ObjIop(S, id, k) : "(null)");
        cert += CfgStore_ObjCert(S, id) != id || CfgStore_ObjUncert(S, id) != id; /* today: always the id */
    }
    for( int id = -1; id < (int)S->enum_count + 1; id++ )
    {
        struct ToriRS_Enum* e = CacheProvider_EnumGet(&P, id);
        if( !e )
        {
            enum_missing += CfgStore_EnumInt(S, id, 0) != -1;
            continue;
        }
        for( int k = 0; k < e->count; k++ )
        {
            if( e->output_is_string )
                enum_str += strcmp(today_enum_string(e, e->keys[k]) ? today_enum_string(e, e->keys[k]) : "",
                                CfgStore_EnumString(S, id, e->keys[k]) ? CfgStore_EnumString(S, id, e->keys[k]) : "") != 0;
            else
                enum_val += today_enum_int(e, e->keys[k]) != CfgStore_EnumInt(S, id, e->keys[k]);
        }
        if( e->output_is_string && e->count == 0 )
            enum_str += strcmp("null", CfgStore_EnumString(S, id, 0)) != 0;
    }
    for( int id = 0; id < (int)S->struct_count; id++ )
    {
        struct ToriRS_Struct* sv = CacheProvider_StructGet(&P, id);
        for( int k = 0; sv && k < sv->param_count; k++ )
        {
            struct ToriRS_ParamType* pt = CacheProvider_ParamGet(&P, sv->params[k].key);
            if( pt && pt->is_string )
                struct_val += strcmp(sv->params[k].string_value ? sv->params[k].string_value : "",
                                  CfgStore_StructParamString(S, id, sv->params[k].key)
                                      ? CfgStore_StructParamString(S, id, sv->params[k].key)
                                      : "") != 0;
            else
                struct_val += sv->params[k].int_value != CfgStore_StructParamInt(S, id, sv->params[k].key);
        }
    }
    printf("\ntoday's client vs the store (the reference's answers), ids that differ:\n");
    printf("  obj name %ld, examine %ld, OC_STACKABLE %ld, members %ld, cost %ld, iop slots %ld, OC_CERT/UNCERT %ld\n",
        name, desc, stack, members, cost, iop, cert);
    printf("  enum: missing-enum answers %ld (today -1, reference 0 via the asked type), int values %ld, string values %ld\n",
        enum_missing, enum_val, enum_str);
    printf("  struct param values %ld\n", struct_val);
}


/* ------------------------------------------- the cache's own bytes kept --- */

/* The candidate the reference uses: keep each record's bytes and decode the
 * record when asked (the reference with a 64-entry cache, RuneLite 1024).
 * Timed here with no cache at all -- every lookup decodes -- and the hit
 * rate an LRU of 64 / 1024 ids would have had on the same stream. */
static double
lru_hit_rate(
    const struct stream* st,
    int cap)
{
    int32_t* ids = calloc((size_t)cap, 4);
    uint64_t* stamp = calloc((size_t)cap, 8);
    uint64_t hits = 0, clock = 0;
    int used = 0;
    for( uint32_t q = 0; q < st->n; q++ )
    {
        int32_t id = st->a[3 * q];
        int hit = -1, old = 0;
        for( int k = 0; k < used; k++ )
            if( ids[k] == id )
            {
                hit = k;
                break;
            }
        clock++;
        if( hit >= 0 )
        {
            hits++;
            stamp[hit] = clock;
            continue;
        }
        if( used < cap )
            old = used++;
        else
            for( int k = 1; k < cap; k++ )
                if( stamp[k] < stamp[old] )
                    old = k;
        ids[old] = id;
        stamp[old] = clock;
    }
    free(ids);
    free(stamp);
    return st->n ? (double)hits / st->n : 0;
}

static int
group_pos(
    const struct CfgStore_Group* g,
    int id)
{
    int lo = 0, hi = g->count;
    while( lo < hi )
    {
        int mid = (lo + hi) / 2;
        if( g->ids[mid] < id )
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo < g->count && g->ids[lo] == id ? lo : -1;
}

static void
raw_candidates(void)
{
    double ns;
    struct stream* st;
    printf("\nkeep the cache's record bytes, decode on lookup (no cache; LRU hit rates on the same stream):\n");
    st = &g_streams[LT_ENUM_INT];
    TIME_LOOP(ns, st, {
        int i = group_pos(&IN->enums, x);
        if( i >= 0 )
        {
            struct RSCache_Dat2ConfigEnum e;
            memset(&e, 0, sizeof(e));
            RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(&IN->enums, i), CfgStore_GroupSize(&IN->enums, i));
            for( int k = 0; k < e.count; k++ )
                if( e.keys[k] == y )
                {
                    acc += e.int_values ? (uint32_t)e.int_values[k] : 0;
                    break;
                }
            RSCache_Dat2ConfigEnumFreeInplace(&e);
        }
    });
    printf("  enum int     %8.1f ns; LRU64 hits %.1f%%, LRU1024 %.1f%%\n", ns, 100 * lru_hit_rate(st, 64),
        100 * lru_hit_rate(st, 1024));
    st = &g_streams[LT_STRUCT];
    TIME_LOOP(ns, st, {
        int i = group_pos(&IN->structs, x);
        if( i >= 0 )
        {
            struct RSCache_Dat2ConfigStruct r;
            memset(&r, 0, sizeof(r));
            RSCache_Dat2ConfigStructDecodeInplace(&r, CfgStore_GroupMember(&IN->structs, i), CfgStore_GroupSize(&IN->structs, i));
            acc += (uint32_t)r.params.count;
            RSCache_Dat2ConfigStructFreeInplace(&r);
        }
    });
    printf("  struct param %8.1f ns; LRU64 hits %.1f%%, LRU1024 %.1f%%\n", ns, 100 * lru_hit_rate(st, 64),
        100 * lru_hit_rate(st, 1024));
    st = &g_streams[LT_OBJ_PARAM];
    TIME_LOOP(ns, st, {
        if( x >= 0 && x < IN->obj.count )
        {
            struct RSCache_Dat2ConfigObj* r =
                RSCache_Dat2ConfigObjNewDecodeProfile(IN->profile, CfgStore_GroupMember(&IN->obj, x), CfgStore_GroupSize(&IN->obj, x));
            acc += (uint32_t)r->params.count;
            RSCache_Dat2ConfigObjFree(r);
        }
    });
    printf("  obj param    %8.1f ns; LRU64 hits %.1f%%, LRU1024 %.1f%%\n", ns, 100 * lru_hit_rate(st, 64),
        100 * lru_hit_rate(st, 1024));
    st = &g_streams[LT_DB_FIELD];
    TIME_LOOP(ns, st, {
        int i = group_pos(&IN->dbrow, x);
        if( i >= 0 )
        {
            struct RSCache_Dat2ConfigDbRow r;
            memset(&r, 0, sizeof(r));
            RSCache_Dat2ConfigDbRowDecodeInplace(&r, CfgStore_GroupMember(&IN->dbrow, i), CfgStore_GroupSize(&IN->dbrow, i));
            acc += (uint32_t)r.column_count;
            RSCache_Dat2ConfigDbRowFreeInplace(&r);
        }
    });
    printf("  db getfield  %8.1f ns; LRU64 hits %.1f%%, LRU1024 %.1f%%\n", ns, 100 * lru_hit_rate(st, 64),
        100 * lru_hit_rate(st, 1024));
}

/* --------------------------------------------------------------- main --- */

int
main(
    int argc,
    char** argv)
{
    const char* dir = argc > 1 ? argv[1] : "../cache.osrs242";
    const char* trace = argc > 2 && argv[2][0] ? argv[2] : NULL;
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct CfgStore_Containers containers;
    struct CfgStore_DiskInput in;
    struct CfgStore_BuildStats st;
    struct CfgStore* store = NULL;
    double t_dec[7], t_build[7];
    struct kind_bytes kinds[] = {
        { "obj (2/10)", 2, 10, 0, 0 }, { "npc (2/9)", 2, 9, 0, 0 }, { "loc (2/6)", 2, 6, 0, 0 },
        { "enum (2/8)", 2, 8, 0, 0 }, { "struct (2/34)", 2, 34, 0, 0 }, { "param (2/11)", 2, 11, 0, 0 },
        { "inv (2/5)", 2, 5, 0, 0 }, { "mapelement (2/35)", 2, 35, 0, 0 }, { "dbrow (2/38)", 2, 38, 0, 0 },
        { "dbtable (2/39)", 2, 39, 0, 0 }, { "db index (21)", 21, -1, 0, 0 },
    };

    ToriMem_Init();
    if( getenv("CFGSTORE_BENCH_EXAMPLES") )
        g_examples = atol(getenv("CFGSTORE_BENCH_EXAMPLES"));
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( !disk )
    {
        printf("cfgstore-bench: no cache at %s\n", dir);
        return 1;
    }
    profile = RSCache_ProfileDat2Osrs242();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CfgStore_ContainersRead(&containers, disk);

    /* Build: decompress + build, seven times; the last store is kept. */
    for( int r = 0; r < 7; r++ )
    {
        double t0 = now_ms(), t1, t2;
        if( store )
        {
            CfgStore_Free(store);
            CfgStore_DiskInputFree(&in);
        }
        CfgStore_DiskInputFromContainers(&in, &containers, &profile);
        t1 = now_ms();
        store = CfgStore_Build(&in.input, &st);
        t2 = now_ms();
        t_dec[r] = t1 - t0;
        t_build[r] = t2 - t1;
    }
    S = store;
    IN = &in.input;
    qsort(t_dec, 7, sizeof(double), cmp_double);
    qsort(t_build, 7, sizeof(double), cmp_double);
    printf("cfgstore-bench: %s, %d containers, digest %08x\n", dir, containers.count, S->digest);
    printf("\nbuild (7 runs, median [min]): decompress + split %.1f ms [%.1f], build %.1f ms [%.1f], total %.1f ms\n",
        t_dec[3], t_dec[0], t_build[3], t_build[0], t_dec[3] + t_build[3]);
    printf("  transient: builder staging peak %.2f MB (the block included); input groups %.2f MB raw\n",
        (double)st.peak_staging_bytes / 1048576.0, (double)in.bytes_raw / 1048576.0);
    {
        struct CfgStore_Builder* b = CfgStore_BuilderNew(&in.input);
        double worst = 0, t0;
        int steps = 0;
        int done = 0;
        struct CfgStore* sliced;
        while( !done )
        {
            t0 = now_ms();
            done = CfgStore_BuilderStep(b, 2000);
            t0 = now_ms() - t0;
            if( t0 > worst )
                worst = t0;
            steps++;
        }
        t0 = now_ms();
        sliced = CfgStore_BuilderFinish(b, NULL);
        t0 = now_ms() - t0;
        printf("  time-sliced at 2000 records a step: %d steps, longest %.2f ms, finish %.2f ms, same bytes: %s\n", steps,
            worst, t0, memcmp(sliced, S, S->total_bytes) == 0 ? "yes" : "NO");
        CfgStore_Free(sliced);
    }

    load_today();
    printf("\nbytes per kind:\n");
    printf("  %-20s %12s %12s\n", "group", "on disk", "raw");
    {
        uint64_t tc = 0, tr = 0;
        for( int k = 0; k < (int)(sizeof(kinds) / sizeof(kinds[0])); k++ )
        {
            group_bytes(&containers, &kinds[k]);
            tc += kinds[k].compressed;
            tr += kinds[k].raw;
            printf("  %-20s %12llu %12llu\n", kinds[k].name, (unsigned long long)kinds[k].compressed,
                (unsigned long long)kinds[k].raw);
        }
        printf("  %-20s %12llu %12llu\n", "total", (unsigned long long)tc, (unsigned long long)tr);
    }
    printf("  store sections: strings %u, obj %u, npc %u, loc %u, enum %u, struct %u, param %u, param runs %u,\n"
           "    inv %u, mapelement %u, db (rows, tables, index) %u; total %u bytes\n",
        st.bytes_strings, st.bytes_obj, st.bytes_npc, st.bytes_loc, st.bytes_enum, st.bytes_struct, st.bytes_param,
        st.bytes_runs, st.bytes_inv, st.bytes_mapelement, st.bytes_db, st.bytes_total);
    printf("  string bytes written %u (before deduplication)\n", st.strings_bytes_seen);
    printf("  strings: %u written, %u unique; param runs %u written, %u unique; enum records %u unique of %d;\n"
           "    enums DIRECT %u, SORTED %u; iop sets %u, ground op sets %u; db columns FIXED %u, BLOCKS %u\n",
        st.strings_seen, st.strings_unique, st.runs_seen, st.runs_unique, st.enum_records_unique, IN->enums.count,
        st.enums_direct, st.enums_sorted, st.iopsets, st.opsets, st.db_columns_fixed, st.db_columns_blocks);
    printf("  today's decoded tables (provider, every record loaded): param %.2f MB, obj %.2f MB, npc %.2f MB,\n"
           "    enum %.2f MB, struct %.2f MB, inv+mapelement %.2f MB, db (rscache structs) %.2f MB; loc not loaded\n",
        g_today_bytes[0] / 1048576.0, g_today_bytes[1] / 1048576.0, g_today_bytes[2] / 1048576.0,
        g_today_bytes[3] / 1048576.0, g_today_bytes[4] / 1048576.0, g_today_bytes[5] / 1048576.0,
        g_today_bytes[6] / 1048576.0);

    if( trace )
        read_trace(trace);
    synthetic();
    time_lookups();
    compare_enum_layouts();
    compare_loc_layouts();
    raw_candidates();
    divergence();
    printf("\ncfgstore-bench: sink %llu\n", (unsigned long long)g_sink);
    return 0;
}
