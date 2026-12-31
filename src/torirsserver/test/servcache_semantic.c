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
 *   rec <kind> <id> ...      every client section of every config kind in the
 *                            server cache: the server decodes its npc/loc/obj/
 *                            struct/enum/param/idk/varp/inv/db info from these.
 *                            loc, npc, obj: `c <hash>` of its opcodes sorted,
 *                            the params opcode left out (order is not meaning;
 *                            params are `eparam`); other kinds: size and a hash
 *                            of the bytes.
 *   npcdef <id> ...          every npc record's def as the engine reads it:
 *                            ToriRSServer_ContentNpc(id), or the default when it
 *                            has none (torirs_server_world.c spawn), every
 *                            member and its patrol.
 *   locdef <id> ...          every loc record's def (category, next stage; the
 *                            loc_def_add values when it has none).
 *   eparam <kind>:<id> ...   every npc, loc, obj and struct param as the script
 *                            ops answer it (the row, else the declared default),
 *                            where the answer is not the default; an npc asks
 *                            its def's authored params first.
 *   objreq <id> ...          every obj record's skill requirements.
 *   varp <id> ...            every varp def (none reads as every flag off).
 *   inv <id> ...             every inv through the shop accessors, and stock.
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

#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_configs.h"
#include "forms/parts/opstream.h"
#include "rscache_rev.h"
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

struct Tok
{
    int code;
    const uint8_t* at;
    int len;
};

static int
tok_cmp(
    const void* a,
    const void* b)
{
    const struct Tok* x = a;
    const struct Tok* y = b;
    int n;

    if( x->code != y->code )
        return x->code < y->code ? -1 : 1;
    n = memcmp(x->at, y->at, (size_t)(x->len < y->len ? x->len : y->len));
    if( n )
        return n;
    return x->len < y->len ? -1 : (x->len > y->len ? 1 : 0);
}

/* The form a loc, npc or obj client section is read with (the server's own
 * profile), or NULL for a kind compared byte for byte. */
