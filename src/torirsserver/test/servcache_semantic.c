/*
 * What a world's server cache MEANS to the server, as text: the semantic
 * checker's dump (tools/servcache_semantic_check.py compares two of them).
 *
 * Two server caches can differ in bytes and still give the server the same
 * world: a band field stated at the value the engine would seed anyway, or a
 * record whose server section states nothing the engine does not already
 * hold. The bytes cannot say which; only the server can. So this boots the
 * server's own content loader on one cache pair (ToriRSServer_BootLoadContent,
 * exactly the boot path: the client record seeds, the `[default]` band, the
 * record's section, the bindings' side effects) and writes what the engine ends
 * up holding, per record, as EFFECTIVE values: what a caller of the engine's
 * own accessors gets.
 *
 *   rec <kind> <id> <hash>   every client section of every config kind in the
 *                            server cache, by a 64-bit hash of its bytes: the
 *                            server decodes its npc/loc/obj/struct/enum/param/
 *                            idk/varp/inv/db info from these, so equal bytes are
 *                            equal info.
 *   npcdef <id> ...          every npc record's def as the engine reads it:
 *                            ToriRSServer_ContentNpc(id), or the default when it
 *                            has none (torirs_server_world.c spawn), every
 *                            member, its params and patrol.
 *   locdef <id> ...          every loc record's def (category, next stage; the
 *                            loc_def_add values when it has none) and every
 *                            band param field of fields/loc.ini as loc_param
 *                            answers it.
 *   objreq <id> ...          every obj record's skill requirements.
 *   varp <id> ...            every varp def.
 *   inv <id> ...             every inv's shop def and stock.
 *   dbtable <id> ...         every db table's column names.
 *   sym / spawn ...          the symbol tables and the spawn tables
 *                            (servcache_dump.c's form).
 *
 * Counts of how a value got there (how many bands, how many overlays) are
 * left out on purpose: they are not behaviour.
 *
 * Usage: servcache_semantic <content> <client cache> <server cache> <out>
 * Build: make -C src servcache-semantic (tools/servcache_semantic_check.py runs it)
 */

#include "torirs_server.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_db.h"
#include "torirs_server_paramtable.h"
#include "torirs_server_servcache.h"
#include "torirs_server_servpack.h"
#include "torirs_server_shop.h"

#include "datatypes/dat2_configs.h"
#include "rscache_register.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The config kinds a server cache's index 2 can hold (group = kind). */
#define SEMANTIC_KIND_MAX 64

struct IdList
{
    int* ids;
    int count;
    int capacity;
};

static struct IdList g_kind_ids[SEMANTIC_KIND_MAX];

struct RecordVisit
{
    FILE* out;
    int kind;
};

