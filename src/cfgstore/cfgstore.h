#ifndef CFGSTORE_CFGSTORE_H
#define CFGSTORE_CFGSTORE_H

/*
 * CfgStore: the config records a CS2 script op reads for a VALUE, resident,
 * read-only, answered synchronously.
 *
 * Why it exists: a client script must never wait on an asset. An op that only
 * causes something to be shown can take a handle; an op that returns a value
 * the script computes with (an enum value, an obj's name, a struct param, a db
 * field) cannot. The reference client has the config archive and the db index
 * resident before login and decodes a record when asked; a missing id is a
 * record of defaults. This store is the same contract in a few MB: built once
 * from the cache groups under the loading bar (cfgstore_build.h), then queried.
 *
 * Shape (logs/taskq/cs2_store/DESIGN.md has the measurements behind every
 * choice):
 *  - ONE block. Everything inside is addressed by 32-bit offsets from the
 *    block's first byte: no pointers, no per-record allocation. The block is
 *    position independent, so it can be built anywhere (a worker) and handed
 *    over, or written to disk, as bytes.
 *  - Each lookup is one plain function below, inline, no allocation, no
 *    callback, no mode flag. An id that is negative, out of range or absent
 *    from the cache answers the reference's default record (the builder
 *    writes that record into every hole and at index `count`, so most lookups
 *    are a clamp and a load, not a branch on "missing").
 *  - Strings are CP-1252 bytes as the cache has them, NUL-terminated, in one
 *    deduplicated pool. A string reference 0 is the reference's Java null
 *    (an absent string), returned as NULL; "" is a real string.
 *  - A value cell carries no type tag where the type is known from the table:
 *    a param's from its ParamType, a db value's from its column's types, an
 *    enum value's from the enum's output type.
 *
 * Thread safety: the block is never written after the build, so any thread
 * may read it at any time after CfgStore_Build returns.
 */

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define CFGSTORE_MAGIC 0x53464743u /* "CGFS" */
#define CFGSTORE_VERSION 2u

/* An obj or obj-link id is held in 16 bits where the id space allows it
 * (this cache: obj ids < 35,027). The builder asserts the ids fit; a cache
 * past 65,534 needs the wider layout, not a silent wrap. A db row id is held
 * in 32 bits: a world's own rows number past the cache's (torirs_extras's
 * summoning skill-guide rows are 66,557..66,769). */
#define CFGSTORE_ID16_NONE 0xFFFFu

/* ---------------------------------------------------------------- layout --- */

/* Param base types: what a ParamType says a value is. */
enum CfgStore_ParamBase
{
    CFGSTORE_PARAM_INT = 0,
    CFGSTORE_PARAM_STRING = 1,
    CFGSTORE_PARAM_LONG = 2,
};

/* Enum layouts, chosen per enum at build time from its keys. */
enum CfgStore_EnumLayout
{
    /* values[key - min] over the key span; holes hold the enum's default. */
    CFGSTORE_ENUM_DIRECT = 0,
    /* keys ascending, values beside them; binary search. */
    CFGSTORE_ENUM_SORTED = 1,
};

/* Obj flag bits (struct CfgStore_ObjHot.flags). */
enum
{
    CFGSTORE_OBJ_STACK_MASK = 0x0003,      /* stackable as stated: 0, 1, or 2 */
    CFGSTORE_OBJ_MEMBERS = 0x0004,         /* opcode 16, after templates */
    CFGSTORE_OBJ_TRADEABLE = 0x0008,       /* reference field5105 */
    CFGSTORE_OBJ_GE_SELLABLE = 0x0010,     /* field5058: STOCKMARKET_SELLABLE */
    CFGSTORE_OBJ_GE_BUYABLE = 0x0020,      /* field5107: STOCKMARKET_BUYABLE */
    CFGSTORE_OBJ_CERT_TEMPLATE = 0x0040,   /* a note: cert template stated */
    CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE = 0x0080,
    CFGSTORE_OBJ_HAS_SUBOPS = 0x0100,      /* iop subops: look in the subop list */
    CFGSTORE_OBJ_HAS_COUNTOBJ = 0x0200,    /* count variants: look in that list */
    CFGSTORE_OBJ_BOUGHT_TEMPLATE = 0x0400,
    CFGSTORE_OBJ_PRESENT = 0x0800,         /* the cache has a record for the id */
};

/* The fields the hot obj ops read: name, params, cost, iops, flags, links.
 * 20 bytes, indexed by obj id (ids are dense in every OSRS cache). */
struct CfgStore_ObjHot
{
    uint32_t name;    /* string ref */
    uint32_t params;  /* param run offset; 0 = none */
    int32_t cost;
    uint16_t iopset;  /* index into the iop sets; 0 = the default set */
    uint16_t flags;
    uint16_t cert_link;        /* CFGSTORE_ID16_NONE = -1 */
    uint16_t placeholder_link; /* CFGSTORE_ID16_NONE = -1 */
};

