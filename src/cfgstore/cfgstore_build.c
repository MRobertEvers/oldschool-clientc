/*
 * CfgStore builder: decode each kind's records with rscache, keep the fields
 * script ops read, write them into section buffers, assemble one block.
 *
 * Determinism: every buffer starts zeroed, deduplication assigns offsets in
 * first-seen order, sorting uses total orders, and nothing iterates a hash
 * table to produce output. The same input gives the same bytes.
 */
#include "cfgstore/cfgstore_build.h"

#include "mem/torirs_mem.h"

#include <rscache.h>
#include "datatypes/dat2_config_db.h"
#include "datatypes/dat2_config_enum.h"
#include "datatypes/dat2_config_inv.h"
#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_config_mapelement.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_config_param.h"
#include "datatypes/dat2_config_struct.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------- buffers --- */

struct cfgstore_vec
{
    uint8_t* data;
    uint32_t len;
    uint32_t cap;
};

static uint64_t g_staging_live;
static uint64_t g_staging_peak;

static void
vec_reserve(
    struct cfgstore_vec* v,
    uint32_t need)
{
    uint32_t cap;
    uint8_t* data;
    if( v->len + need <= v->cap )
        return;
    cap = v->cap ? v->cap : 256;
    while( cap < v->len + need )
        cap *= 2;
    data = ToriMem_Realloc(ToriMem_Assets(), v->data, cap);
    assert(data);
    memset(data + v->cap, 0, cap - v->cap);
    g_staging_live += cap - v->cap;
    if( g_staging_live > g_staging_peak )
        g_staging_peak = g_staging_live;
    v->data = data;
    v->cap = cap;
}

static uint32_t
vec_put(
    struct cfgstore_vec* v,
    const void* bytes,
    uint32_t n)
{
    uint32_t at;
    vec_reserve(v, n);
    at = v->len;
    if( n )
        memcpy(v->data + at, bytes, n);
    v->len += n;
    return at;
}

static uint32_t
vec_put_u32(
    struct cfgstore_vec* v,
    uint32_t x)
{
    return vec_put(v, &x, 4);
}

static void
vec_align(
    struct cfgstore_vec* v,
    uint32_t a)
{
    uint32_t pad = (a - (v->len & (a - 1))) & (a - 1);
    vec_reserve(v, pad);
    v->len += pad;
}

static void
vec_free(struct cfgstore_vec* v)
{
    g_staging_live -= v->cap;
    ToriMem_Free(ToriMem_Assets(), v->data);
    memset(v, 0, sizeof(*v));
}

static void*
staging_calloc(
    size_t n,
    size_t size)
{
    void* p = ToriMem_Calloc(ToriMem_Assets(), n ? n : 1, size);
    assert(p);
    g_staging_live += n * size;
    if( g_staging_live > g_staging_peak )
        g_staging_peak = g_staging_live;
    return p;
}

static void
staging_free(
    void* p,
    size_t bytes)
{
    if( !p )
        return;
    g_staging_live -= bytes;
    ToriMem_Free(ToriMem_Assets(), p);
}

static uint32_t
fnv1a(
    const void* data,
    uint32_t n,
    uint32_t h)
{
    const uint8_t* p = (const uint8_t*)data;
    for( uint32_t i = 0; i < n; i++ )
    {
        h ^= p[i];
        h *= 16777619u;
    }
    return h;
}

/* A dedup table over byte ranges of one section buffer: (offset, length). */
struct cfgstore_dedup
{
    uint32_t* slot_off; /* offset + 1; 0 = empty */
    uint32_t* slot_len;
    uint32_t cap;       /* power of two */
    uint32_t used;
};

static void
dedup_init(
    struct cfgstore_dedup* d,
    uint32_t cap)
{
    d->cap = cap;
    d->used = 0;
    d->slot_off = staging_calloc(cap, 4);
    d->slot_len = staging_calloc(cap, 4);
}

static void
dedup_free(struct cfgstore_dedup* d)
{
    staging_free(d->slot_off, (size_t)d->cap * 4);
    staging_free(d->slot_len, (size_t)d->cap * 4);
    memset(d, 0, sizeof(*d));
}

static void dedup_grow(
    struct cfgstore_dedup* d,
    const struct cfgstore_vec* v);

/* The offset of `bytes` in `v`, appended (aligned to `align`) when new. */
static uint32_t
dedup_put(
    struct cfgstore_dedup* d,
    struct cfgstore_vec* v,
    const void* bytes,
    uint32_t n,
    uint32_t align,
    uint32_t* seen_new)
{
    uint32_t h, i, at;
    if( (d->used + 1) * 2 > d->cap )
        dedup_grow(d, v);
    h = fnv1a(bytes, n, 2166136261u);
    i = h & (d->cap - 1);
    while( d->slot_off[i] )
    {
        if( d->slot_len[i] == n && memcmp(v->data + d->slot_off[i] - 1, bytes, n) == 0 )
            return d->slot_off[i] - 1;
        i = (i + 1) & (d->cap - 1);
    }
    vec_align(v, align);
    at = vec_put(v, bytes, n);
    d->slot_off[i] = at + 1;
    d->slot_len[i] = n;
    d->used++;
    if( seen_new )
        (*seen_new)++;
    return at;
}

static void
dedup_grow(
    struct cfgstore_dedup* d,
    const struct cfgstore_vec* v)
{
    struct cfgstore_dedup bigger;
    dedup_init(&bigger, d->cap * 2);
    for( uint32_t k = 0; k < d->cap; k++ )
    {
        uint32_t off = d->slot_off[k], i;
        if( !off )
            continue;
        i = fnv1a(v->data + off - 1, d->slot_len[k], 2166136261u) & (bigger.cap - 1);
        while( bigger.slot_off[i] )
            i = (i + 1) & (bigger.cap - 1);
        bigger.slot_off[i] = off;
        bigger.slot_len[i] = d->slot_len[k];
    }
    bigger.used = d->used;
    dedup_free(d);
    *d = bigger;
}

/* ------------------------------------------------------------- builder --- */

enum cfgstore_phase
{
    PHASE_PARAM,
    PHASE_OBJ,
    PHASE_OBJ_FINISH,
    PHASE_NPC,
    PHASE_LOC,
    PHASE_STRUCT,
    PHASE_ENUM,
    PHASE_INV,
    PHASE_MAPELEMENT,
    PHASE_DBTABLE,
    PHASE_DBROW,
    PHASE_DBROW_FINISH,
    PHASE_DBINDEX,
    PHASE_DONE,
};

/* The pieces of PHASE_DBROW_FINISH, each done in bounded steps
 * (dbrow_finish_step). */
enum cfgstore_dbfin
{
    DBFIN_BEGIN,   /* bucket bases per table */
    DBFIN_COUNT,   /* cells per (table, column) bucket */
    DBFIN_PREFIX,  /* bucket starts */
    DBFIN_SCATTER, /* cells into bucket order */
    DBFIN_TABLES,  /* each table's columns, in table order */
    DBFIN_DONE,
};

/* An obj as decoded, before templates: what the store keeps of it. */
struct obj_stage
{
    uint32_t name;
    uint32_t desc;
    uint32_t params;
    uint32_t subop_first; /* into builder->subops */
    uint16_t subop_count;
    uint16_t iopset;      /* the five inventory ops, as their set's index */
    uint16_t opset;       /* the five ground ops */
    uint8_t present;
    uint8_t members;
    uint8_t tradeable;
    uint8_t ge;           /* opcode 65: sellable and buyable */
    uint8_t stack;
    uint8_t done;         /* 0, 1 = in progress, 2 = templates applied */
    int32_t cost;
    int32_t cert_link, cert_template;
    int32_t placeholder_link, placeholder_template;
    int32_t bought_link, bought_template;
    /* Held at the store's widths: build_obj asserts every value fits. */
    int8_t shiftclick;
    int8_t wearpos[3];
    int16_t category, weight;
    int16_t xan2d, yan2d, zan2d, offset_x2d, offset_y2d;
    uint16_t zoom2d;
    uint8_t has_count; /* count variants: written to the store as decoded */
};

struct subop_stage
{
    uint32_t key; /* (op << 5) | sub, the obj id added at finish */
    uint32_t ref;
};

struct db_col_stage
{
    uint32_t types;     /* db section offset of the types, 0 = none yet */
    int32_t type_count;
    uint32_t default_block;
};

struct db_table_stage
{
    int present;        /* the table's own record was in group 39 */
    uint32_t row_count;
    int32_t column_count;
    struct db_col_stage* cols;
};

struct db_cell
{
    uint32_t table, column, rank, tuple_count, value_count;
    uint32_t values; /* index into dbvals, in uint32 units */
};

struct CfgStore_Builder
{
    struct CfgStore_Input in;
    enum cfgstore_phase phase;
    int cursor;

    struct cfgstore_vec strings;
    struct cfgstore_dedup strings_dedup;
    struct cfgstore_vec longs;
    struct cfgstore_vec runs;
    struct cfgstore_dedup runs_dedup;
    struct cfgstore_vec enums;
    struct cfgstore_dedup enums_dedup;
    struct cfgstore_vec db;
    struct cfgstore_dedup types_dedup;

    struct cfgstore_vec obj_hot, obj_cold, iopsets, opsets, subop_keys, subop_values;
    struct cfgstore_dedup iopsets_dedup, opsets_dedup;
    struct cfgstore_vec countobj_keys, countobj_vals;
    struct cfgstore_vec npc, loc_bits, loc_rank, loc_params, enum_dir, struct_dir, param, inv,
        mapelement, dbtable_dir, dbrow_meta, dbindex_dir, dbcells, dbvals;
    struct db_table_stage* db_tables;
    uint32_t db_table_cap;
    /* PHASE_DBROW_FINISH's state: the piece, how far it is, the bucket base
     * of each table and the cells per bucket (then each bucket's next slot),
     * the cells in (table, column, rank) order, and the next sorted cell. */
    enum cfgstore_dbfin dbfin;
    uint32_t dbfin_at;
    uint32_t* dbfin_base;
    uint32_t* dbfin_bucket;
    uint32_t dbfin_buckets;
    struct db_cell* dbfin_sorted;
    uint32_t dbfin_k;

