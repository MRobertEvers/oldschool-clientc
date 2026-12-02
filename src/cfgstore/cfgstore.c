/*
 * The CfgStore lookups that are not inline: the cold ones (a scan, a copy)
 * and the db index searches.
 */
#include "cfgstore/cfgstore.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

int32_t
CfgStore_ObjCountVariant(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t count)
{
    const uint32_t* keys;
    uint32_t lo = 0, hi;
    const struct
    {
        int32_t co[10];
        uint16_t obj[10];
    } * rec;
    int32_t pick = obj_id;
    assert(s);
    if( !(CfgStore_ObjHot(s, obj_id)->flags & CFGSTORE_OBJ_HAS_COUNTOBJ) || count <= 1 )
        return obj_id;
    keys = (const uint32_t*)cfgstore_at(s, s->obj_countobj_keys);
    hi = s->obj_countobj_count;
    while( lo < hi )
    {
        uint32_t mid = (lo + hi) >> 1;
        if( keys[mid] < (uint32_t)obj_id )
            lo = mid + 1;
        else
            hi = mid;
    }
    assert(lo < s->obj_countobj_count && keys[lo] == (uint32_t)obj_id);
    rec = (const void*)(cfgstore_at(s, s->obj_countobj_vals) + (size_t)lo * 60u);
    /* The reference's rule: the last variant whose threshold the count meets. */
    for( int k = 0; k < 10; k++ )
        if( count >= rec->co[k] && rec->co[k] != 0 )
            pick = rec->obj[k];
    return pick;
}

static int
contains_lower(
    const char* hay,
    const char* needle_lower)
{
    size_t n = strlen(needle_lower);
    if( n == 0 )
        return 1;
    for( const char* p = hay; *p; p++ )
    {
        size_t k = 0;
        while( k < n && p[k] )
        {
            unsigned char c = (unsigned char)p[k];
            if( c >= 'A' && c <= 'Z' )
                c = (unsigned char)(c + 32);
            if( c != (unsigned char)needle_lower[k] )
                break;
            k++;
        }
        if( k == n )
            return 1;
    }
    return 0;
}

const char*
CfgStore_ObjSearchName(
    const struct CfgStore* s,
    int32_t obj_id,
    int32_t free_world,
    char* buf,
    size_t buf_len)
{
    const struct CfgStore_ObjHot* o;
    const char* name;
    assert(s);
    assert(buf);
    assert(buf_len > 0);
    o = CfgStore_ObjHot(s, obj_id);
    name = CfgStore_String(s, o->name);
    if( !free_world || !(o->flags & CFGSTORE_OBJ_MEMBERS) ||
        (o->flags & (CFGSTORE_OBJ_CERT_TEMPLATE | CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE | CFGSTORE_OBJ_BOUGHT_TEMPLATE)) )
        return name;
    snprintf(buf, buf_len, "%s%s", name, CFGSTORE_OBJ_FREE_WORLD_SUFFIX);
    return buf;
}

int32_t
CfgStore_ObjFind(
    const struct CfgStore* s,
    const char* query_lower,
    int32_t buyable_only,
    int32_t free_world,
    int32_t* out_ids,
    int32_t cap)
{
    int32_t found = 0;
    char named[512];
    assert(s);
    assert(query_lower);
    for( uint32_t id = 0; id < s->obj_count; id++ )
    {
        const struct CfgStore_ObjHot* o = (const struct CfgStore_ObjHot*)cfgstore_at(s, s->obj_hot) + id;
        if( o->flags & (CFGSTORE_OBJ_CERT_TEMPLATE | CFGSTORE_OBJ_PLACEHOLDER_TEMPLATE) )
            continue;
        if( buyable_only && !(o->flags & CFGSTORE_OBJ_GE_BUYABLE) )
            continue;
        /* On a free world a members obj is not buyable (the reference clears
         * field5107 as it decodes the obj), so it is skipped here, before the
         * 250 cap counts it, as the reference's scan skips it. */
        if( buyable_only && free_world && (o->flags & CFGSTORE_OBJ_MEMBERS) )
            continue;
        if( !contains_lower(CfgStore_ObjSearchName(s, (int32_t)id, free_world, named, sizeof(named)), query_lower) )
            continue;
        if( found == 250 )
            return -1;
        if( found < cap )
            out_ids[found] = (int32_t)id;
        found++;
    }
    return found;
}

int
CfgStore_EnumHasKey(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t key)
{
    const struct CfgStore_Enum* e = CfgStore_Enum(s, enum_id);
    int32_t n;
    assert(s);
    n = e->count;
    if( e->order )
    {
        const int32_t* keys = (const int32_t*)((const uint8_t*)e + e->order);
        for( int32_t i = 0; i < n; i++ )
            if( keys[i] == key )
                return 1;
        return 0;
    }
    for( int32_t i = 0; i < n; i++ )
        if( ((const int32_t*)(e + 1))[i] == key )
            return 1;
    return 0;
}

int32_t
CfgStore_EnumKeys(
    const struct CfgStore* s,
    int32_t enum_id,
    int32_t* out,
    int32_t cap)
{
    const struct CfgStore_Enum* e = CfgStore_Enum(s, enum_id);
    const int32_t* keys;
    assert(s);
    keys = e->order ? (const int32_t*)((const uint8_t*)e + e->order) : (const int32_t*)(e + 1);
    for( int32_t i = 0; i < e->count && i < cap; i++ )
        out[i] = keys[i];
    return e->count;
}