/* What fewer ops read: examine, ground ops, shift-click, wearpos, category,
 * weight, and the 2D pose a MODEL widget takes from CC_SETOBJECT. 28 bytes. */
struct CfgStore_ObjCold
{
    uint32_t desc;    /* string ref */
    uint16_t opset;   /* index into the ground op sets; 0 = {_, _, "Take", _, _} */
    int8_t shiftclick;
    int8_t wearpos[3];
    int16_t category;
    int16_t weight;
    int16_t xan2d;
    int16_t yan2d;
    int16_t zan2d;
    uint16_t zoom2d;
    int16_t offset_x2d;
    int16_t offset_y2d;
};

struct CfgStore_Npc
{
    uint32_t name;   /* string ref */
    uint32_t params; /* param run offset; 0 = none */
    int32_t combat_level;
};

struct CfgStore_ParamType
{
    uint8_t base;        /* enum CfgStore_ParamBase */
    uint8_t type_char;   /* the cache's type char */
    uint8_t autodisable; /* reference field5484: removed on a free world */
    uint8_t pad;
    int32_t default_int;
    uint32_t default_ref; /* string ref (base STRING) or long ref (base LONG) */
};

struct CfgStore_MapElement
{
    uint32_t text; /* string ref */
    int32_t sprite;
    int32_t category;
    int32_t text_size;
};

struct CfgStore_Enum
{
    uint8_t layout;      /* enum CfgStore_EnumLayout */
    uint8_t input_type;  /* the cache's type chars; 0 when unstated */
    uint8_t output_type;
    uint8_t flags;       /* CFGSTORE_ENUM_* */
    int32_t count;       /* entries as the cache states them */
    uint32_t default_value; /* the cell a missing key answers: int, or string ref */
    uint32_t default_string; /* string ref: opcode 3, else "null" */
    uint32_t order;      /* offset of int32_t keys[count] in cache order; 0 = SORTED keys[] are */
    int32_t min_key;     /* DIRECT: the span's first key */
    uint32_t span;       /* DIRECT: slots; SORTED: distinct keys */
    /* DIRECT: uint32_t values[span]; SORTED: int32_t keys[span], uint32_t values[span] */
};

enum
{
    CFGSTORE_ENUM_STRING_OUT = 0x01, /* values are string refs */
    CFGSTORE_ENUM_LONG_OUT = 0x02,   /* values are long refs */
};

/* Db rows are stored by column per table (cfgstore_build.c says why). */
enum
{
    CFGSTORE_DBCOL_NONE = 0,   /* no row states it: the table default only */
    CFGSTORE_DBCOL_FIXED = 1,  /* one tuple per stating row: bitmap + values[rows * types] */
    CFGSTORE_DBCOL_BLOCKS = 2, /* uint32_t block[rows]: 0, or -> {tuple_count, values} */
};

#define CFGSTORE_DBROW_NONE 0xFFFFFFFFu      /* no such row */
#define CFGSTORE_DBROW_TABLELESS 0xFFFFFFFEu /* a row that names no table */

struct CfgStore_DbColumn
{
    uint8_t shape;
    uint8_t type_count;
    uint16_t pad;
    uint32_t types;         /* int32_t types[type_count] (ScriptVarType codes) */
    uint32_t data;          /* per shape, above */
    uint32_t default_block; /* the table's default: {tuple_count, values}; 0 = none */
};

struct CfgStore_DbTable
{
    uint32_t row_count;
    uint32_t column_count;
    /* struct CfgStore_DbColumn columns[column_count] */
};

/* One indexed tuple position of one db column (cache archive 21). */
struct CfgStore_DbIndexTuple
{
    uint8_t base_type;  /* rscache RSCache_DbBaseType */
    uint8_t pad[3];
    uint32_t entry_count;
    /* uint32_t keys[entry_count] ascending: int, or string ref sorted by bytes;
     * uint32_t row_start[entry_count + 1]: into this tuple's uint32_t rows[] */
};

struct CfgStore
{
    uint32_t magic;
    uint32_t version;
    uint32_t total_bytes;
    uint32_t digest; /* FNV-1a of the block with this field zero: the build's identity */

    uint32_t strings;       /* pool offset */
    uint32_t strings_bytes;
    uint32_t null_name;     /* ref of the literal "null" */
    uint32_t longs;         /* int64 pool offset; a long ref indexes it */
    uint32_t runs;          /* param run section: a run offset is relative to it, 0 = none */
    uint32_t enums;         /* enum record section: enum_dir offsets are relative to it */
    uint32_t db;            /* db section: every db offset is relative to it */