static uint64_t
fnv64(
    const uint8_t* data,
    uint32_t size)
{
    uint64_t hash = 1469598103934665603ULL;

    for( uint32_t i = 0; i < size; i++ )
    {
        hash ^= data[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static void
record_visit(
    void* context,
    int id,
    const uint8_t* body,
    uint32_t size)
{
    struct RecordVisit* visit = context;
    struct IdList* list = &g_kind_ids[visit->kind];

    if( list->count == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 1024;
        list->ids = realloc(list->ids, (size_t)list->capacity * sizeof(*list->ids));
        assert(list->ids);
    }
    list->ids[list->count++] = id;
    fprintf(visit->out, "rec %d %d %u %016llx\n", visit->kind, id, size,
            (unsigned long long)(size ? fnv64(body, size) : 0));
}

static void
dump_records(
    FILE* out,
    const char* server_cache)
{
    struct ToriRSServerCache* cache = calloc(1, sizeof(*cache));
    struct RSCache_ServerPack pack;

    assert(cache);
    if( !ToriRSServer_ServCacheOpen(cache, server_cache) )
    {
        fprintf(stderr, "servcache-semantic: cannot open the server cache %s\n", server_cache);
        exit(2);
    }
    ToriRSServer_ServPackOpenCache(&pack, cache);
    for( int kind = 0; kind < SEMANTIC_KIND_MAX; kind++ )
    {
        struct RecordVisit visit = { out, kind };

        if( ToriRSServer_ServPackEachRecord(&pack, kind, record_visit, &visit) < 0 )
        {
            fprintf(stderr, "servcache-semantic: kind %d does not validate\n", kind);
            exit(2);
        }
    }
    ToriRSServer_ServPackCloseCache(&pack);
    ToriRSServer_ServCacheClose(cache);
    free(cache);
}

static int
param_cmp(
    const void* a,
    const void* b)
{
    const struct ToriRSServerNpcDefParam* x = a;
    const struct ToriRSServerNpcDefParam* y = b;

    if( x->key != y->key )
        return x->key < y->key ? -1 : 1;
    return x->value < y->value ? -1 : (x->value > y->value ? 1 : 0);
}

static void
dump_npc(
    FILE* out,
    const char* label,
    int id,
    const struct ToriRSServerNpcDef* d)
{
    struct ToriRSServerNpcDefParam* params = NULL;

    fprintf(out,
            "%s %d hp %d att %d str %d def %d mag %d rng %d resp %d timer %d dd %d wr %d bw %d "
            "bs %d mr %d nm %d ts %d face %d hm %d hr %d mx %d gc %d ret %d fm %d hb %d hs %d "
            "ar %d arng %d dt %d anims %d %d %d drop %d snd %d %d %d sndr %d %d hbi %d "
            "mode %d/%d bonus",
            label, id, d->hitpoints, d->attack, d->strength, d->defence, d->magic, d->ranged,
            d->respawnrate, d->timer, d->death_delay, d->wanderrange, d->blockwalk, d->blocksight,
            d->moverestrict, d->nomove, d->turnspeed, d->facing, (int)d->huntmode, d->huntrange,
            d->maxrange, d->givechase, d->retaliate, d->forcemulti, d->healthbar, d->hitsplat,
            d->attackrate, d->attackrange, d->damagetype, d->attack_anim, d->defend_anim,
            d->death_anim, d->death_drop, d->attack_sound, d->defend_sound, d->death_sound,
            d->defend_sound_range, d->death_sound_range, d->headbar_inverted, d->defaultmode,
            d->defaultmode_stated);
    for( int b = 0; b < TORIRSSERVER_PARAM_BONUS_COUNT; b++ )
        fprintf(out, " %d", d->bonus[b]);
    /* The params as npc_param reads them: by key, first match. A key stated
     * twice answers its first row, so the rows are printed in order as well
     * as a sorted set would hide a reorder that changes the answer. */
    fprintf(out, " params %d", d->param_count);
    if( d->param_count > 0 )
    {
        params = malloc((size_t)d->param_count * sizeof(*params));
        assert(params);
        for( int i = 0; i < d->param_count; i++ )
        {
            int32_t first = 0;

            params[i].key = d->params[i].key;
            ToriRSServer_ContentNpcParam(d, d->params[i].key, &first);
            params[i].value = first;
        }
        qsort(params, (size_t)d->param_count, sizeof(*params), param_cmp);
        for( int i = 0; i < d->param_count; i++ )
        {
            if( i > 0 && params[i].key == params[i - 1].key )
                continue;
            fprintf(out, " %d=%d", params[i].key, params[i].value);
        }
        free(params);
    }
    fprintf(out, " patrol %d", d->patrol_count);
    for( int i = 0; i < d->patrol_count; i++ )
        fprintf(out, " %d,%d,%d,%d", d->patrol[i].level, d->patrol[i].x, d->patrol[i].z,
                d->patrol[i].pause);
    fprintf(out, "\n");
}

static void
dump_npcs(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_NPC];

    dump_npc(out, "npcdefault", -1, ToriRSServer_ContentNpcDefault());
    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerNpcDef* d = ToriRSServer_ContentNpc(ids->ids[i]);

        /* The engine's own fallback (torirs_server_world.c, a spawn): an npc
         * with no def is the default. */
        if( !d )
            d = ToriRSServer_ContentNpcDefault();
        dump_npc(out, "npcdef", ids->ids[i], d);
    }
}

static void
dump_locs(
    FILE* out,
    const char* content)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_LOCS];
    struct RSCache_Register reg;
    int param_ids[RSCACHE_REGISTER_MAX];
    int params = 0;

    memset(&reg, 0, sizeof(reg));
    RSCache_RegisterLoad(&reg, content, "loc");
    for( int f = 0; f < reg.band_count; f++ )
    {
        if( !reg.entries[f].param_name[0] )
            continue;
        param_ids[params] =
            ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_PARAM, reg.entries[f].param_name);
        fprintf(out, "locparam %s %d\n", reg.entries[f].param_name, param_ids[params]);
        params++;
    }
    for( int i = 0; i < ids->count; i++ )
    {
        int id = ids->ids[i];
        const struct ToriRSServerLocDef* d = ToriRSServer_ContentLoc(id);

        /* No def reads as loc_def_add's: no category, no next stage. */
        fprintf(out, "locdef %d cat %d next %d", id, d ? d->category : -1,
                d ? d->next_loc_stage : -1);
        for( int p = 0; p < params; p++ )
        {
            const struct ToriRSServerParamRow* row =
                param_ids[p] >= 0 ? ToriRSServer_LocParam(id, param_ids[p]) : NULL;

            if( !row )
                fprintf(out, " -");
            else if( row->sval )
                fprintf(out, " s:%s", row->sval);
            else
                fprintf(out, " %d", row->ival);
        }
        fprintf(out, "\n");
    }
    /* A def for an id the cache holds no record of (a band past the records). */
    for( int i = 0;; i++ )
    {
        const struct ToriRSServerLocDef* d = ToriRSServer_ContentLocAt(i);
        int found = 0;
        int low = 0;
        int high = ids->count - 1;

        if( !d )
            break;
        while( low <= high && !found )
        {
            int mid = low + (high - low) / 2;

            if( ids->ids[mid] == d->loc_id )
                found = 1;
            else if( ids->ids[mid] < d->loc_id )
                low = mid + 1;
            else
                high = mid - 1;
        }
        if( !found )
            fprintf(out, "locdef-orphan %d cat %d next %d\n", d->loc_id, d->category,
                    d->next_loc_stage);
    }

}

