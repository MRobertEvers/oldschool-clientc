/*
 * The server cache and today's server pack + script pack, one tree's build of
 * each, give the server the same things (gate C of docs/PACK_REVCONFIG.md
 * phase 5: "the server boots from it"). Not the selftest's coverage: every
 * record and every script, compared directly.
 *
 *   1. Through the server's door (torirs_server_servpack.h), in this process,
 *      one handle on today's pack and one bound to the server cache:
 *        - every config kind's client records (KindLoad): ids and bytes;
 *        - every server band against the record's server section, each decoded
 *          (RSCache_BandDecode with the tree's `fields/<type>.ini`; the section
 *          with the cache's own `fields`) and compared field by field;
 *        - each kind's `[default]`, decoded the same way;
 *        - the registers themselves (the tree's and the cache's);
 *        - each kind's client-id bound;
 *        - the `category` and `stat` name tables against pack/<ns>.pack.
 *   2. Every script: script.dat/script.idx/script.dbg through
 *      SSVM_ProviderLoadDir against the cache through
 *      ToriRSServer_ServCacheScriptsLoad -- count, loaded, compiler version,
 *      every script's name, key, params, locals, opcodes, operands, strings,
 *      switch tables, lines, local names, and the name and trigger indexes.
 *   3. Two whole boots (ToriRSServer_BootLoadContent), each in a child process
 *      so neither inherits the other's tables: one on today's pack, one with
 *      TORIRSSERVER_SERVER_CACHE set. Each dumps what the server ends up
 *      holding (every symbol table, every npc def's numbers, every varp def,
 *      every loc def, the info tables' counts, the varp mapping, the content
 *      error count, and the spawn tables: every npc row with its event NAME
 *      and every obj row, in roster and list order); the two dumps must be
 *      identical. The old boot reads the `.spawn` text, the new one the
 *      cache's mapspawns index. After its dump the new-mode child checks that
 *      a spawn reload (the content half, and a control-link RELOAD) is
 *      refused and leaves the tables alone.
 *
 * Usage: servcache_equal_test <content> <server pack> <server cache>
 *                             <script pack dir> <client cache> <scratch dir>
 * Run:   make -C src test-torirsserver-servcache SERVCACHE_ARGS="..."
 */

#include "torirs_server.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_control.h"
#include "torirs_server_servcache.h"
#include "torirs_server_servpack.h"

#include "content/content_fields.h"
#include "serverscript/ssvm_provider.h"
#include "torirspack/torirspack_format.h"

#include "rscache_alloc.h"
#include "rscache_band.h"
#include "rscache_serverpack.h"

#include <assert.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static int g_checks;
static int g_failures;

static void
fail(const char* fmt, ...) __attribute__((format(printf, 1, 2)));

static void
fail(const char* fmt, ...)
{
    va_list args;

    g_failures++;
    printf("servcache-equal: FAIL ");
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    printf("\n");
}

static void
check(
    int ok,
    const char* what,
    int kind)
{
    g_checks++;
    if( !ok )
        fail("%s (kind %d)", what, kind);
}

/* The config type's extension, which is also its `fields/<type>.ini`. */
static const char*
kind_type(int kind)
{
    switch( kind )
    {
    case 1: return "underlay";
    case 3: return "idk";
    case 4: return "overlay";
    case 5: return "inv";
    case 6: return "loc";
    case 8: return "enum";
    case 9: return "npc";
    case 10: return "obj";
    case 11: return "param";
    case 12: return "seq";
    case 13: return "spotanim";
    case 14: return "varbit";
    case 16: return "varp";
    case 19: return "varc";
    case 32: return "hitsplat";
    case 33: return "healthbar";
    case 34: return "struct";
    case 38: return "dbrow";
    case 39: return "dbtable";
    default: return NULL;
    }
}

/* ---- 1. the door -------------------------------------------------------- */

struct Collected
{
    int count;
    int capacity;
    int* ids;
    uint8_t** data;
    uint32_t* sizes;
};

static void
collect(
    void* context,
    int id,
    const uint8_t* data,
    uint32_t size)
{
    struct Collected* out = context;

    if( out->count == out->capacity )
    {
        out->capacity = out->capacity ? out->capacity * 2 : 256;
        out->ids = realloc(out->ids, (size_t)out->capacity * sizeof(*out->ids));
        out->data = realloc(out->data, (size_t)out->capacity * sizeof(*out->data));
        out->sizes = realloc(out->sizes, (size_t)out->capacity * sizeof(*out->sizes));
        assert(out->ids);
        assert(out->data);
        assert(out->sizes);
    }
    out->data[out->count] = malloc(size ? size : 1);
    assert(out->data[out->count]);
    if( size )
        memcpy(out->data[out->count], data, size);
    out->ids[out->count] = id;
    out->sizes[out->count] = size;
    out->count++;
}

