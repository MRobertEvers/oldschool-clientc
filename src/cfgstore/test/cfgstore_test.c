/*
 * CfgStore against the cache, exhaustively.
 *
 *   make -C src test-cfgstore [CFGSTORE_CACHE=<dat2 dir>]   (default: ../cache.osrs242)
 *
 * For every id of every kind the store holds, and every field a script op
 * reads, the store's answer must equal what the rscache decoders give for
 * that record with the reference client's rules on top (deob 242: defaults
 * of a missing record, an obj's note / bought / placeholder templates, an
 * enum's first-match scan and its defaults, a db row's column falling back
 * to its table's default). The oracle below works on the decoded structs
 * directly -- linear scans, no layout -- so a layout bug cannot hide in it.
 *
 * Also: ids and keys outside every range answer the defaults; a random
 * stream of lookups agrees with the oracle; the build is deterministic
 * (whole-run, time-sliced and a second decompress give the same bytes).
 */
#include "cfgstore/cfgstore.h"
#include "cfgstore/cfgstore_build.h"
#include "cfgstore/cfgstore_disk.h"
#include "mem/torirs_mem.h"

#include <rscache.h>
#include "dat2disk.h"
#include "datatypes/dat2_config_db.h"
#include "datatypes/dat2_config_enum.h"
#include "datatypes/dat2_config_inv.h"
#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_config_mapelement.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_config_param.h"
#include "datatypes/dat2_config_struct.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static long g_checks;
static long g_fail;
static const struct CfgStore* S;
static struct CfgStore_Input* IN;

#define CHECK(cond, ...)                                                        \
    do                                                                          \
    {                                                                           \
        g_checks++;                                                             \
        if( !(cond) )                                                           \
        {                                                                       \
            if( g_fail++ < 40 )                                                 \
            {                                                                   \
                printf("cfgstore-test: FAIL %s:%d: ", __FILE__, __LINE__);      \
                printf(__VA_ARGS__);                                            \
                printf("\n");                                                   \
            }                                                                   \
        }                                                                       \
    } while( 0 )

static int
str_eq(
    const char* a,
    const char* b)
{
    /* null-sentinel: two NULLs are equal */
    if( !a || !b )
        return a == b;
    return strcmp(a, b) == 0;
}