const int32_t*
CfgStore_DbColumnTypes(
    const struct CfgStore* s,
    int32_t column_ref,
    int32_t* out_type_count)
{
    const struct CfgStore_DbColumn* c;
    assert(s);
    assert(out_type_count);
    *out_type_count = 0;
    c = cfgstore_dbcolumn(cfgstore_dbtable(s, (uint32_t)column_ref >> 12), ((uint32_t)column_ref >> 4) & 0xFFu);
    if( !c || !c->types )
        return NULL;
    *out_type_count = c->type_count;
    return (const int32_t*)cfgstore_at(s, s->db + c->types);
}

/* The index tuple a column ref names, or NULL. File = column + 1; the
 * tuple index below 0 is taken as 0 (class692.java:96-102). */
static const struct CfgStore_DbIndexTuple*
db_index_tuple(
    const struct CfgStore* s,
    uint32_t table,
    uint32_t file,
    int32_t tuple)
{
    uint32_t off;
    const uint32_t* t;
    const uint32_t* f;
    if( table >= s->dbindex_count )
        return NULL;
    off = ((const uint32_t*)cfgstore_at(s, s->dbindex_dir))[table];
    if( !off )
        return NULL;
    t = (const uint32_t*)cfgstore_at(s, s->db + off);
    if( file >= t[0] || !t[1 + file] )
        return NULL;
    f = (const uint32_t*)cfgstore_at(s, s->db + t[1 + file]);
    if( tuple < 0 )
        tuple = 0;
    if( (uint32_t)tuple >= f[0] )
        return NULL;
    return (const struct CfgStore_DbIndexTuple*)cfgstore_at(s, s->db + f[1 + tuple]);
}

static int32_t
db_rows_at(
    const struct CfgStore_DbIndexTuple* tu,
    uint32_t e,
    const uint16_t** out_rows)
{
    const uint32_t* keys = (const uint32_t*)(tu + 1);
    const uint32_t* starts = keys + tu->entry_count;
    const uint16_t* rows = (const uint16_t*)(starts + tu->entry_count + 1);
    *out_rows = rows + starts[e];
    return (int32_t)(starts[e + 1] - starts[e]);
}

int32_t
CfgStore_DbFindInt(
    const struct CfgStore* s,
    int32_t column_ref,
    int32_t value,
    const uint16_t** out_rows)
{
    const struct CfgStore_DbIndexTuple* tu;
    const int32_t* keys;
    uint32_t lo = 0, hi;
    assert(s);
    assert(out_rows);
    *out_rows = NULL;
    tu = db_index_tuple(s, (uint32_t)column_ref >> 12, (((uint32_t)column_ref >> 4) & 0xFFu) + 1u,
        (column_ref & 0xF) - 1);
    if( !tu || tu->base_type != 0 )
        return 0;
    keys = (const int32_t*)(tu + 1);
    hi = tu->entry_count;
    while( lo < hi )
    {
        uint32_t mid = (lo + hi) >> 1;
        if( keys[mid] < value )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo >= tu->entry_count || keys[lo] != value )
        return 0;
    return db_rows_at(tu, lo, out_rows);
}

int32_t
CfgStore_DbFindString(
    const struct CfgStore* s,
    int32_t column_ref,
    const char* value,
    const uint16_t** out_rows)
{
    const struct CfgStore_DbIndexTuple* tu;
    const uint32_t* keys;
    uint32_t lo = 0, hi;
    assert(s);
    assert(value);
    assert(out_rows);
    *out_rows = NULL;
    tu = db_index_tuple(s, (uint32_t)column_ref >> 12, (((uint32_t)column_ref >> 4) & 0xFFu) + 1u,
        (column_ref & 0xF) - 1);
    if( !tu || tu->base_type != 2 )
        return 0;
    keys = (const uint32_t*)(tu + 1);
    hi = tu->entry_count;
    while( lo < hi )
    {
        uint32_t mid = (lo + hi) >> 1;
        if( strcmp(CfgStore_String(s, keys[mid]), value) < 0 )
            lo = mid + 1;
        else
            hi = mid;
    }
    if( lo >= tu->entry_count || strcmp(CfgStore_String(s, keys[lo]), value) != 0 )
        return 0;
    return db_rows_at(tu, lo, out_rows);
}

int32_t
CfgStore_DbListAll(
    const struct CfgStore* s,
    int32_t table_id,
    const uint16_t** out_rows)
{
    const struct CfgStore_DbIndexTuple* tu;
    const int32_t* keys;
    assert(s);
    assert(out_rows);
    *out_rows = NULL;
    tu = db_index_tuple(s, (uint32_t)table_id, 0, 0);
    if( !tu || tu->entry_count == 0 )
        return 0;
    /* The master file's one key is Integer 0 (S:58893-58922). */
    keys = (const int32_t*)(tu + 1);
    for( uint32_t e = 0; e < tu->entry_count; e++ )
        if( keys[e] == 0 )
            return db_rows_at(tu, e, out_rows);
    return 0;
}