static void
collected_free(struct Collected* c)
{
    for( int i = 0; i < c->count; i++ )
        free(c->data[i]);
    free(c->ids);
    free(c->data);
    free(c->sizes);
    memset(c, 0, sizeof(*c));
}

struct DoorTotals
{
    int kinds;
    long records;
    long bands;
    int defaults;
    int registers;
    int bounds;
};

/* One band (today) against one section (the cache), decoded and compared. */
static int
band_section_same(
    const struct RSCache_Register* tree_reg,
    const struct RSCache_Register* cache_reg,
    const uint8_t* band,
    uint32_t band_size,
    const uint8_t* section,
    uint32_t section_size,
    int kind,
    int id)
{
    struct RSCache_BandRecord a;
    struct RSCache_BandRecord b;
    int diff;
    int ok = 1;

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    if( RSCache_BandDecode(tree_reg, &a, band, (int)band_size) != (int)band_size )
    {
        fail("kind %d id %d: today's band does not decode whole", kind, id);
        ok = 0;
    }
    else if( TorirsPack_SectionDecode(cache_reg, &b, section, section_size) !=
             (int)section_size )
    {
        fail("kind %d id %d: the cache's section does not decode whole", kind, id);
        ok = 0;
    }
    else if( (diff = TorirsPack_BandRecordDiff(tree_reg, &a, &b)) >= 0 )
    {
        fail("kind %d id %d: field %s differs", kind, id, tree_reg->entries[diff].name);
        ok = 0;
    }
    RSCache_BandRecordFree(&a);
    RSCache_BandRecordFree(&b);
    return ok;
}

static void
door_kind(
    const char* content,
    const char* old_dir,
    struct RSCache_ServerPack* new_pack,
    struct ToriRSServerCache* cache,
    int kind,
    struct DoorTotals* totals)
{
    struct ToriRSServerKindRecords a;
    struct ToriRSServerKindRecords b;
    struct RSCache_ServerPack old_handle;
    struct RSCache_ServerPack* old_pack = &old_handle;
    const struct TorirsPack_GroupFiles* files = NULL;
    struct Collected old_bands;
    struct Collected new_bands;
    struct RSCache_Register tree_reg;
    struct RSCache_Register cache_reg;
    const char* type = kind_type(kind);
    const char* text = NULL;
    size_t text_size = 0;
    int has_register;
    int old_present;
    int new_present;

    /* A handle per kind: one caches at most 64 groups' idx files
     * (rscache_serverpack.h), and a walk of every kind touches 130. */
    if( !RSCache_ServerPackOpen(old_pack, old_dir) )
    {
        fail("no server pack at %s", old_dir);
        return;
    }
    old_present = RSCache_ServerPackEntryCount(old_pack, kind + 64) > 0 ||
                  RSCache_ServerPackEntryCount(old_pack, kind) > 0;
    if( !ToriRSServer_ServCacheKind(cache, kind, &files) )
    {
        fail("kind %d: the cache's group does not load", kind);
        RSCache_ServerPackClose(old_pack);
        return;
    }
    new_present = files->count > 0;
    if( !old_present && !new_present )
    {
        RSCache_ServerPackClose(old_pack);
        return;
    }
    totals->kinds++;

    /* Client records. */
    check(ToriRSServer_ServPackKindLoad(old_pack, kind, &a), "today's records load", kind);
    check(ToriRSServer_ServPackKindLoad(new_pack, kind, &b), "the cache's records load", kind);
    if( a.count != b.count )
        fail("kind %d: %d client records today, %d from the cache", kind, a.count, b.count);
    for( int i = 0; i < a.count && i < b.count; i++ )
    {
        g_checks++;
        if( a.ids[i] != b.ids[i] || a.sizes[i] != b.sizes[i] ||
            memcmp(a.files[i], b.files[i], a.sizes[i]) != 0 )
        {
            fail("kind %d: client record #%d differs (id %d/%d, %u/%u bytes)", kind, i, a.ids[i],
                 b.ids[i], a.sizes[i], b.sizes[i]);
            break;
        }
    }
    check(ToriRSServer_ServPackKindIdBound(&a) == ToriRSServer_ServPackKindIdBound(&b),
          "record id bound", kind);
    totals->records += a.count;
    ToriRSServer_ServPackKindFree(&a);
    ToriRSServer_ServPackKindFree(&b);