    /* obj (config group 10) */
    uint32_t obj_count;     /* the group's file count (OC_BYID's bound) */
    uint32_t obj_hot;       /* struct CfgStore_ObjHot[obj_count + 1]; [obj_count] = default */
    uint32_t obj_cold;      /* struct CfgStore_ObjCold[obj_count + 1] */
    uint32_t obj_iopsets;   /* uint32_t[n][5] string refs */
    uint32_t obj_opsets;    /* uint32_t[n][5] string refs */
    uint32_t obj_subop_count;
    uint32_t obj_subop_keys;   /* uint32_t[], (obj << 8) | (op << 5) | sub, ascending */
    uint32_t obj_subop_values; /* uint32_t[] string refs */
    uint32_t obj_countobj_count;
    uint32_t obj_countobj_keys; /* uint32_t[] obj ids ascending */
    uint32_t obj_countobj_vals; /* struct { int32_t co[10]; uint16_t obj[10]; }[] */

    /* npc (group 9) */
    uint32_t npc_count;     /* max id + 1 */
    uint32_t npc;           /* struct CfgStore_Npc[npc_count + 1] */

    /* loc params (group 6): a rank map, since 98 % of locs have none */
    uint32_t loc_count;     /* max id + 1 */
    uint32_t loc_bits;      /* uint64_t[(loc_count + 63) / 64] */
    uint32_t loc_rank;      /* uint32_t per word: present locs before it */
    uint32_t loc_params;    /* uint32_t per present loc: param run offset */

    /* enum (group 8) */
    uint32_t enum_count;    /* max id + 1 */
    uint32_t enum_dir;      /* uint32_t[enum_count + 1] -> struct CfgStore_Enum */

    /* struct (group 34) */
    uint32_t struct_count;  /* max id + 1 */
    uint32_t struct_dir;    /* uint32_t[struct_count + 1]: param run offset, 0 = none */

    /* param type (group 11) */
    uint32_t param_count;   /* max id + 1 */
    uint32_t param;         /* struct CfgStore_ParamType[param_count + 1] */

    /* inv (group 5) */
    uint32_t inv_count;
    uint32_t inv_size;      /* uint16_t[inv_count + 1] */

    /* map element (group 35) */
    uint32_t mapelement_count;
    uint32_t mapelement;    /* struct CfgStore_MapElement[count + 1] */

    /* db (groups 38, 39; archive 21) */
    uint32_t dbtable_count; /* max id + 1 */
    uint32_t dbtable_dir;   /* uint32_t[] -> struct CfgStore_DbTable; 0 = none */
    uint32_t dbrow_count;   /* max id + 1 */
    uint32_t dbrow_meta;    /* uint32_t[]: (table << 16) | rank, or CFGSTORE_DBROW_* */
    uint32_t dbindex_count; /* max table id + 1 */
    uint32_t dbindex_dir;   /* uint32_t[] -> uint32_t file_count, uint32_t file[file_count] */
};

/* ------------------------------------------------------------ primitives --- */

static inline const uint8_t*
cfgstore_at(
    const struct CfgStore* s,
    uint32_t off)
{
    return (const uint8_t*)s + off;
}

static inline const char*
CfgStore_String(
    const struct CfgStore* s,
    uint32_t ref)
{
    return ref ? (const char*)cfgstore_at(s, s->strings + ref) : NULL;
}

static inline uint32_t
cfgstore_clamp(
    int32_t id,
    uint32_t count)
{
    return (uint32_t)id < count ? (uint32_t)id : count;
}

/* A param run: uint32_t count, int32_t keys[count] ascending, uint32_t values[count].
 * Up to this many keys a scan beats a binary search (measured, DESIGN.md). */
#ifndef CFGSTORE_RUN_LINEAR_MAX
#define CFGSTORE_RUN_LINEAR_MAX 8u
#endif
static inline int
cfgstore_run_find(
    const struct CfgStore* s,
    uint32_t run,
    int32_t key,
    uint32_t* out)
{
    const uint32_t* r = (const uint32_t*)cfgstore_at(s, s->runs + run);
    uint32_t n = r[0];
    const int32_t* keys = (const int32_t*)(r + 1);
    uint32_t i = 0;
    if( n <= CFGSTORE_RUN_LINEAR_MAX )
    {
        /* A short run: a scan that stops at the first key not below it. */
        for( ; i < n && keys[i] < key; i++ )
            ;
    }
    else
    {
        /* A long run (npcs carry up to 21, objs 55): the enum's lower bound. */
        uint32_t m = n;
        while( m > 1 )
        {
            uint32_t half = m >> 1;
            i = keys[i + half - 1] < key ? i + half : i;
            m -= half;
        }
    }
    if( i < n && keys[i] == key )
    {
        *out = r[1 + n + i];
        return 1;
    }
    return 0;
}