static int
group_index(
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

static int
max_id(const struct CfgStore_Group* g)
{
    return g->count ? g->ids[g->count - 1] : -1;
}

/* ------------------------------------------------------------ params --- */

struct oparam
{
    int present;
    int base; /* CfgStore_ParamBase */
    int default_int;
    const char* default_string;
    int autodisable;
};

static struct oparam* g_params;
static int g_param_n;

static struct oparam
oracle_param(int id)
{
    struct oparam none = { 0, CFGSTORE_PARAM_INT, 0, NULL, 1 };
    if( id < 0 || id >= g_param_n || !g_params[id].present )
        return none;
    return g_params[id];
}

static void
load_params(void)
{
    const struct CfgStore_Group* g = &IN->params;
    g_param_n = max_id(g) + 1;
    g_params = calloc((size_t)g_param_n + 1, sizeof(*g_params));
    for( int i = 0; i < g->count; i++ )
    {
        struct RSCache_Dat2ConfigParam p;
        struct oparam* o = &g_params[g->ids[i]];
        memset(&p, 0, sizeof(p));
        RSCache_Dat2ConfigParamInit(&p);
        RSCache_Dat2ConfigParamDecodeInplace(&p, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        o->present = 1;
        o->base = p.type == 's' ? CFGSTORE_PARAM_STRING
                                : ((unsigned char)p.type == 0xCF ? CFGSTORE_PARAM_LONG : CFGSTORE_PARAM_INT);
        o->default_int = p.default_int;
        o->default_string = p.default_string ? strdup(p.default_string) : NULL;
        o->autodisable = p.auto_disable != 0;
        RSCache_Dat2ConfigParamFreeInplace(&p);
    }
}

static void
test_params(void)
{
    for( int id = -3; id < g_param_n + 3; id++ )
    {
        struct oparam o = oracle_param(id);
        const struct CfgStore_ParamType* t = CfgStore_ParamType(S, id);
        CHECK(t->base == o.base, "param %d base %d want %d", id, t->base, o.base);
        CHECK(t->default_int == o.default_int, "param %d default_int", id);
        if( o.base == CFGSTORE_PARAM_STRING )
            CHECK(str_eq(CfgStore_String(S, t->default_ref), o.default_string), "param %d default string", id);
        CHECK(t->autodisable == o.autodisable, "param %d autodisable", id);
    }
}

/* A record's param, the reference's way: typed by the ParamType; a value of
 * the other kind is the reference's exception (the store leaves it out and
 * counts it: zero in this cache, checked by the build stats). */
static void
check_params_of(
    const char* kind,
    int id,
    const struct RSCache_Params* p,
    int32_t (*get_int)(const struct CfgStore*, int32_t, int32_t),
    const char* (*get_str)(const struct CfgStore*, int32_t, int32_t))
{
    int probe[4] = { 0, 1, 1275, 5000 };
    for( int i = 0; p && i < p->count; i++ )
    {
        int key = p->keys[i], last = i;
        struct oparam t = oracle_param(key);
        for( int k = i + 1; k < p->count; k++ )
            if( p->keys[k] == key )
                last = k; /* a repeated key: the later value */
        if( last != i )
            continue;
        if( t.base == CFGSTORE_PARAM_STRING )
            CHECK(str_eq(get_str(S, id, key), (const char*)p->values[i]), "%s %d param %d string", kind, id, key);
        else if( p->kinds[i] == RSCACHE_PARAM_LONG )
            CHECK(get_int(S, id, key) == (int32_t)*(int64_t*)p->values[i], "%s %d param %d long", kind, id, key);
        else if( t.base == CFGSTORE_PARAM_INT )
            CHECK(get_int(S, id, key) == *(int*)p->values[i], "%s %d param %d = %d want %d", kind, id, key,
                get_int(S, id, key), *(int*)p->values[i]);
    }
    for( int k = 0; k < 4; k++ )
    {
        int key = probe[k], has = 0;
        struct oparam t = oracle_param(key);
        for( int i = 0; p && i < p->count; i++ )
            has |= p->keys[i] == key;
        if( has )
            continue;
        if( t.base == CFGSTORE_PARAM_STRING )
            CHECK(str_eq(get_str(S, id, key), t.default_string), "%s %d absent param %d string", kind, id, key);
        else
            CHECK(get_int(S, id, key) == t.default_int, "%s %d absent param %d", kind, id, key);
    }
}

/* ---------------------------------------------------------------- obj --- */

struct oobj
{
    struct RSCache_Dat2ConfigObj* r; /* NULL: missing */
    int done;
    const char* name;
    const char* desc;
    int cost, stack, members, tradeable, ge_sell, ge_buy;
    int category, weight, wearpos[3];
    int pose[6]; /* zoom2d xan2d yan2d zan2d offx offy */
    const char* iops[5];
    const char* ops[5];
    int subops_from; /* whose subops: own id, or the bought link */
    int subops_op_limit;
};

static struct oobj* g_objs;
static int g_obj_n;
static struct oobj g_obj_missing;

static struct oobj*
oobj_at(int id)
{
    return id >= 0 && id < g_obj_n ? &g_objs[id] : &g_obj_missing;
}

static void
oobj_base(
    struct oobj* o,
    int id)
{
    struct RSCache_Dat2ConfigObj* r = o->r;
    o->subops_from = id;
    o->subops_op_limit = 5;
    if( !r )
    {
        o->name = "null";
        o->desc = "null";
        o->cost = 1;
        o->tradeable = 0;
        o->category = -1;
        o->wearpos[0] = o->wearpos[1] = o->wearpos[2] = -1;
        o->pose[0] = 2000;
        o->iops[4] = "Drop";
        o->ops[2] = "Take";
        o->subops_from = -1;
        return;
    }
    o->name = r->name;
    o->desc = r->examine ? r->examine : "null";
    o->cost = r->cost;
    o->stack = r->stacking_behaviour;
    o->members = r->is_members;
    o->tradeable = r->tradeable;
    o->ge_sell = o->ge_buy = r->ge_tradeable;
    o->category = r->category;
    o->weight = r->stacking_behaviour == 1 ? 0 : r->weight;
    o->wearpos[0] = r->wearpos_1;
    o->wearpos[1] = r->wearpos_2;
    o->wearpos[2] = r->wearpos_3;
    o->pose[0] = r->zoom2d;
    o->pose[1] = r->xan2d;
    o->pose[2] = r->yan2d;
    o->pose[3] = r->zan2d;
    o->pose[4] = r->offset_x2d;
    o->pose[5] = r->offset_y2d;
    for( int k = 0; k < 5; k++ )
    {
        o->iops[k] = r->if_actions[k] ? r->if_actions[k] : (k == 4 ? "Drop" : NULL);
        o->ops[k] = r->actions[k] ? r->actions[k] : (k == 2 && !r->hidden_actions[k] ? "Take" : NULL);
    }
}

static void
oobj_resolve(int id)
{
    struct oobj* o = oobj_at(id);
    struct RSCache_Dat2ConfigObj* r = o->r;
    struct oobj *t, *l;
    if( o->done )
        return;
    o->done = 1;
    oobj_base(o, id);
    if( !r || (r->noted_template == -1 && r->bought_template_id == -1 && r->placeholder_template_id == -1) )
        return;
    if( r->noted_template != -1 )
    {
        oobj_resolve(r->noted_template);
        oobj_resolve(r->noted_id);
        t = oobj_at(r->noted_template);
        l = oobj_at(r->noted_id);
    }
    else if( r->bought_template_id != -1 )
    {
        oobj_resolve(r->bought_template_id);
        oobj_resolve(r->bought_id);
        t = oobj_at(r->bought_template_id);
        l = oobj_at(r->bought_id);
    }
    else
    {
        oobj_resolve(r->placeholder_template_id);
        oobj_resolve(r->placeholder_id);
        t = oobj_at(r->placeholder_template_id);
        l = oobj_at(r->placeholder_id);
    }
    memcpy(o->pose, t->pose, sizeof(o->pose));
    if( r->noted_template != -1 )
    {
        o->name = l->name;
        o->desc = "Swap this note at any bank for the equivalent item";
        o->members = l->members;
        o->cost = l->cost;
        o->tradeable = l->tradeable;
        o->stack = 1;
    }
    if( r->bought_template_id != -1 )
    {
        o->name = l->name;
        o->desc = l->desc;
        o->members = l->members;
        o->stack = l->stack;
        o->category = l->category;
        memcpy(o->wearpos, l->wearpos, sizeof(o->wearpos));
        o->weight = l->weight;
        memcpy(o->ops, l->ops, sizeof(o->ops));
        for( int k = 0; k < 4; k++ )
            o->iops[k] = l->iops[k];
        o->iops[4] = "Discard";
        o->subops_from = l->subops_from;
        o->subops_op_limit = 4;
        o->cost = 0;
        o->tradeable = o->ge_sell = o->ge_buy = 0;
    }
    if( r->placeholder_template_id != -1 )
    {
        o->stack = t->stack;
        o->category = t->category;
        o->name = l->name;
        o->desc = l->desc;
        o->cost = 0;
        o->members = 0;
        o->tradeable = o->ge_sell = o->ge_buy = 0;
    }
}

static const char*
oobj_subop(
    int id,
    int op,
    int sub)
{
    struct oobj* o = oobj_at(id);
    struct RSCache_Dat2ConfigObj* r;
    if( op < 0 || op >= 5 || sub < 0 || sub >= 20 || o->subops_from < 0 || op >= o->subops_op_limit )
        return NULL;
    r = oobj_at(o->subops_from)->r;
    if( !r || !r->sub_actions[op] )
        return NULL;
    return r->sub_actions[op][sub];
}

static int
ref_shiftclick(int id)
{
    struct oobj* o = oobj_at(id);
    int v = o->r ? o->r->shift_click_drop_index : -2;
    if( v >= 0 && v < 5 )
        return o->iops[v] ? v : -1;
    if( v == -2 )
        return o->iops[4] && strcasecmp(o->iops[4], "Drop") == 0 ? 4 : -1;
    return -1;
}

static void
load_objs(void)
{
    const struct CfgStore_Group* g = &IN->obj;
    g_obj_n = max_id(g) + 1;
    g_objs = calloc((size_t)g_obj_n + 1, sizeof(*g_objs));
    for( int i = 0; i < g->count; i++ )
        g_objs[g->ids[i]].r = RSCache_Dat2ConfigObjNewDecodeProfile(IN->profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    for( int id = 0; id < g_obj_n; id++ )
        oobj_resolve(id);
    oobj_resolve(-1);
}

static void
test_objs(void)
{
    static const int counts[] = { 0, 1, 2, 3, 4, 5, 10, 25, 100, 1000, 10000, 100000, INT_MAX };
    for( int id = -2; id < g_obj_n + 2; id++ )
    {
        struct oobj* o = oobj_at(id);
        struct RSCache_Dat2ConfigObj* r = o->r;
        const struct CfgStore_ObjCold* c = CfgStore_ObjCold(S, id);
        int cert_t = r ? r->noted_template : -1, cert_l = r ? r->noted_id : -1;
        int ph_t = r ? r->placeholder_template_id : -1, ph_l = r ? r->placeholder_id : -1;
        CHECK(str_eq(CfgStore_ObjName(S, id), o->name), "obj %d name '%s' want '%s'", id, CfgStore_ObjName(S, id),
            o->name);
        CHECK(str_eq(CfgStore_ObjDesc(S, id), o->desc), "obj %d desc", id);
        CHECK(CfgStore_ObjCost(S, id) == o->cost, "obj %d cost", id);
        CHECK(CfgStore_ObjStackable(S, id) == o->stack, "obj %d stack", id);
        CHECK(CfgStore_ObjMembers(S, id) == o->members, "obj %d members", id);
        CHECK(CfgStore_ObjGeSellable(S, id) == o->ge_sell, "obj %d ge sell", id);
        CHECK(CfgStore_ObjGeBuyable(S, id) == o->ge_buy, "obj %d ge buy", id);
        CHECK(((CfgStore_ObjHot(S, id)->flags & CFGSTORE_OBJ_TRADEABLE) != 0) == (o->tradeable != 0),
            "obj %d tradeable", id);
        /* The reference's 4205..4209 (S:54916-55267). */
        CHECK(CfgStore_ObjCert(S, id) == (cert_t == -1 && cert_l >= 0 ? cert_l : id), "obj %d cert", id);
        CHECK(CfgStore_ObjUncert(S, id) == (cert_t >= 0 && cert_l >= 0 ? cert_l : id), "obj %d uncert", id);
        CHECK(CfgStore_ObjPlaceholder(S, id) == (ph_t == -1 && ph_l >= 0 ? ph_l : id), "obj %d placeholder", id);
        CHECK(CfgStore_ObjUnplaceholder(S, id) == (ph_t >= 0 && ph_l >= 0 ? ph_l : id), "obj %d unplaceholder",
            id);
        for( int k = -1; k <= 5; k++ )
        {
            CHECK(str_eq(CfgStore_ObjIop(S, id, k), k >= 0 && k < 5 ? o->iops[k] : NULL), "obj %d iop %d", id, k);
            CHECK(str_eq(CfgStore_ObjOp(S, id, k), k >= 0 && k < 5 ? o->ops[k] : NULL), "obj %d op %d", id, k);
        }
        for( int k = -1; k <= 5; k++ )
            for( int sub = -1; sub <= 20; sub++ )
                CHECK(str_eq(CfgStore_ObjIopSubop(S, id, k, sub), oobj_subop(id, k, sub)), "obj %d subop %d/%d", id,
                    k, sub);
        CHECK(CfgStore_ObjShiftClickIop(S, id) == ref_shiftclick(id), "obj %d shiftclick %d want %d", id,
            CfgStore_ObjShiftClickIop(S, id), ref_shiftclick(id));
        CHECK(c->category == o->category, "obj %d category", id);
        CHECK(c->weight == o->weight, "obj %d weight", id);
        for( int k = 0; k < 3; k++ )
            CHECK(c->wearpos[k] == o->wearpos[k], "obj %d wearpos", id);
        CHECK(c->zoom2d == o->pose[0] && c->xan2d == o->pose[1] && c->yan2d == o->pose[2] &&
                  c->zan2d == o->pose[3] && c->offset_x2d == o->pose[4] && c->offset_y2d == o->pose[5],
            "obj %d pose", id);
        CHECK(CfgStore_ObjById(S, id) == (id >= 0 && id < g_obj_n ? id : -1), "obj %d byid", id);
        check_params_of("obj", id, r ? &r->params : NULL, CfgStore_ObjParamInt, CfgStore_ObjParamString);
        for( int k = 0; k < (int)(sizeof(counts) / sizeof(counts[0])); k++ )
        {
            int want = id, n = counts[k];
            if( r && n > 1 )
            {
                int pick = -1;
                for( int v = 0; v < 10; v++ )
                    if( r->count_obj[v] > 0 && n >= r->count_co[v] && r->count_co[v] != 0 )
                        pick = r->count_obj[v];
                if( pick != -1 )
                    want = pick;
            }
            CHECK(CfgStore_ObjCountVariant(S, id, n) == want, "obj %d count variant for %d", id, n);
        }
    }
}

/* The reference's OC_FIND filter (S:36503-36578), without its sort. On a
 * free world it scans the objs as it decodes them there (class411.java
 * 795-825): a members obj not buyable, its name with " (Members)" unless it
 * is a note, bought form or placeholder -- both met before the 250 cap. */
static void
test_obj_find(void)
{
    static const char* queries[] = { "rune", "dragon", "coins", "zzzz", "", "a", "(", "potion(4)", "(members)",
        "bolts" };
    static int32_t got[256];
    for( int q = 0; q < (int)(sizeof(queries) / sizeof(queries[0])); q++ )
        for( int buy = 0; buy < 2; buy++ )
            for( int free_world = 0; free_world < 2; free_world++ )
            {
                int32_t n = CfgStore_ObjFind(S, queries[q], buy, free_world, got, 256);
                int want = 0, over = 0;
                for( int id = 0; id < g_obj_n && !over; id++ )
                {
                    struct oobj* o = &g_objs[id];
                    char named[600];
                    char lower[600];
                    size_t k;
                    int const members_here = free_world && o->members;
                    if( o->r && (o->r->noted_template != -1 || o->r->placeholder_template_id != -1) )
                        continue;
                    if( buy && (!o->ge_buy || members_here) )
                        continue;
                    snprintf(named, sizeof(named), "%s%s", o->name,
                        members_here && !(o->r && o->r->bought_template_id != -1) ? " (Members)" : "");
                    for( k = 0; named[k] && k < sizeof(lower) - 1; k++ )
                        lower[k] = (char)((named[k] >= 'A' && named[k] <= 'Z') ? named[k] + 32 : named[k]);
                    lower[k] = 0;
                    if( !strstr(lower, queries[q]) )
                        continue;
                    if( want == 250 )
                    {
                        over = 1;
                        break;
                    }
                    if( n >= 0 && want < n )
                        CHECK(got[want] == id, "oc_find '%s' free=%d #%d", queries[q], free_world, want);
                    want++;
                }
                CHECK(n == (over ? -1 : want), "oc_find '%s' buy=%d free=%d count %d want %d", queries[q], buy,
                    free_world, n, over ? -1 : want);
                /* "(": more than 250 GE-buyable objs on a members world, fewer on a
                 * free one -- the pair that tells "before the cap" from "after". */
                if( buy && strcmp(queries[q], "(") == 0 )
                    printf("cfgstore-test: oc_find '%s' buy=%d free=%d: %d\n", queries[q], buy, free_world, n);
            }
}

/* ---------------------------------------------------------- npc, loc --- */

static void
test_npcs(void)
{
    const struct CfgStore_Group* g = &IN->npc;
    for( int id = -2; id < max_id(g) + 3; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigNpc* r =
            i >= 0 ? RSCache_Dat2ConfigNpcNewDecodeProfile(IN->profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i)) : NULL;
        CHECK(str_eq(CfgStore_NpcName(S, id), r ? r->name : "null"), "npc %d name", id);
        CHECK(CfgStore_NpcCombatLevel(S, id) == (r ? r->combat_level : -1), "npc %d combat", id);
        check_params_of("npc", id, r ? &r->params : NULL, CfgStore_NpcParamInt, CfgStore_NpcParamString);
        if( r )
            RSCache_Dat2ConfigNpcFree(r);
    }
}

static void
test_locs(void)
{
    const struct CfgStore_Group* g = &IN->loc;
    for( int id = -2; id < max_id(g) + 70; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigLoc* r =
            i >= 0 ? RSCache_Dat2ConfigLocNewDecodeProfile(IN->profile, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i)) : NULL;
        check_params_of("loc", id, r ? &r->params : NULL, CfgStore_LocParamInt, CfgStore_LocParamString);
        if( r )
            RSCache_Dat2ConfigLocFree(r);
    }
}

/* ------------------------------------------------------------ structs --- */

static void
test_structs(void)
{
    const struct CfgStore_Group* g = &IN->structs;
    for( int id = -2; id < max_id(g) + 3; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigStruct r;
        memset(&r, 0, sizeof(r));
        if( i >= 0 )
            RSCache_Dat2ConfigStructDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        check_params_of("struct", id, i >= 0 ? &r.params : NULL, CfgStore_StructParamInt, CfgStore_StructParamString);
        if( i >= 0 )
            RSCache_Dat2ConfigStructFreeInplace(&r);
    }
}

/* -------------------------------------------------------------- enums --- */

static void
check_enum_key(
    int id,
    const struct RSCache_Dat2ConfigEnum* e,
    int key)
{
    int string_out = e && (e->string_values || e->output_is_string);
    const char* dstr = e && e->default_string ? e->default_string : "null";
    int found = -1;
    for( int i = 0; e && i < e->count; i++ )
        if( e->keys[i] == key )
        {
            found = i; /* the first wins: the reference's linear scan */
            break;
        }
    CHECK(CfgStore_EnumHasKey(S, id, key) == (found >= 0), "enum %d haskey %d", id, key);
    if( string_out )
    {
        const char* want = found >= 0 ? (e->string_values ? e->string_values[found] : NULL) : dstr;
        CHECK(str_eq(CfgStore_EnumString(S, id, key), want), "enum %d key %d string", id, key);
    }
    else
    {
        int want = found >= 0 ? (e->int_values ? e->int_values[found] : 0) : (e ? e->default_int : 0);
        CHECK(CfgStore_EnumInt(S, id, key) == want, "enum %d key %d = %d want %d", id, key,
            CfgStore_EnumInt(S, id, key), want);
        CHECK(str_eq(CfgStore_EnumString(S, id, key), dstr), "enum %d key %d default string", id, key);
    }
}

static void
test_enums(void)
{
    const struct CfgStore_Group* g = &IN->enums;
    static int32_t keys[1 << 16];
    for( int id = -2; id < max_id(g) + 3; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigEnum e;
        int32_t n;
        int lo = INT_MAX, hi = INT_MIN;
        memset(&e, 0, sizeof(e));
        if( i >= 0 )
            RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        CHECK(CfgStore_EnumCount(S, id) == e.count, "enum %d count", id);
        CHECK(CfgStore_EnumInputType(S, id) == (unsigned char)e.input_type, "enum %d in type", id);
        CHECK(CfgStore_EnumOutputType(S, id) == (unsigned char)e.output_type, "enum %d out type", id);
        n = CfgStore_EnumKeys(S, id, keys, 1 << 16);
        CHECK(n == e.count, "enum %d keys count", id);
        for( int k = 0; k < e.count && k < (1 << 16); k++ )
            CHECK(keys[k] == e.keys[k], "enum %d key order %d", id, k);
        for( int k = 0; k < e.count; k++ )
        {
            check_enum_key(id, i >= 0 ? &e : NULL, e.keys[k]);
            if( e.keys[k] < lo )
                lo = e.keys[k];
            if( e.keys[k] > hi )
                hi = e.keys[k];
        }
        {
            int absent[] = { INT_MIN, INT_MAX, -1, 0, 1, lo - 1, hi + 1, (lo / 2 + hi / 2) | 1 };
            for( int k = 0; k < (int)(sizeof(absent) / sizeof(absent[0])); k++ )
                check_enum_key(id, i >= 0 ? &e : NULL, absent[k]);
            /* Every key of a DIRECT span's gaps. */
            if( e.count > 0 && (long)hi - lo < 4096 )
                for( long k = lo; k <= hi; k++ )
                    check_enum_key(id, i >= 0 ? &e : NULL, (int)k);
        }
        if( i >= 0 )
            RSCache_Dat2ConfigEnumFreeInplace(&e);
    }
}

/* ---------------------------------------------------------- inv, mapel --- */

static void
test_inv_mapel(void)
{
    const struct CfgStore_Group* g = &IN->inv;
    for( int id = -2; id < max_id(g) + 3; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigInv r;
        memset(&r, 0, sizeof(r));
        if( i >= 0 )
            RSCache_Dat2ConfigInvDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        CHECK(CfgStore_InvSize(S, id) == (i >= 0 ? r.size : 0), "inv %d size", id);
        if( i >= 0 )
            RSCache_Dat2ConfigInvFreeInplace(&r);
    }
    g = &IN->mapelement;
    for( int id = -2; id < max_id(g) + 3; id++ )
    {
        int i = group_index(g, id);
        struct RSCache_MapElement r;
        const struct CfgStore_MapElement* m = CfgStore_MapElement(S, id);
        memset(&r, 0, sizeof(r));
        RSCache_MapElementInit(&r);
        if( i >= 0 )
            RSCache_MapElementDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        CHECK(str_eq(CfgStore_MapElementText(S, id), i >= 0 ? r.name : NULL), "mapelement %d text", id);
        CHECK(m->sprite == (i >= 0 ? r.sprite_id : -1), "mapelement %d sprite", id);
        CHECK(m->category == (i >= 0 ? r.category : -1), "mapelement %d category", id);
        CHECK(m->text_size == (i >= 0 ? r.text_size : 0), "mapelement %d text size", id);
        RSCache_MapElementFreeInplace(&r);
    }
}

/* ----------------------------------------------------------------- db --- */

static struct RSCache_Dat2ConfigDbTable* g_tables;
static int g_table_n;

static const struct RSCache_DbColumn*
table_column(
    int table,
    int column)
{
    if( table < 0 || table >= g_table_n || column < 0 || column >= g_tables[table].column_count )
        return NULL;
    return g_tables[table].columns[column].present ? &g_tables[table].columns[column] : NULL;
}

static void
check_field(
    int row,
    const struct RSCache_Dat2ConfigDbRow* r,
    int ref_table,
    int column)
{
    struct CfgStore_DbField f;
    const struct RSCache_DbColumn* want = NULL;
    int ref = (ref_table << 12) | (column << 4);
    int got;
    if( r && column < r->column_count && r->columns[column].present )
        want = &r->columns[column];
    else
    {
        want = table_column(ref_table, column);
        if( want && want->tuple_count <= 0 )
            want = NULL; /* a column without a default */
    }
    got = CfgStore_DbFieldOf(S, row, ref, &f);
    CHECK(got == (want != NULL), "db row %d table %d column %d exists %d", row, ref_table, column, got);
    if( !want || !got )
        return;
    CHECK(f.tuple_count == want->tuple_count, "db row %d column %d tuples %d want %d", row, column, f.tuple_count,
        want->tuple_count);
    CHECK(f.type_count == want->type_count, "db row %d column %d types", row, column);
    for( int t = 0; t < want->type_count && t < f.type_count; t++ )
        CHECK(f.types[t] == want->types[t], "db row %d column %d type %d", row, column, t);
    for( int v = 0; v < want->tuple_count * want->type_count && f.tuple_count == want->tuple_count; v++ )
    {
        if( want->values[v].is_string )
            CHECK(str_eq(CfgStore_String(S, f.values[v]), want->values[v].string_value), "db row %d col %d v %d", row,
                column, v);
        else
            CHECK((int32_t)f.values[v] == want->values[v].int_value, "db row %d col %d v %d", row, column, v);
    }
}

/* DB_FIND's whole-tuple ref (field nibble 0) searches field 0 of the tuple
 * and no other, as the reference does (class692.java 96-102: a field below
 * 0 is 0; Statics.java 58710-58717): for any field's value, it finds exactly
 * the rows field 0 holds that value in -- none when field 0 never holds it,
 * or holds another type. */
static void
check_whole_tuple(
    const struct RSCache_DbIndexFile* x,
    int table,
    int t,
    const struct RSCache_DbIndexEntry* en)
{
    static int g_example_shown;
    const struct RSCache_DbIndexTuple* tu = &x->tuples[t];
    const struct RSCache_DbIndexTuple* t0 = &x->tuples[0];
    const struct RSCache_DbIndexEntry* want = NULL;
    const uint16_t* rows = NULL;
    int whole = (table << 12) | ((x->file_id - 1) << 4);
    int32_t n;

    if( t0->base_type == tu->base_type )
        for( int e = 0; e < t0->entry_count && !want; e++ )
        {
            const struct RSCache_DbIndexEntry* e0 = &t0->entries[e];
            if( tu->base_type == RSCACHE_DB_BASE_STRING
                    ? strcmp(e0->string_value ? e0->string_value : "", en->string_value ? en->string_value : "") == 0
                    : e0->int_value == en->int_value )
                want = e0;
        }
    if( tu->base_type == RSCACHE_DB_BASE_STRING )
        n = CfgStore_DbFindString(S, whole, en->string_value ? en->string_value : "", &rows);
    else
        n = CfgStore_DbFindInt(S, whole, en->int_value, &rows);
    CHECK(n == (want ? want->row_count : 0), "dbindex %d column %d whole-tuple ref, field %d's value: %d rows want %d",
        table, x->file_id - 1, t, n, want ? want->row_count : 0);
    for( int q = 0; want && q < n && q < want->row_count; q++ )
        CHECK(rows[q] == want->row_ids[q], "dbindex %d whole-tuple row order", table);
    if( t > 0 && !want && tu->base_type == RSCACHE_DB_BASE_INT && !g_example_shown )
    {
        g_example_shown = 1;
        printf("cfgstore-test: whole-tuple: table %d column %d field %d holds %d in %d rows; field 0 never does\n",
            table, x->file_id - 1, t, en->int_value, en->row_count);
    }
}

static void
test_db(void)
{
    const struct CfgStore_Group* g = &IN->dbtable;
    g_table_n = max_id(g) + 1;
    g_tables = calloc((size_t)g_table_n + 1, sizeof(*g_tables));
    for( int i = 0; i < g->count; i++ )
        RSCache_Dat2ConfigDbTableDecodeInplace(&g_tables[g->ids[i]], CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
    g = &IN->dbrow;
    for( int row = -2; row < max_id(g) + 3; row++ )
    {
        int i = group_index(g, row);
        struct RSCache_Dat2ConfigDbRow r;
        int table, ncol;
        memset(&r, 0, sizeof(r));
        r.table_id = -1;
        if( i >= 0 )
            RSCache_Dat2ConfigDbRowDecodeInplace(&r, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        CHECK(CfgStore_DbRowTable(S, row) == r.table_id, "db row %d table %d want %d", row,
            CfgStore_DbRowTable(S, row), r.table_id);
        table = r.table_id >= 0 ? r.table_id : 0;
        ncol = r.column_count;
        if( table < g_table_n && g_tables[table].column_count > ncol )
            ncol = g_tables[table].column_count;
        for( int c = 0; c < ncol + 2; c++ )
            check_field(row, i >= 0 ? &r : NULL, table, c);
        /* A ref naming another table: the row's own column, else that
         * table's default. */
        if( (row & 31) == 0 )
            for( int c = 0; c < 4; c++ )
                check_field(row, i >= 0 ? &r : NULL, (table + 1) % (g_table_n ? g_table_n : 1), c);
        if( i >= 0 )
            RSCache_Dat2ConfigDbRowFreeInplace(&r);
    }
    /* The index: every value of every column finds exactly the cache's rows. */
    for( int k = 0; k < IN->dbindex_count; k++ )
    {
        const struct CfgStore_Group* ig = &IN->dbindex[k];
        int table = IN->dbindex_tables[k];
        for( int f = 0; f < ig->count; f++ )
        {
            struct RSCache_DbIndexFile x;
            memset(&x, 0, sizeof(x));
            RSCache_Dat2DbIndexFileDecodeInplace(&x, ig->ids[f], CfgStore_GroupMember(ig, f), CfgStore_GroupSize(ig, f));
            for( int t = 0; t < x.tuple_size; t++ )
            {
                const struct RSCache_DbIndexTuple* tu = &x.tuples[t];
                for( int e = 0; e < tu->entry_count; e++ )
                {
                    const struct RSCache_DbIndexEntry* en = &tu->entries[e];
                    const uint16_t* rows = NULL;
                    int32_t n;
                    if( x.file_id == 0 )
                    {
                        if( t != 0 || en->int_value != 0 )
                            continue;
                        n = CfgStore_DbListAll(S, table, &rows);
                    }
                    else
                    {
                        int ref = (table << 12) | ((x.file_id - 1) << 4) | (t + 1);
                        if( tu->base_type == RSCACHE_DB_BASE_STRING )
                            n = CfgStore_DbFindString(S, ref, en->string_value ? en->string_value : "", &rows);
                        else if( tu->base_type == RSCACHE_DB_BASE_INT )
                            n = CfgStore_DbFindInt(S, ref, en->int_value, &rows);
                        else
                            continue;
                        check_whole_tuple(&x, table, t, en);
                    }
                    CHECK(n == en->row_count, "dbindex table %d file %d tuple %d entry %d rows %d want %d", table,
                        x.file_id, t, e, n, en->row_count);
                    for( int q = 0; q < n && q < en->row_count; q++ )
                        CHECK(rows[q] == en->row_ids[q], "dbindex %d row order", table);
                }
                if( x.file_id > 0 && tu->base_type == RSCACHE_DB_BASE_INT )
                {
                    const uint16_t* rows = NULL;
                    int ref = (table << 12) | ((x.file_id - 1) << 4) | (t + 1);
                    int absent = INT_MIN;
                    for( int e = 0; e < tu->entry_count; e++ )
                        CHECK(tu->entries[e].int_value != absent, "absent probe collides");
                    CHECK(CfgStore_DbFindInt(S, ref, absent, &rows) == 0, "dbindex %d absent value", table);
                }
            }
            RSCache_Dat2DbIndexFileFreeInplace(&x);
        }
    }
    {
        const uint16_t* rows;
        CHECK(CfgStore_DbFindInt(S, (5000 << 12) | (1 << 4), 1, &rows) == 0, "dbindex missing table");
        CHECK(CfgStore_DbListAll(S, -1, &rows) == 0, "dbindex listall -1");
        CHECK(CfgStore_DbRowTable(S, INT_MIN) == -1, "db row INT_MIN");
    }
}

/* ------------------------------------------------- random, determinism --- */

static uint64_t g_rng = 0x9E3779B97F4A7C15ull;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)g_rng;
}

/* Random ids and keys, wild and in range, for the kinds the stream checks
 * above walk only in order. */
static void
test_random(void)
{
    const struct CfgStore_Group* g = &IN->enums;
    for( int k = 0; k < 200000; k++ )
    {
        int id = (rnd() & 7) ? (int)(rnd() % (unsigned)(max_id(g) + 10)) - 5 : (int)rnd();
        int i = group_index(g, id);
        struct RSCache_Dat2ConfigEnum e;
        int key;
        memset(&e, 0, sizeof(e));
        if( i >= 0 )
            RSCache_Dat2ConfigEnumDecodeInplace(&e, CfgStore_GroupMember(g, i), CfgStore_GroupSize(g, i));
        key = (e.count && (rnd() & 1)) ? e.keys[rnd() % (unsigned)e.count] + (int)(rnd() % 3) - 1 : (int)rnd();
        check_enum_key(id, i >= 0 ? &e : NULL, key);
        if( i >= 0 )
            RSCache_Dat2ConfigEnumFreeInplace(&e);
    }
    for( int k = 0; k < 200000; k++ )
    {
        int id = (rnd() & 7) ? (int)(rnd() % (unsigned)(g_obj_n + 10)) - 5 : (int)rnd();
        int param = (int)(rnd() % (unsigned)(g_param_n + 4)) - 2;
        struct oobj* o = oobj_at(id);
        struct oparam t = oracle_param(param);
        int has = -1;
        for( int q = 0; o->r && q < o->r->params.count; q++ )
            if( o->r->params.keys[q] == param )
                has = q;
        if( t.base == CFGSTORE_PARAM_STRING )
            CHECK(str_eq(CfgStore_ObjParamString(S, id, param),
                      has >= 0 ? (const char*)o->r->params.values[has] : t.default_string),
                "random obj %d param %d", id, param);
        else if( t.base == CFGSTORE_PARAM_INT && (has < 0 || o->r->params.kinds[has] == RSCACHE_PARAM_INT) )
            CHECK(CfgStore_ObjParamInt(S, id, param) == (has >= 0 ? *(int*)o->r->params.values[has] : t.default_int),
                "random obj %d param %d", id, param);
    }
}

static void
test_determinism(
    const struct CfgStore_Containers* containers,
    const struct RSCache* profile)
{
    struct CfgStore_DiskInput again;
    struct CfgStore_Builder* b;
    struct CfgStore* whole;
    struct CfgStore* sliced;
    int steps = 0;
    CfgStore_DiskInputFromContainers(&again, containers, profile);
    whole = CfgStore_Build(&again.input, NULL);
    b = CfgStore_BuilderNew(&again.input);
    while( !CfgStore_BuilderStep(b, 97) )
        steps++;
    sliced = CfgStore_BuilderFinish(b, NULL);
    CHECK(whole->total_bytes == S->total_bytes && memcmp(whole, S, S->total_bytes) == 0,
        "a second build of the same cache is the same bytes");
    CHECK(sliced->total_bytes == S->total_bytes && memcmp(sliced, S, S->total_bytes) == 0,
        "a build in %d slices of 97 records is the same bytes", steps);
    CHECK(CfgStore_Digest(S) == S->digest, "the digest covers the block");
    printf("cfgstore-test: determinism: whole and %d-slice builds identical, digest %08x\n", steps, S->digest);
    CfgStore_Free(whole);
    CfgStore_Free(sliced);
    CfgStore_DiskInputFree(&again);

    /* The boot's road: the containers handed over as bytes (copied, as the
     * IO queue's gather hands them), decompressed and split a piece at a
     * time with the build (CfgStore_Staged). */
    {
        struct CfgStore_Containers copy;
        struct CfgStore_Staged* staged;
        struct CfgStore* booted;
        int staged_steps = 1;
        CfgStore_ContainersInit(&copy, containers->count);
        for( int i = 0; i < containers->count; i++ )
        {
            const struct CfgStore_Container* c = &containers->items[i];
            CfgStore_ContainersAdd(&copy, c->table, c->archive, c->bytes, c->size, c->file_count, c->file_ids);
        }
        CHECK(CfgStore_ContainersBytes(&copy) == CfgStore_ContainersBytes(containers),
            "the copied containers hold the same bytes");
        staged = CfgStore_StagedNew(&copy, profile);
        while( !CfgStore_StagedStep(staged) )
            staged_steps++;
        booted = CfgStore_StagedFinish(staged, NULL);
        CHECK(booted->total_bytes == S->total_bytes && memcmp(booted, S, S->total_bytes) == 0,
            "a staged build from copied containers in %d steps is the same bytes", staged_steps);
        printf("cfgstore-test: determinism: staged build from copied containers in %d steps identical\n",
            staged_steps);
        CfgStore_Free(booted);
        CfgStore_ContainersFree(&copy);
    }
}

int
main(
    int argc,
    char** argv)
{
    const char* dir = argc > 1 ? argv[1] : "../cache.osrs242";
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    struct CfgStore_Containers containers;
    struct CfgStore_DiskInput in;
    struct CfgStore_BuildStats st;
    struct CfgStore* store;
    long before;

    ToriMem_Init();
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( !disk )
    {
        printf("cfgstore-test: SKIP: no cache at %s\n", dir);
        return 0;
    }
    profile = RSCache_ProfileDat2Osrs242();
    RSCache_Dat2DiskSetProfile(disk, &profile);
    CfgStore_ContainersRead(&containers, disk);
    CfgStore_DiskInputFromContainers(&in, &containers, &profile);
    IN = &in.input;
    store = CfgStore_Build(IN, &st);
    S = store;
    printf("cfgstore-test: %s: %u bytes, %u param-kind mismatches, %u db type mismatches\n", dir, st.bytes_total,
        st.param_kind_mismatch, st.db_type_mismatch);

#define RUN(fn)                                                                 \
    do                                                                          \
    {                                                                           \
        before = g_checks;                                                      \
        long fails = g_fail;                                                    \
        fn;                                                                     \
        printf("cfgstore-test: %-16s %9ld checks, %ld failed\n", #fn, g_checks - before, g_fail - fails);   \
    } while( 0 )

    load_params();
    RUN(test_params());
    load_objs();
    RUN(test_objs());
    RUN(test_obj_find());
    RUN(test_npcs());
    RUN(test_locs());
    RUN(test_structs());
    RUN(test_enums());
    RUN(test_inv_mapel());
    RUN(test_db());
    RUN(test_random());
    RUN(test_determinism(&containers, &profile));
    CHECK(st.param_kind_mismatch == 0, "no record value disagrees with its ParamType in this cache");
    CHECK(st.db_type_mismatch == 0, "no db row column disagrees with its table's types in this cache");

    printf("cfgstore-test: %ld checks, %ld failed\n", g_checks, g_fail);
    CfgStore_Free(store);
    CfgStore_DiskInputFree(&in);
    CfgStore_ContainersFree(&containers);
    RSCache_Dat2DiskFree(disk);
    return g_fail ? 1 : 0;
}