    /* Client-id bound, where today's pack states one. */
    {
        void* owned = NULL;
        const uint8_t* payload = NULL;
        uint32_t size = 0;
        int read = RSCache_ServerPackRead(old_pack, RSCACHE_SERVERPACK_CLIENT_IDS_GROUP, kind,
                                          RSCACHE_SERVERPACK_KIND_IDS, &owned, &payload, &size);

        if( owned )
            RSCACHE_FREE(owned);
        if( read == 1 )
        {
            int old_bound = ToriRSServer_ServPackClientIdBound(old_pack, kind);
            int new_bound = ToriRSServer_ServPackClientIdBound(new_pack, kind);

            g_checks++;
            if( old_bound != new_bound )
                fail("kind %d: client-id bound %d today, %d from the cache", kind, old_bound,
                     new_bound);
            totals->bounds++;
        }
        else
        {
            check(TorirsPack_GroupFilesFind(&cache->client_ids, (uint32_t)kind) < 0,
                  "the cache has a client-id set today's pack does not", kind);
        }
    }

    /* Bands against sections. */
    memset(&old_bands, 0, sizeof(old_bands));
    memset(&new_bands, 0, sizeof(new_bands));
    check(ToriRSServer_ServPackEachBand(old_pack, kind, collect, &old_bands) >= 0,
          "today's bands load", kind);
    check(ToriRSServer_ServPackEachBand(new_pack, kind, collect, &new_bands) >= 0,
          "the cache's sections load", kind);
    has_register = ToriRSServer_ServCacheFields(cache, kind, &text, &text_size);
    if( (old_bands.count || new_bands.count) && !type )
        fail("kind %d: bands but no type name in this test", kind);
    if( type )
    {
        memset(&tree_reg, 0, sizeof(tree_reg));
        memset(&cache_reg, 0, sizeof(cache_reg));
        ContentFields_Load(&tree_reg, content, type);
        ContentFields_FromText(&cache_reg, type, text, has_register ? text_size : 0);
        g_checks++;
        if( !TorirsPack_RegisterSame(&tree_reg, &cache_reg) )
            fail("kind %d (%s): the cache's register is not the tree's fields/%s.ini", kind,
                 type, type);
        if( has_register )
            totals->registers++;
    }
    if( old_bands.count != new_bands.count )
        fail("kind %d: %d bands today, %d non-empty sections in the cache", kind, old_bands.count,
             new_bands.count);
    for( int i = 0; type && i < old_bands.count && i < new_bands.count; i++ )
    {
        g_checks++;
        if( old_bands.ids[i] != new_bands.ids[i] )
        {
            fail("kind %d: band #%d is id %d today, %d in the cache", kind, i, old_bands.ids[i],
                 new_bands.ids[i]);
            break;
        }
        if( !band_section_same(&tree_reg, &cache_reg, old_bands.data[i], old_bands.sizes[i],
                               new_bands.data[i], new_bands.sizes[i], kind, old_bands.ids[i]) )
            break;
    }
    totals->bands += old_bands.count;
    collected_free(&old_bands);
    collected_free(&new_bands);

    /* `[default]`. */
    if( type )
    {
        void* owned = NULL;
        const uint8_t* band = NULL;
        uint32_t size = 0;
        int old_has = RSCache_ServerPackRead(old_pack, RSCACHE_SERVERPACK_DEFAULTS_GROUP, kind,
                                             RSCACHE_SERVERPACK_KIND_BAND, &owned, &band,
                                             &size) == 1;
        int new_has = TorirsPack_GroupFilesFind(files, TORIRSPACK_DEFAULT_RECORD) >= 0;

        if( owned )
            RSCACHE_FREE(owned);
        if( old_has != new_has )
            fail("kind %d: `[default]` %s today, %s in the cache", kind,
                 old_has ? "present" : "absent", new_has ? "present" : "absent");
        else if( old_has )
        {
            void* a_owned = NULL;
            void* b_owned = NULL;
            const uint8_t* a_band = NULL;
            const uint8_t* b_band = NULL;
            uint32_t a_size = 0;
            uint32_t b_size = 0;

            check(ToriRSServer_ServPackDefaults(old_pack, kind, &a_owned, &a_band, &a_size),
                  "today's [default]", kind);
            check(ToriRSServer_ServPackDefaults(new_pack, kind, &b_owned, &b_band, &b_size),
                  "the cache's [default]", kind);
            if( a_owned && b_owned )
                band_section_same(&tree_reg, &cache_reg, a_band, a_size, b_band, b_size, kind,
                                  -1);
            RSCACHE_FREE(a_owned);
            RSCACHE_FREE(b_owned);
            totals->defaults++;
        }
    }
    RSCache_ServerPackClose(old_pack);
}