/* --------------------------------------------------------------- params --- */

static inline const struct CfgStore_ParamType*
CfgStore_ParamType(
    const struct CfgStore* s,
    int32_t param_id)
{
    return (const struct CfgStore_ParamType*)cfgstore_at(s, s->param) +
           cfgstore_clamp(param_id, s->param_count);
}

/* A param of a run as an int: the record's value, else the ParamType's
 * default int. For a STRING-typed param the caller uses ..._ParamString. */
static inline int32_t
cfgstore_run_int(
    const struct CfgStore* s,
    uint32_t run,
    int32_t param_id)
{
    uint32_t v;
    if( run && cfgstore_run_find(s, run, param_id, &v) )
        return (int32_t)v;
    return CfgStore_ParamType(s, param_id)->default_int;
}

static inline const char*
cfgstore_run_string(
    const struct CfgStore* s,
    uint32_t run,
    int32_t param_id)
{
    uint32_t v;
    if( run && cfgstore_run_find(s, run, param_id, &v) )
        return CfgStore_String(s, v);
    return CfgStore_String(s, CfgStore_ParamType(s, param_id)->default_ref);
}

/* ----------------------------------------------------------------- obj --- */

static inline const struct CfgStore_ObjHot*
CfgStore_ObjHot(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (const struct CfgStore_ObjHot*)cfgstore_at(s, s->obj_hot) +
           cfgstore_clamp(obj_id, s->obj_count);
}

static inline const struct CfgStore_ObjCold*
CfgStore_ObjCold(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (const struct CfgStore_ObjCold*)cfgstore_at(s, s->obj_cold) +
           cfgstore_clamp(obj_id, s->obj_count);
}

/* OC_NAME 4200 (templates applied: a note's name is its link's). */
static inline const char*
CfgStore_ObjName(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return CfgStore_String(s, CfgStore_ObjHot(s, obj_id)->name);
}

/* OC_COST 4203 */
static inline int32_t
CfgStore_ObjCost(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return CfgStore_ObjHot(s, obj_id)->cost;
}

/* The stackable value as stated (0, 1 or 2). OC_STACKABLE 4204 answers 1
 * only for 1. */
static inline int32_t
CfgStore_ObjStackable(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_STACK_MASK;
}

/* OC_MEMBERS 4207 */
static inline int32_t
CfgStore_ObjMembers(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_MEMBERS) != 0;
}

/* STOCKMARKET_SELLABLE 3931 (field5058) */
static inline int32_t
CfgStore_ObjGeSellable(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_GE_SELLABLE) != 0;
}

/* STOCKMARKET_BUYABLE 3939 (field5107) before any free-world rule. */
static inline int32_t
CfgStore_ObjGeBuyable(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_GE_BUYABLE) != 0;
}

/* OC_CERT 4205: the noted form of an unnoted obj, else the id itself. */
static inline int32_t
CfgStore_ObjCert(
    const struct CfgStore* s,
    int32_t obj_id)
{
    const struct CfgStore_ObjHot* o = CfgStore_ObjHot(s, obj_id);
    if( !(o->flags & CFGSTORE_OBJ_CERT_TEMPLATE) && o->cert_link != CFGSTORE_ID16_NONE )
        return o->cert_link;
    return obj_id;
}

/* OC_UNCERT 4206: the unnoted form of a note, else the id itself. */
static inline int32_t
CfgStore_ObjUncert(
    const struct CfgStore* s,
    int32_t obj_id)
{
    const struct CfgStore_ObjHot* o = CfgStore_ObjHot(s, obj_id);
    if( (o->flags & CFGSTORE_OBJ_CERT_TEMPLATE) && o->cert_link != CFGSTORE_ID16_NONE )
        return o->cert_link;
    return obj_id;
}

/* OC_PLACEHOLDER 4208 */
static inline int32_t
CfgStore_ObjPlaceholder(
    const struct CfgStore* s,
    int32_t obj_id)
{
    const struct CfgStore_ObjHot* o = CfgStore_ObjHot(s, obj_id);
    if( !(o->flags & CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE) &&
        o->placeholder_link != CFGSTORE_ID16_NONE )
        return o->placeholder_link;
    return obj_id;
}

/* OC_UNPLACEHOLDER 4209 */
static inline int32_t
CfgStore_ObjUnplaceholder(
    const struct CfgStore* s,
    int32_t obj_id)
{
    const struct CfgStore_ObjHot* o = CfgStore_ObjHot(s, obj_id);
    if( (o->flags & CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE) &&
        o->placeholder_link != CFGSTORE_ID16_NONE )
        return o->placeholder_link;
    return obj_id;
}

/* OC_IOP 4202: inventory op 0..4 (the op's argument minus one); NULL where
 * the obj has none (the op pushes ""). */