static void
dump_objs(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_OBJECT];

    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerObjRequire* r = ToriRSServer_ObjRequire(ids->ids[i]);

        if( !r || r->count == 0 )
            continue;
        fprintf(out, "objreq %d", ids->ids[i]);
        for( int q = 0; q < r->count; q++ )
            fprintf(out, " %d:%d", r->req[q].stat, r->req[q].level);
        fprintf(out, "\n");
    }
}

static void
dump_varps(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_VARPLAYER];

    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerVarpDef* v = ToriRSServer_ContentVarp(ids->ids[i]);

        if( !v )
        {
            fprintf(out, "varp %d none\n", ids->ids[i]);
            continue;
        }
        fprintf(out, "varp %d slot %d transmit %d protect %d perm %d clientcode %d ww %d wr %d\n",
                ids->ids[i], ToriRSServer_VarpSlot(ids->ids[i]), v->transmit, v->protect,
                v->scope_perm, v->clientcode, v->wholewrite_allowed, v->wholeread_allowed);
    }
    fprintf(out, "varp slots client_top %d server_count %d\n", ToriRSServer_VarpSlots()->client_top,
            ToriRSServer_VarpSlots()->server_count);
}

static void
dump_invs(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_INV];

    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerShopDef* s = ToriRSServer_ShopDef(ids->ids[i]);

        if( !s )
        {
            fprintf(out, "inv %d none\n", ids->ids[i]);
            continue;
        }
        fprintf(out, "inv %d shared %d restock %d allstock %d stackall %d size %d stock %d",
                ids->ids[i], s->shared, s->restock, s->allstock, s->stackall,
                ToriRSServer_ShopContentSize(ids->ids[i]), s->stock_count);
        for( int k = 0; k < s->stock_count; k++ )
            fprintf(out, " %d,%d,%d", s->stock[k].obj_id, s->stock[k].baseline, s->stock[k].rate);
        fprintf(out, "\n");
    }
}