/* A name table: the cache's group against `<content>/pack/<ns>.pack`. */
struct NameList
{
    int count;
    int ids[8192];
    char names[8192][64];
};

static void
name_collect(
    void* context,
    int id,
    const char* name)
{
    struct NameList* list = context;

    assert(list->count < 8192);
    list->ids[list->count] = id;
    snprintf(list->names[list->count], sizeof(list->names[0]), "%s", name);
    list->count++;
}

static int
name_find(
    const struct NameList* list,
    int id,
    const char* name)
{
    for( int i = 0; i < list->count; i++ )
        if( list->ids[i] == id && strcmp(list->names[i], name) == 0 )
            return 1;
    return 0;
}

static void
door_names(
    const char* content,
    struct ToriRSServerCache* cache,
    const char* table)
{
    static struct NameList from_cache;
    static struct NameList from_file;
    char path[1200];
    char raw[512];
    FILE* file;

    memset(&from_cache, 0, sizeof(from_cache));
    memset(&from_file, 0, sizeof(from_file));
    g_checks++;
    if( ToriRSServer_ServCacheNames(cache, table, name_collect, &from_cache) < 0 )
    {
        fail("the cache has no `%s` table", table);
        return;
    }
    snprintf(path, sizeof(path), "%s/pack/%s.pack", content, table);
    file = fopen(path, "rb");
    if( !file )
    {
        fail("cannot read %s", path);
        return;
    }
    /* As the server's pack_load reads it. */
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = ToriRSServer_ContentCleanLine(raw);
        char* name;

        if( !*line )
            continue;
        name = ToriRSServer_ContentSplitKeyValue(line);
        if( !name || !*name )
            continue;
        name_collect(&from_file, atoi(line), name);
    }
    fclose(file);
    if( from_cache.count != from_file.count )
        fail("`%s`: %d names in the cache, %d in %s", table, from_cache.count, from_file.count,
             path);
    for( int i = 0; i < from_file.count; i++ )
    {
        g_checks++;
        if( !name_find(&from_cache, from_file.ids[i], from_file.names[i]) )
        {
            fail("`%s`: %d=%s is not in the cache", table, from_file.ids[i], from_file.names[i]);
            break;
        }
    }
    printf("servcache-equal: names `%s`: %d in both\n", table, from_file.count);
}

/* ---- 2. scripts --------------------------------------------------------- */

static int
str_same(
    const char* a,
    const char* b)
{
    if( !a || !b )
        return a == b;
    return strcmp(a, b) == 0;
}

static int
script_same(
    const struct SSVM_Script* a,
    const struct SSVM_Script* b,
    const char** what)
{
    int locals = a->int_local_count + a->string_local_count;

#define SAME(cond, label)                                                                          \
    if( !(cond) )                                                                                  \
    {                                                                                              \
        *what = label;                                                                             \
        return 0;                                                                                  \
    }
    SAME(a->id == b->id, "id");
    SAME(str_same(a->name, b->name), "name");
    SAME(str_same(a->source_path, b->source_path), "source_path");
    SAME(a->lookup_key == b->lookup_key, "lookup_key");
    SAME(a->param_type_count == b->param_type_count, "param_type_count");
    SAME(memcmp(a->param_types, b->param_types, sizeof(a->param_types)) == 0, "param_types");
    SAME(a->int_local_count == b->int_local_count, "int_local_count");
    SAME(a->string_local_count == b->string_local_count, "string_local_count");
    SAME(a->int_arg_count == b->int_arg_count, "int_arg_count");
    SAME(a->string_arg_count == b->string_arg_count, "string_arg_count");
    SAME(a->op_count == b->op_count, "op_count");
    SAME(a->var_secondary_bit == b->var_secondary_bit, "var_secondary_bit");
    for( int pc = 0; pc < a->op_count; pc++ )
    {
        SAME(a->opcodes[pc] == b->opcodes[pc], "opcodes");
        SAME(a->int_operands[pc] == b->int_operands[pc], "int_operands");
        SAME(str_same(a->string_operands ? a->string_operands[pc] : NULL,
                      b->string_operands ? b->string_operands[pc] : NULL),
             "string_operands");
    }
    SAME(a->switch_table_count == b->switch_table_count, "switch_table_count");
    for( int t = 0; t < a->switch_table_count; t++ )
    {
        SAME(a->switch_tables[t].case_count == b->switch_tables[t].case_count, "switch cases");
        SAME(a->switch_tables[t].case_count == 0 ||
                 memcmp(a->switch_tables[t].cases, b->switch_tables[t].cases,
                        a->switch_tables[t].case_count * sizeof(*a->switch_tables[t].cases)) == 0,
             "switch case keys");
    }
    SAME(a->line_count == b->line_count, "line_count");
    SAME(a->line_count == 0 ||
             (memcmp(a->line_pcs, b->line_pcs, a->line_count * sizeof(*a->line_pcs)) == 0 &&
              memcmp(a->line_numbers, b->line_numbers,
                     a->line_count * sizeof(*a->line_numbers)) == 0),
         "lines");
    SAME((a->local_names == NULL) == (b->local_names == NULL), "local_names present");
    for( int l = 0; a->local_names && l < locals; l++ )
        SAME(str_same(a->local_names[l], b->local_names[l]), "local_names");
#undef SAME
    return 1;
}