static inline const char*
CfgStore_ObjIop(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t op)
{
    const uint32_t* set;
    if( (uint32_t)op >= 5u )
        return NULL;
    set = (const uint32_t*)cfgstore_at(s, s->obj_iopsets) + 5u * CfgStore_ObjHot(s, obj_id)->iopset;
    return CfgStore_String(s, set[op]);
}

/* OC_OP 4201: ground op 0..4, base text (a hidden op is NULL). */
static inline const char*
CfgStore_ObjOp(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t op)
{
    const uint32_t* set;
    if( (uint32_t)op >= 5u )
        return NULL;
    set = (const uint32_t*)cfgstore_at(s, s->obj_opsets) + 5u * CfgStore_ObjCold(s, obj_id)->opset;
    return CfgStore_String(s, set[op]);
}

/* OC_ISUBOP 4222: inventory op 0..4's sub-op 0..19, NULL when absent. One
 * flag test answers every obj without sub-ops (all but 50 in this cache). */
static inline const char*
CfgStore_ObjIopSubop(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t op,
    int32_t sub)
{
    const uint32_t* keys;
    uint32_t key, lo, hi;
    if( !(CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_HAS_SUBOPS) )
        return NULL;
    if( (uint32_t)op >= 5u || (uint32_t)sub >= 20u )
        return NULL;
    key = ((uint32_t)obj_id << 8) | ((uint32_t)op << 5) | (uint32_t)sub;
    keys = (const uint32_t*)cfgstore_at(s, s->obj_subop_keys);
    lo = 0;
    hi = s->obj_subop_count;
    while( lo < hi )
    {
        uint32_t mid = (lo + hi) >> 1;
        if( keys[mid] < key )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo < s->obj_subop_count && keys[lo] == key )
        return CfgStore_String(s, ((const uint32_t*)cfgstore_at(s, s->obj_subop_values))[lo]);
    return NULL;
}

/* OC_DESC 4218 */
static inline const char*
CfgStore_ObjDesc(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return CfgStore_String(s, CfgStore_ObjCold(s, obj_id)->desc);
}

/* OC_SHIFTCLICKIOP 4213, the reference's rule: the op index, or -1. */
static inline int32_t
CfgStore_ObjShiftClickIop(
    const struct CfgStore* s,
    int32_t obj_id)
{
    int32_t v = CfgStore_ObjCold(s, obj_id)->shiftclick;
    const char* drop;
    if( v >= 0 )
        return CfgStore_ObjIop(s, obj_id, v) ? v : -1;
    if( v != -2 )
        return -1;
    drop = CfgStore_ObjIop(s, obj_id, 4);
    if( drop && (drop[0] | 0x20) == 'd' && (drop[1] | 0x20) == 'r' && (drop[2] | 0x20) == 'o' &&
        (drop[3] | 0x20) == 'p' && drop[4] == '\0' )
        return 4;
    return -1;
}

/* OC_PARAM 6515: an int- or long-typed param as int. */
static inline int32_t
CfgStore_ObjParamInt(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t param_id)
{
    return cfgstore_run_int(s, CfgStore_ObjHot(s, obj_id)->params, param_id);
}

/* OC_PARAM 6515: a string-typed param (NULL = the type's null default). */
static inline const char*
CfgStore_ObjParamString(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t param_id)
{
    return cfgstore_run_string(s, CfgStore_ObjHot(s, obj_id)->params, param_id);
}

/* OC_BYID 4224 */
static inline int32_t
CfgStore_ObjById(
    const struct CfgStore* s,
    int32_t obj_id)
{
    return (uint32_t)obj_id < s->obj_count ? obj_id : -1;
}

/* The obj a count of this obj draws as (count variants, opcodes 100-109),
 * or the id itself. */
int32_t
CfgStore_ObjCountVariant(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t count);

/* What a members obj's name reads on a free world (class316.java 34). */
#define CFGSTORE_OBJ_FREE_WORLD_SUFFIX " (Members)"

/* An obj's name as the reference's obj search reads it: on a free world
 * (`free_world` nonzero) a members obj that is not a note, bought form or
 * placeholder gains " (Members)" (class411.java 797-799), written into
 * `buf`; else the store's own name. */
const char*
CfgStore_ObjSearchName(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t free_world,
    char* buf,
    size_t buf_len);

/* OC_FIND 4210: names containing `query_lower` (lowercase, CP-1252), notes and
 * placeholders excluded, optionally GE-buyable only, in id order (the caller
 * sorts them as the reference does). On a free world (`free_world` nonzero)
 * the obj is the one the reference decodes there: a members obj is not
 * buyable and its name has " (Members)" (CfgStore_ObjSearchName), both
 * applied as the scan meets it, before the 250 cap counts it (deob
 * Statics.java 36513-36540). Writes at most `cap` ids; returns the count, or
 * -1 when more than 250 match (the reference's own abort). A scan: no index
 * is kept for a lookup no measured session made. */