static void
dump_dbtables(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_DBTABLE];

    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerDbTable* t = ToriRSServer_DbTable(ids->ids[i]);

        if( !t )
        {
            fprintf(out, "dbtable %d none\n", ids->ids[i]);
            continue;
        }
        fprintf(out, "dbtable %d columns %d", ids->ids[i], t->column_count);
        for( int c = 0; c < t->column_count; c++ )
            fprintf(out, " %s", t->columns[c].name ? t->columns[c].name : "-");
        fprintf(out, "\n");
    }
}

struct SymRow
{
    int id;
    const char* name;
};

static int
sym_row_cmp(
    const void* a,
    const void* b)
{
    const struct SymRow* x = a;
    const struct SymRow* y = b;

    if( x->id != y->id )
        return x->id < y->id ? -1 : 1;
    return strcmp(x->name, y->name);
}

static void
dump_symbols_and_spawns(FILE* out)
{
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        int count = ToriRSServer_ContentSymbolWalk((enum ToriRSServerPackKind)kind, -1, NULL, NULL);
        struct SymRow* rows = calloc((size_t)(count ? count : 1), sizeof(*rows));

        assert(rows);
        for( int i = 0; i < count; i++ )
        {
            const char* name = NULL;

            rows[i].id = -1;
            ToriRSServer_ContentSymbolWalk((enum ToriRSServerPackKind)kind, i, &rows[i].id, &name);
            rows[i].name = name ? name : "-";
        }
        qsort(rows, (size_t)count, sizeof(*rows), sym_row_cmp);
        for( int i = 0; i < count; i++ )
            fprintf(out, "sym %d %d %s %d\n", kind, rows[i].id, rows[i].name,
                    ToriRSServer_ContentSymbolIsMinted((enum ToriRSServerPackKind)kind,
                                                       rows[i].id));
        free(rows);
    }
    {
        int count = 0;
        const struct ToriRSServerMapNpcSpawn* npcs = ToriRSServer_ContentNpcSpawns(&count);

        for( int i = 0; i < count; i++ )
        {
            const char* event =
                npcs[i].event >= 0 ? ToriRSServer_ContentEventName(npcs[i].event) : "-";

            fprintf(out, "spawn npc %d %d %d %d %d %s\n", i, npcs[i].npc_id, npcs[i].x, npcs[i].z,
                    npcs[i].level, event ? event : "(event without a name)");
        }
    }
    {
        int count = 0;
        const struct ToriRSServerMapObjSpawn* objs = ToriRSServer_ContentObjSpawns(&count);

        for( int i = 0; i < count; i++ )
            fprintf(out, "spawn obj %d %d %d %d %d %d\n", i, objs[i].obj_id, objs[i].count,
                    objs[i].x, objs[i].z, objs[i].level);
    }
}

int
main(
    int argc,
    char** argv)
{
    FILE* out;
    int answer;

    if( argc != 5 )
    {
        fprintf(stderr, "usage: %s <content> <client cache> <server cache> <out>\n", argv[0]);
        return 2;
    }
    out = fopen(argv[4], "w");
    if( !out )
    {
        fprintf(stderr, "servcache-semantic: cannot write %s\n", argv[4]);
        return 2;
    }
    dump_records(out, argv[3]);
    setenv(TORIRSSERVER_SERVCACHE_ENV, argv[3], 1);
    answer = ToriRSServer_BootLoadContent(argv[1], argv[2]);
    if( answer != 0 )
    {
        fprintf(stderr, "servcache-semantic: the boot on %s refused (%d)\n", argv[3], answer);
        fclose(out);
        return 3;
    }
    fprintf(out, "errors %d\n", ToriRSServer_ContentErrorCount());
    dump_npcs(out);
    dump_locs(out, argv[1]);
    dump_objs(out);
    dump_varps(out);
    dump_invs(out);
    dump_dbtables(out);
    dump_symbols_and_spawns(out);
    fclose(out);
    return 0;
}