static void
scripts_compare(
    const char* script_dir,
    const char* server_cache)
{
    struct SSVM_Provider a;
    struct SSVM_Provider b;
    struct SSVM_Error err;
    int scripts = 0;
    int named = 0;

    SSVM_ErrorClear(&err);
    if( !SSVM_ProviderLoadDir(&a, script_dir, &err) )
    {
        fail("script.dat at %s does not load: %s", script_dir, err.message);
        return;
    }
    SSVM_ErrorClear(&err);
    if( !ToriRSServer_ServCacheScriptsLoad(server_cache, &b, &err) )
    {
        fail("the cache's scripts do not load: %s", err.message);
        SSVM_ProviderFree(&a);
        return;
    }
    g_checks += 4;
    if( a.count != b.count || a.loaded != b.loaded || a.compiler_version != b.compiler_version ||
        a.duplicate_keys != b.duplicate_keys )
        fail("scripts: count %d/%d loaded %d/%d version %d/%d duplicate keys %d/%d", a.count,
             b.count, a.loaded, b.loaded, a.compiler_version, b.compiler_version,
             a.duplicate_keys, b.duplicate_keys);
    for( int i = 0; i < a.count && i < b.count; i++ )
    {
        const char* what = "";

        g_checks++;
        if( !script_same(&a.scripts[i], &b.scripts[i], &what) )
        {
            fail("script %d (%s): %s differs", i, a.scripts[i].name ? a.scripts[i].name : "?",
                 what);
            continue;
        }
        if( a.scripts[i].op_count > 0 )
            scripts++;
        if( a.scripts[i].local_names )
            named++;
    }
    g_checks += 2;
    if( a.by_name_count != b.by_name_count ||
        (a.by_name_count &&
         memcmp(a.by_name, b.by_name, (size_t)a.by_name_count * sizeof(*a.by_name)) != 0) )
        fail("scripts: the name index differs (%d/%d entries)", a.by_name_count, b.by_name_count);
    if( a.by_key_count != b.by_key_count ||
        (a.by_key_count &&
         memcmp(a.by_key, b.by_key, (size_t)a.by_key_count * sizeof(*a.by_key)) != 0) )
        fail("scripts: the trigger index differs (%d/%d entries)", a.by_key_count,
             b.by_key_count);
    printf("servcache-equal: scripts: %d slots, %d scripts, %d with local names, %d names "
           "indexed, %d keys indexed, compiler %d\n",
           a.count, scripts, named, a.by_name_count, a.by_key_count, a.compiler_version);
    SSVM_ProviderFree(&a);
    SSVM_ProviderFree(&b);
}