int32_t
CfgStore_ObjFind(
    const struct CfgStore* s,
    const char* query_lower,
    int32_t buyable_only,
    int32_t free_world,
    int32_t* out_ids,
    int32_t cap);

/* ----------------------------------------------------------------- npc --- */

static inline const struct CfgStore_Npc*
CfgStore_Npc(
    const struct CfgStore* s,
    int32_t npc_id)
{
    return (const struct CfgStore_Npc*)cfgstore_at(s, s->npc) + cfgstore_clamp(npc_id, s->npc_count);
}

/* NC_NAME 6754 */
static inline const char*
CfgStore_NpcName(
    const struct CfgStore* s,
    int32_t npc_id)
{
    return CfgStore_String(s, CfgStore_Npc(s, npc_id)->name);
}

/* NC combat level 6765 (-1 when unstated) */
static inline int32_t
CfgStore_NpcCombatLevel(
    const struct CfgStore* s,
    int32_t npc_id)
{
    return CfgStore_Npc(s, npc_id)->combat_level;
}

/* NC_PARAM 6513 */
static inline int32_t
CfgStore_NpcParamInt(
    const struct CfgStore* s,
    int32_t npc_id,
    int32_t param_id)
{
    return cfgstore_run_int(s, CfgStore_Npc(s, npc_id)->params, param_id);
}

static inline const char*
CfgStore_NpcParamString(
    const struct CfgStore* s,
    int32_t npc_id,
    int32_t param_id)
{
    return cfgstore_run_string(s, CfgStore_Npc(s, npc_id)->params, param_id);
}

/* ----------------------------------------------------------------- loc --- */

static inline uint32_t
cfgstore_loc_run(
    const struct CfgStore* s,
    int32_t loc_id)
{
    uint32_t id = (uint32_t)loc_id, word;
    uint64_t bits, below;
    if( id >= s->loc_count )
        return 0;
    word = id >> 6;
    bits = ((const uint64_t*)cfgstore_at(s, s->loc_bits))[word];
    if( !(bits >> (id & 63) & 1) )
        return 0;
    below = bits & ((((uint64_t)1) << (id & 63)) - 1);
    return ((const uint32_t*)cfgstore_at(s, s->loc_params))
        [((const uint32_t*)cfgstore_at(s, s->loc_rank))[word] + (uint32_t)__builtin_popcountll(below)];
}

/* LC_PARAM 6514 */
static inline int32_t
CfgStore_LocParamInt(
    const struct CfgStore* s,
    int32_t loc_id,
    int32_t param_id)
{
    return cfgstore_run_int(s, cfgstore_loc_run(s, loc_id), param_id);
}

static inline const char*
CfgStore_LocParamString(
    const struct CfgStore* s,
    int32_t loc_id,
    int32_t param_id)
{
    return cfgstore_run_string(s, cfgstore_loc_run(s, loc_id), param_id);
}

/* -------------------------------------------------------------- struct --- */

static inline uint32_t
cfgstore_struct_run(
    const struct CfgStore* s,
    int32_t struct_id)
{
    return ((const uint32_t*)cfgstore_at(s, s->struct_dir))[cfgstore_clamp(struct_id, s->struct_count)];
}

/* STRUCT_PARAM 6516 for an int- or long-typed param. */
static inline int32_t
CfgStore_StructParamInt(
    const struct CfgStore* s,
    int32_t struct_id,
    int32_t param_id)
{
    return cfgstore_run_int(s, cfgstore_struct_run(s, struct_id), param_id);
}

/* STRUCT_PARAM 6516 for a string-typed param (NULL = the type's null default). */
static inline const char*
CfgStore_StructParamString(
    const struct CfgStore* s,
    int32_t struct_id,
    int32_t param_id)
{
    return cfgstore_run_string(s, cfgstore_struct_run(s, struct_id), param_id);
}

/* ---------------------------------------------------------------- enum --- */

static inline const struct CfgStore_Enum*
CfgStore_Enum(
    const struct CfgStore* s,
    int32_t enum_id)
{
    uint32_t off = ((const uint32_t*)cfgstore_at(s, s->enum_dir))[cfgstore_clamp(enum_id, s->enum_count)];
    return (const struct CfgStore_Enum*)cfgstore_at(s, s->enums + off);
}