    struct obj_stage* objs;
    uint32_t obj_count;
    struct subop_stage* subops;
    uint32_t subop_len, subop_cap;

    uint32_t* loc_run_by_id; /* staging: run per loc id */

    uint32_t ref_null;   /* "null" */
    uint32_t ref_empty;  /* "" */
    uint32_t ref_take;
    uint32_t ref_drop;
    uint32_t ref_discard;
    uint32_t ref_note_examine;

    struct CfgStore_BuildStats stats;
};

static uint32_t
max_id_plus1(const struct CfgStore_Group* g)
{
    return g->count > 0 ? (uint32_t)g->ids[g->count - 1] + 1u : 0u;
}

/* A string field's ref (0 for NULL). */
static uint32_t
str_ref(
    struct CfgStore_Builder* b,
    const char* s)
{
    /* null-sentinel: NULL is ref 0 */
    if( !s )
        return 0;
    b->stats.strings_seen++;
    b->stats.strings_bytes_seen += (uint32_t)strlen(s) + 1u;
    return dedup_put(&b->strings_dedup, &b->strings, s, (uint32_t)strlen(s) + 1u, 1,
        &b->stats.strings_unique);
}

static uint32_t
long_ref(
    struct CfgStore_Builder* b,
    int64_t v)
{
    vec_align(&b->longs, 8);
    return vec_put(&b->longs, &v, 8) / 8u;
}

static const struct CfgStore_ParamType*
staged_param(
    struct CfgStore_Builder* b,
    int32_t id)
{
    uint32_t n = max_id_plus1(&b->in.params);
    return (const struct CfgStore_ParamType*)b->param.data + ((uint32_t)id < n ? (uint32_t)id : n);
}

/* A record's params as a run in the run section (0 when it has none). The
 * value cell is typed by the param's ParamType; a value of another kind is
 * one the reference's typed getter refuses, so it is left out and counted. */
static uint32_t
params_run(
    struct CfgStore_Builder* b,
    const struct RSCache_Params* p)
{
    uint32_t n = 0, run;
    int32_t* keys;
    uint32_t* vals;
    uint32_t* buf;
    if( p->count <= 0 )
        return 0;
    buf = staging_calloc((size_t)1 + 2u * (size_t)p->count, 4);
    keys = (int32_t*)(buf + 1);
    vals = (uint32_t*)staging_calloc((size_t)p->count, 4);
    for( int i = 0; i < p->count; i++ )
    {
        const struct CfgStore_ParamType* t = staged_param(b, p->keys[i]);
        int kind = p->kinds ? p->kinds[i] : RSCACHE_PARAM_INT;
        uint32_t v;
        int32_t key = p->keys[i];
        uint32_t at, k;
        if( (t->base == CFGSTORE_PARAM_STRING) != (kind == RSCACHE_PARAM_STRING) )
        {
            b->stats.param_kind_mismatch++;
            continue;
        }
        if( kind == RSCACHE_PARAM_STRING )
            v = str_ref(b, (const char*)p->values[i]);
        else if( t->base == CFGSTORE_PARAM_LONG )
            v = long_ref(b, kind == RSCACHE_PARAM_LONG ? *(int64_t*)p->values[i] : *(int*)p->values[i]);
        else if( kind == RSCACHE_PARAM_LONG )
            v = (uint32_t)(int32_t)*(int64_t*)p->values[i];
        else
            v = (uint32_t)*(int*)p->values[i];
        /* Insert sorted; a repeated key keeps the later value (the reference's
         * hash table put replaces). */
        for( at = 0; at < n && keys[at] < key; at++ )
            ;
        if( at < n && keys[at] == key )
        {
            vals[at] = v;
            continue;
        }
        for( k = n; k > at; k-- )
        {
            keys[k] = keys[k - 1];
            vals[k] = vals[k - 1];
        }
        keys[at] = key;
        vals[at] = v;
        n++;
    }
    if( n == 0 )
    {
        staging_free(buf, (size_t)(1 + 2 * p->count) * 4);
        staging_free(vals, (size_t)p->count * 4);
        return 0;
    }
    buf[0] = n;
    memcpy(buf + 1 + n, vals, n * 4u);
    b->stats.runs_seen++;
    run = dedup_put(&b->runs_dedup, &b->runs, buf, (1u + 2u * n) * 4u, 4, &b->stats.runs_unique);
    staging_free(buf, (size_t)(1 + 2 * p->count) * 4);
    staging_free(vals, (size_t)p->count * 4);
    return run;
}

static uint16_t id16(int32_t id);
static uint16_t set5_index(
    struct CfgStore_Builder* b,
    struct cfgstore_dedup* d,
    struct cfgstore_vec* v,
    const uint32_t refs[5],
    uint32_t* counter);

/* -------------------------------------------------------------- params --- */