/* ---- 3. two boots ------------------------------------------------------- */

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
dump_state(FILE* out)
{
    fprintf(out, "errors %d\n", ToriRSServer_ContentErrorCount());
    fprintf(out, "objinfo %d npcinfo %d locinfo %d structinfo %d structparams %d\n",
            ToriRSServer_ObjInfoCount(), ToriRSServer_NpcInfoCount(), ToriRSServer_LocInfoCount(),
            ToriRSServer_StructInfoCount(), ToriRSServer_StructInfoParamCount());
    fprintf(out, "locinfo params %d overlaid %d names %d sizes %d categories %d ops %d\n",
            ToriRSServer_LocInfoParamCount(), ToriRSServer_LocInfoParamOverlaidCount(),
            ToriRSServer_LocInfoNameCount(), ToriRSServer_LocInfoSizeCount(),
            ToriRSServer_LocInfoCategoryCount(), ToriRSServer_LocInfoOpCount());
    fprintf(out, "varp slots client_top %d server_count %d\n",
            ToriRSServer_VarpSlots()->client_top, ToriRSServer_VarpSlots()->server_count);
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        int count = ToriRSServer_ContentSymbolWalk((enum ToriRSServerPackKind)kind, -1, NULL,
                                                   NULL);

        fprintf(out, "symbols %d count %d bound %d\n", kind, count,
                ToriRSServer_ContentSymbolCount((enum ToriRSServerPackKind)kind));
        /* By id: a server cache's name table holds no file order, so the walk
         * order of `category` and `stat` is ids ascending, not pack/<ns>.pack's
         * line order. Lookups are by name or id; the walk is compared as a set. */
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
        int count = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_NPC, -1, NULL, NULL);
        const struct ToriRSServerNpcDef* d = ToriRSServer_ContentNpcDefault();

        fprintf(out, "npcdefault %d %d %d %d %d %d %d %d %d\n", d->hitpoints, d->attack,
                d->respawnrate, d->wanderrange, d->blockwalk, d->huntmode, d->huntrange,
                d->maxrange, d->attackrate);
        for( int i = 0; i < count; i++ )
        {
            int id = -1;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_NPC, i, &id, NULL);
            d = ToriRSServer_ContentNpc(id);
            if( !d )
                continue;
            fprintf(out,
                    "npc %d %s hp %d att %d str %d def %d mag %d rng %d resp %d timer %d dd %d "
                    "wr %d bw %d bs %d mr %d nm %d ts %d face %d hm %d hr %d mx %d gc %d ret %d "
                    "fm %d hb %d hs %d ar %d arng %d dt %d anims %d %d %d drop %d snd %d %d %d "
                    "params %d patrol %d mode %d/%d\n",
                    id, d->symbol ? d->symbol : "-", d->hitpoints, d->attack, d->strength,
                    d->defence, d->magic, d->ranged, d->respawnrate, d->timer, d->death_delay,
                    d->wanderrange, d->blockwalk, d->blocksight, d->moverestrict, d->nomove,
                    d->turnspeed, d->facing, (int)d->huntmode, d->huntrange, d->maxrange,
                    d->givechase, d->retaliate, d->forcemulti, d->healthbar, d->hitsplat,
                    d->attackrate, d->attackrange, d->damagetype, d->attack_anim,
                    d->defend_anim, d->death_anim, d->death_drop, d->attack_sound,
                    d->defend_sound, d->death_sound, d->param_count, d->patrol_count,
                    d->defaultmode, d->defaultmode_stated);
            for( int b = 0; b < TORIRSSERVER_PARAM_BONUS_COUNT; b++ )
                fprintf(out, " %d", d->bonus[b]);
            fprintf(out, "\n");
        }
    }
    {
        int count = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, -1, NULL, NULL);

        for( int i = 0; i < count; i++ )
        {
            int id = -1;
            const struct ToriRSServerVarpDef* v;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, i, &id, NULL);
            v = ToriRSServer_ContentVarp(id);
            fprintf(out, "varp %d slot %d", id, ToriRSServer_VarpSlot(id));
            if( v )
                fprintf(out, " %s %d %d %d %d %d %d", v->symbol ? v->symbol : "-", v->transmit,
                        v->protect, v->scope_perm, v->clientcode, v->wholewrite_allowed,
                        v->wholeread_allowed);
            fprintf(out, "\n");
        }
    }
    for( int i = 0;; i++ )
    {
        const struct ToriRSServerLocDef* l = ToriRSServer_ContentLocAt(i);

        if( !l )
            break;
        fprintf(out, "loc %d %s %d %d\n", l->loc_id, l->symbol ? l->symbol : "-", l->category,
                l->next_loc_stage);
    }
    /* The spawn tables, every row in order: an npc's roster position is its
     * static-spawn number and decides its slot, and ground objs stack in list
     * order. An npc row's event by NAME: its index is only a position in this
     * process's event table. */
    {
        int count = 0;
        const struct ToriRSServerMapNpcSpawn* npcs = ToriRSServer_ContentNpcSpawns(&count);

        fprintf(out, "npc spawns %d\n", count);
        for( int i = 0; i < count; i++ )
        {
            const char* event = npcs[i].event >= 0 ? ToriRSServer_ContentEventName(npcs[i].event)
                                                   : "-";

            fprintf(out, "spawn npc %d %d %d %d %d %s\n", i, npcs[i].npc_id, npcs[i].x,
                    npcs[i].z, npcs[i].level, event ? event : "(event without a name)");
        }
    }
    {
        int count = 0;
        const struct ToriRSServerMapObjSpawn* objs = ToriRSServer_ContentObjSpawns(&count);

        fprintf(out, "obj spawns %d\n", count);
        for( int i = 0; i < count; i++ )
            fprintf(out, "spawn obj %d %d %d %d %d %d\n", i, objs[i].obj_id, objs[i].count,
                    objs[i].x, objs[i].z, objs[i].level);
    }
}