/* The enum's cell for a key, or its default. */
static inline uint32_t
cfgstore_enum_value(
    const struct CfgStore_Enum* e,
    int32_t key)
{
    const uint32_t* data = (const uint32_t*)(e + 1);
    if( e->layout == CFGSTORE_ENUM_DIRECT )
    {
        uint32_t slot = (uint32_t)key - (uint32_t)e->min_key;
        return slot < e->span ? data[slot] : e->default_value;
    }
    else
    {
        const int32_t* keys = (const int32_t*)data;
        uint32_t lo = 0, n = e->span;
        /* Branch-light lower bound: halve the window by a conditional move. */
        while( n > 1 )
        {
            uint32_t half = n >> 1;
            lo = keys[lo + half - 1] < key ? lo + half : lo;
            n -= half;
        }
        if( n && keys[lo] == key )
            return data[e->span + lo];
        return e->default_value;
    }
}

/* ENUM 3408 with an int output: the value for `key`, else the enum's
 * default int. The op compares the asked types with
 * CfgStore_EnumInputType/OutputType first (the reference answers the asked
 * type's default on a mismatch, which is also how a missing enum answers). */
static inline int32_t
CfgStore_EnumInt(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t key)
{
    return (int32_t)cfgstore_enum_value(CfgStore_Enum(s, enum_id), key);
}

/* ENUM 3408 with output 's', and ENUM_STRING 3400: the string for `key`,
 * else the enum's default string ("null" unless stated). For an enum whose
 * outputs are not strings it answers the default string (the reference
 * throws when such a key exists: CfgStore_EnumHasKey tells the op). */
static inline const char*
CfgStore_EnumString(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t key)
{
    const struct CfgStore_Enum* e = CfgStore_Enum(s, enum_id);
    if( !(e->flags & CFGSTORE_ENUM_STRING_OUT) )
        return CfgStore_String(s, e->default_string);
    return CfgStore_String(s, cfgstore_enum_value(e, key));
}

int
CfgStore_EnumHasKey(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t key);

static inline int32_t
CfgStore_EnumInputType(
    const struct CfgStore* s,
    int32_t enum_id)
{
    return CfgStore_Enum(s, enum_id)->input_type;
}

static inline int32_t
CfgStore_EnumOutputType(
    const struct CfgStore* s,
    int32_t enum_id)
{
    return CfgStore_Enum(s, enum_id)->output_type;
}

/* ENUM_GETOUTPUTCOUNT 3411 */
static inline int32_t
CfgStore_EnumCount(
    const struct CfgStore* s,
    int32_t enum_id)
{
    return CfgStore_Enum(s, enum_id)->count;
}

/* ENUM_GETINPUTS 8020: the keys in cache order. Writes min(count, cap);
 * returns count. */
int32_t
CfgStore_EnumKeys(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t* out,
    int32_t cap);

/* --------------------------------------------------------- inv, mapel --- */

/* INV_SIZE 3304 (0 for a missing inv) */
static inline int32_t
CfgStore_InvSize(
    const struct CfgStore* s,
    int32_t inv_id)
{
    return ((const uint16_t*)cfgstore_at(s, s->inv_size))[cfgstore_clamp(inv_id, s->inv_count)];
}

static inline const struct CfgStore_MapElement*
CfgStore_MapElement(
    const struct CfgStore* s,
    int32_t id)
{
    return (const struct CfgStore_MapElement*)cfgstore_at(s, s->mapelement) +
           cfgstore_clamp(id, s->mapelement_count);
}

/* MEC_TEXT 6693 (NULL: the op pushes "") */
static inline const char*
CfgStore_MapElementText(
    const struct CfgStore* s,
    int32_t id)
{
    return CfgStore_String(s, CfgStore_MapElement(s, id)->text);
}

/* ------------------------------------------------------------------ db --- */

/* What DB_GETFIELD / DB_GETFIELDCOUNT read: a view of one column's values,
 * the row's own, else the table's default; tuple_count 0 when neither. */
struct CfgStore_DbField
{
    const uint32_t* values; /* [tuple_count * type_count]: int, or string ref */
    const int32_t* types;   /* [type_count] ScriptVarType codes */
    int32_t tuple_count;
    int32_t type_count;
};

static inline uint32_t
cfgstore_dbrow_meta(
    const struct CfgStore* s,
    int32_t row_id)
{
    if( (uint32_t)row_id >= s->dbrow_count )
        return CFGSTORE_DBROW_NONE;
    return ((const uint32_t*)cfgstore_at(s, s->dbrow_meta))[row_id];
}

/* DB_GETROWTABLE 7505 (-1 for a missing row) */
static inline int32_t
CfgStore_DbRowTable(
    const struct CfgStore* s,
    int32_t row_id)
{
    uint32_t meta = cfgstore_dbrow_meta(s, row_id);
    return meta >= CFGSTORE_DBROW_TABLELESS ? -1 : (int32_t)(meta >> 16);
}