static const struct RSCache_OpForm*
kind_form(int kind)
{
    static struct RSCache profile;
    static int have;

    if( !have )
    {
        profile = ToriRSServer_PackProfile();
        have = 1;
    }
    if( kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
        return RSCache_ProfileRev(&profile)->loc.loc;
    if( kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
        return RSCache_ProfileRev(&profile)->npc.npc;
    if( kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT )
        return RSCache_ProfileRev(&profile)->obj.obj;
    return NULL;
}

static void
kind_record_free(
    int kind,
    void* record)
{
    if( kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
        RSCache_Dat2ConfigLocFreeInplace(record);
    else if( kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
        RSCache_Dat2ConfigNpcFreeInplace(record);
    else
        RSCache_Dat2ConfigObjFreeInplace(record);
    free(record);
}

/*
 * A loc, npc or obj client section as the server reads it, order aside: its
 * opcodes sorted (code, then payload), the params opcode left out (the params
 * are compared as the engine answers them: `eparam` lines). Two sections that
 * state the same fields in another order, or the same params where one also
 * states a param at its declared default, read the same. -1 when the section
 * does not tokenize (then the caller hashes its bytes).
 */
static int
canonical_hash(
    int kind,
    const uint8_t* data,
    uint32_t size,
    uint64_t* out)
{
    const struct RSCache_OpForm* form = kind_form(kind);
    struct Tok toks[1024];
    struct RSCache_Buffer buffer;
    struct RSCache_OpState state;
    void* record;
    int count = 0;
    int ended = 0;
    uint64_t hash = 1469598103934665603ULL;

    if( !form )
        return -1;
    record = calloc(1, form->record_size);
    assert(record);
    if( form->record_init )
        form->record_init(record);
    RSCache_BufferInit(&buffer, (uint8_t*)data, size);
    RSCache_OpStateInit(&state, form);
    while( buffer.position < size )
    {
        uint32_t at = buffer.position;
        int code = data[buffer.position++];

        if( code == 0 )
        {
            ended = 1;
            break;
        }
        if( count == (int)(sizeof(toks) / sizeof(toks[0])) ||
            !RSCache_OpStreamDecodeOp(form, record, code, &buffer, &state) ||
            buffer.position > size )
        {
            count = -1;
            break;
        }
        state.prev_code = code;
        toks[count].code = code;
        toks[count].at = data + at;
        toks[count].len = (int)(buffer.position - at);
        count++;
    }
    kind_record_free(kind, record);
    if( count < 0 || !ended || buffer.position != size )
        return -1;
    qsort(toks, (size_t)count, sizeof(toks[0]), tok_cmp);
    for( int i = 0; i < count; i++ )
    {
        if( toks[i].code == 249 )
            continue;
        for( int b = 0; b < toks[i].len; b++ )
        {
            hash ^= toks[i].at[b];
            hash *= 1099511628211ULL;
        }
    }
    *out = hash;
    return 0;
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
    uint64_t hash = 0;

    if( list->count == list->capacity )
    {
        list->capacity = list->capacity ? list->capacity * 2 : 1024;
        list->ids = realloc(list->ids, (size_t)list->capacity * sizeof(*list->ids));
        assert(list->ids);
    }
    list->ids[list->count++] = id;
    if( size && canonical_hash(visit->kind, body, size, &hash) == 0 )
        fprintf(visit->out, "rec %d %d c %016llx\n", visit->kind, id, (unsigned long long)hash);
    else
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

static void
dump_npc(
    FILE* out,
    const char* label,
    int id,
    const struct ToriRSServerNpcDef* d)
{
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
dump_locs(FILE* out)
{
    const struct IdList* ids = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_LOCS];

    for( int i = 0; i < ids->count; i++ )
    {
        const struct ToriRSServerLocDef* d = ToriRSServer_ContentLoc(ids->ids[i]);

        /* No def reads as loc_def_add's: no category, no next stage. */
        fprintf(out, "locdef %d cat %d next %d\n", ids->ids[i], d ? d->category : -1,
                d ? d->next_loc_stage : -1);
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

/*
 * Every param of every npc, loc, obj and struct record as the script ops
 * answer it (torirs_server_ops_param.c ToriRSServer_PushTypedParam): the row's
 * value, else the param's declared default (an int) or "" (a string). Only the
 * answers that are not the default are written: a row stating the default and
 * no row read the same. An npc asks its def's authored params first
 * (npc_param, the combat and healthbar readers), the record's row second.
 */
static void
dump_params(FILE* out)
{
    const struct IdList* params = &g_kind_ids[RSCACHE_DAT2_CONFIG_KIND_PARAMS];
    static const int kinds[] = { RSCACHE_DAT2_CONFIG_KIND_NPC, RSCACHE_DAT2_CONFIG_KIND_LOCS,
                                 RSCACHE_DAT2_CONFIG_KIND_OBJECT, RSCACHE_DAT2_CONFIG_KIND_STRUCT };
    static const char* const names[] = { "npc", "loc", "obj", "struct" };

    for( int k = 0; k < (int)(sizeof(kinds) / sizeof(kinds[0])); k++ )
    {
        const struct IdList* ids = &g_kind_ids[kinds[k]];

        for( int i = 0; i < ids->count; i++ )
        {
            int id = ids->ids[i];
            int wrote = 0;
            const struct ToriRSServerNpcDef* def = NULL;

            if( kinds[k] == RSCACHE_DAT2_CONFIG_KIND_NPC )
            {
                def = ToriRSServer_ContentNpc(id);
                if( !def )
                    def = ToriRSServer_ContentNpcDefault();
            }
            for( int p = 0; p < params->count; p++ )
            {
                int param = params->ids[p];
                int present = 0;
                int32_t ival = 0;
                const char* sval = NULL;

                if( def && ToriRSServer_ContentNpcParam(def, param, &ival) )
                    present = 1;
                else if( kinds[k] == RSCACHE_DAT2_CONFIG_KIND_NPC )
                {
                    const struct ToriRSServerNpcParam* row = ToriRSServer_NpcParam(id, param);

                    if( row )
                        present = 1, ival = row->ival, sval = row->sval;
                }
                else if( kinds[k] == RSCACHE_DAT2_CONFIG_KIND_OBJECT )
                {
                    const struct ToriRSServerObjParam* row = ToriRSServer_ObjParam(id, param);

                    if( row )
                        present = 1, ival = row->ival, sval = row->sval;
                }
                else
                {
                    const struct ToriRSServerParamRow* row =
                        kinds[k] == RSCACHE_DAT2_CONFIG_KIND_LOCS ? ToriRSServer_LocParam(id, param)
                                                                 : ToriRSServer_StructParam(id, param);

                    if( row )
                        present = 1, ival = row->ival, sval = row->sval;
                }
                if( !present )
                    continue;
                if( sval )
                {
                    if( !sval[0] )
                        continue;
                    if( !wrote )
                        fprintf(out, "eparam %s:%d", names[k], id);
                    fprintf(out, " %d=s:%s", param, sval);
                    wrote = 1;
                    continue;
                }
                if( ival == ToriRSServer_ContentParamDefault(param) )
                    continue;
                if( !wrote )
                    fprintf(out, "eparam %s:%d", names[k], id);
                fprintf(out, " %d=%d", param, ival);
                wrote = 1;
            }
            if( wrote )
                fprintf(out, "\n");
        }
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

        /* No def reads as every flag off (each reader asks `!def || !def->...`). */
        fprintf(out, "varp %d slot %d transmit %d protect %d perm %d clientcode %d ww %d wr %d\n",
                ids->ids[i], ToriRSServer_VarpSlot(ids->ids[i]), v ? v->transmit : 0,
                v ? v->protect : 0, v ? v->scope_perm : 0, v ? v->clientcode : -1,
                v ? v->wholewrite_allowed : 0, v ? v->wholeread_allowed : 0);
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
        int inv = ids->ids[i];
        const struct ToriRSServerShopDef* s = ToriRSServer_ShopDef(inv);

        /* The accessors the containers and ops read (torirs_server_container.c);
         * no def reads as no stock and no restock. */
        fprintf(out, "inv %d shared %d restock %d allstock %d stackall %d size %d stock %d", inv,
                ToriRSServer_ShopIsShared(inv), s ? s->restock : 0, ToriRSServer_ShopAllstock(inv),
                ToriRSServer_ShopStackall(inv), ToriRSServer_ShopContentSize(inv),
                s ? s->stock_count : 0);
        for( int k = 0; s && k < s->stock_count; k++ )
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
    setenv(TORIRSSERVER_SERVCACHE_ENV, argv[3], 1);
    answer = ToriRSServer_BootLoadContent(argv[1], argv[2]);
    if( answer != 0 )
    {
        fprintf(stderr, "servcache-semantic: the boot on %s refused (%d)\n", argv[3], answer);
        fclose(out);
        return 3;
    }
    dump_records(out, argv[3]);
    fprintf(out, "errors %d\n", ToriRSServer_ContentErrorCount());
    dump_npcs(out);
    dump_locs(out);
    dump_params(out);
    dump_objs(out);
    dump_varps(out);
    dump_invs(out);
    dump_dbtables(out);
    dump_symbols_and_spawns(out);
    fclose(out);
    return 0;
}