/*
 * In the new mode, after the dump: every way back to the `.spawn` text after
 * boot refuses and leaves the tables as the cache gave them. 1 when it does;
 * 0 after saying what did not refuse (on stderr: the child's log).
 */
static int
spawn_reload_refused(const char* content)
{
    struct ToriRSServerReloadRequest* request;
    struct ToriRSServerReloadResult* result;
    struct ToriRSServer* srv;
    const struct ToriRSServerMapNpcSpawn* npcs;
    struct ToriRSServerMapNpcSpawn* before;
    char scripts_dir[1100];
    const char* file = "areas/lumbridge/configs/lumbridge.spawn";
    int count_before = 0;
    int count_after = 0;
    int ok = 1;
    int refused_line = 0;

    snprintf(scripts_dir, sizeof(scripts_dir), "%s/server/scripts", content);
    npcs = ToriRSServer_ContentNpcSpawns(&count_before);
    before = malloc(((size_t)count_before + 1) * sizeof(*before));
    assert(before);
    if( count_before )
        memcpy(before, npcs, (size_t)count_before * sizeof(*before));

    /* The content half, as ToriRSServer_WorldReloadSpawns calls it. */
    result = calloc(1, sizeof(*result));
    assert(result);
    if( ToriRSServer_ContentReloadSpawnFiles(scripts_dir, &file, 1, result) != 0 )
    {
        fprintf(stderr, "servcache-equal: ToriRSServer_ContentReloadSpawnFiles re-read %s over "
                        "the server cache's spawns\n",
                file);
        ok = 0;
    }

    /* The control link's RELOAD, as the map editor sends it after a spawn
     * save. */
    request = calloc(1, sizeof(*request));
    srv = calloc(1, sizeof(*srv));
    assert(request);
    assert(srv);
    request->spawn_count = 1;
    snprintf(request->spawn_files[0], sizeof(request->spawn_files[0]), "%s", file);
    ToriRSServer_Reload(srv, request, result);
    for( int i = 0; i < result->line_count; i++ )
        refused_line |= strstr(result->lines[i], "spawns: 0 of 1 file(s) re-read") != NULL;
    if( result->status != TORIRSSERVER_RELOAD_FAILED || result->spawns_changed != 0 ||
        !refused_line )
    {
        fprintf(stderr, "servcache-equal: a RELOAD naming a spawn file was not refused (status "
                        "%d, %d changed, refusal line %s)\n",
                (int)result->status, result->spawns_changed, refused_line ? "present" : "absent");
        ok = 0;
    }

    npcs = ToriRSServer_ContentNpcSpawns(&count_after);
    if( count_after != count_before ||
        (count_before && memcmp(before, npcs, (size_t)count_before * sizeof(*before)) != 0) )
    {
        fprintf(stderr, "servcache-equal: the spawn tables changed under a refused reload "
                        "(%d rows before, %d after)\n",
                count_before, count_after);
        ok = 0;
    }
    free(before);
    free(request);
    free(result);
    free(srv);
    return ok;
}

/* Boot in a child (with or without the server cache) and dump into `path`.
 * Returns the boot's answer. */