static inline const struct CfgStore_DbTable*
cfgstore_dbtable(
    const struct CfgStore* s,
    uint32_t table)
{
    uint32_t off;
    if( table >= s->dbtable_count )
        return NULL;
    off = ((const uint32_t*)cfgstore_at(s, s->dbtable_dir))[table];
    return off ? (const struct CfgStore_DbTable*)cfgstore_at(s, s->db + off) : NULL;
}

static inline const struct CfgStore_DbColumn*
cfgstore_dbcolumn(
    const struct CfgStore_DbTable* t,
    uint32_t column)
{
    return t && column < t->column_count ? (const struct CfgStore_DbColumn*)(t + 1) + column : NULL;
}

/* The column `column_ref` names ((table << 12) | (column << 4) | tuple + 1)
 * of `row_id`: the row's own values (its own table's column), else the
 * referenced table's default, else nothing. Returns 1 when either exists. */
static inline int
CfgStore_DbFieldOf(
    const struct CfgStore* s,
    int32_t row_id,
    int32_t column_ref,
    struct CfgStore_DbField* out)
{
    uint32_t meta = cfgstore_dbrow_meta(s, row_id);
    uint32_t column = ((uint32_t)column_ref >> 4) & 0xFFu;
    const struct CfgStore_DbColumn* c;
    if( meta < CFGSTORE_DBROW_TABLELESS )
    {
        uint32_t rank = meta & 0xFFFFu;
        c = cfgstore_dbcolumn(cfgstore_dbtable(s, meta >> 16), column);
        if( c && c->shape == CFGSTORE_DBCOL_FIXED )
        {
            const uint32_t* data = (const uint32_t*)cfgstore_at(s, s->db + c->data);
            if( data[rank >> 5] >> (rank & 31) & 1u )
            {
                const struct CfgStore_DbTable* t = cfgstore_dbtable(s, meta >> 16);
                out->values = data + ((t->row_count + 31) >> 5) + rank * c->type_count;
                out->types = (const int32_t*)cfgstore_at(s, s->db + c->types);
                out->tuple_count = 1;
                out->type_count = c->type_count;
                return 1;
            }
        }
        else if( c && c->shape == CFGSTORE_DBCOL_BLOCKS )
        {
            uint32_t off = ((const uint32_t*)cfgstore_at(s, s->db + c->data))[rank];
            if( off )
            {
                const uint32_t* block = (const uint32_t*)cfgstore_at(s, s->db + off);
                out->values = block + 1;
                out->types = (const int32_t*)cfgstore_at(s, s->db + c->types);
                out->tuple_count = (int32_t)block[0];
                out->type_count = c->type_count;
                return 1;
            }
        }
    }
    c = cfgstore_dbcolumn(cfgstore_dbtable(s, (uint32_t)column_ref >> 12), column);
    if( c && c->default_block )
    {
        const uint32_t* block = (const uint32_t*)cfgstore_at(s, s->db + c->default_block);
        out->values = block + 1;
        out->types = (const int32_t*)cfgstore_at(s, s->db + c->types);
        out->tuple_count = (int32_t)block[0];
        out->type_count = c->type_count;
        return 1;
    }
    memset(out, 0, sizeof(*out));
    return 0;
}

/* The types a table declares for a column (for DB_GETFIELD's answer on a
 * missing row: one default per type). NULL when the table has no such column. */
const int32_t*
CfgStore_DbColumnTypes(
    const struct CfgStore* s,
    int32_t column_ref,
    int32_t* out_type_count);

/* DB_FIND 7500 / DB_FIND_REFINE 7507 / DB_LISTALL 7504: the rows whose
 * column holds `value` (an int, or for a string column a CP-1252 string
 * through ..._DbFindString). Returns the count and points *out_rows at the
 * row ids (uint32, ascending as the cache lists them); 0 when absent. The
 * ref's low nibble names the tuple field searched, field (nibble - 1); a
 * whole-tuple ref (nibble 0) searches field 0 and no other, as the reference
 * does (class692.java 96-102), so the op hands it the ref as it is. */
int32_t
CfgStore_DbFindInt(
    const struct CfgStore* s,
    int32_t column_ref,
    int32_t value,
    const uint32_t** out_rows);

int32_t
CfgStore_DbFindString(
    const struct CfgStore* s,
    int32_t column_ref,
    const char* value,
    const uint32_t** out_rows);

/* DB_LISTALL 7504: every row of a table. */
int32_t
CfgStore_DbListAll(
    const struct CfgStore* s,
    int32_t table_id,
    const uint32_t** out_rows);

/* ------------------------------------------------------------ lifetime --- */

/* Bytes the store occupies (its one block). */
static inline uint32_t
CfgStore_Bytes(const struct CfgStore* s)
{
    return s->total_bytes;
}

/* Gives the block back. NULL is accepted. */
void
CfgStore_Free(struct CfgStore* store);

#endif