static void
build_param(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.params;
    struct RSCache_Dat2ConfigParam p;
    struct CfgStore_ParamType* t = (struct CfgStore_ParamType*)b->param.data + g->ids[i];
    memset(&p, 0, sizeof(p));
    RSCache_Dat2ConfigParamInit(&p);
    RSCache_Dat2ConfigParamDecodeInplace(&p, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    t->type_char = (uint8_t)p.type;
    t->base = p.type == 's' ? CFGSTORE_PARAM_STRING
                            : ((uint8_t)p.type == 0xCF ? CFGSTORE_PARAM_LONG : CFGSTORE_PARAM_INT);
    t->autodisable = (uint8_t)(p.auto_disable != 0);
    t->default_int = p.default_int;
    if( t->base == CFGSTORE_PARAM_STRING )
        t->default_ref = str_ref(b, p.default_string);
    else if( t->base == CFGSTORE_PARAM_LONG )
        t->default_ref = long_ref(b, p.default_long);
    RSCache_Dat2ConfigParamFreeInplace(&p);
}

/* ----------------------------------------------------------------- obj --- */

static void
obj_stage_default(
    struct CfgStore_Builder* b,
    struct obj_stage* o)
{
    memset(o, 0, sizeof(*o));
    o->name = b->ref_null;
    o->desc = b->ref_null;
    o->cost = 1;
    o->tradeable = 0; /* a missing file: field5105 false */
    o->cert_link = o->cert_template = -1;
    o->placeholder_link = o->placeholder_template = -1;
    o->bought_link = o->bought_template = -1;
    o->shiftclick = -2;
    o->category = -1;
    o->wearpos[0] = o->wearpos[1] = o->wearpos[2] = -1;
    o->zoom2d = 2000;
    o->iopset = 0; /* index 0 of each set table is the default set */
    o->opset = 0;
    o->done = 2;
}

static void
build_obj(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.obj;
    struct RSCache_Dat2ConfigObj* r;
    struct obj_stage* o = &b->objs[g->ids[i]];

    r = RSCache_Dat2ConfigObjNewDecodeProfile(b->in.profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    assert(r);
    o->present = 1;
    o->done = 0;
    o->name = str_ref(b, r->name);
    o->desc = r->examine ? str_ref(b, r->examine) : b->ref_null;
    o->params = params_run(b, &r->params);
    o->members = r->is_members;
    o->tradeable = r->tradeable;
    o->ge = r->ge_tradeable;
    o->stack = (uint8_t)r->stacking_behaviour;
    o->cost = r->cost;
    o->cert_link = r->noted_id;
    o->cert_template = r->noted_template;
    o->placeholder_link = r->placeholder_id;
    o->placeholder_template = r->placeholder_template_id;
    o->bought_link = r->bought_id;
    o->bought_template = r->bought_template_id;
    /* The store keeps these narrow; a value that does not fit is a cache
     * this layout was not measured for. */
    assert(r->shift_click_drop_index >= -128 && r->shift_click_drop_index <= 127);
    assert(r->category >= -1 && r->category <= 32767 && "cfgstore: an obj category past int16");
    assert(r->wearpos_1 >= -1 && r->wearpos_1 <= 127 && r->wearpos_2 >= -1 && r->wearpos_2 <= 127 &&
           r->wearpos_3 >= -1 && r->wearpos_3 <= 127);
    assert(r->xan2d >= -32768 && r->xan2d <= 32767 && r->yan2d >= -32768 && r->yan2d <= 32767 &&
           r->zan2d >= -32768 && r->zan2d <= 32767 && r->zoom2d >= 0 && r->zoom2d <= 65535);
    o->shiftclick = (int8_t)r->shift_click_drop_index;
    o->category = (int16_t)r->category;
    /* Opcode 75's weight is zeroed for an obj that stacks (class411.java:713). */
    o->weight = r->stacking_behaviour == 1 ? 0 : r->weight;
    o->wearpos[0] = r->wearpos_1;
    o->wearpos[1] = r->wearpos_2;
    o->wearpos[2] = r->wearpos_3;
    o->xan2d = r->xan2d;
    o->yan2d = r->yan2d;
    o->zan2d = r->zan2d;
    o->zoom2d = r->zoom2d;
    o->offset_x2d = r->offset_x2d;
    o->offset_y2d = r->offset_y2d;
    /* Count variants go straight to their list: ids arrive ascending, and
     * no template copies them. */
    for( int k = 0; k < 10; k++ )
        o->has_count |= r->count_obj[k] > 0;
    if( o->has_count )
    {
        struct
        {
            int32_t co[10];
            uint16_t obj[10];
        } rec;
        memset(&rec, 0, sizeof(rec));
        for( int k = 0; k < 10; k++ )
        {
            rec.co[k] = r->count_co[k];
            rec.obj[k] = r->count_obj[k] > 0 ? id16(r->count_obj[k]) : 0;
        }
        vec_put_u32(&b->countobj_keys, (uint32_t)g->ids[i]);
        vec_put(&b->countobj_vals, &rec, sizeof(rec));
    }
    if( r->entity_ops.cond_ops_count > 0 || r->entity_ops.cond_sub_ops_count > 0 )
        b->stats.obj_cond_ops++;
    {
        uint32_t ops[5] = { 0 }, iops[5] = { 0 };
        for( int k = 0; k < 5; k++ )
        {
            /* Ground ops: index 2 is "Take" unless stated; an op spelled
             * "hidden" is absent (rscache keeps its spelling aside). */
            if( r->actions[k] )
                ops[k] = str_ref(b, r->actions[k]);
            else if( !r->hidden_actions[k] && k == 2 )
                ops[k] = b->ref_take;
            /* Inventory ops: index 4 is "Drop" unless stated; no hidden rule. */
            if( r->if_actions[k] )
                iops[k] = str_ref(b, r->if_actions[k]);
            else if( k == 4 )
                iops[k] = b->ref_drop;
        }
        o->opset = set5_index(b, &b->opsets_dedup, &b->opsets, ops, &b->stats.opsets);
        o->iopset = set5_index(b, &b->iopsets_dedup, &b->iopsets, iops, &b->stats.iopsets);
    }
    o->subop_first = b->subop_len;
    for( int k = 0; k < 5; k++ )
    {
        if( !r->sub_actions[k] )
            continue;
        for( int sub = 0; sub < 20; sub++ )
        {
            if( !r->sub_actions[k][sub] )
                continue;
            if( b->subop_len == b->subop_cap )
            {
                uint32_t cap = b->subop_cap ? b->subop_cap * 2 : 256;
                struct subop_stage* more = staging_calloc(cap, sizeof(*more));
                if( b->subop_len )
                    memcpy(more, b->subops, b->subop_len * sizeof(*more));
                staging_free(b->subops, (size_t)b->subop_cap * sizeof(*more));
                b->subops = more;
                b->subop_cap = cap;
            }
            b->subops[b->subop_len].key = ((uint32_t)k << 5) | (uint32_t)sub;
            b->subops[b->subop_len].ref = str_ref(b, r->sub_actions[k][sub]);
            b->subop_len++;
        }
    }
    o->subop_count = (uint16_t)(b->subop_len - o->subop_first);
    RSCache_Dat2ConfigObjFree(r);
}

static struct obj_stage*
obj_at(
    struct CfgStore_Builder* b,
    int32_t id)
{
    return &b->objs[(uint32_t)id < b->obj_count ? (uint32_t)id : b->obj_count];
}

/* The reference's post-decode (class411.java:716-796): a note, a bought
 * form and a placeholder take fields from their link (and pose from their
 * template), each of which has had its own post-decode first. */
static void
obj_apply_templates(
    struct CfgStore_Builder* b,
    int32_t id)
{
    struct obj_stage* o = obj_at(b, id);
    struct obj_stage* tmpl;
    struct obj_stage* link;
    int32_t template_id;
    if( o->done == 2 )
        return;
    assert(o->done == 0 && "cfgstore: an obj template cycle");
    o->done = 1;
    template_id = o->cert_template != -1     ? o->cert_template
                  : o->bought_template != -1 ? o->bought_template
                                             : o->placeholder_template;
    if( template_id == -1 && o->cert_template == -1 && o->bought_template == -1 &&
        o->placeholder_template == -1 )
    {
        o->done = 2;
        return;
    }
    /* The reference resolves the template and the link of whichever kind the
     * record states; a record stating none of the three skips all of this. */
    if( o->cert_template != -1 )
    {
        obj_apply_templates(b, o->cert_template);
        obj_apply_templates(b, o->cert_link);
        tmpl = obj_at(b, o->cert_template);
        link = obj_at(b, o->cert_link);
    }
    else if( o->bought_template != -1 )
    {
        obj_apply_templates(b, o->bought_template);
        obj_apply_templates(b, o->bought_link);
        tmpl = obj_at(b, o->bought_template);
        link = obj_at(b, o->bought_link);
    }
    else
    {
        obj_apply_templates(b, o->placeholder_template);
        obj_apply_templates(b, o->placeholder_link);
        tmpl = obj_at(b, o->placeholder_template);
        link = obj_at(b, o->placeholder_link);
    }
    o->zoom2d = tmpl->zoom2d;
    o->xan2d = tmpl->xan2d;
    o->yan2d = tmpl->yan2d;
    o->zan2d = tmpl->zan2d;
    o->offset_x2d = tmpl->offset_x2d;
    o->offset_y2d = tmpl->offset_y2d;
    if( o->cert_template != -1 )
    {
        o->name = link->name;
        o->desc = b->ref_note_examine;
        o->members = link->members;
        o->cost = link->cost;
        o->tradeable = link->tradeable;
        o->stack = 1;
    }
    if( o->bought_template != -1 )
    {
        o->name = link->name;
        o->desc = link->desc;
        o->members = link->members;
        o->stack = link->stack;
        o->category = link->category;
        o->wearpos[0] = link->wearpos[0];
        o->wearpos[1] = link->wearpos[1];
        o->wearpos[2] = link->wearpos[2];
        o->weight = link->weight;
        o->opset = link->opset;
        {
            uint32_t iops[5];
            memcpy(iops, b->iopsets.data + 20u * link->iopset, sizeof(iops));
            iops[4] = b->ref_discard;
            o->iopset = set5_index(b, &b->iopsets_dedup, &b->iopsets, iops, &b->stats.iopsets);
        }
        /* Sub-ops 0..3 come from the link (index 4 is dropped). */
        o->subop_first = link->subop_first;
        o->subop_count = link->subop_count;
        o->cost = 0;
        o->tradeable = 0;
        o->ge = 0;
    }
    if( o->placeholder_template != -1 )
    {
        o->stack = tmpl->stack;
        o->category = tmpl->category;
        o->name = link->name;
        o->desc = link->desc;
        o->cost = 0;
        o->members = 0;
        o->tradeable = 0;
        o->ge = 0;
    }
    o->done = 2;
}

static int
subop_cmp(
    const void* a,
    const void* c)
{
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)c;
    return x < y ? -1 : x > y;
}

static uint16_t
set5_index(
    struct CfgStore_Builder* b,
    struct cfgstore_dedup* d,
    struct cfgstore_vec* v,
    const uint32_t refs[5],
    uint32_t* counter)
{
    uint32_t at = dedup_put(d, v, refs, 20, 4, counter);
    assert(at / 20u < 0xFFFFu);
    (void)b;
    return (uint16_t)(at / 20u);
}

static uint16_t
id16(int32_t id)
{
    if( id < 0 )
        return CFGSTORE_ID16_NONE;
    assert(id < (int32_t)CFGSTORE_ID16_NONE && "cfgstore: an obj link past the 16-bit layout");
    return (uint16_t)id;
}

static void
obj_finish(struct CfgStore_Builder* b)
{
    uint32_t n = b->obj_count;
    struct CfgStore_ObjHot* hot;
    struct CfgStore_ObjCold* cold;
    uint32_t* keys;
    uint32_t* vals;
    uint32_t subop_total = 0;


    for( uint32_t id = 0; id < n; id++ )
        obj_apply_templates(b, (int32_t)id);

    vec_reserve(&b->obj_hot, (n + 1) * sizeof(*hot));
    vec_reserve(&b->obj_cold, (n + 1) * sizeof(*cold));
    b->obj_hot.len = (n + 1) * sizeof(*hot);
    b->obj_cold.len = (n + 1) * sizeof(*cold);
    hot = (struct CfgStore_ObjHot*)b->obj_hot.data;
    cold = (struct CfgStore_ObjCold*)b->obj_cold.data;

    for( uint32_t id = 0; id <= n; id++ )
    {
        struct obj_stage* o = &b->objs[id];
        uint16_t flags = (uint16_t)(o->stack & CFGSTORE_OBJ_STACK_MASK);
        int has_count = 0;
        if( o->members )
            flags |= CFGSTORE_OBJ_MEMBERS;
        if( o->tradeable )
            flags |= CFGSTORE_OBJ_TRADEABLE;
        if( o->ge )
            flags |= CFGSTORE_OBJ_GE_SELLABLE | CFGSTORE_OBJ_GE_BUYABLE;
        if( o->cert_template != -1 )
            flags |= CFGSTORE_OBJ_CERT_TEMPLATE;
        if( o->placeholder_template != -1 )
            flags |= CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE;
        if( o->bought_template != -1 )
            flags |= CFGSTORE_OBJ_BOUGHT_TEMPLATE;
        if( o->present )
            flags |= CFGSTORE_OBJ_PRESENT;
        for( int k = 0; k < o->subop_count; k++ )
        {
            uint32_t op = b->subops[o->subop_first + k].key >> 5;
            /* A bought form keeps sub-ops 0..3 of its link only. */
            if( o->bought_template != -1 && op == 4 )
                continue;
            flags |= CFGSTORE_OBJ_HAS_SUBOPS;
            subop_total++;
        }
        has_count = o->has_count;
        if( has_count && id < n )
            flags |= CFGSTORE_OBJ_HAS_COUNTOBJ;
        hot[id].name = o->name;
        hot[id].params = o->params;
        hot[id].cost = o->cost;
        hot[id].iopset = o->iopset;
        hot[id].flags = flags;
        hot[id].cert_link = id16(o->cert_link);
        hot[id].placeholder_link = id16(o->placeholder_link);
        hot = (struct CfgStore_ObjHot*)b->obj_hot.data;

        cold[id].desc = o->desc;
        cold[id].opset = o->opset;
        cold[id].shiftclick = o->shiftclick;
        for( int k = 0; k < 3; k++ )
            cold[id].wearpos[k] = (int8_t)o->wearpos[k];
        cold[id].category = (int16_t)o->category;
        cold[id].weight = (int16_t)o->weight;
        cold[id].xan2d = (int16_t)o->xan2d;
        cold[id].yan2d = (int16_t)o->yan2d;
        cold[id].zan2d = (int16_t)o->zan2d;
        cold[id].zoom2d = (uint16_t)o->zoom2d;
        cold[id].offset_x2d = (int16_t)o->offset_x2d;
        cold[id].offset_y2d = (int16_t)o->offset_y2d;
        cold = (struct CfgStore_ObjCold*)b->obj_cold.data;
    }

    /* Sub-ops: one ascending list keyed (obj, op, sub). */
    keys = staging_calloc(subop_total ? subop_total : 1, 4);
    {
        uint32_t m = 0;
        for( uint32_t id = 0; id < n; id++ )
        {
            struct obj_stage* o = &b->objs[id];
            for( int k = 0; k < o->subop_count; k++ )
            {
                struct subop_stage* sop = &b->subops[o->subop_first + k];
                if( o->bought_template != -1 && (sop->key >> 5) == 4 )
                    continue;
                keys[m++] = (id << 8) | sop->key;
            }
        }
        assert(m == subop_total);
    }
    /* Pair each key with its ref through a parallel sort of (key, ref). */
    {
        uint32_t* pairs = staging_calloc((size_t)subop_total * 2 + 2, 4);
        uint32_t m = 0;
        for( uint32_t id = 0; id < n; id++ )
        {
            struct obj_stage* o = &b->objs[id];
            for( int k = 0; k < o->subop_count; k++ )
            {
                struct subop_stage* sop = &b->subops[o->subop_first + k];
                if( o->bought_template != -1 && (sop->key >> 5) == 4 )
                    continue;
                pairs[2 * m] = (id << 8) | sop->key;
                pairs[2 * m + 1] = sop->ref;
                m++;
            }
        }
        qsort(pairs, subop_total, 8, subop_cmp);
        vals = staging_calloc(subop_total ? subop_total : 1, 4);
        for( uint32_t k = 0; k < subop_total; k++ )
        {
            keys[k] = pairs[2 * k];
            vals[k] = pairs[2 * k + 1];
        }
        staging_free(pairs, ((size_t)subop_total * 2 + 2) * 4);
    }
    vec_put(&b->subop_keys, keys, subop_total * 4u);
    vec_put(&b->subop_values, vals, subop_total * 4u);
    staging_free(keys, (size_t)(subop_total ? subop_total : 1) * 4);
    staging_free(vals, (size_t)(subop_total ? subop_total : 1) * 4);

    staging_free(b->objs, ((size_t)b->obj_count + 1) * sizeof(*b->objs));
    b->objs = NULL;
    staging_free(b->subops, (size_t)b->subop_cap * sizeof(*b->subops));
    b->subops = NULL;
    b->subop_cap = 0;
}

/* ----------------------------------------------------------------- npc --- */

static void
build_npc(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.npc;
    struct RSCache_Dat2ConfigNpc* r =
        RSCache_Dat2ConfigNpcNewDecodeProfile(b->in.profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    struct CfgStore_Npc* n;
    assert(r);
    n = (struct CfgStore_Npc*)b->npc.data + g->ids[i];
    n->name = str_ref(b, r->name);
    n->params = params_run(b, &r->params);
    n->combat_level = r->combat_level;
    RSCache_Dat2ConfigNpcFree(r);
}

/* ----------------------------------------------------------------- loc --- */

static void
build_loc(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.loc;
    struct RSCache_Dat2ConfigLoc* r =
        RSCache_Dat2ConfigLocNewDecodeProfile(b->in.profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    assert(r);
    b->loc_run_by_id[g->ids[i]] = params_run(b, &r->params);
    RSCache_Dat2ConfigLocFree(r);
}

static void
loc_finish(struct CfgStore_Builder* b)
{
    uint32_t n = max_id_plus1(&b->in.loc);
    uint32_t words = (n + 63) / 64, present = 0;
    uint64_t* bits;
    uint32_t* rank;
    vec_reserve(&b->loc_bits, words * 8 + 8);
    vec_reserve(&b->loc_rank, words * 4 + 4);
    b->loc_bits.len = words * 8;
    b->loc_rank.len = words * 4;
    bits = (uint64_t*)b->loc_bits.data;
    rank = (uint32_t*)b->loc_rank.data;
    for( uint32_t w = 0; w < words; w++ )
    {
        rank[w] = present;
        for( uint32_t k = 0; k < 64 && w * 64 + k < n; k++ )
        {
            uint32_t run = b->loc_run_by_id[w * 64 + k];
            if( !run )
                continue;
            bits[w] |= (uint64_t)1 << k;
            vec_put_u32(&b->loc_params, run);
            present++;
            bits = (uint64_t*)b->loc_bits.data;
        }
    }
    staging_free(b->loc_run_by_id, ((size_t)n + 1) * 4);
    b->loc_run_by_id = NULL;
}

/* -------------------------------------------------------------- struct --- */

static void
build_struct(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.structs;
    struct RSCache_Dat2ConfigStruct r;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigStructDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    ((uint32_t*)b->struct_dir.data)[g->ids[i]] = params_run(b, &r.params);
    RSCache_Dat2ConfigStructFreeInplace(&r);
}

/* ---------------------------------------------------------------- enum --- */

static int
key_cmp(
    const void* a,
    const void* c)
{
    int64_t x = ((const int64_t*)a)[0], y = ((const int64_t*)c)[0];
    return x < y ? -1 : x > y;
}

/* One enum record, built in `rec` (staging) and deduplicated into the enum
 * section. */
static uint32_t
enum_record(
    struct CfgStore_Builder* b,
    const struct RSCache_Dat2ConfigEnum* e)
{
    struct CfgStore_Enum h;
    int32_t count = e->count;
    int string_out = e->string_values != NULL || e->output_is_string;
    int long_out = e->long_values != NULL;
    int64_t* pairs; /* (key, original index) sorted by key then index */
    uint32_t distinct = 0, words, at;
    int32_t min_key = 0, max_key = 0;
    int ascending = 1;
    uint32_t* buf;
    uint32_t buf_words;

    memset(&h, 0, sizeof(h));
    h.input_type = (uint8_t)e->input_type;
    h.output_type = (uint8_t)e->output_type;
    h.count = count;
    h.flags = (uint8_t)((string_out ? CFGSTORE_ENUM_STRING_OUT : 0) | (long_out ? CFGSTORE_ENUM_LONG_OUT : 0));
    h.default_string = e->default_string ? str_ref(b, e->default_string) : b->ref_null;
    h.default_value = string_out ? h.default_string
                      : long_out ? long_ref(b, e->default_long)
                                 : (uint32_t)e->default_int;

    pairs = staging_calloc((size_t)(count ? count : 1) * 2, 8);
    for( int32_t i = 0; i < count; i++ )
    {
        pairs[2 * i] = e->keys[i];
        pairs[2 * i + 1] = i;
        if( i > 0 && e->keys[i] <= e->keys[i - 1] )
            ascending = 0;
    }
    qsort(pairs, (size_t)count, 16, key_cmp);
    /* Stable for equal keys: qsort is not, so order equal keys by index. */
    for( int32_t i = 1; i < count; i++ )
    {
        int32_t j = i;
        while( j > 0 && pairs[2 * j] == pairs[2 * (j - 1)] && pairs[2 * j + 1] < pairs[2 * (j - 1) + 1] )
        {
            int64_t k0 = pairs[2 * j], k1 = pairs[2 * j + 1];
            pairs[2 * j] = pairs[2 * (j - 1)];
            pairs[2 * j + 1] = pairs[2 * (j - 1) + 1];
            pairs[2 * (j - 1)] = k0;
            pairs[2 * (j - 1) + 1] = k1;
            j--;
        }
    }
    for( int32_t i = 0; i < count; i++ )
        if( i == 0 || pairs[2 * i] != pairs[2 * (i - 1)] )
            distinct++;
    if( count )
    {
        min_key = (int32_t)pairs[0];
        max_key = (int32_t)pairs[2 * (count - 1)];
    }

    /* DIRECT when the key span costs no more than the sorted keys and values
     * (4 bytes a slot against 8 an entry): both denser and one load. */
    if( count && (uint64_t)((int64_t)max_key - min_key + 1) <= 2u * (uint64_t)distinct )
    {
        h.layout = CFGSTORE_ENUM_DIRECT;
        h.min_key = min_key;
        h.span = (uint32_t)((int64_t)max_key - min_key + 1);
        words = h.span;
        b->stats.enums_direct++;
    }
    else
    {
        h.layout = CFGSTORE_ENUM_SORTED;
        h.span = distinct;
        words = 2u * distinct;
        b->stats.enums_sorted++;
    }
    /* Keys in cache order, for ENUM_GETINPUTS, unless SORTED keys already are. */
    if( count && !(h.layout == CFGSTORE_ENUM_SORTED && ascending) )
        words += (uint32_t)count;
    buf_words = (uint32_t)(sizeof(h) / 4) + words;
    buf = staging_calloc(buf_words, 4);
    {
        uint32_t* data = buf + sizeof(h) / 4;
        uint32_t k = 0;
        if( h.layout == CFGSTORE_ENUM_DIRECT )
            for( uint32_t s = 0; s < h.span; s++ )
                data[s] = h.default_value;
        for( int32_t i = 0; i < count; i++ )
        {
            int32_t idx = (int32_t)pairs[2 * i + 1];
            uint32_t v;
            if( i > 0 && pairs[2 * i] == pairs[2 * (i - 1)] )
                continue; /* the first in cache order wins, as the reference's scan */
            if( string_out )
                v = e->string_values ? str_ref(b, e->string_values[idx]) : 0;
            else if( long_out )
                v = long_ref(b, e->long_values[idx]);
            else
                v = (uint32_t)(e->int_values ? e->int_values[idx] : 0);
            if( h.layout == CFGSTORE_ENUM_DIRECT )
                data[(uint32_t)((int32_t)pairs[2 * i] - min_key)] = v;
            else
            {
                ((int32_t*)data)[k] = (int32_t)pairs[2 * i];
                data[distinct + k] = v;
                k++;
            }
        }
        if( count && !(h.layout == CFGSTORE_ENUM_SORTED && ascending) )
        {
            uint32_t base = h.layout == CFGSTORE_ENUM_DIRECT ? h.span : 2u * distinct;
            /* `order` is patched below once the record's offset is known: a
             * position inside the record, relative to the enum section. */
            for( int32_t i = 0; i < count; i++ )
                ((int32_t*)data)[base + (uint32_t)i] = e->keys[i];
            h.order = (uint32_t)sizeof(h) + base * 4u; /* relative to the record */
        }
    }
    memcpy(buf, &h, sizeof(h));
    at = dedup_put(&b->enums_dedup, &b->enums, buf, buf_words * 4u, 4, &b->stats.enum_records_unique);
    staging_free(buf, (size_t)buf_words * 4);
    staging_free(pairs, (size_t)(count ? count : 1) * 16);
    return at;
}

static void
build_enum(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.enums;
    struct RSCache_Dat2ConfigEnum e;
    memset(&e, 0, sizeof(e));
    e.id = g->ids[i];
    RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    ((uint32_t*)b->enum_dir.data)[g->ids[i]] = enum_record(b, &e);
    RSCache_Dat2ConfigEnumFreeInplace(&e);
}

/* ------------------------------------------------------- inv, mapelement --- */

static void
build_inv(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.inv;
    struct RSCache_Dat2ConfigInv r;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigInvDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    assert(r.size >= 0 && r.size <= 0xFFFF);
    ((uint16_t*)b->inv.data)[g->ids[i]] = (uint16_t)r.size;
    RSCache_Dat2ConfigInvFreeInplace(&r);
}

static void
build_mapelement(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.mapelement;
    struct RSCache_MapElement r;
    struct CfgStore_MapElement* m = (struct CfgStore_MapElement*)b->mapelement.data + g->ids[i];
    memset(&r, 0, sizeof(r));
    RSCache_MapElementInit(&r);
    RSCache_MapElementDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    m->text = str_ref(b, r.name);
    m->sprite = r.sprite_id;
    m->category = r.category;
    m->text_size = r.text_size;
    RSCache_MapElementFreeInplace(&r);
}

/* ------------------------------------------------------------------ db --- */

/*
 * Db rows are stored by column, per table: a row is (table, rank within its
 * table), and each column of a table is one of
 *  - FIXED: every row that states it holds exactly one tuple (752 + 50 of the
 *    954 stated columns in this cache): a presence bitmap over the table's
 *    rows and values[rows * type_count] beside it, no header per cell;
 *  - BLOCKS: rows that hold several tuples: an offset per row to a block
 *    {tuple_count, values}.
 * The column's types are the table's, once, not a tag per value.
 */

static uint32_t
db_types(
    struct CfgStore_Builder* b,
    const int* types,
    int n)
{
    if( n <= 0 )
        return 0;
    return dedup_put(&b->types_dedup, &b->db, types, (uint32_t)n * 4u, 4, NULL);
}

static uint32_t
db_values_of(
    struct CfgStore_Builder* b,
    const struct RSCache_DbColumn* c)
{
    uint32_t total = (uint32_t)(c->tuple_count * c->type_count);
    uint32_t at = b->dbvals.len / 4u;
    for( uint32_t k = 0; k < total; k++ )
        vec_put_u32(&b->dbvals,
            c->values[k].is_string ? str_ref(b, c->values[k].string_value) : (uint32_t)c->values[k].int_value);
    return at;
}

static struct db_table_stage*
db_table_stage(
    struct CfgStore_Builder* b,
    int32_t table_id,
    int32_t need_columns)
{
    struct db_table_stage* t;
    assert(table_id >= 0 && (uint32_t)table_id < b->db_table_cap);
    t = &b->db_tables[table_id];
    if( need_columns > t->column_count )
    {
        struct db_col_stage* more = staging_calloc((size_t)need_columns, sizeof(*more));
        if( t->column_count )
            memcpy(more, t->cols, (size_t)t->column_count * sizeof(*more));
        staging_free(t->cols, (size_t)t->column_count * sizeof(*more));
        t->cols = more;
        t->column_count = need_columns;
    }
    return t;
}

static void
build_dbtable(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.dbtable;
    struct RSCache_Dat2ConfigDbTable r;
    struct db_table_stage* t;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigDbTableDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    t = db_table_stage(b, g->ids[i], r.column_count);
    t->present = 1;
    for( int c = 0; c < r.column_count; c++ )
    {
        const struct RSCache_DbColumn* col = &r.columns[c];
        if( !col->present )
            continue;
        t->cols[c].types = db_types(b, col->types, col->type_count);
        t->cols[c].type_count = col->type_count;
        if( col->tuple_count > 0 && col->values )
        {
            /* The default block: tuple_count, then the values. */
            uint32_t total = (uint32_t)(col->tuple_count * col->type_count);
            uint32_t* vals = staging_calloc(total ? total : 1, 4);
            for( uint32_t k = 0; k < total; k++ )
                vals[k] = col->values[k].is_string ? str_ref(b, col->values[k].string_value)
                                                   : (uint32_t)col->values[k].int_value;
            vec_align(&b->db, 4);
            t->cols[c].default_block = vec_put_u32(&b->db, (uint32_t)col->tuple_count);
            vec_put(&b->db, vals, total * 4u);
            staging_free(vals, (size_t)(total ? total : 1) * 4);
        }
    }
    RSCache_Dat2ConfigDbTableFreeInplace(&r);
}

static void
build_dbrow(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.dbrow;
    struct RSCache_Dat2ConfigDbRow r;
    uint32_t* meta = (uint32_t*)b->dbrow_meta.data;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigDbRowDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    if( r.table_id >= 0 )
    {
        struct db_table_stage* t = db_table_stage(b, r.table_id, r.column_count);
        uint32_t rank = t->row_count++;
        assert(rank < 0xFFFFu && (uint32_t)r.table_id < 0xFFFFu);
        meta[g->ids[i]] = ((uint32_t)r.table_id << 16) | rank;
        for( int c = 0; c < r.column_count; c++ )
        {
            const struct RSCache_DbColumn* col = &r.columns[c];
            struct db_cell cell;
            if( !col->present )
                continue;
            if( !t->cols[c].types && col->type_count > 0 )
            {
                t->cols[c].types = db_types(b, col->types, col->type_count);
                t->cols[c].type_count = col->type_count;
            }
            if( col->type_count != t->cols[c].type_count ||
                (col->type_count > 0 &&
                    memcmp(b->db.data + t->cols[c].types, col->types, (size_t)col->type_count * 4) != 0) )
                b->stats.db_type_mismatch++;
            memset(&cell, 0, sizeof(cell));
            cell.table = (uint32_t)r.table_id;
            cell.column = (uint32_t)c;
            cell.rank = rank;
            cell.tuple_count = (uint32_t)col->tuple_count;
            cell.value_count = (uint32_t)(col->tuple_count * col->type_count);
            cell.values = db_values_of(b, col);
            vec_put(&b->dbcells, &cell, sizeof(cell));
        }
    }
    else
        meta[g->ids[i]] = CFGSTORE_DBROW_TABLELESS;
    RSCache_Dat2ConfigDbRowFreeInplace(&r);
}

/* One table's column blocks and descriptor, from the sorted cells at
 * b->dbfin_k on: what the finish writes for table `tid`, in table order. */
static void
dbrow_finish_table(
    struct CfgStore_Builder* b,
    uint32_t tid)
{
    struct db_cell* cells = b->dbfin_sorted;
    uint32_t ncells = b->dbcells.len / (uint32_t)sizeof(struct db_cell);
    const uint32_t* vals = (const uint32_t*)b->dbvals.data;
    uint32_t k = b->dbfin_k;
    {
        struct db_table_stage* t = &b->db_tables[tid];
        struct CfgStore_DbColumn* descs;
        uint32_t at;
        if( !t->present && t->row_count == 0 )
            return;
        descs = staging_calloc((size_t)(t->column_count ? t->column_count : 1), sizeof(*descs));
        for( int32_t c = 0; c < t->column_count; c++ )
        {
            uint32_t first = k, end, all_one = 1;
            while( k < ncells && cells[k].table == tid && cells[k].column == (uint32_t)c )
            {
                all_one &= cells[k].tuple_count == 1;
                k++;
            }
            end = k;
            descs[c].type_count = (uint8_t)t->cols[c].type_count;
            descs[c].types = t->cols[c].types;
            descs[c].default_block = t->cols[c].default_block;
            if( first == end )
            {
                descs[c].shape = CFGSTORE_DBCOL_NONE;
                continue;
            }
            vec_align(&b->db, 4);
            if( all_one )
            {
                uint32_t words = (t->row_count + 31) / 32, tc = (uint32_t)t->cols[c].type_count;
                uint32_t* data = staging_calloc((size_t)words + (size_t)t->row_count * tc + 1, 4);
                for( uint32_t e = first; e < end; e++ )
                {
                    data[cells[e].rank >> 5] |= 1u << (cells[e].rank & 31);
                    memcpy(data + words + (size_t)cells[e].rank * tc, vals + cells[e].values, (size_t)tc * 4);
                }
                descs[c].shape = CFGSTORE_DBCOL_FIXED;
                descs[c].data = vec_put(&b->db, data, (words + t->row_count * tc) * 4u);
                staging_free(data, ((size_t)words + (size_t)t->row_count * tc + 1) * 4);
                b->stats.db_columns_fixed++;
            }
            else
            {
                uint32_t* offs = staging_calloc((size_t)t->row_count + 1, 4);
                for( uint32_t e = first; e < end; e++ )
                {
                    vec_align(&b->db, 4);
                    offs[cells[e].rank] = vec_put_u32(&b->db, cells[e].tuple_count);
                    vec_put(&b->db, vals + cells[e].values, cells[e].value_count * 4u);
                }
                vec_align(&b->db, 4);
                descs[c].shape = CFGSTORE_DBCOL_BLOCKS;
                descs[c].data = vec_put(&b->db, offs, t->row_count * 4u);
                staging_free(offs, ((size_t)t->row_count + 1) * 4);
                b->stats.db_columns_blocks++;
            }
        }
        /* Cells of columns past the table's count cannot exist: the count
         * grew to every column a row named. */
        vec_align(&b->db, 4);
        at = vec_put_u32(&b->db, t->row_count);
        vec_put_u32(&b->db, (uint32_t)t->column_count);
        vec_put(&b->db, descs, (uint32_t)t->column_count * (uint32_t)sizeof(*descs));
        ((uint32_t*)b->dbtable_dir.data)[tid] = at;
        staging_free(descs, (size_t)(t->column_count ? t->column_count : 1) * sizeof(*descs));
    }
    b->dbfin_k = k;
}

/* Cells counted, placed or assembled per unit of a step's budget: a unit is
 * about one decoded record's work, as in every other phase. */
#define CFGSTORE_DBFIN_COUNT_PER_UNIT 64u
#define CFGSTORE_DBFIN_SCATTER_PER_UNIT 32u
#define CFGSTORE_DBFIN_TABLE_CELLS_PER_UNIT 16u

/*
 * The rows' cells into the db section, table by table, in steps of at most
 * `budget` units; returns the units spent (at least 1). The cells must be in
 * (table, column, rank) order. They were put in one qsort, the build's longest
 * step (5 ms of thread time natively, 26-29 ms in Chrome); a counting sort on
 * the (table, column) bucket gives the same order in bounded steps, because
 * build_dbrow appends each table's rows in rank order (rank = the table's row
 * count so far) and a row has one cell per column, so within a bucket the
 * cells already ascend by rank and the keys are unique.
 */
static int
dbrow_finish_step(
    struct CfgStore_Builder* b,
    int budget)
{
    struct db_cell const* cells = (struct db_cell const*)b->dbcells.data;
    uint32_t const ncells = b->dbcells.len / (uint32_t)sizeof(struct db_cell);
    int used = 0;

    while( used < budget && b->dbfin != DBFIN_DONE )
    {
        switch( b->dbfin )
        {
        case DBFIN_BEGIN:
        {
            uint32_t base = 0;
            b->dbfin_base = staging_calloc((size_t)b->db_table_cap + 1, 4);
            for( uint32_t tid = 0; tid < b->db_table_cap; tid++ )
            {
                b->dbfin_base[tid] = base;
                base += (uint32_t)b->db_tables[tid].column_count;
            }
            b->dbfin_base[b->db_table_cap] = base;
            b->dbfin_buckets = base;
            b->dbfin_bucket = staging_calloc((size_t)base + 1, 4);
            b->dbfin_at = 0;
            b->dbfin = DBFIN_COUNT;
            used += (int)(b->db_table_cap / CFGSTORE_DBFIN_COUNT_PER_UNIT) + 1;
            break;
        }
        case DBFIN_COUNT:
        {
            uint32_t end = b->dbfin_at + (uint32_t)(budget - used) * CFGSTORE_DBFIN_COUNT_PER_UNIT;
            if( end > ncells )
                end = ncells;
            for( uint32_t i = b->dbfin_at; i < end; i++ )
            {
                assert((int32_t)cells[i].column < b->db_tables[cells[i].table].column_count);
                b->dbfin_bucket[b->dbfin_base[cells[i].table] + cells[i].column]++;
            }
            used += (int)((end - b->dbfin_at) / CFGSTORE_DBFIN_COUNT_PER_UNIT) + 1;
            b->dbfin_at = end;
            if( end == ncells )
                b->dbfin = DBFIN_PREFIX;
            break;
        }
        case DBFIN_PREFIX:
        {
            uint32_t start = 0;
            for( uint32_t q = 0; q < b->dbfin_buckets; q++ )
            {
                uint32_t const n = b->dbfin_bucket[q];
                b->dbfin_bucket[q] = start;
                start += n;
            }
            assert(start == ncells);
            b->dbfin_sorted = staging_calloc(ncells ? ncells : 1, sizeof(struct db_cell));
            b->dbfin_at = 0;
            b->dbfin = DBFIN_SCATTER;
            used += (int)(b->dbfin_buckets / CFGSTORE_DBFIN_COUNT_PER_UNIT) + 1;
            break;
        }
        case DBFIN_SCATTER:
        {
            uint32_t end = b->dbfin_at + (uint32_t)(budget - used) * CFGSTORE_DBFIN_SCATTER_PER_UNIT;
            if( end > ncells )
                end = ncells;
            for( uint32_t i = b->dbfin_at; i < end; i++ )
            {
                uint32_t const slot = b->dbfin_bucket[b->dbfin_base[cells[i].table] + cells[i].column]++;
                /* The bucket's cell before this one is a lower rank. */
                assert(slot == 0 || b->dbfin_sorted[slot - 1].table != cells[i].table ||
                       b->dbfin_sorted[slot - 1].column != cells[i].column ||
                       b->dbfin_sorted[slot - 1].rank < cells[i].rank);
                b->dbfin_sorted[slot] = cells[i];
            }
            used += (int)((end - b->dbfin_at) / CFGSTORE_DBFIN_SCATTER_PER_UNIT) + 1;
            b->dbfin_at = end;
            if( end == ncells )
            {
                b->dbfin_at = 0;
                b->dbfin_k = 0;
                b->dbfin = DBFIN_TABLES;
            }
            break;
        }
        case DBFIN_TABLES:
        {
            uint32_t const k0 = b->dbfin_k;
            dbrow_finish_table(b, b->dbfin_at++);
            used += (int)((b->dbfin_k - k0) / CFGSTORE_DBFIN_TABLE_CELLS_PER_UNIT) + 1;
            if( b->dbfin_at == b->db_table_cap )
            {
                assert(b->dbfin_k == ncells);
                staging_free(b->dbfin_sorted, (size_t)(ncells ? ncells : 1) * sizeof(struct db_cell));
                b->dbfin_sorted = NULL;
                staging_free(b->dbfin_bucket, ((size_t)b->dbfin_buckets + 1) * 4);
                b->dbfin_bucket = NULL;
                staging_free(b->dbfin_base, ((size_t)b->db_table_cap + 1) * 4);
                b->dbfin_base = NULL;
                vec_free(&b->dbcells);
                vec_free(&b->dbvals);
                b->dbfin = DBFIN_DONE;
            }
            break;
        }
        case DBFIN_DONE:
            break;
        }
    }
    return used > 0 ? used : 1;
}

struct dbkey
{
    int64_t key;   /* int or long value; for a string, its rank */
    const char* str;
    int index;
};

static int
dbkey_cmp(
    const void* a,
    const void* c)
{
    const struct dbkey* x = (const struct dbkey*)a;
    const struct dbkey* y = (const struct dbkey*)c;
    if( x->str || y->str )
    {
        int r = strcmp(x->str ? x->str : "", y->str ? y->str : "");
        if( r )
            return r;
    }
    else if( x->key != y->key )
        return x->key < y->key ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

/* One index file: tuple_size, then per tuple an offset to
 * struct CfgStore_DbIndexTuple + keys + row starts + rows. */
static uint32_t
dbindex_file(
    struct CfgStore_Builder* b,
    const struct RSCache_DbIndexFile* f)
{
    uint32_t at, *tuple_offs = staging_calloc((size_t)(f->tuple_size ? f->tuple_size : 1), 4);
    for( int t = 0; t < f->tuple_size; t++ )
    {
        const struct RSCache_DbIndexTuple* tu = &f->tuples[t];
        struct CfgStore_DbIndexTuple h;
        struct dbkey* order = staging_calloc((size_t)(tu->entry_count ? tu->entry_count : 1), sizeof(*order));
        uint32_t rows = 0, start = 0;
        for( int e = 0; e < tu->entry_count; e++ )
        {
            order[e].index = e;
            order[e].str = tu->base_type == RSCACHE_DB_BASE_STRING ? tu->entries[e].string_value : NULL;
            if( tu->base_type == RSCACHE_DB_BASE_STRING && !order[e].str )
                order[e].str = "";
            order[e].key = tu->base_type == RSCACHE_DB_BASE_LONG ? tu->entries[e].long_value
                                                                : tu->entries[e].int_value;
            rows += (uint32_t)tu->entries[e].row_count;
        }
        qsort(order, (size_t)tu->entry_count, sizeof(*order), dbkey_cmp);
        memset(&h, 0, sizeof(h));
        h.base_type = (uint8_t)tu->base_type;
        h.entry_count = (uint32_t)tu->entry_count;
        /* String keys need their refs first: they grow the pool, not db. */
        {
            uint32_t* keys = staging_calloc((size_t)(tu->entry_count ? tu->entry_count : 1), 4);
            for( int e = 0; e < tu->entry_count; e++ )
                keys[e] = tu->base_type == RSCACHE_DB_BASE_STRING ? str_ref(b, order[e].str)
                          : tu->base_type == RSCACHE_DB_BASE_LONG ? long_ref(b, order[e].key)
                                                                  : (uint32_t)(int32_t)order[e].key;
            vec_align(&b->db, 4);
            tuple_offs[t] = vec_put(&b->db, &h, sizeof(h));
            vec_put(&b->db, keys, (uint32_t)tu->entry_count * 4u);
            staging_free(keys, (size_t)(tu->entry_count ? tu->entry_count : 1) * 4);
        }
        for( int e = 0; e < tu->entry_count; e++ )
        {
            vec_put_u32(&b->db, start);
            start += (uint32_t)tu->entries[order[e].index].row_count;
        }
        vec_put_u32(&b->db, start);
        for( int e = 0; e < tu->entry_count; e++ )
        {
            const struct RSCache_DbIndexEntry* en = &tu->entries[order[e].index];
            for( int r = 0; r < en->row_count; r++ )
            {
                /* Four bytes: a world's own rows take ids past the cache's
                 * (torirs_extras pins its skill-guide rows at 66,557..), and
                 * a release build cut them to 16 bits without a word. */
                assert(en->row_ids[r] >= 0);
                vec_put_u32(&b->db, (uint32_t)en->row_ids[r]);
            }
        }
        (void)rows;
        staging_free(order, (size_t)(tu->entry_count ? tu->entry_count : 1) * sizeof(*order));
    }
    vec_align(&b->db, 4);
    at = vec_put_u32(&b->db, (uint32_t)f->tuple_size);
    vec_put(&b->db, tuple_offs, (uint32_t)f->tuple_size * 4u);
    staging_free(tuple_offs, (size_t)(f->tuple_size ? f->tuple_size : 1) * 4);
    return at;
}

static void
build_dbindex(
    struct CfgStore_Builder* b,
    int i)
{
    const struct CfgStore_Group* g = &b->in.dbindex[i];
    uint32_t nfiles = max_id_plus1(g), at;
    uint32_t* files = staging_calloc(nfiles ? nfiles : 1, 4);
    for( int k = 0; k < g->count; k++ )
    {
        struct RSCache_DbIndexFile f;
        memset(&f, 0, sizeof(f));
        RSCache_Dat2DbIndexFileDecodeInplace(&f, g->ids[k], CfgStore_GroupMember(g, k), CfgStore_GroupSize(g, k));
        files[g->ids[k]] = dbindex_file(b, &f);
        RSCache_Dat2DbIndexFileFreeInplace(&f);
    }
    vec_align(&b->db, 4);
    at = vec_put_u32(&b->db, nfiles);
    vec_put(&b->db, files, nfiles * 4u);
    ((uint32_t*)b->dbindex_dir.data)[b->in.dbindex_tables[i]] = at;
    staging_free(files, (size_t)(nfiles ? nfiles : 1) * 4);
}

/* --------------------------------------------------------------- phases --- */

static void
zero_array(
    struct cfgstore_vec* v,
    uint32_t bytes)
{
    vec_reserve(v, bytes);
    v->len = bytes;
}

struct CfgStore_Builder*
CfgStore_BuilderNew(const struct CfgStore_Input* input)
{
    struct CfgStore_Builder* b;
    uint32_t n;
    assert(input);
    assert(input->profile);
    g_staging_live = 0;
    g_staging_peak = 0;
    b = staging_calloc(1, sizeof(*b));
    b->in = *input;
    b->phase = PHASE_PARAM;

    dedup_init(&b->strings_dedup, 1u << 16);
    dedup_init(&b->runs_dedup, 1u << 14);
    dedup_init(&b->enums_dedup, 1u << 13);
    dedup_init(&b->types_dedup, 1u << 10);
    dedup_init(&b->iopsets_dedup, 1u << 12);
    dedup_init(&b->opsets_dedup, 1u << 8);

    /* Offset 0 of these sections means "none": take it with a zero word. */
    vec_put_u32(&b->strings, 0);
    b->strings.len = 1;
    vec_put_u32(&b->runs, 0);
    vec_put_u32(&b->enums, 0);
    vec_put_u32(&b->db, 0);
    vec_put(&b->longs, "\0\0\0\0\0\0\0\0", 8);

    b->ref_empty = str_ref(b, "");
    b->ref_null = str_ref(b, "null");
    b->ref_take = str_ref(b, "Take");
    b->ref_drop = str_ref(b, "Drop");
    b->ref_discard = str_ref(b, "Discard");
    b->ref_note_examine = str_ref(b, "Swap this note at any bank for the equivalent item");
    {
        /* Index 0 of each set table is the default set. */
        uint32_t default_iops[5] = { 0, 0, 0, 0, b->ref_drop };
        uint32_t default_ops[5] = { 0, 0, b->ref_take, 0, 0 };
        set5_index(b, &b->iopsets_dedup, &b->iopsets, default_iops, &b->stats.iopsets);
        set5_index(b, &b->opsets_dedup, &b->opsets, default_ops, &b->stats.opsets);
    }

    /* Param types: every hole and index `count` is the missing ParamType:
     * int, default 0, default string null, autodisable on. */
    n = max_id_plus1(&input->params);
    zero_array(&b->param, (n + 1) * (uint32_t)sizeof(struct CfgStore_ParamType));
    for( uint32_t k = 0; k <= n; k++ )
        ((struct CfgStore_ParamType*)b->param.data)[k].autodisable = 1;

    /* Indexed by id up to the last one: a hole (cache.osrs239 has them, and a
     * sparse cache more) is the default record, as every other kind's is,
     * and reads as absent (no CFGSTORE_OBJ_PRESENT). */
    b->obj_count = max_id_plus1(&input->obj);
    b->objs = staging_calloc((size_t)b->obj_count + 1, sizeof(*b->objs));
    for( uint32_t k = 0; k <= b->obj_count; k++ )
        obj_stage_default(b, &b->objs[k]);

    n = max_id_plus1(&input->npc);
    zero_array(&b->npc, (n + 1) * (uint32_t)sizeof(struct CfgStore_Npc));
    for( uint32_t k = 0; k <= n; k++ )
    {
        struct CfgStore_Npc* np = (struct CfgStore_Npc*)b->npc.data + k;
        np->name = b->ref_null;
        np->combat_level = -1;
    }
    b->loc_run_by_id = staging_calloc(max_id_plus1(&input->loc) + 1, 4);
    zero_array(&b->struct_dir, (max_id_plus1(&input->structs) + 1) * 4);
    zero_array(&b->enum_dir, (max_id_plus1(&input->enums) + 1) * 4);
    zero_array(&b->inv, (max_id_plus1(&input->inv) + 1) * 2);
    n = max_id_plus1(&input->mapelement);
    zero_array(&b->mapelement, (n + 1) * (uint32_t)sizeof(struct CfgStore_MapElement));
    for( uint32_t k = 0; k <= n; k++ )
    {
        struct CfgStore_MapElement* m = (struct CfgStore_MapElement*)b->mapelement.data + k;
        m->sprite = -1;
        m->category = -1;
    }
    /* Rows may name a table past the last table record: room for that. */
    b->db_table_cap = max_id_plus1(&input->dbtable) + 1024u;
    b->db_tables = staging_calloc(b->db_table_cap, sizeof(*b->db_tables));
    zero_array(&b->dbtable_dir, b->db_table_cap * 4);
    n = max_id_plus1(&input->dbrow);
    zero_array(&b->dbrow_meta, (n + 1) * 4);
    memset(b->dbrow_meta.data, 0xFF, (n + 1) * 4);
    zero_array(&b->dbindex_dir,
        (input->dbindex_count ? (uint32_t)input->dbindex_tables[input->dbindex_count - 1] + 1u : 0u) * 4 + 4);
    return b;
}

/* The records of the current phase's group, or -1 for a phase with no group. */
static int
phase_records(struct CfgStore_Builder* b)
{
    switch( b->phase )
    {
    case PHASE_PARAM:
        return b->in.params.count;
    case PHASE_OBJ:
        return b->in.obj.count;
    case PHASE_NPC:
        return b->in.npc.count;
    case PHASE_LOC:
        return b->in.loc.count;
    case PHASE_STRUCT:
        return b->in.structs.count;
    case PHASE_ENUM:
        return b->in.enums.count;
    case PHASE_INV:
        return b->in.inv.count;
    case PHASE_MAPELEMENT:
        return b->in.mapelement.count;
    case PHASE_DBTABLE:
        return b->in.dbtable.count;
    case PHASE_DBROW:
        return b->in.dbrow.count;
    case PHASE_DBINDEX:
        return b->in.dbindex_count;
    default:
        return -1;
    }
}

static void
phase_one(
    struct CfgStore_Builder* b,
    int i)
{
    switch( b->phase )
    {
    case PHASE_PARAM:
        build_param(b, i);
        break;
    case PHASE_OBJ:
        build_obj(b, i);
        break;
    case PHASE_NPC:
        build_npc(b, i);
        break;
    case PHASE_LOC:
        build_loc(b, i);
        break;
    case PHASE_STRUCT:
        build_struct(b, i);
        break;
    case PHASE_ENUM:
        build_enum(b, i);
        break;
    case PHASE_INV:
        build_inv(b, i);
        break;
    case PHASE_MAPELEMENT:
        build_mapelement(b, i);
        break;
    case PHASE_DBTABLE:
        build_dbtable(b, i);
        break;
    case PHASE_DBROW:
        build_dbrow(b, i);
        break;
    case PHASE_DBINDEX:
        build_dbindex(b, i);
        break;
    default:
        assert(0 && "cfgstore: phase without records");
    }
}

int
CfgStore_BuilderStep(
    struct CfgStore_Builder* b,
    int budget)
{
    assert(b);
    assert(budget > 0);
    b->stats.steps++;
    while( budget > 0 && b->phase != PHASE_DONE )
    {
        int records;
        if( b->phase == PHASE_OBJ_FINISH )
        {
            obj_finish(b);
            budget -= (int)b->obj_count / 4 + 1; /* a pass over every obj */
            b->phase++;
            continue;
        }
        if( b->phase == PHASE_DBROW_FINISH )
        {
            budget -= dbrow_finish_step(b, budget);
            if( b->dbfin == DBFIN_DONE )
            {
                b->phase++;
                b->cursor = 0;
            }
            continue;
        }
        records = phase_records(b);
        if( b->cursor < records )
        {
            phase_one(b, b->cursor++);
            budget--;
            continue;
        }
        if( b->phase == PHASE_LOC )
            loc_finish(b);
        if( b->phase == PHASE_ENUM )
        {
            /* Holes and index `count`: the missing enum (types 0, no entries,
             * default 0, default string "null"). */
            struct RSCache_Dat2ConfigEnum none;
            uint32_t n = max_id_plus1(&b->in.enums), missing;
            memset(&none, 0, sizeof(none));
            missing = enum_record(b, &none);
            /* The enum section reserves offset 0, so 0 in the directory is a
             * hole. */
            for( uint32_t k = 0; k <= n; k++ )
            {
                uint32_t* dir = (uint32_t*)b->enum_dir.data;
                if( !dir[k] )
                    dir[k] = missing;
            }
        }
        b->phase++;
        b->cursor = 0;
    }
    return b->phase == PHASE_DONE;
}

/* ------------------------------------------------------------- assemble --- */

uint32_t
CfgStore_Digest(const struct CfgStore* store)
{
    struct CfgStore h = *store;
    uint32_t d;
    h.digest = 0;
    d = fnv1a(&h, sizeof(h), 2166136261u);
    return fnv1a((const uint8_t*)store + sizeof(h), store->total_bytes - (uint32_t)sizeof(h), d);
}

struct CfgStore*
CfgStore_BuilderFinish(
    struct CfgStore_Builder* b,
    struct CfgStore_BuildStats* stats)
{
    struct CfgStore h;
    uint32_t page_bytes;
    uint8_t* block;
    assert(b);
    assert(b->phase == PHASE_DONE);

    /* Nothing is added from here: the dedup tables go first. */
    dedup_free(&b->strings_dedup);
    dedup_free(&b->runs_dedup);
    dedup_free(&b->enums_dedup);
    dedup_free(&b->types_dedup);
    dedup_free(&b->iopsets_dedup);
    dedup_free(&b->opsets_dedup);

    memset(&h, 0, sizeof(h));
    h.magic = CFGSTORE_MAGIC;
    h.version = CFGSTORE_VERSION;
    h.null_name = b->ref_null;
    h.strings_bytes = b->strings.len;
    h.obj_count = b->obj_count;
    h.obj_subop_count = b->subop_keys.len / 4;
    h.obj_countobj_count = b->countobj_keys.len / 4;
    h.npc_count = max_id_plus1(&b->in.npc);
    h.loc_count = max_id_plus1(&b->in.loc);
    h.enum_count = max_id_plus1(&b->in.enums);
    h.struct_count = max_id_plus1(&b->in.structs);
    h.param_count = max_id_plus1(&b->in.params);
    h.inv_count = max_id_plus1(&b->in.inv);
    h.mapelement_count = max_id_plus1(&b->in.mapelement);
    h.dbtable_count = b->db_table_cap;
    h.dbrow_count = max_id_plus1(&b->in.dbrow);
    h.dbindex_count =
        b->in.dbindex_count ? (uint32_t)b->in.dbindex_tables[b->in.dbindex_count - 1] + 1u : 0u;

    {
        /* Every section at an 8-aligned offset, in this order. */
        struct
        {
            uint32_t* field;
            struct cfgstore_vec* vec;
        } sections[] = {
            { &h.strings, &b->strings },
            { &h.longs, &b->longs },
            { &h.runs, &b->runs },
            { &h.enums, &b->enums },
            { &h.db, &b->db },
            { &h.obj_hot, &b->obj_hot },
            { &h.obj_cold, &b->obj_cold },
            { &h.obj_iopsets, &b->iopsets },
            { &h.obj_opsets, &b->opsets },
            { &h.obj_subop_keys, &b->subop_keys },
            { &h.obj_subop_values, &b->subop_values },
            { &h.obj_countobj_keys, &b->countobj_keys },
            { &h.obj_countobj_vals, &b->countobj_vals },
            { &h.npc, &b->npc },
            { &h.loc_bits, &b->loc_bits },
            { &h.loc_rank, &b->loc_rank },
            { &h.loc_params, &b->loc_params },
            { &h.enum_dir, &b->enum_dir },
            { &h.struct_dir, &b->struct_dir },
            { &h.param, &b->param },
            { &h.inv_size, &b->inv },
            { &h.mapelement, &b->mapelement },
            { &h.dbtable_dir, &b->dbtable_dir },
            { &h.dbrow_meta, &b->dbrow_meta },
            { &h.dbindex_dir, &b->dbindex_dir },
        };
        uint32_t nsec = (uint32_t)(sizeof(sections) / sizeof(sections[0]));
        uint32_t at = ((uint32_t)sizeof(h) + 7u) & ~7u;
        for( uint32_t k = 0; k < nsec; k++ )
        {
            *sections[k].field = at;
            at = (at + sections[k].vec->len + 7u) & ~7u;
        }
        h.total_bytes = at;

        /* The one block: a page, because it is past TORIMEM_BIG_BLOCK_BYTES
         * and a new provider builds it again. Exactly the store's size: page
         * classes are exact sizes, so a rebuild from the same cache takes the
         * same class back without rounding, and the whole-MiB rounding this
         * replaced left 0.66 MB of a 7 MiB page unused on the OSRS 243 cache
         * (6,644,248 bytes). The floor is the pool's least page, which only a
         * test's handful of records is under. Each section's staging is
         * given back as soon as it is copied. */
        page_bytes = at < (uint32_t)TORIMEM_PAGE_MIN_BYTES ? (uint32_t)TORIMEM_PAGE_MIN_BYTES : at;
        block = ToriMem_PageAlloc(ToriMem_Assets(), page_bytes);
        assert(block);
        g_staging_live += page_bytes;
        if( g_staging_live > g_staging_peak )
            g_staging_peak = g_staging_live;
        memset(block, 0, page_bytes);
        memcpy(block, &h, sizeof(h));
        b->stats.bytes_strings = b->strings.len;
        b->stats.bytes_obj = b->obj_hot.len + b->obj_cold.len + b->iopsets.len + b->opsets.len +
                             b->subop_keys.len + b->subop_values.len + b->countobj_keys.len +
                             b->countobj_vals.len;
        b->stats.bytes_npc = b->npc.len;
        b->stats.bytes_loc = b->loc_bits.len + b->loc_rank.len + b->loc_params.len;
        b->stats.bytes_enum = b->enums.len + b->enum_dir.len;
        b->stats.bytes_struct = b->struct_dir.len;
        b->stats.bytes_param = b->param.len;
        b->stats.bytes_runs = b->runs.len;
        b->stats.bytes_inv = b->inv.len;
        b->stats.bytes_mapelement = b->mapelement.len;
        b->stats.bytes_db = b->db.len + b->dbtable_dir.len + b->dbrow_meta.len + b->dbindex_dir.len;
        for( uint32_t k = 0; k < nsec; k++ )
        {
            if( sections[k].vec->len )
                memcpy(block + *sections[k].field, sections[k].vec->data, sections[k].vec->len);
            vec_free(sections[k].vec);
        }
    }
    ((struct CfgStore*)block)->digest = CfgStore_Digest((const struct CfgStore*)block);
    g_staging_live -= page_bytes;

    b->stats.bytes_total = h.total_bytes;
    b->stats.peak_staging_bytes = g_staging_peak;
    if( stats )
        *stats = b->stats;

    vec_free(&b->strings);
    vec_free(&b->longs);
    vec_free(&b->runs);
    vec_free(&b->enums);
    vec_free(&b->db);
    vec_free(&b->obj_hot);
    vec_free(&b->obj_cold);
    vec_free(&b->iopsets);
    vec_free(&b->opsets);
    vec_free(&b->subop_keys);
    vec_free(&b->subop_values);
    vec_free(&b->countobj_keys);
    vec_free(&b->countobj_vals);
    vec_free(&b->npc);
    vec_free(&b->loc_bits);
    vec_free(&b->loc_rank);
    vec_free(&b->loc_params);
    vec_free(&b->enum_dir);
    vec_free(&b->struct_dir);
    vec_free(&b->param);
    vec_free(&b->inv);
    vec_free(&b->mapelement);
    vec_free(&b->dbtable_dir);
    vec_free(&b->dbrow_meta);
    vec_free(&b->dbcells);
    vec_free(&b->dbvals);
    for( uint32_t t = 0; t < b->db_table_cap; t++ )
        staging_free(b->db_tables[t].cols, (size_t)b->db_tables[t].column_count * sizeof(struct db_col_stage));
    staging_free(b->db_tables, (size_t)b->db_table_cap * sizeof(*b->db_tables));
    vec_free(&b->dbindex_dir);
    staging_free(b, sizeof(*b));
    return (struct CfgStore*)block;
}

struct CfgStore*
CfgStore_Build(
    const struct CfgStore_Input* input,
    struct CfgStore_BuildStats* stats)
{
    struct CfgStore_Builder* b = CfgStore_BuilderNew(input);
    while( !CfgStore_BuilderStep(b, 1 << 30) )
        ;
    return CfgStore_BuilderFinish(b, stats);
}

void
CfgStore_Free(struct CfgStore* store)
{
    if( !store )
        return;
    ToriMem_PageFree(ToriMem_Assets(), store);
}