static int
boot_dump(
    const char* content,
    const char* client_cache,
    const char* server_cache,
    const char* path,
    const char* log)
{
    pid_t pid;
    int status = 0;

    fflush(stdout);
    fflush(stderr);
    pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        FILE* out;
        int answer;

        FILE* log_file = freopen(log, "w", stderr);

        assert(log_file);
        if( server_cache )
            setenv(TORIRSSERVER_SERVCACHE_ENV, server_cache, 1);
        else
            unsetenv(TORIRSSERVER_SERVCACHE_ENV);
        answer = ToriRSServer_BootLoadContent(content, client_cache);
        if( answer != 0 )
            _exit(3);
        out = fopen(path, "w");
        assert(out);
        dump_state(out);
        fclose(out);
        if( server_cache && !spawn_reload_refused(content) )
        {
            fflush(stderr);
            _exit(4);
        }
        fflush(stderr);
        _exit(0);
    }
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 99;
}

static void
boots_compare(
    const char* content,
    const char* client_cache,
    const char* server_cache,
    const char* scratch)
{
    char old_path[1200];
    char new_path[1200];
    char old_log[1200];
    char new_log[1200];
    char cmd[5000];
    int old_rc;
    int new_rc;

    snprintf(old_path, sizeof(old_path), "%s/boot_old.dump", scratch);
    snprintf(new_path, sizeof(new_path), "%s/boot_new.dump", scratch);
    snprintf(old_log, sizeof(old_log), "%s/boot_old.log", scratch);
    snprintf(new_log, sizeof(new_log), "%s/boot_new.log", scratch);
    old_rc = boot_dump(content, client_cache, NULL, old_path, old_log);
    new_rc = boot_dump(content, client_cache, server_cache, new_path, new_log);
    g_checks += 3;
    if( old_rc != 0 )
        fail("the boot on today's pack failed (%d; %s)", old_rc, old_log);
    if( new_rc == 4 )
        fail("on the server cache, a spawn reload was not refused (%s)", new_log);
    else if( new_rc != 0 )
        fail("the boot on the server cache failed (%d; %s)", new_rc, new_log);
    if( old_rc || new_rc )
        return;
    snprintf(cmd, sizeof(cmd), "cmp -s '%s' '%s'", old_path, new_path);
    if( system(cmd) != 0 )
    {
        fail("the two boots hold different tables: diff %s %s", old_path, new_path);
        snprintf(cmd, sizeof(cmd), "diff '%s' '%s' | head -20", old_path, new_path);
        if( system(cmd) )
        {
        }
        return;
    }
    snprintf(cmd, sizeof(cmd), "wc -l < '%s' | xargs printf 'servcache-equal: boots: %%s dump "
                               "lines identical\\n'",
             old_path);
    if( system(cmd) )
    {
    }
}

int
main(
    int argc,
    char** argv)
{
    struct RSCache_ServerPack new_pack;
    struct ToriRSServerCache* cache;
    struct DoorTotals totals;

    if( argc != 7 )
    {
        fprintf(stderr,
                "usage: %s <content> <server pack> <server cache> <script pack> <client cache> "
                "<scratch>\n",
                argv[0]);
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    /* The two boots write their dumps and logs here: make it, so a missing
     * directory is not two failed boots with nothing to read. */
    if( mkdir(argv[6], 0777) != 0 && errno != EEXIST )
    {
        fprintf(stderr, "servcache-equal: cannot make the scratch directory %s: %s\n", argv[6],
                strerror(errno));
        return 2;
    }
    /* The door half reads the tree's registers and names, never boots. */
    unsetenv(TORIRSSERVER_SERVCACHE_ENV);
    memset(&totals, 0, sizeof(totals));
    cache = calloc(1, sizeof(*cache));
    assert(cache);
    if( !ToriRSServer_ServCacheOpen(cache, argv[3]) )
        return 1;
    ToriRSServer_ServPackOpenCache(&new_pack, cache);
    for( int kind = 0; kind < 64; kind++ )
        door_kind(argv[1], argv[2], &new_pack, cache, kind, &totals);
    printf("servcache-equal: door: %d kinds, %ld client records, %ld bands, %d defaults, %d "
           "registers, %d client-id bounds\n",
           totals.kinds, totals.records, totals.bands, totals.defaults, totals.registers,
           totals.bounds);
    door_names(argv[1], cache, "category");
    door_names(argv[1], cache, "stat");
    ToriRSServer_ServPackCloseCache(&new_pack);
    ToriRSServer_ServCacheClose(cache);
    free(cache);

    scripts_compare(argv[4], argv[3]);

    setenv("TORIRSSERVER_PACK_DIR", argv[2], 1);
    boots_compare(argv[1], argv[5], argv[3], argv[6]);

    printf("servcache-equal: %d checks, %d failed\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
