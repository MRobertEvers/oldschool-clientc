/*
 * The LostCity content tree, read at boot.
 *
 * Three grammars, all of them LostCity's:
 *
 *   .pack   `id=name`, one line each, one file per namespace
 *   configs `[symbol]` sections of `key=value`, with `param=<name>,<value>`
 *   .spawn  `==== NPC ====` / `==== OBJ ====` banners over `name x z level` rows
 *
 * The map squares (`maps/m<x>_<z>.jm2`) are not read here: they are the cache's
 * terrain, and a spawn is never in one (cachepack refuses a square that has
 * one; see map_read in cp_decode.c).
 *
 * Nothing here is clever. The value of matching the reference's syntax exactly
 * is that a LostCity config can be pasted in and a config written here can be
 * pasted back, so the two content trees stay one skill rather than two.
 *
 * Load order matters and is documented on ToriRSServer_ContentLoad: bonuses are
 * seeded from the cache params that ToriRSServer_ObjInfo / ToriRSServer_NpcInfo decoded,
 * and a config block overlays that.
 */

#include "mem/torirs_mem.h"
#include "mem/torimem_rscache.h"
#include "torirs_server_content.h"
#include <assert.h>

#include "content/content_fields.h"
#include "content/content_name_index.h"
#include "content/content_register.h"
#include "content/content_value.h"
#include "torirs_server.h"
#include "torirs_server_paramtable.h"
#include "torirs_server_ids.h"
#include "torirs_server_db.h"
/* A `.loc` block's `opN=` is pushed straight to the scene as it is parsed —
 * see the note beside `struct ToriRSServerLocDef`. */
#include "torirs_server_scene.h"
#include "torirs_server_servercodec.h"
#include "torirs_server_servpack.h"
#include "torirs_server_servcache.h"
#include "torirs_server_shop.h"
#include "torirs_server_control.h"
#include "torirs_mapspawns.h"
#include "torirs_spawn_text.h"

#include <rscache.h>
#include "rscache_nameids.h"
#include "rscache_valuetype.h"

#include <ctype.h>
#include <dirent.h>
#include <limits.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* dirent's d_type is a BSD/Linux extension MinGW's dirent lacks, so classify by
 * path with stat() instead -- portable across the unix and win32 builds. */
static int
ToriRSServer_PathIsDir(const char* path)
{
    struct stat st;
    return stat(path, &st) == 0 && (st.st_mode & S_IFDIR) != 0;
}


/* ------------------------------------------------------------------ */
/* Diagnostics                                                         */
/* ------------------------------------------------------------------ */

static int g_errors;

/* The npc and loc field registers (content/content_fields.h), loaded once per
 * content load: each band field's opcode and width, and what a stated field
 * means beyond its member (`text = param`, `param = <name>`). */
static struct RSCache_Register g_npc_fields;
static struct RSCache_Register g_loc_fields;
static struct RSCache_Register g_obj_fields;
static struct RSCache_Register g_varp_fields;
static struct RSCache_Register g_inv_fields;
static struct RSCache_Register g_dbtable_fields;
/* Problems between a register and the server's band bindings, found at content
 * load (ToriRSServer_ServerCheck). Non-zero refuses the pack: it is a startup
 * error, already counted in g_errors. */
static int g_band_register_problems;
/* 1 when this load's registers came from a server cache's `fields` group
 * (content_load_symbols): its records' server fields are SECTIONS
 * (torirspack_format.h), read by ToriRSServer_ServerDecodeSection, not bands. */
static int g_band_sections;
/* 1 while content_load_symbols reads the `category` and `stat` names from a
 * server cache: the tree's pack files for those two are not read. */
static int g_names_from_cache;

/*
 * Every rejection prints and counts. A content tree that half-loads is the
 * worst outcome available: the server runs, the fight is subtly wrong, and
 * nothing in the log says which line stopped meaning anything. `ToriRSServer_Pack`
 * turns a non-zero count into a non-zero exit status.
 */
#define CONTENT_ERROR(...)                                                                         \
    do                                                                                             \
    {                                                                                              \
        fprintf(stderr, "torirsserver: content: " __VA_ARGS__);                                         \
        g_errors++;                                                                                \
    } while( 0 )

int
ToriRSServer_ContentErrorCount(void)
{
    return g_errors;
}

void
ToriRSServer_ContentReportError(
    const char* fmt,
    ...)
{
    va_list args;

    /* Same prefix and the same counter as CONTENT_ERROR, so a bad line in a
     * `.dbtable` read by torirs_server_db.c is indistinguishable from a bad line in a
     * `.npc` read here — which is the point. A second reader with its own error
     * channel is a reader whose failures do not stop the server. */
    fprintf(stderr, "torirsserver: content: ");
    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    g_errors++;
}

/* ------------------------------------------------------------------ */
/* Text helpers                                                        */
/* ------------------------------------------------------------------ */

/** Strip a `//` comment and surrounding whitespace, in place. */
char*
ToriRSServer_ContentCleanLine(char* line)
{
    char* comment = strstr(line, "//");
    size_t length;

    if( comment )
        *comment = '\0';
    while( *line == ' ' || *line == '\t' )
        line++;
    length = strlen(line);
    while( length && (unsigned char)line[length - 1] <= ' ' )
        line[--length] = '\0';
    return line;
}

/** Split `key=value` in place. Returns the value, or NULL when there is no `=`. */
char*
ToriRSServer_ContentSplitKeyValue(char* line)
{
    char* equals = strchr(line, '=');

    if( !equals )
        return NULL;
    *equals = '\0';
    /* Trim the key's trailing space so `hitpoints = 5` reads the same as
     * `hitpoints=5`. LostCity's own files never put a space there, but a config
     * that silently ignores the key it cannot parse is a bad neighbour. */
    for( size_t i = strlen(line); i > 0 && (unsigned char)line[i - 1] <= ' '; i-- )
        line[i - 1] = '\0';
    equals++;
    while( *equals == ' ' || *equals == '\t' )
        equals++;
    return equals;
}

/** `[name]` section header; returns the name in place, or NULL. */
char*
ToriRSServer_ContentSectionHeader(char* line)
{
    size_t length = strlen(line);

    if( length < 2 || line[0] != '[' || line[length - 1] != ']' )
        return NULL;
    line[length - 1] = '\0';
    return line + 1;
}

/* ------------------------------------------------------------------ */
/* Packs                                                               */
/* ------------------------------------------------------------------ */

/*
 * One file per namespace: `pack/<rev>/<ns>.pack`, `id=name` per line.
 *
 * There used to be two — `pack/` for what the cache's gameval table said and
 * `names/` for what a human wrote — and the reason was never that a namespace has
 * two name domains. It was that a pack *save* emitted nothing but `id=name` lines,
 * so any tool regenerating `configs/all.varp.compack` deleted every comment in it and every
 * line it had not generated. `configs/all.param.compack` lost all 58 of its header lines to
 * one `cachepack unpack`, and that header was the record of which param-id claims
 * had been checked against a cache and how.
 *
 * That hazard is fixed at the writer rather than worked around by the directory
 * layout (docs/CONTENT_PACK_PLAN.md §1): a pack save preserves comments and
 * *merges*, so one file can hold the cache's names and this world's. Where the two
 * disagree about an id, the authored name is the line and the cache's is a
 * trailing note:
 *
 *     <id>=<authored name>  // cache: <gameval name>
 *
 * The one thing a single file cannot hold is an *alias* — a second name for an id
 * the cache already names — because a line binds one name to one id. That is a
 * deliberate loss, decided per case during the migration; no alias in this tree
 * needed keeping, and `validate_symbols` refuses a file that tries.
 *
 * Which makes an override a *rename*, not an addition, and worth spending only
 * where the cache's name is wrong for what the id now holds. No file in this
 * tree spends it: there is not one `// cache:` note left. There were eleven, all
 * in `configs/all.varp.compack`, and none of them earned it — eight varps
 * relabelled after a varbit they merely carry (`843=varp_weapon_category`,
 * `867=bank_tab_a`, …) plus three holding this server's scratch counters. Each
 * cost the cache's own spelling: `randomhitsound` and `prayer23` resolved to
 * nothing while the rename stood. One of them cost more — varp 1 put a
 * whole-varp counter on top of twelve Dwarf Cannon varbits. `--selftest` now
 * pins the eight cache names and the three scratch ids.
 */
struct PackEntry
{
    char* name;
    int id;
    /*
     * 1 when this name came from `pack/<rev>/<ns>.alloc` rather than from the
     * cache's own `configs/all.<ns>.compack`.
     *
     * The two files are one namespace on purpose -- a lookup is one pass and a
     * rename across them is caught like a duplicate inside one -- so nothing
     * downstream could tell a MINTED record from a cache one afterwards. It
     * has to, in exactly one place: a `.obj` block for a record content
     * invented is the whole record and legitimately states the cache-side keys
     * (`name`, `model`, `2dzoom`...) for `cachepack` to bake, while the same
     * keys on an overlay of a cache record are a paste from a LostCity tree and
     * are reported. See obj_apply_key.
     */
    int minted;
};

/* Names are bump-allocated into a chain of these, never realloc'd (entries
 * point straight into the bytes) and never freed one at a time — every free
 * site tears down a whole pack. One strdup per symbol put ~212k tiny blocks on
 * the heap for ~5MB of names; the chain carries the same bytes in a few
 * hundred blocks. */
#define PACK_NAME_CHUNK_BYTES (16 * 1024)

struct PackNameChunk
{
    struct PackNameChunk* next;
    size_t used;
    char bytes[PACK_NAME_CHUNK_BYTES];
};

struct Pack
{
    struct PackEntry* entries;
    struct PackEntry** by_name;
    struct PackEntry** by_id;
    /* Var packs only: the entries spelled `varp<id>_<base>` / `varb<id>_<base>`,
     * sorted by `<base>`, for ToriRSServer_ContentVarSymbol. */
    struct PackEntry** by_base;
    int base_count;
    int count;
    int capacity;
    struct PackNameChunk* names;
};

static struct Pack g_packs[TORIRSSERVER_PACK_COUNT];

static int
pack_entry_name_compare(
    const void* lhs,
    const void* rhs)
{
    const struct PackEntry* left = *(const struct PackEntry* const*)lhs;
    const struct PackEntry* right = *(const struct PackEntry* const*)rhs;
    int order = strcmp(left->name, right->name);

    if( order != 0 )
        return order;
    if( left->id != right->id )
        return left->id < right->id ? -1 : 1;
    return left < right ? -1 : left > right;
}

static int
pack_entry_id_compare(
    const void* lhs,
    const void* rhs)
{
    const struct PackEntry* left = *(const struct PackEntry* const*)lhs;
    const struct PackEntry* right = *(const struct PackEntry* const*)rhs;

    if( left->id != right->id )
        return left->id < right->id ? -1 : 1;
    return left < right ? -1 : left > right;
}

/* `varbit_cutscene_status` -> `cutscene_status`, and ours,
 * `varp_torirs_bankpin_code` -> `bankpin_code`; NULL for a name that does not
 * spell a var's kind (docs/PACK_REVCONFIG.md, "Names, not ids, on disk"). */
static const char*
pack_var_base(const char* name)
{
    static const char* const k_kinds[] = { "varbit_", "varp_", "varc_" };
    static const char k_ours[] = "torirs_";

    for( size_t i = 0; i < sizeof(k_kinds) / sizeof(k_kinds[0]); i++ )
    {
        size_t length = strlen(k_kinds[i]);
        const char* rest;

        if( strncmp(name, k_kinds[i], length) != 0 )
            continue;
        rest = name + length;
        if( strncmp(rest, k_ours, sizeof(k_ours) - 1) == 0 && rest[sizeof(k_ours) - 1] )
            rest += sizeof(k_ours) - 1;
        return *rest ? rest : NULL;
    }
    return NULL;
}

static int
pack_entry_base_compare(
    const void* lhs,
    const void* rhs)
{
    const struct PackEntry* left = *(const struct PackEntry* const*)lhs;
    const struct PackEntry* right = *(const struct PackEntry* const*)rhs;

    return strcmp(pack_var_base(left->name), pack_var_base(right->name));
}

static void
pack_build_indexes(struct Pack* pack)
{
    if( pack->count <= 0 )
        return;
    pack->by_name =
        ToriMem_Alloc(ToriMem_ServerContent(), (size_t)pack->count * sizeof(*pack->by_name));
    pack->by_id =
        ToriMem_Alloc(ToriMem_ServerContent(), (size_t)pack->count * sizeof(*pack->by_id));
    assert(pack->by_name);
    assert(pack->by_id);
    for( int i = 0; i < pack->count; i++ )
    {
        pack->by_name[i] = &pack->entries[i];
        pack->by_id[i] = &pack->entries[i];
    }
    qsort(pack->by_name,
          (size_t)pack->count,
          sizeof(*pack->by_name),
          pack_entry_name_compare);
    qsort(pack->by_id, (size_t)pack->count, sizeof(*pack->by_id), pack_entry_id_compare);

    if( pack != &g_packs[TORIRSSERVER_PACK_VARP] && pack != &g_packs[TORIRSSERVER_PACK_VARBIT] )
        return;
    pack->by_base =
        ToriMem_Alloc(ToriMem_ServerContent(), (size_t)pack->count * sizeof(*pack->by_base));
    assert(pack->by_base);
    pack->base_count = 0;
    for( int i = 0; i < pack->count; i++ )
    {
        if( pack_var_base(pack->entries[i].name) )
            pack->by_base[pack->base_count++] = &pack->entries[i];
    }
    qsort(pack->by_base,
          (size_t)pack->base_count,
          sizeof(*pack->by_base),
          pack_entry_base_compare);
}

static char*
pack_name_intern(
    struct Pack* pack,
    const char* name)
{
    size_t len = strlen(name) + 1;
    struct PackNameChunk* chunk = pack->names;

    /* Symbols come out of 512-byte line buffers, so a name can never outgrow a
     * chunk. */
    assert(len <= PACK_NAME_CHUNK_BYTES);
    if( !chunk || chunk->used + len > PACK_NAME_CHUNK_BYTES )
    {
        chunk = ToriMem_Alloc(ToriMem_ServerContent(), sizeof(*chunk));
        assert(chunk);
        chunk->next = pack->names;
        chunk->used = 0;
        pack->names = chunk;
    }
    memcpy(chunk->bytes + chunk->used, name, len);
    chunk->used += len;
    return chunk->bytes + chunk->used - len;
}

static void
pack_names_free(struct Pack* pack)
{
    struct PackNameChunk* chunk = pack->names;

    while( chunk )
    {
        struct PackNameChunk* next = chunk->next;
        ToriMem_Free(ToriMem_ServerContent(), chunk);
        chunk = next;
    }
    pack->names = NULL;
}

static void
pack_add(
    struct Pack* pack,
    const char* name,
    int id,
    int minted)
{
    if( pack->count == pack->capacity )
    {
        int capacity = pack->capacity ? pack->capacity * 2 : 64;
        struct PackEntry* grown = ToriMem_Realloc(
            ToriMem_ServerContent(), pack->entries, (size_t)capacity * sizeof(*grown));

        assert(grown);
        pack->entries = grown;
        pack->capacity = capacity;
    }
    pack->entries[pack->count].name = pack_name_intern(pack, name);
    pack->entries[pack->count].id = id;
    pack->entries[pack->count].minted = minted;
    pack->count++;
}

static int
pack_load(
    struct Pack* pack,
    const char* path,
    int minted)
{
    FILE* file = fopen(path, "rb");
    char raw[512];
    int loaded = 0;

    /* A missing file is not an error: a namespace nothing has named yet has no
     * file at all, which is a different claim from an empty one. */
    if( !file )
        return 0;
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = ToriRSServer_ContentCleanLine(raw);
        char* name;

        if( !*line )
            continue;
        name = ToriRSServer_ContentSplitKeyValue(line);
        if( !name || !*name )
            continue;
        /* A symbol never contains whitespace: what follows the name on a
         * revision's pack line (`file("...")`) is where its files are. */
        name[strcspn(name, " \t")] = '\0';
        pack_add(pack, name, atoi(line), minted);
        loaded++;
    }
    fclose(file);
    return loaded;
}

/* Per namespace, the first server-only id and whether one was recorded, and
 * how many server-only ids the encoder has been handed
 * (ToriRSServer_WireClientId). */
static int64_t g_server_only_base[TORIRSSERVER_PACK_COUNT];
static uint8_t g_server_only_set[TORIRSSERVER_PACK_COUNT];
static int g_wire_leaks;

/**
 * Our names of kind `name` that one table holds: the tree's
 * `pack/<rev>/<name>.names` (`lane` NULL) or lane `lane`'s `pack/<name>.names`, with the ids the build
 * gives them (rscache_nameids.h: every reader numbers them the same way).
 * A table that does not load is a content error.
 */
/* The world a server cache was built for, when it has a folder of its own:
 * its stamp's pack revconfig ("pack_revconfig_torirs", or the stem) names
 * configs/<world>, a folder a `.revision` marks. "" for the tree itself and
 * for a labelled revision (pack/osrs243 has no such folder). */
static char g_boot_world[64];
/* The boot's server cache names world tables this content lacks. */
static int g_world_tables_refused;

int
ToriRSServer_ContentWorldTablesRefused(void)
{
    return g_world_tables_refused;
}

/* 1 once a world table has been read this boot (the boot line says so then,
 * and only then: osrs1 is a revision folder with no tables of its own). */
static int g_world_tables_read;

static void
content_boot_world(
    const char* dir,
    const struct ToriRSServerCache* cache)
{
    const char* stem;
    const char* end;
    char world[64];
    char marker[1200];
    char pack_path[1200];
    char pin_ref[160];
    char own_ref[160];
    char line[4096];
    struct stat st;
    FILE* f;
    int have_folder;
    int named = 0;

    g_boot_world[0] = '\0';
    g_world_tables_refused = 0;
    g_world_tables_read = 0;
    /* null-sentinel: a boot from the content tree alone has no world */
    if( !cache || !cache->stamp.name[0] )
        return;
    stem = cache->stamp.name;
    if( strncmp(stem, "pack_revconfig_", 15) == 0 )
        stem += 15;
    end = strstr(stem, ".ini");
    snprintf(world, sizeof(world), "%.*s", (int)(end ? (size_t)(end - stem) : strlen(stem)), stem);
    if( !world[0] )
        return;
    snprintf(marker, sizeof(marker), "%s/configs/%s/.revision", dir, world);
    have_folder = stat(marker, &st) == 0;

    /* Which world the cache is, and which tables it needs, are the pack's to
     * say, not the folder marker's: pack/<world>/2_configs.server.pack names
     * them, as `../../configs/<world>/<ns>.names` (its pins) and as
     * `tables/<world>.<ns>.server.names` (its own server-only names, from
     * the same file). A pack that names none (osrs243, osrs1) boots without
     * a world table. One that names some needs configs/<world> and every one
     * of them, or the boot is refused, not run world-less: the server would
     * name none of that world's records (thistle_pelt was held from every
     * save that way). Real branches: the package is -DNDEBUG. */
    snprintf(pack_path, sizeof(pack_path), "%s/pack/%s/2_configs.server.pack", dir, world);
    f = fopen(pack_path, "rb");
    if( !f )
    {
        if( have_folder )
        {
            CONTENT_ERROR("the server cache was built from %s, and this content has no %s: the world's tables "
                          "cannot be checked\n",
                cache->stamp.name, pack_path);
            g_world_tables_refused = 1;
        }
        return;
    }
    snprintf(pin_ref, sizeof(pin_ref), "configs/%s/", world);
    snprintf(own_ref, sizeof(own_ref), "tables/%s.", world);
    while( fgets(line, sizeof(line), f) )
    {
        for( char* at = line; at && *at; )
        {
            char ns[64];
            char* pin = strstr(at, pin_ref);
            char* own = strstr(at, own_ref);
            char* hit = pin && (!own || pin < own) ? pin : own;
            size_t n = 0;
            char* from;

            if( !hit )
                break;
            from = hit + (hit == pin ? strlen(pin_ref) : strlen(own_ref));
            while( from[n] && from[n] != '.' && from[n] != ' ' && from[n] != '\n' && n + 1 < sizeof(ns) )
            {
                ns[n] = from[n];
                n++;
            }
            ns[n] = '\0';
            at = from + n;
            /* Only a name table is one: `configs/<world>/<ns>.names` or
             * `tables/<world>.<ns>.server.names`. A revision's folder
             * also holds its records (`configs/osrs1/all.npc.compack`),
             * which are not tables and name no `all.names`. */
            if( n == 0 )
                continue;
            if( strncmp(from + n, hit == pin ? ".names" : ".server.names", hit == pin ? 6 : 13) != 0 )
                continue;
            if( named++ == 0 && !have_folder )
            {
                CONTENT_ERROR("the server cache was built from %s, whose %s names the world's own tables, and "
                              "this content has no configs/%s (its .revision): the world would name none of its "
                              "records\n",
                    cache->stamp.name, pack_path, world);
                g_world_tables_refused = 1;
            }
            if( !have_folder )
                continue;
            snprintf(marker, sizeof(marker), "%s/configs/%s/%s.names", dir, world, ns);
            if( stat(marker, &st) != 0 && ++g_world_tables_refused )
                CONTENT_ERROR("the server cache was built from %s with the world's own %s names, and this "
                              "content has no configs/%s/%s.names: the world would name none of its %s "
                              "records\n",
                    cache->stamp.name, ns, world, ns, ns);
        }
    }
    fclose(f);
    if( have_folder )
        snprintf(g_boot_world, sizeof(g_boot_world), "%s", world);
}

static int
pack_load_names(
    struct Pack* pack,
    const char* content_root,
    const char* name,
    const char* lane)
{
    struct RSCache_NameIds ids;
    char err[1600];
    char world_table[1400];
    int lane_index = -1;
    int loaded = 0;
    int world = 0;
    int ok;

    /* The root's names (`lane` NULL) on a world's server cache are the
     * world's too: its own table, configs/<world>/<ns>.names, read last by
     * the one rule (RSCache_NameIdsLoadWorld), so thistle_pelt is a name on
     * the torirs world as varbit_hw26_main is. Its rows' lane is
     * RSCACHE_NAMEIDS_WORLD. */
    if( !lane && g_boot_world[0] )
    {
        struct stat st;

        snprintf(world_table, sizeof(world_table), "%s/configs/%s/%s.names", content_root, g_boot_world, name);
        world = stat(world_table, &st) == 0;
    }
    if( world && !g_world_tables_read++ )
        fprintf(stderr, "torirsserver: the server cache is world %s's: its own names (configs/%s/*.names) "
                        "are read with the tree's\n",
            g_boot_world, g_boot_world);
    if( world )
        ok = RSCache_NameIdsLoadWorld(content_root, name, world_table, &ids, err, (int)sizeof(err));
    else
        ok = RSCache_NameIdsLoad(content_root, name, &ids, err, (int)sizeof(err));
    if( !ok )
    {
        CONTENT_ERROR("%s\n", err);
        return 0;
    }
    if( lane )
    {
        lane_index = -2;
        for( int l = 0; l < ids.lane_count; l++ )
        {
            if( strcmp(ids.lanes[l], lane) == 0 )
                lane_index = l;
        }
    }
    for( int r = 0; r < ids.count; r++ )
    {
        if( ids.rows[r].lane != lane_index && !(world && ids.rows[r].lane == RSCACHE_NAMEIDS_WORLD) )
            continue;
        pack_add(pack, ids.rows[r].name, (int)ids.rows[r].id, 1);
        loaded++;
    }
    /* The whole tree's numbering, whichever table asked: every id at or past
     * it is server-only (ToriRSServer_WireClientId). */
    g_server_only_base[pack - g_packs] = (int64_t)ids.server_base;
    g_server_only_set[pack - g_packs] = 1;
    RSCache_NameIdsFree(&ids);
    return loaded;
}

/*
 * The wire's guard (docs/PACK_REVCONFIG.md, "The wire"). A server-only record
 * has no client counterpart, so its id written into a client-bound packet field
 * names nothing on the client, or a different record. Where server-only ids
 * start is the name tables' rule (RSCache_ServerOnlyIdBase, one function, one
 * constant), recorded per namespace as the tables load; a namespace whose
 * tables were not loaded falls back to the band, TORIRSSERVER_ID_SERVER_BASE.
 */
void
ToriRSServer_WireClientId(
    enum ToriRSServerPackKind kind,
    int64_t id)
{
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_PACK_COUNT);
    if( id < 0 || id < ToriRSServer_ContentServerOnlyBase(kind) )
        return;
    g_wire_leaks++;
    if( g_wire_leaks <= 16 )
        fprintf(stderr,
                "torirsserver: server-only %s id %lld (%s) written to a client-bound packet "
                "field\n",
                ToriRSServer_ContentPackName(kind), (long long)id,
                ToriRSServer_ContentSymbolName(kind, (int)id)
                    ? ToriRSServer_ContentSymbolName(kind, (int)id)
                    : "?");
    assert(!"a server-only id reached a client-bound packet field");
}

int64_t
ToriRSServer_ContentServerOnlyBase(enum ToriRSServerPackKind kind)
{
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_PACK_COUNT);
    return g_server_only_set[kind] ? g_server_only_base[kind]
                                   : (int64_t)TORIRSSERVER_ID_SERVER_BASE;
}

void
ToriRSServer_ContentSetServerOnlyBase(
    enum ToriRSServerPackKind kind,
    int64_t base)
{
    assert(kind >= 0);
    assert(kind < TORIRSSERVER_PACK_COUNT);
    g_server_only_base[kind] = base < 0 ? 0 : base;
    g_server_only_set[kind] = base >= 0;
}

int
ToriRSServer_WireLeakCount(void)
{
    return g_wire_leaks;
}

/* The server cache's `names <rev>` (TorirsPack_Lanes.names_rev): the world's
 * names are the tree's pack/<rev>/ and configs/<rev>/, and the tree's lanes,
 * renames and constants are not the world's. Empty: the tree's own. */
static char g_names_rev[64];

/* `<dir>/<sub>/<rev>/<file>` under g_names_rev. Otherwise the tree's own:
 * `<dir>/pack/<rev>/<file>` for "pack", its revision's folder
 * (RSCache_TreePackDir: there is no pack/ root), and `<dir>/<sub>/<file>`
 * for "configs". */
static void
names_path(
    char* out,
    size_t cap,
    const char* dir,
    const char* sub,
    const char* file)
{
    char tree_pack[1024];

    if( g_names_rev[0] )
        snprintf(out, cap, "%s/%s/%s/%s", dir, sub, g_names_rev, file);
    else if( strcmp(sub, "pack") != 0 )
        snprintf(out, cap, "%s/%s/%s", dir, sub, file);
    else if( RSCache_TreePackDir(dir, tree_pack, sizeof(tree_pack)) )
        snprintf(out, cap, "%s/%s", tree_pack, file);
    else
    {
        /* No revision folder to read: the tree's meta.ini names no
         * `[cache] rev_name`. Counted, so the load fails; the empty path
         * opens nothing. */
        CONTENT_ERROR("%s/meta.ini names no [cache] rev_name, so the tree has no "
                      "pack/<rev>/ to read %s from\n",
                      dir, file);
        snprintf(out, cap, "%s", "");
    }
}

/**
 * Build the component symbols the way the client addresses a component: an
 * interface id in the high 16 bits and a child id in the low 16.
 *
 * There is no `pack/component.pack` to read. There used to be — 26,491 lines of
 * `786432=bankmain:infinite` — and it was a second index over members that
 * `interfaces/bankmain.compack` already indexes, one named and one filler. The
 * compack carries the cache's own names now, so the id composes from the two files
 * that remain: `pack/<rev>/3_interfaces.pack` says `bankmain` is 12, the compack says
 * `infinite` is child 0, and `(12 << 16) | 0` is 786432.
 *
 * Composed at load into the same flat table the other namespaces use, so a lookup
 * stays one pass and `torirs_server_ids.c` still asks for `"bankmain:items"`.
 */
/* The member index of interface `iface_id` under `dir`: interfaces/<name>, or,
 * for a revision (g_names_rev), the `file("...")` its line in
 * pack/<rev>/3_interfaces.pack names (the file is shared between revisions;
 * the name is this revision's). */
static void
component_compack_path(
    char* out,
    size_t cap,
    const char* dir,
    const char* iface_name,
    int iface_id)
{
    if( g_names_rev[0] )
    {
        static char loaded_for[1024];
        static char** files;
        static int file_count;

        if( strcmp(loaded_for, dir) != 0 )
        {
            char pack_path[1200];
            char raw[512];
            FILE* in;

            for( int i = 0; i < file_count; i++ )
                free(files[i]);
            free(files);
            files = NULL;
            file_count = 0;
            snprintf(loaded_for, sizeof(loaded_for), "%s", dir);
            names_path(pack_path, sizeof(pack_path), dir, "pack", "3_interfaces.pack");
            in = fopen(pack_path, "rb");
            while( in && fgets(raw, sizeof(raw), in) )
            {
                char* at = strstr(raw, "file(\"");
                char* end;
                int id = atoi(raw);

                if( !at || id < 0 || id > 0xffff )
                    continue;
                at += 6;
                end = strchr(at, '"');
                if( !end )
                    continue;
                *end = '\0';
                if( id >= file_count )
                {
                    char** grown = realloc(files, (size_t)(id + 1) * sizeof(*grown));

                    assert(grown);
                    memset(grown + file_count, 0, (size_t)(id + 1 - file_count) * sizeof(*grown));
                    files = grown;
                    file_count = id + 1;
                }
                free(files[id]);
                files[id] = strdup(at);
                assert(files[id]);
            }
            if( in )
                fclose(in);
        }
        if( iface_id >= 0 && iface_id < file_count && files[iface_id] )
        {
            snprintf(out, cap, "%s/interfaces/%s.compack", dir, files[iface_id]);
            return;
        }
    }
    snprintf(out, cap, "%s/interfaces/%s.compack", dir, iface_name);
}

static int
load_component_symbols_from_root(
    const char* dir,
    int additions_only)
{
    const struct Pack* interfaces = &g_packs[TORIRSSERVER_PACK_INTERFACE];
    int loaded = 0;

    for( int i = 0; i < interfaces->count; i++ )
    {
        const char* iface_name = interfaces->entries[i].name;
        int iface_id = interfaces->entries[i].id;
        struct Pack children;
        char path[1024];

        if( iface_id < 0 || !iface_name )
            continue;
        memset(&children, 0, sizeof(children));
        component_compack_path(path, sizeof(path), dir, iface_name, iface_id);
        if( pack_load(&children, path, 0) == 0 )
        {
            pack_names_free(&children);
            ToriMem_Free(ToriMem_ServerContent(), children.entries);
            continue;
        }
        for( int c = 0; c < children.count; c++ )
        {
            char full[512];
            int uid;
            const char* existing;

            if( children.entries[c].id < 0 || children.entries[c].id > 0xffff )
                continue;
            snprintf(full, sizeof(full), "%s:%s", iface_name, children.entries[c].name);
            uid = (iface_id << 16) | children.entries[c].id;
            existing = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, uid);
            if( additions_only && existing )
            {
                if( strcmp(existing, full) != 0 )
                    CONTENT_ERROR("%s: component %d:%d is both `%s` and `%s`\n",
                                  path, iface_id, children.entries[c].id, existing, full);
                continue;
            }
            pack_add(&g_packs[TORIRSSERVER_PACK_COMPONENT], full, uid, 0);
            loaded++;
        }
        pack_names_free(&children);
        ToriMem_Free(ToriMem_ServerContent(), children.entries);
    }
    return loaded;
}

/*
 * Marked client-content lanes may extend an existing interface without making
 * that extension part of a flag-off cache bake.  Their RuneScript compiler is
 * given the lane as a --component-root; the runtime needs the same name->uid
 * view so it can find name-addressed component triggers.  Component uids above
 * the script lookup-key's 21-bit subject range (including every stats child)
 * cannot be recovered from the numeric trigger index alone.
 *
 * Loading these names does not mount an interface or expose a cache record.  It
 * only lets an already-selected server script pack resolve a packet uid back to
 * the spelling under which that pack was compiled.  Existing children must be
 * restated identically; a lane can add a child, but cannot silently rename one.
 */
static int
load_ported_component_symbols(const char* dir)
{
    DIR* handle;
    struct dirent* entry;
    char ported[1024];
    char lane[1024];
    int loaded = 0;

    if( g_names_rev[0] )
        return 0; /* a revision's world has no lanes of the tree's */
    snprintf(ported, sizeof(ported), "%s/ported", dir);
    handle = opendir(ported);
    if( !handle )
        return 0;
    while( (entry = readdir(handle)) != NULL )
    {
        char overlays[1152];

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(lane, sizeof(lane), "%s/%s", ported, entry->d_name);
        if( ToriRSServer_PathIsDir(lane) )
        {
            loaded += load_component_symbols_from_root(lane, 1);
            /* Existing-interface additions live here so the feature-off lane
             * never replaces the base archive. The script compiler receives
             * this as an explicit component root; give runtime packet dispatch
             * the same name-to-uid view. */
            snprintf(overlays, sizeof(overlays), "%s/interface_overlays", lane);
            loaded += load_component_symbols_from_root(overlays, 1);
        }
    }
    closedir(handle);
    return loaded;
}

/*
 * One past the highest id this pack names.
 *
 * `count` is the number of ENTRIES, and a `.compack` is dense in practice but
 * not by contract, so the answer is the last id plus one rather than the entry
 * count. Callers size an id-indexed array with it; getting that wrong is an
 * out-of-bounds write on the one record whose id is the highest.
 */
/*
 * Whether this id was MINTED by content rather than named by the cache.
 *
 * `pack/<rev>/<ns>.alloc` is the server's allocation ledger and `configs/all.<ns>.compack`
 * is the cache's member index; both load into one namespace, so this is the
 * only thing that can still tell them apart afterwards. A lane's own
 * `pack/<rev>/<ns>.{pack,alloc}` counts as minted too -- a lane exists to bring
 * records the base cache does not have.
 */
int
ToriRSServer_ContentSymbolIsMinted(
    enum ToriRSServerPackKind kind,
    int id)
{
    const struct Pack* pack;

    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return 0;
    pack = &g_packs[kind];
    for( int i = 0; i < pack->count; i++ )
        if( pack->entries[i].id == id )
            return pack->entries[i].minted;
    return 0;
}

int
ToriRSServer_ContentSymbolCount(enum ToriRSServerPackKind kind)
{
    const struct Pack* pack;

    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return 0;
    pack = &g_packs[kind];
    if( !pack->by_id || pack->count <= 0 )
        return 0;
    return pack->by_id[pack->count - 1]->id + 1;
}

int
ToriRSServer_ContentSymbol(
    enum ToriRSServerPackKind kind,
    const char* name)
{
    const struct Pack* pack;

    assert(name);
    if( !*name )
        return -1;
    /* LostCity spells "no value" as the literal `null`, in configs and as a
     * param default. Resolving it to -1 without complaint is what lets
     * `param=death_drop,null` mean "drops nothing". */
    if( strcmp(name, "null") == 0 )
        return -1;
    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return -1;

    /* One file, one pass. There is no precedence question left: a name means one
     * id or the loader refused to start (see validate_symbols). */
    pack = &g_packs[kind];
    if( pack->by_name )
    {
        int low = 0;
        int high = pack->count;

        while( low < high )
        {
            int mid = low + (high - low) / 2;

            if( strcmp(pack->by_name[mid]->name, name) < 0 )
                low = mid + 1;
            else
                high = mid;
        }
        if( low < pack->count && strcmp(pack->by_name[low]->name, name) == 0 )
            return pack->by_name[low]->id;
        return -1;
    }
    for( int i = 0; i < pack->count; i++ )
    {
        if( strcmp(pack->entries[i].name, name) == 0 )
            return pack->entries[i].id;
    }
    return -1;
}

int
ToriRSServer_ContentSymbolChecked(
    enum ToriRSServerPackKind kind,
    const char* name,
    int* out_id)
{
    *out_id = -1;
    assert(name);
    if( !*name )
        return 0;
    /* The one spelling of -1 that is an answer rather than a miss. Kept here and
     * not in the caller so "how LostCity writes nothing" is stated once. */
    if( strcmp(name, "null") == 0 )
        return 1;
    *out_id = ToriRSServer_ContentSymbol(kind, name);
    return *out_id >= 0;
}

int
ToriRSServer_ContentVarSymbol(
    enum ToriRSServerPackKind kind,
    const char* base)
{
    const struct Pack* pack;
    int low = 0;
    int high;

    assert(base);
    assert(kind == TORIRSSERVER_PACK_VARP || kind == TORIRSSERVER_PACK_VARBIT);
    pack = &g_packs[kind];
    if( !pack->by_base )
        return -1;
    high = pack->base_count;
    while( low < high )
    {
        int mid = low + (high - low) / 2;

        if( strcmp(pack_var_base(pack->by_base[mid]->name), base) < 0 )
            low = mid + 1;
        else
            high = mid;
    }
    if( low < pack->base_count && strcmp(pack_var_base(pack->by_base[low]->name), base) == 0 )
        return pack->by_base[low]->id;
    return -1;
}

const char*
ToriRSServer_ContentSymbolName(
    enum ToriRSServerPackKind kind,
    int symbol_id)
{
    const struct Pack* pack;

    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return NULL;
    pack = &g_packs[kind];
    if( pack->by_id )
    {
        int low = 0;
        int high = pack->count;

        while( low < high )
        {
            int mid = low + (high - low) / 2;

            if( pack->by_id[mid]->id < symbol_id )
                low = mid + 1;
            else
                high = mid;
        }
        if( low < pack->count && pack->by_id[low]->id == symbol_id )
            return pack->by_id[low]->name;
        return NULL;
    }
    for( int i = 0; i < pack->count; i++ )
    {
        if( pack->entries[i].id == symbol_id )
            return pack->entries[i].name;
    }
    return NULL;
}

int
ToriRSServer_ContentSymbolWalk(
    enum ToriRSServerPackKind kind,
    int index,
    int* out_id,
    const char** out_name)
{
    const struct Pack* pack;

    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return 0;
    pack = &g_packs[kind];
    if( index < 0 || index >= pack->count )
        return pack->count;
    if( out_id )
        *out_id = pack->entries[index].id;
    if( out_name )
        *out_name = pack->entries[index].name;
    return pack->count;
}

/* Forward: the diagnostic namespace name, defined just below. */
static const char*
pack_kind_name(enum ToriRSServerPackKind kind);

/**
 * Refuse to start on a symbol table that answers a name two ways.
 *
 * Two rules, both LostCity's (`packConfigs()`), and neither of them about how many
 * *files* a namespace has — which is why both survived the collapse to one file
 * per namespace while the third rule (an authored name shadowing a cache name in a
 * different file) simply stopped being expressible:
 *
 * 1. **A name means one id within a namespace.** Two lines binding `bankcert` to
 *    115 and to 843 make it mean one thing to a reader and another to the loader,
 *    and last-one-wins is not a resolution. This is also the check that catches
 *    the one thing the single-file format cannot hold: an alias for an id the
 *    cache already names, which a migration might try to reintroduce.
 *
 * 2. **varp, varbit, varn and vars share one RuneScript name domain.** `%name`
 *    does not say which of the four it is, so a name meaning varp 115 and varbit 4
 *    cannot coexist however separate their pack files look. The membership comes
 *    from the register's `vardomain` column rather than a list here, so adding a
 *    namespace to the domain is one declaration.
 *
 * Returns the number of collisions; each is reported through the content error
 * count, so `ToriRSServer_Pack` fails on them too.
 */
/**
 * One symbol, tagged with the namespace it came from, for the collision sort.
 *
 * Sorted rather than compared pairwise, and that is not a micro-optimisation: the
 * merged tables are large — 62,194 locs, 26,491 components — and the pairwise form
 * of this check is billions of `strcmp`s before the server prints its first line.
 */
struct SymbolRow
{
    const char* name;
    int id;
    int kind;
};

static int
compare_symbol_row(
    const void* lhs,
    const void* rhs)
{
    const struct SymbolRow* left = lhs;
    const struct SymbolRow* right = rhs;
    int order = strcmp(left->name, right->name);

    if( order != 0 )
        return order;
    /* Ties by id so the report is stable, and so a name listed twice for the same
     * id lands adjacent and reads as redundant rather than ambiguous. */
    return left->id - right->id;
}

/** Sorted copy of one or more namespaces' rows. Caller frees. */
static struct SymbolRow*
collect_rows(
    const int* kinds,
    int kind_count,
    int* out_count)
{
    int total = 0;

    for( int k = 0; k < kind_count; k++ )
        total += g_packs[kinds[k]].count;
    *out_count = total;
    if( total == 0 )
        return NULL;

    struct SymbolRow* rows = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)total * sizeof(*rows));
    assert(rows);
    int at = 0;
    for( int k = 0; k < kind_count; k++ )
    {
        const struct Pack* pack = &g_packs[kinds[k]];
        for( int i = 0; i < pack->count; i++ )
        {
            rows[at].name = pack->entries[i].name;
            rows[at].id = pack->entries[i].id;
            rows[at].kind = kinds[k];
            at++;
        }
    }
    qsort(rows, (size_t)total, sizeof(*rows), compare_symbol_row);
    return rows;
}

static int
validate_symbols(const struct ContentRegister* reg)
{
    int collisions = 0;
    int shared[TORIRSSERVER_PACK_COUNT];
    int shared_count = 0;

    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        int only[1] = { kind };
        int count = 0;
        struct SymbolRow* rows = collect_rows(only, 1, &count);
        const struct ContentNamespace* ns =
            ContentRegister_Find(reg, pack_kind_name((enum ToriRSServerPackKind)kind));

        if( ns && ns->shared_var_domain )
            shared[shared_count++] = kind;

        for( int i = 1; i < count; i++ )
        {
            if( strcmp(rows[i].name, rows[i - 1].name) != 0 )
                continue;
            if( rows[i].id == rows[i - 1].id )
                continue; /* the same line twice is redundant, not ambiguous */
            CONTENT_ERROR("%s.pack: `%s` is both %d and %d — a name means one id\n",
                          pack_kind_name((enum ToriRSServerPackKind)kind), rows[i].name,
                          rows[i - 1].id, rows[i].id);
            collisions++;
        }
        ToriMem_Free(ToriMem_ServerContent(), rows);
    }

    /* The `%name` domain, as the register declares it: all its namespaces sorted
     * together, so a name appearing under two of them lands adjacent. */
    if( shared_count > 1 )
    {
        int count = 0;
        struct SymbolRow* rows = collect_rows(shared, shared_count, &count);

        for( int i = 1; i < count; i++ )
        {
            if( strcmp(rows[i].name, rows[i - 1].name) != 0 )
                continue;
            if( rows[i].kind == rows[i - 1].kind )
                continue; /* already reported by the per-namespace pass */
            CONTENT_ERROR("`%s` is both %s %d and %s %d — one RuneScript name domain "
                          "covers both\n",
                          rows[i].name, pack_kind_name((enum ToriRSServerPackKind)rows[i - 1].kind),
                          rows[i - 1].id, pack_kind_name((enum ToriRSServerPackKind)rows[i].kind),
                          rows[i].id);
            collisions++;
        }
        ToriMem_Free(ToriMem_ServerContent(), rows);
    }

    return collisions;
}

/**
 * The namespace a kind is spelled with: `pack/<rev>/<name>.pack`, and the register row.
 *
 * One table rather than two. This used to name only the thirteen kinds a
 * diagnostic had ever mentioned, with the other eight left NULL, while a second
 * list inside `ToriRSServer_ContentLoad` said which files to read — so a kind could be
 * loadable and unnameable, or named and never loaded, and nothing compared them.
 * Every kind is spelled here and the loader walks this.
 */
const char*
ToriRSServer_ContentPackName(enum ToriRSServerPackKind kind)
{
    return pack_kind_name(kind);
}

static const char*
pack_kind_name(enum ToriRSServerPackKind kind)
{
    static const char* k_names[TORIRSSERVER_PACK_COUNT] = {
        [TORIRSSERVER_PACK_NPC] = "npc",
        [TORIRSSERVER_PACK_OBJ] = "obj",
        [TORIRSSERVER_PACK_LOC] = "loc",
        [TORIRSSERVER_PACK_SEQ] = "seq",
        [TORIRSSERVER_PACK_SPOTANIM] = "spotanim",
        [TORIRSSERVER_PACK_INV] = "inv",
        [TORIRSSERVER_PACK_VARP] = "varp",
        [TORIRSSERVER_PACK_VARBIT] = "varbit",
        [TORIRSSERVER_PACK_VARN] = "varn",
        [TORIRSSERVER_PACK_VARS] = "vars",
        /* The archive index of cache index 3; see content_register.h `cache_index`. */
        [TORIRSSERVER_PACK_INTERFACE] = "3_interfaces",
        [TORIRSSERVER_PACK_COMPONENT] = "component",
        [TORIRSSERVER_PACK_STAT] = "stat",
        [TORIRSSERVER_PACK_PARAM] = "param",
        [TORIRSSERVER_PACK_HITSPLAT] = "hitsplat",
        [TORIRSSERVER_PACK_HEALTHBAR] = "healthbar",
        /* Cache index 4's archive index, same shape as 3_interfaces above. */
        [TORIRSSERVER_PACK_SYNTH] = "4_soundeffects",
        [TORIRSSERVER_PACK_ENUM] = "enum",
        [TORIRSSERVER_PACK_STRUCT] = "struct",
        [TORIRSSERVER_PACK_DBTABLE] = "dbtable",
        [TORIRSSERVER_PACK_DBROW] = "dbrow",
        [TORIRSSERVER_PACK_CATEGORY] = "category",
        [TORIRSSERVER_PACK_IDK] = "idk",
    };

    if( kind < 0 || kind >= TORIRSSERVER_PACK_COUNT )
        return "?";
    return k_names[kind];
}

/*
 * Imported client lanes own minted ids outside the rank-0 cache's member
 * compacks.  The ServerScript compiler layers each lane's pack directory over
 * the ordinary symbols; the runtime must resolve server overlay headers through
 * the same view (`[rs2012_tormented_demon_melee]`, for example), or the script
 * compiles while its npc definition silently fails to load.
 *
 * Keep this generic over marked directories below `ported/`: Summoning and the
 * RS2012 QBD/TD lane use the same `.alloc` contract, and future lanes should not
 * require another hard-coded root in C.  `validate_symbols` below still rejects
 * either a duplicate id with a different name or a duplicate name with a
 * different id after all layers have been read.
 */
static int
load_ported_pack_symbols(const char* dir)
{
    DIR* handle;
    struct dirent* entry;
    char ported[1024];
    char lane[1024];
    char path[1280];
    int loaded = 0;

    if( g_names_rev[0] )
        return 0; /* a revision's world has no lanes of the tree's */
    snprintf(ported, sizeof(ported), "%s/ported", dir);
    handle = opendir(ported);
    if( !handle )
        return 0;
    while( (entry = readdir(handle)) != NULL )
    {
        if( entry->d_name[0] == '.' )
            continue;
        snprintf(lane, sizeof(lane), "%s/%s", ported, entry->d_name);
        if( !ToriRSServer_PathIsDir(lane) )
            continue;
        for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
        {
            const char* name = pack_kind_name((enum ToriRSServerPackKind)kind);

            if( kind == TORIRSSERVER_PACK_COMPONENT )
                continue; /* composed from lane interface compacks below */
            if( g_names_from_cache &&
                (kind == TORIRSSERVER_PACK_CATEGORY || kind == TORIRSSERVER_PACK_STAT) )
                continue; /* the server cache's table (content_load_symbols) */
            snprintf(path, sizeof(path), "%s/pack/%s.pack", lane, name);
            loaded += pack_load(&g_packs[kind], path, 1);
            /* The lane's own names (pack/<name>.names). */
            loaded += pack_load_names(&g_packs[kind], dir, name, entry->d_name);
        }
    }
    closedir(handle);
    return loaded;
}

/*
 * A world's own groups (configs/<world>/<index>_<name>.pack: the extras world's
 * interfaces and sound effects, docs/PACK_REVCONFIG.md "The extras world"),
 * layered over the tree's packs as a lane's were. The world is the boot's
 * (g_boot_world); a world with no such file adds nothing. Its interfaces'
 * children come from the `file("...")` each line names
 * (interfaces/<file>.compack): a child the tree's interface already has must
 * keep its name, so a world adds children and renames none.
 */
static int pack_kind_is_config(enum ToriRSServerPackKind kind);

static int
load_world_pack_symbols(const char* dir)
{
    char path[1400];
    char raw[512];
    FILE* in;
    int loaded = 0;

    if( !g_boot_world[0] || g_names_rev[0] )
        return 0;
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        if( kind == TORIRSSERVER_PACK_COMPONENT || pack_kind_is_config((enum ToriRSServerPackKind)kind) )
            continue;
        if( g_names_from_cache &&
            (kind == TORIRSSERVER_PACK_CATEGORY || kind == TORIRSSERVER_PACK_STAT) )
            continue; /* the server cache's table (content_load_symbols) */
        snprintf(path, sizeof(path), "%s/configs/%s/%s.pack", dir, g_boot_world,
                 pack_kind_name((enum ToriRSServerPackKind)kind));
        loaded += pack_load(&g_packs[kind], path, 1);
    }
    snprintf(path, sizeof(path), "%s/configs/%s/3_interfaces.pack", dir, g_boot_world);
    in = fopen(path, "rb");
    while( in && fgets(raw, sizeof(raw), in) )
    {
        char* at = strstr(raw, "file(\"");
        char* end;
        char* name;
        int iface_id;
        struct Pack children;
        char compack[1400];

        if( raw[0] < '0' || raw[0] > '9' || !at )
            continue;
        iface_id = atoi(raw);
        at += 6;
        end = strchr(at, '"');
        if( !end )
            continue;
        *end = '\0';
        name = strchr(raw, '=');
        if( !name )
            continue;
        name++;
        while( *name == ' ' || *name == '\t' )
            name++;
        name[strcspn(name, " \t")] = '\0';
        memset(&children, 0, sizeof(children));
        snprintf(compack, sizeof(compack), "%s/interfaces/%s.compack", dir, at);
        if( pack_load(&children, compack, 0) == 0 )
        {
            CONTENT_ERROR("%s: interface %s names %s, which has no children\n", path, name, compack);
            pack_names_free(&children);
            ToriMem_Free(ToriMem_ServerContent(), children.entries);
            continue;
        }
        for( int c = 0; c < children.count; c++ )
        {
            char full[512];
            int uid;
            const char* existing;

            if( children.entries[c].id < 0 || children.entries[c].id > 0xffff )
                continue;
            snprintf(full, sizeof(full), "%s:%s", name, children.entries[c].name);
            uid = (iface_id << 16) | children.entries[c].id;
            existing = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_COMPONENT, uid);
            if( existing )
            {
                if( strcmp(existing, full) != 0 )
                    CONTENT_ERROR("%s: component %d:%d is both `%s` and `%s`\n", compack, iface_id,
                                  children.entries[c].id, existing, full);
                continue;
            }
            pack_add(&g_packs[TORIRSSERVER_PACK_COMPONENT], full, uid, 1);
            loaded++;
        }
        pack_names_free(&children);
        ToriMem_Free(ToriMem_ServerContent(), children.entries);
    }
    if( in )
        fclose(in);
    return loaded;
}

/**
 * 1 when this kind's records are files of a config archive, so its index is a
 * `.compack` beside `configs/all.<type>` rather than a pack in `pack/`.
 *
 * The five that are not: interfaces and sound effects are whole cache archives
 * (index 3 and 4) and get an archive-level pack; components are named across
 * every interface archive at once; `stat` is fixed by the wire; `category` is an
 * obj field the cache numbers and nothing names.
 */
static int
pack_kind_is_config(enum ToriRSServerPackKind kind)
{
    switch( kind )
    {
    case TORIRSSERVER_PACK_INTERFACE:
    case TORIRSSERVER_PACK_COMPONENT:
    case TORIRSSERVER_PACK_STAT:
    case TORIRSSERVER_PACK_CATEGORY:
    case TORIRSSERVER_PACK_VARN:
    case TORIRSSERVER_PACK_VARS:
    /* Sound effects are cache index 4 and get an archive-level pack, the same
     * shape as interfaces above: there is no `configs/all.synth`, because a
     * sound effect is a whole archive rather than a file inside one. */
    case TORIRSSERVER_PACK_SYNTH:
        return 0;
    default:
        return 1;
    }
}

/*
 * The world's answers to the engine's built-in id register (the server cache's
 * `engine_ids` group): OS1 names its backpack `inv_93`, the engine asks for
 * `inv`. Consulted by ToriRSServer_ContentResolve only -- a script's own names
 * are the world's already, and the symbol tables stay exactly what the cache
 * says.
 */
struct EngineAlias
{
    char engine[128];
    char world[128];
};
static struct EngineAlias* g_engine_aliases;
static int g_engine_alias_count;

static void
content_engine_alias(
    void* context,
    const char* engine_name,
    const char* world_name)
{
    struct EngineAlias* row;

    (void)context;
    g_engine_aliases = realloc(g_engine_aliases,
                               (size_t)(g_engine_alias_count + 1) * sizeof(*g_engine_aliases));
    assert(g_engine_aliases);
    row = &g_engine_aliases[g_engine_alias_count++];
    snprintf(row->engine, sizeof(row->engine), "%s", engine_name);
    snprintf(row->world, sizeof(row->world), "%s", world_name);
}

/* What the world says for the engine's `name`: its alias line's value, or
 * NULL when it has none. `-` means the world has no such record. */
static const char*
engine_alias_line(const char* name)
{
    for( int i = 0; i < g_engine_alias_count; i++ )
    {
        if( strcmp(g_engine_aliases[i].engine, name) == 0 )
            return g_engine_aliases[i].world;
    }
    return NULL;
}

int
ToriRSServer_ContentEngineAbsent(const char* name)
{
    const char* line;

    assert(name);
    line = engine_alias_line(name);
    return line && strcmp(line, "-") == 0;
}

/* The world's name for the engine's `name`: its alias, else `name`. */
static const char*
engine_alias(const char* name)
{
    for( int i = 0; i < g_engine_alias_count; i++ )
    {
        if( strcmp(g_engine_aliases[i].engine, name) == 0 )
            return g_engine_aliases[i].world;
    }
    return name;
}

int
ToriRSServer_ContentResolve(
    const char* what,
    const struct ToriRSServerSymbolRef* refs,
    int count)
{
    int failed = 0;

    for( int i = 0; i < count; i++ )
    {
        const char* name = engine_alias(refs[i].name);

        /* Stated absent (`<name> = -`): the world has no such record, and
         * says so. The id stays -1; a feature that needs it refuses when it
         * is used (ToriRSServer_IdsRequire), not here. */
        if( strcmp(name, "-") == 0 )
        {
            *refs[i].out = -1;
            continue;
        }
        *refs[i].out = ToriRSServer_ContentSymbol(refs[i].kind, name);
        if( *refs[i].out >= 0 )
            continue;
        if( name != refs[i].name )
            CONTENT_ERROR("%s: no `%s` (the world's `%s`) in %s.pack\n", what, name,
                          refs[i].name, pack_kind_name(refs[i].kind));
        else
            CONTENT_ERROR("%s: no `%s` in %s.pack\n", what, refs[i].name,
                          pack_kind_name(refs[i].kind));
        failed++;
    }
    return failed;
}

/* ------------------------------------------------------------------ */
/* Constants                                                           */
/* ------------------------------------------------------------------ */

struct Constant
{
    char* name; /* without the caret */
    char* text;
};

static struct Constant* g_constants;
static int g_constant_count;
static int g_constant_capacity;
/* name -> position in g_constants. The loader asks for every new line's name
 * to refuse a duplicate, which a scan made O(n^2) over the tree's constants. */
static struct ContentNameIndex g_constant_index;

const char*
ToriRSServer_ContentConstant(const char* name)
{
    int at;

    assert(name);
    if( *name == '^' )
        name++;
    at = ContentNameIndex_Find(&g_constant_index, name);
    if( at < 0 )
    {
        /* A constant the engine asks for, stated by the world's engine_ids
         * (`^name = value`) rather than a .constant file: a revision's world
         * whose content root is a cache's unpack has no server/scripts. */
        char key[160];
        const char* line;

        snprintf(key, sizeof(key), "^%s", name);
        line = engine_alias_line(key);
        return line && strcmp(line, "-") != 0 ? line : NULL;
    }
    return g_constants[at].text;
}

int
ToriRSServer_ContentConstantInt(
    const char* name,
    int fallback)
{
    const char* text = ToriRSServer_ContentConstant(name);
    char* end;
    long value;

    if( !text )
    {
        CONTENT_ERROR("no `^%s` in any .constant\n", *name == '^' ? name + 1 : name);
        return fallback;
    }
    value = strtol(text, &end, 10);
    while( *end == ' ' || *end == '\t' )
        end++;
    if( end == text || *end )
    {
        CONTENT_ERROR("`^%s` is `%s`, which is not a number\n",
                      *name == '^' ? name + 1 : name, text);
        return fallback;
    }
    return (int)value;
}

/* ------------------------------------------------------------------ */
/* Definition tables                                                   */
/* ------------------------------------------------------------------ */

/*
 * Sparse ids over a dense array would be 15,000 entries of mostly nothing, so
 * definitions live in a growable list and lookup is a scan. The list is the
 * size of the content tree — a few dozen — not the size of the cache.
 */

static struct ToriRSServerNpcDef* g_npc_defs;
static int g_npc_def_count;
static int g_npc_def_capacity;

static struct ToriRSServerEnumDef* g_enum_defs;
static int g_enum_def_count;
static int g_enum_def_capacity;
/* symbol -> position in g_enum_defs, for the first g_enum_indexed defs. The
 * list holds every server-pack enum (~5,900), and a scan of it was asked for
 * by name for every appearance slot of every player every tick. Defs only
 * append between frees, so the index catches up on the next lookup. */
static struct ContentNameIndex g_enum_index;
static int g_enum_indexed;

static struct ToriRSServerVarpDef* g_varp_defs;
static int g_varp_def_count;
static int g_varp_def_capacity;

static struct ToriRSServerLocDef* g_loc_defs;
static int g_loc_def_count;
static int g_loc_def_capacity;

static struct ToriRSServerMapNpcSpawn* g_npc_spawns;
static int g_npc_spawn_count;
static int g_npc_spawn_capacity;

static struct ToriRSServerMapObjSpawn* g_obj_spawns;
static int g_obj_spawn_count;
static int g_obj_spawn_capacity;

/* `-name x z level` rows: spawns another file makes that the edited lane
 * suppresses. Collected while the .spawn files merge, applied once after
 * the last one (ToriRSServer_ContentLoadSpawns), then dropped. */
static struct ToriRSSpawnSuppression* g_spawn_suppressions;
static int g_spawn_suppression_count;
static int g_spawn_suppression_capacity;

/** Engine defaults. OpenRune's NpcCombatDef.DEFAULT, with LostCity's animation
 *  names — the two agree on all of it. */
static struct ToriRSServerNpcDef g_npc_default;

static void*
grow(
    void* array,
    int* capacity,
    int count,
    size_t element)
{
    if( count < *capacity )
        return array;
    *capacity = *capacity ? *capacity * 2 : 32;
    return ToriMem_Realloc(ToriMem_ServerContent(), array, (size_t)*capacity * element);
}

/*
 * Both def tables are ascending by id: the pack loader creates them in the
 * order the pack's band archives are read, which is id order, and sorts the loc
 * table once more after the category pass appends to it. So a lookup is a binary
 * search rather than the linear scan the text loader's arrival order needed.
 */
const struct ToriRSServerNpcDef*
ToriRSServer_ContentNpc(int npc_id)
{
    int low = 0;
    int high = g_npc_def_count - 1;

    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_npc_defs[mid].npc_id == npc_id )
            return &g_npc_defs[mid];
        if( g_npc_defs[mid].npc_id < npc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

const struct ToriRSServerNpcDef*
ToriRSServer_ContentNpcDefault(void)
{
    return &g_npc_default;
}

int
ToriRSServer_ContentNpcParam(
    const struct ToriRSServerNpcDef* def,
    int param_id,
    int32_t* out)
{
    assert(def);
    for( int i = 0; i < def->param_count; i++ )
    {
        if( def->params[i].key != param_id )
            continue;
        if( out )
            *out = def->params[i].value;
        return 1;
    }
    return 0;
}

const struct ToriRSServerEnumDef*
ToriRSServer_ContentEnum(const char* symbol)
{
    int at;

    assert(symbol);
    /* In storage order, and the first symbol added wins: the def a front-to-back
     * scan met first. */
    for( ; g_enum_indexed < g_enum_def_count; g_enum_indexed++ )
    {
        if( g_enum_defs[g_enum_indexed].symbol )
            ContentNameIndex_Add(&g_enum_index, g_enum_defs[g_enum_indexed].symbol,
                                 g_enum_indexed);
    }
    at = ContentNameIndex_Find(&g_enum_index, symbol);
    return at < 0 ? NULL : &g_enum_defs[at];
}

const struct ToriRSServerEnumDef*
ToriRSServer_ContentEnumById(int enum_id)
{
    const char* symbol;

    if( enum_id < 0 )
        return NULL;
    /*
     * Id -> name -> def, rather than storing the id on the def.
     *
     * The name is the only thing a `.enum` block states; the id comes from
     * `configs/all.enum.compack`, which is loaded by the time any config is read. Going
     * through the pack keeps one answer to "what number is this enum" — the
     * alternative, resolving it while parsing and caching it on the def, is a
     * second answer that silently disagrees when a pack is regenerated.
     */
    symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_ENUM, enum_id);
    if( !symbol )
        return NULL;
    return ToriRSServer_ContentEnum(symbol);
}

const struct ToriRSServerVarpDef*
ToriRSServer_ContentVarp(int varp_id)
{
    /* Ascending by id, as the npc table is: one def per varp, in band order.
     * Searched, because every varp now has one and a player's whole varp array
     * is walked through this at login and on every save. */
    int low = 0;
    int high = g_varp_def_count - 1;

    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_varp_defs[mid].varp_id == varp_id )
            return &g_varp_defs[mid];
        if( g_varp_defs[mid].varp_id < varp_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

const struct ToriRSServerLocDef*
ToriRSServer_ContentLoc(int loc_id)
{
    int low = 0;
    int high = g_loc_def_count - 1;

    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_loc_defs[mid].loc_id == loc_id )
            return &g_loc_defs[mid];
        if( g_loc_defs[mid].loc_id < loc_id )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return NULL;
}

const struct ToriRSServerLocDef*
ToriRSServer_ContentLocAt(int index)
{
    if( index < 0 || index >= g_loc_def_count )
        return NULL;
    return &g_loc_defs[index];
}

const struct ToriRSServerMapNpcSpawn*
ToriRSServer_ContentNpcSpawns(int* count)
{
    *count = g_npc_spawn_count;
    return g_npc_spawns;
}

const struct ToriRSServerMapObjSpawn*
ToriRSServer_ContentObjSpawns(int* count)
{
    *count = g_obj_spawn_count;
    return g_obj_spawns;
}

/* ------------------------------------------------------------------ */
/* npc definitions                                                     */
/* ------------------------------------------------------------------ */

/* An int param off npc `npc_id`'s cache record, by param name; 0 when the
 * record does not carry it or the param pack does not declare it. */
static int
npc_record_int_param(
    int npc_id,
    const char* name)
{
    int const param_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_PARAM, name);
    const struct ToriRSServerNpcParam* row;

    assert(name);
    if( param_id < 0 )
        return 0;
    row = ToriRSServer_NpcParam(npc_id, param_id);
    return row ? (int)row->ival : 0;
}

static void
npc_def_seed_from_cache(
    struct ToriRSServerNpcDef* def,
    int npc_id)
{
    /*
     * The ungated row: the bonuses are the record's whether or not it has a
     * name. The name-gated accessor answers a placeholder for a nameless record
     * (every multinpc shell), and seeding through it gave a shell none of the
     * params its own record states — invisible while the text parse restated
     * them on the def, wrong once the record is the one place they live.
     */
    const struct ToriRSServerNpcInfo* info = ToriRSServer_NpcInfoRecord(npc_id);

    *def = g_npc_default;
    /* The struct copy aliased the default's heap arrays — a `[default]` block
     * may state `param=` or a patrol, and every def's free would then be a
     * double free. Own copies, or nothing. */
    if( g_npc_default.params )
    {
        def->params = ToriMem_Alloc(
            ToriMem_ServerContent(), (size_t)g_npc_default.param_count * sizeof(*def->params));
        assert(def->params);
        memcpy(def->params, g_npc_default.params,
               (size_t)g_npc_default.param_count * sizeof(*def->params));
    }
    if( g_npc_default.patrol )
    {
        def->patrol = ToriMem_Calloc(
            ToriMem_ServerContent(), TORIRSSERVER_NPC_PATROL_MAX, sizeof(*def->patrol));
        assert(def->patrol);
        memcpy(def->patrol, g_npc_default.patrol,
               TORIRSSERVER_NPC_PATROL_MAX * sizeof(*def->patrol));
    }
    def->npc_id = npc_id;
    if( info && info->has_params )
    {
        for( int i = 0; i < TORIRSSERVER_PARAM_BONUS_COUNT; i++ )
            def->bonus[i] = info->bonus[i];
        def->attackrate = info->attackrate;
    }
    /* Area-mode sounds: params on the record, never band fields (see the
     * field). A pack that does not declare the param answers 0 for all. */
    def->defend_sound_range = npc_record_int_param(npc_id, "defend_sound_range");
    def->death_sound_range = npc_record_int_param(npc_id, "death_sound_range");
    def->headbar_inverted = npc_record_int_param(npc_id, "headbar_inverted");
}

/*
 * Also file the param under its *id*, so `npc_param` can find it.
 *
 * Every branch below writes a named C field, which is what the engine reads.
 * That is fine for the engine and useless to a script: `npc_param` is handed a
 * param *id* and has no way back to a field name. Until this list existed the
 * only opcode-visible authored param was `death_drop`, and it was visible
 * because `torirs_server_scripts.c` compared the popped id against
 * `ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_PARAM, "death_drop")` — one game-facing
 * name in C, answering one param, pushing 0 for the rest.
 *
 * These rows are rank 1 in the sense CONTENT_ARCHITECTURE.md §3.1 uses: an
 * authored overlay value that overrides the cache record's own param table.
 * `npc_param` reads them first and the cache row second, which is the same
 * precedence `npc_def_seed_from_cache` already gives the bonuses.
 *
 * A name the param pack does not know is filed under no id and still writes its
 * field — `attack_anim`, `defend_anim` and the rest are engine spellings that
 * predate the pack, and refusing them here would break loading rather than
 * teach anyone anything.
 */
static void
record_authored_param(
    struct ToriRSServerNpcDef* def,
    const char* name,
    int32_t resolved,
    const char* where)
{
    int param_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_PARAM, name);

    if( param_id < 0 )
        return;
    for( int i = 0; i < def->param_count; i++ )
    {
        if( def->params[i].key == param_id )
        {
            def->params[i].value = resolved;
            return;
        }
    }
    if( def->param_count >= TORIRSSERVER_NPCDEF_PARAM_MAX )
    {
        CONTENT_ERROR("%s: more than %d authored params on one npc\n", where,
                      TORIRSSERVER_NPCDEF_PARAM_MAX);
        return;
    }
    /* Exact-size realloc: appends are capped at PARAM_MAX per def and happen
     * only at load, so growth games buy nothing here. */
    def->params = ToriMem_Realloc(
        ToriMem_ServerContent(),
        def->params,
        ((size_t)def->param_count + 1) * sizeof(*def->params));
    assert(def->params);
    def->params[def->param_count].key = param_id;
    def->params[def->param_count].value = resolved;
    def->param_count++;
}

/* ------------------------------------------------------------------ */
/* .constant configs                                                   */
/* ------------------------------------------------------------------ */

/*
 * `^name = value`, one per line, no sections. LostCity writes the caret on the
 * declaration as well as at every use, so the file is greppable for either.
 *
 * The text is kept verbatim rather than parsed: a constant expands to whatever
 * the grammar accepts — a number here, but a coord or a string in a `.rs2` — and
 * the serverscript compiler reads the same files through ssc_symbols.
 */
static void
load_constant_config(const char* path)
{
    FILE* file = fopen(path, "rb");
    char raw[1024];
    int line_number = 0;

    if( !file )
        return;
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = ToriRSServer_ContentCleanLine(raw);
        char* value;

        line_number++;
        if( !*line )
            continue;
        if( *line != '^' )
        {
            CONTENT_ERROR("%s:%d: a .constant holds `^name = value` lines only\n", path,
                          line_number);
            continue;
        }
        value = ToriRSServer_ContentSplitKeyValue(line);
        if( !value )
        {
            CONTENT_ERROR("%s:%d: `%s` has no `=`\n", path, line_number, line);
            continue;
        }
        if( ToriRSServer_ContentConstant(line + 1) )
        {
            CONTENT_ERROR("%s:%d: `%s` is declared twice\n", path, line_number, line);
            continue;
        }
        g_constants =
            grow(g_constants, &g_constant_capacity, g_constant_count, sizeof(*g_constants));
        g_constants[g_constant_count].name = ToriMem_Strdup(ToriMem_ServerContent(), line + 1);
        assert(g_constants[g_constant_count].name);
        g_constants[g_constant_count].text = ToriMem_Strdup(ToriMem_ServerContent(), value);
        assert(g_constants[g_constant_count].text);
        ContentNameIndex_Add(&g_constant_index, g_constants[g_constant_count].name,
                             g_constant_count);
        g_constant_count++;
    }
    fclose(file);
}

/* ------------------------------------------------------------------ */
/* .enum configs                                                       */
/* ------------------------------------------------------------------ */

/** Map a `.enum` type name onto the pack it resolves against. */
static enum ToriRSServerPackKind
pack_kind_for_type(const char* name)
{
    static const struct
    {
        const char* name;
        enum ToriRSServerPackKind kind;
    } k_map[] = {
        { "npc", TORIRSSERVER_PACK_NPC },         { "namedobj", TORIRSSERVER_PACK_OBJ },
        { "obj", TORIRSSERVER_PACK_OBJ },         { "loc", TORIRSSERVER_PACK_LOC },
        { "seq", TORIRSSERVER_PACK_SEQ },         { "spotanim", TORIRSSERVER_PACK_SPOTANIM },
        { "4_soundeffects", TORIRSSERVER_PACK_SYNTH },
        /* And the same namespace under the name a person writes. A sound param
         * declared `type=int` has no namespace, so `obj_resolve_param_value`
         * guesses — and it guesses seq, then obj, before synth, so
         * `param=attack_sound_stance1,longbow` resolved to the longbow *item*
         * and every bow in the game swung with the wrong noise. */
        { "synth", TORIRSSERVER_PACK_SYNTH },
        { "inv", TORIRSSERVER_PACK_INV },         { "varp", TORIRSSERVER_PACK_VARP },
        { "varbit", TORIRSSERVER_PACK_VARBIT },
        { "interface", TORIRSSERVER_PACK_INTERFACE },
        { "component", TORIRSSERVER_PACK_COMPONENT },
        { "stat", TORIRSSERVER_PACK_STAT },       { "param", TORIRSSERVER_PACK_PARAM },
        { "hitsplat", TORIRSSERVER_PACK_HITSPLAT },
        { "hitmark", TORIRSSERVER_PACK_HITSPLAT }, /* cachepack's (Jagex's) word */
        { "enum", TORIRSSERVER_PACK_ENUM },       { "struct", TORIRSSERVER_PACK_STRUCT },
        { "dbtable", TORIRSSERVER_PACK_DBTABLE }, { "dbrow", TORIRSSERVER_PACK_DBROW },
        { "category", TORIRSSERVER_PACK_CATEGORY },
    };

    for( size_t i = 0; i < sizeof(k_map) / sizeof(k_map[0]); i++ )
    {
        if( strcmp(name, k_map[i].name) == 0 )
            return k_map[i].kind;
    }
    /* `int` and anything else unlisted: the operand is a literal, not a
     * symbol. TORIRSSERVER_PACK_COUNT is the sentinel for that. */
    return TORIRSSERVER_PACK_COUNT;
}

/* ------------------------------------------------------------------ */
/* Renames                                                             */
/* ------------------------------------------------------------------ */

/* port/save_old_ids.compack: what our numbers meant before names. */
struct SaveOldId
{
    enum ToriRSServerPackKind kind;
    int id;
    char* name;
};

static struct SaveOldId* g_save_old_ids;
static int g_save_old_id_count;
/** The file ToriRSServer_ContentLoadSaveOldIds read ("" when it was absent). */
static char g_save_old_ids_path[1024];

static int
save_old_id_compare(
    const void* a,
    const void* b)
{
    const struct SaveOldId* x = a;
    const struct SaveOldId* y = b;

    if( x->kind != y->kind )
        return x->kind < y->kind ? -1 : 1;
    return x->id < y->id ? -1 : x->id > y->id;
}

static void
save_old_ids_free(void)
{
    for( int i = 0; i < g_save_old_id_count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), g_save_old_ids[i].name);
    ToriMem_Free(ToriMem_ServerContent(), g_save_old_ids);
    g_save_old_ids = NULL;
    g_save_old_id_count = 0;
    g_save_old_ids_path[0] = '\0';
}

const char*
ToriRSServer_ContentSaveOldIdsPath(void)
{
    return g_save_old_ids_path;
}

void
ToriRSServer_ContentLoadSaveOldIds(const char* path)
{
    FILE* file;
    char raw[512];
    int line_number = 0;
    int capacity = 0;

    assert(path);
    save_old_ids_free();
    file = fopen(path, "rb");
    if( !file )
        return;
    snprintf(g_save_old_ids_path, sizeof(g_save_old_ids_path), "%s", path);
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = ToriRSServer_ContentCleanLine(raw);
        char* rest = line;
        char* name;
        char* end;
        long id;
        enum ToriRSServerPackKind kind;
        size_t size;

        line_number++;
        if( !*line )
            continue;
        while( *rest && !isspace((unsigned char)*rest) )
            rest++;
        if( *rest )
            *rest++ = '\0';
        while( isspace((unsigned char)*rest) )
            rest++;
        name = ToriRSServer_ContentSplitKeyValue(rest);
        kind = pack_kind_for_type(line);
        id = strtol(rest, &end, 10);
        if( kind == TORIRSSERVER_PACK_COUNT || !*rest || *end || id < 0 || !name || !*name )
        {
            CONTENT_ERROR("%s:%d: an old id is `<type> <id>=<name>`\n", path, line_number);
            continue;
        }
        if( g_save_old_id_count == capacity )
        {
            capacity = capacity ? capacity * 2 : 1024;
            g_save_old_ids = (struct SaveOldId*)ToriMem_Realloc(
                ToriMem_ServerContent(), g_save_old_ids, (size_t)capacity * sizeof(*g_save_old_ids));
            assert(g_save_old_ids);
        }
        size = strlen(name) + 1;
        g_save_old_ids[g_save_old_id_count].kind = kind;
        g_save_old_ids[g_save_old_id_count].id = (int)id;
        g_save_old_ids[g_save_old_id_count].name = (char*)ToriMem_Alloc(ToriMem_ServerContent(), size);
        assert(g_save_old_ids[g_save_old_id_count].name);
        memcpy(g_save_old_ids[g_save_old_id_count].name, name, size);
        g_save_old_id_count++;
    }
    fclose(file);
    if( g_save_old_id_count > 1 )
        qsort(g_save_old_ids, (size_t)g_save_old_id_count, sizeof(*g_save_old_ids), save_old_id_compare);
    for( int i = 1; i < g_save_old_id_count; i++ )
    {
        if( save_old_id_compare(&g_save_old_ids[i - 1], &g_save_old_ids[i]) == 0 )
            CONTENT_ERROR("%s: %s %d is listed twice\n", path, ToriRSServer_ContentPackName(g_save_old_ids[i].kind),
                          g_save_old_ids[i].id);
    }
}

const char*
ToriRSServer_ContentSaveOldIdName(
    enum ToriRSServerPackKind kind,
    int old_id)
{
    struct SaveOldId want;
    const struct SaveOldId* found;

    want.kind = kind;
    want.id = old_id;
    want.name = NULL;
    if( g_save_old_id_count == 0 )
        return NULL;
    found = bsearch(&want, g_save_old_ids, (size_t)g_save_old_id_count, sizeof(*g_save_old_ids),
                    save_old_id_compare);
    return found ? found->name : NULL;
}

struct Rename
{
    enum ToriRSServerPackKind kind;
    char* old_name;
    char* new_name;
};

static struct Rename* g_renames;
static int g_rename_count;
static int g_rename_capacity;
/* The file the table was read from, whether or not it exists. */
static char g_renames_path[1024];

static void
renames_free(void)
{
    for( int i = 0; i < g_rename_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), g_renames[i].old_name);
        ToriMem_Free(ToriMem_ServerContent(), g_renames[i].new_name);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_renames);
    g_renames = NULL;
    g_rename_count = 0;
    g_rename_capacity = 0;
}

static char*
rename_copy(const char* text)
{
    size_t size = strlen(text) + 1;
    char* copy = (char*)ToriMem_Alloc(ToriMem_ServerContent(), size);

    assert(copy);
    memcpy(copy, text, size);
    return copy;
}

static int
rename_compare(
    const void* a,
    const void* b)
{
    const struct Rename* left = (const struct Rename*)a;
    const struct Rename* right = (const struct Rename*)b;

    if( left->kind != right->kind )
        return left->kind < right->kind ? -1 : 1;
    return strcmp(left->old_name, right->old_name);
}

const char*
ToriRSServer_ContentRenamesPath(void)
{
    return g_renames_path;
}

/*
 * A missing file is no renames. A line this cannot read is a content error:
 * a rename silently not applied is a player's item silently held back.
 */
void
ToriRSServer_ContentLoadRenames(const char* path)
{
    FILE* file;
    char raw[512];
    int line_number = 0;
    char keep[sizeof(g_renames_path)];

    assert(path);
    /* `path` may be g_renames_path itself (a reload of the same table). */
    snprintf(keep, sizeof(keep), "%s", path);
    renames_free();
    snprintf(g_renames_path, sizeof(g_renames_path), "%s", keep);
    path = g_renames_path;
    file = fopen(path, "rb");
    if( !file )
        return;
    while( fgets(raw, sizeof(raw), file) )
    {
        char* line = ToriRSServer_ContentCleanLine(raw);
        char* type = line;
        char* old_name;
        char* new_name;
        enum ToriRSServerPackKind kind;

        line_number++;
        if( !*line )
            continue;
        old_name = line;
        while( *old_name && !isspace((unsigned char)*old_name) )
            old_name++;
        if( *old_name )
            *old_name++ = '\0';
        while( isspace((unsigned char)*old_name) )
            old_name++;
        new_name = ToriRSServer_ContentSplitKeyValue(old_name);
        kind = pack_kind_for_type(type);
        if( kind == TORIRSSERVER_PACK_COUNT || !*old_name || !new_name || !*new_name )
        {
            CONTENT_ERROR("%s:%d: a rename is `<type> <old>=<new>`\n", path, line_number);
            continue;
        }
        if( g_rename_count == g_rename_capacity )
        {
            int capacity = g_rename_capacity ? g_rename_capacity * 2 : 64;

            g_renames = (struct Rename*)ToriMem_Realloc(ToriMem_ServerContent(), g_renames,
                                                        (size_t)capacity * sizeof(*g_renames));
            assert(g_renames);
            g_rename_capacity = capacity;
        }
        g_renames[g_rename_count].kind = kind;
        g_renames[g_rename_count].old_name = rename_copy(old_name);
        g_renames[g_rename_count].new_name = rename_copy(new_name);
        g_rename_count++;
    }
    fclose(file);
    if( g_rename_count > 1 )
        qsort(g_renames, (size_t)g_rename_count, sizeof(*g_renames), rename_compare);
    for( int i = 1; i < g_rename_count; i++ )
    {
        if( rename_compare(&g_renames[i - 1], &g_renames[i]) == 0 )
            CONTENT_ERROR("%s: `%s %s` is renamed twice\n", path,
                          pack_kind_name(g_renames[i].kind), g_renames[i].old_name);
    }
}

const char*
ToriRSServer_ContentRenamed(
    enum ToriRSServerPackKind kind,
    const char* old_name)
{
    int low = 0;
    int high = g_rename_count;

    assert(old_name);
    while( low < high )
    {
        int mid = low + (high - low) / 2;
        const struct Rename* entry = &g_renames[mid];
        int order = entry->kind != kind ? (entry->kind < kind ? -1 : 1)
                                        : strcmp(entry->old_name, old_name);

        if( order < 0 )
            low = mid + 1;
        else if( order > 0 )
            high = mid;
        else
            return entry->new_name;
    }
    return NULL;
}

/*
 * Rank-0 enums — the cache export at `configs/all.enum`.
 *
 * ServerScript's `enum` / `enum_getoutputcount` used to answer only for the
 * handful of authored `.enum` files under `server/scripts`. Everything the
 * client's own CS2 reads — Combat Achievement tier lists, the collection-log
 * catalog, the popout strip's panel list (`enum_4067`) — lives here, and
 * content that needed a count hardcoded it. Loading this file is what retires
 * that limitation.
 *
 * The grammar is the authored one (cachepack writes `inputtype=`/`outputtype=`
 * words, `val=<key>,<value>` and `default=` spelled by those types, names for
 * references), so the same reader reads both -- `load_enum_file`.
 */
/* ------------------------------------------------------------------ */
/* Identity kits (configs/all.idk)                                     */
/* ------------------------------------------------------------------ */

/*
 * One number per idk record: `bodypart`.
 *
 * That is the whole of what a server needs from the idk table, and it is what
 * `SETIDKIT` cannot work without: content names a KIT ("give me hair 7") and
 * the appearance array is indexed by WEAR POSITION, so something has to know
 * that hair 7 is a hair. The cache states it and nothing here read it, which is
 * why the opcode was declared and unimplemented.
 *
 * The numbering is the classic one and this cache still uses it (checked by
 * reading `configs/all.idk`: idk 0/10/18/26/33/36/42 are bodyparts 0..6, which
 * are the seven ids `player/configs/appearance.enum` deals a new character):
 *
 *     0 hair   1 jaw   2 torso   3 arms   4 hands   5 legs   6 feet
 *
 * and 7..13 are the same seven for the female body. `ToriRSServer_ContentIdkWearpos`
 * collapses both halves onto the wear position, because the appearance array
 * has one slot for "hair" whichever body is wearing it.
 *
 * A machine dump, like `configs/all.enum` below: no symbol resolution, no
 * `^constants`, and a record this does not understand is skipped rather than
 * refused.
 */
/* By idk SLOT (torirs_server_idslot.h): a server-only kit folds on past the
 * highest client-range one. `g_idk_count` is the slots in use. */
static int8_t* g_idk_bodypart;
static int g_idk_count;
static struct ToriRSServerIdSlots g_idk_slots;

/*
 * bodypart -> wear position, for both bodies.
 *
 * The seven are the reference's own (`Player.body = [0, 10, 18, 26, 33, 36,
 * 42]` paired with `player/configs/appearance.enum`'s keys) and the 239
 * client's own (`Statics.method8884`'s design-part table, transcribed in
 * app.c as `app_ifplayer_design_slots`). Both agree, which is the check worth
 * recording: the two were derived from different sources.
 */
static const int k_idk_bodypart_wearpos[7] = {
    8,  /* 0 hair  */
    11, /* 1 jaw   */
    4,  /* 2 torso */
    6,  /* 3 arms  */
    9,  /* 4 hands */
    7,  /* 5 legs  */
    10, /* 6 feet  */
};

int
ToriRSServer_ContentIdkBodypart(int idk_id)
{
    int slot = ToriRSServer_IdSlot(&g_idk_slots, idk_id);

    if( !g_idk_bodypart || slot < 0 || slot >= g_idk_count )
        return -1;
    return g_idk_bodypart[slot];
}

int
ToriRSServer_ContentIdkWearpos(int idk_id)
{
    int part = ToriRSServer_ContentIdkBodypart(idk_id);

    if( part < 0 )
        return -1;
    /* The female half is the same seven parts on the same seven positions. */
    if( part >= 7 )
        part -= 7;
    if( part >= 7 )
        return -1;
    return k_idk_bodypart_wearpos[part];
}

int
ToriRSServer_ContentIdkIsFemale(int idk_id)
{
    return ToriRSServer_ContentIdkBodypart(idk_id) >= 7;
}

/*
 * The same kit on the other body.
 *
 * The reference hand-writes two maps for this (`Player.MALE_FEMALE_MAP` and
 * its inverse) because 2004's two bodies have different kit counts and no
 * arithmetic relation. They DO have a relation, and the cache states it: kits
 * are grouped by body part, so "the third hairstyle" is the third record with
 * `bodypart=0` for a man and the third with `bodypart=7` for a woman. Counting
 * offsets within a part gets the same answer from the data and survives a cache
 * that adds a hairstyle, which a pinned table does not.
 *
 * Where the other body has fewer kits in that part, the last is used rather
 * than nothing: a character mid-design must always be wearing something, and
 * the reference's `?? -1` (fall back to the content default) would silently
 * undo a choice the player had just made on a neighbouring row.
 *
 * Returns the input unchanged when it is already on the wanted body, and -1
 * when the id is not an idk at all.
 */
int
ToriRSServer_ContentIdkForGender(int idk_id, int gender)
{
    int part = ToriRSServer_ContentIdkBodypart(idk_id);
    int want_part;
    int offset = 0;
    int last = -1;
    int seen = 0;

    if( part < 0 )
        return -1;
    if( gender != 0 && gender != 1 )
        return idk_id;
    want_part = (part >= 7 ? part - 7 : part) + (gender == 1 ? 7 : 0);
    if( want_part == part )
        return idk_id;

    /* Over slots, which run in id order; the answer is an id again. */
    for( int slot = 0; slot < g_idk_count; slot++ )
    {
        if( g_idk_bodypart[slot] != (int8_t)part )
            continue;
        if( slot == ToriRSServer_IdSlot(&g_idk_slots, idk_id) )
            break;
        offset++;
    }
    for( int slot = 0; slot < g_idk_count; slot++ )
    {
        if( g_idk_bodypart[slot] != (int8_t)want_part )
            continue;
        last = ToriRSServer_IdAtSlot(&g_idk_slots, slot);
        if( seen++ == offset )
            return last;
    }
    /* The other body is short of this part: its last kit, or -1 if it has none
     * at all (which sends the encoder back to the content default). */
    return last;
}

/* ------------------------------------------------------------------ */
/* .varp configs                                                       */
/* ------------------------------------------------------------------ */
/* .struct configs                                                     */
/* ------------------------------------------------------------------ */

/*
 * A struct record is a param map and nothing else, so a `.struct` block is
 * `[name]` plus `param=<name>,<value>` rows and nothing else either.
 *
 * Most struct ids are the cache's, and `ToriRSServer_StructInfoLoad` decodes
 * them. Content also ALLOCATES its own (`pack/struct.alloc`, 8000 and up --
 * Mort'ton's `pyre_logs` .. `pyre_teak_logs` and `*_shades`, the gnome
 * cooking trays), and those records exist nowhere but in these text files.
 * Until 2026-09-22 nothing here read them: `struct_param(pyre_logs,
 * pyre_log_output)` answered the declared default `null`, so sacred oil on
 * logs consumed the logs and gave an obj named `item`. A block for a cache id
 * is the same overlay a `.loc` block is -- its rows replace the cache's.
 *
 * Values resolve through the param's DECLARED namespace (`type=namedobj`,
 * `type=loc`, ... in the server `.param` files, walked before this), exactly
 * as `.obj` params do, so `param=pyre_logs_loc,temple_pyre_logs` is a loc id
 * and a misspelling is a load error rather than a zero.
 *
 * The rows live HERE rather than in torirs_server_structinfo.c's cache table:
 * the pack validator links this file without that one, and a separate table
 * does not care whether the cache decode ran before or after this load.
 * `ToriRSServer_StructParam` asks `ToriRSServer_ContentStructParam` first.
 */
static struct ToriRSServerParamTable g_struct_overlay;

const struct ToriRSServerParamRow*
ToriRSServer_ContentStructParam(
    int struct_id,
    int param_id)
{
    return ToriRSServer_ParamTableFind(&g_struct_overlay, struct_id, param_id);
}

/* ------------------------------------------------------------------ */
/* .spawn configs                                                      */
/* ------------------------------------------------------------------ */

/*
 * Where the world's npcs and ground objs stand: the `.spawn` text, whose one
 * parser (grammar, `#<id>` escape, `-name` suppressions, `event=` sections) is
 * torirs_spawn_text.h, shared with the server's packer. This side resolves
 * names against the packs the loader has read, keeps the rows, and counts
 * every rejection as a content error.
 */

/*
 * World-event names a `.spawn` section may be tagged with. A row under
 * `==== NPC event=halloween2026 ====` carries the name's index here and stands
 * only while that event is on (torirs_server_world.c `world_static_npcs_sync`);
 * the switch is the world's, at run time, so one pack holds every holiday.
 * Not cleared by ToriRSServer_ContentFree: a name keeps its index for the
 * life of the process.
 */
static struct ToriRSSpawnEvents g_spawn_events;

const char*
ToriRSServer_ContentEventName(int index)
{
    if( index < 0 || index >= g_spawn_events.count )
        return NULL;
    return g_spawn_events.names[index];
}

static int
spawn_text_resolve(
    void* user,
    enum ToriRSSpawnKind kind,
    const char* name)
{
    (void)user;
    return ToriRSServer_ContentSymbol(
        kind == TORIRS_SPAWN_NPC ? TORIRSSERVER_PACK_NPC : TORIRSSERVER_PACK_OBJ, name);
}

static void
spawn_text_error(
    void* user,
    const char* path,
    int line,
    const char* message)
{
    (void)user;
    (void)path;
    (void)line;
    ToriRSServer_ContentReportError("%s", message);
}

static void
spawn_text_npc(
    void* user,
    const char* path,
    int line,
    const struct ToriRSServerMapNpcSpawn* row)
{
    (void)user;
    (void)path;
    (void)line;
    g_npc_spawns =
        grow(g_npc_spawns, &g_npc_spawn_capacity, g_npc_spawn_count, sizeof(*g_npc_spawns));
    assert(g_npc_spawns);
    g_npc_spawns[g_npc_spawn_count++] = *row;
}

static void
spawn_text_obj(
    void* user,
    const char* path,
    int line,
    const struct ToriRSServerMapObjSpawn* row)
{
    (void)user;
    (void)path;
    (void)line;
    g_obj_spawns =
        grow(g_obj_spawns, &g_obj_spawn_capacity, g_obj_spawn_count, sizeof(*g_obj_spawns));
    assert(g_obj_spawns);
    g_obj_spawns[g_obj_spawn_count++] = *row;
}

static void
spawn_text_suppression(
    void* user,
    const char* path,
    int line,
    const struct ToriRSSpawnSuppression* row)
{
    (void)user;
    (void)path;
    (void)line;
    g_spawn_suppressions = grow(g_spawn_suppressions, &g_spawn_suppression_capacity,
                                g_spawn_suppression_count, sizeof(*g_spawn_suppressions));
    assert(g_spawn_suppressions);
    g_spawn_suppressions[g_spawn_suppression_count++] = *row;
}

/* Append one file's rows to the merged tables (and its suppressions to the
 * pending list). */
static void
load_spawn_config(const char* path)
{
    struct ToriRSSpawnTextReader reader;

    memset(&reader, 0, sizeof(reader));
    reader.resolve = spawn_text_resolve;
    reader.unknown[TORIRS_SPAWN_NPC] = "in configs/all.npc.compack";
    reader.unknown[TORIRS_SPAWN_OBJ] = "in configs/all.obj.compack";
    reader.error = spawn_text_error;
    reader.npc = spawn_text_npc;
    reader.obj = spawn_text_obj;
    reader.suppression = spawn_text_suppression;
    reader.events = &g_spawn_events;
    ToriRSSpawnText_ParseFile(&reader, path);
}

/*
 * Apply the merged suppression rows to the merged spawn tables, once: one
 * pass per table, compacting in place so the merge order of every surviving
 * spawn is unchanged -- and a tree with no `-` rows is untouched. Frees the
 * suppression list. Returns the spawns removed.
 */
static int
spawn_apply_suppressions(void)
{
    int removed = ToriRSSpawnText_Suppress(g_npc_spawns, &g_npc_spawn_count, g_obj_spawns,
                                           &g_obj_spawn_count, g_spawn_suppressions,
                                           g_spawn_suppression_count);

    /* A suppression that hides nothing is stale — the generated spawn it
     * named moved or went away — which is worth a line, not an error:
     * the world it asked for (no such spawn there) is the world loaded. */
    for( int i = 0; i < g_spawn_suppression_count; i++ )
    {
        if( !g_spawn_suppressions[i].matched )
            fprintf(stderr,
                    "torirsserver: spawn suppression of %s %d at %d %d %d matched nothing\n",
                    g_spawn_suppressions[i].is_obj ? "obj" : "npc", g_spawn_suppressions[i].id,
                    g_spawn_suppressions[i].x, g_spawn_suppressions[i].z,
                    g_spawn_suppressions[i].level);
    }

    ToriMem_Free(ToriMem_ServerContent(), g_spawn_suppressions);
    g_spawn_suppressions = NULL;
    g_spawn_suppression_count = 0;
    g_spawn_suppression_capacity = 0;
    return removed;
}

/*
 * Each .spawn file's own rows, as parsed and before any suppression: what
 * lets the live reload re-read ONE lane file and rebuild the merged tables
 * without parsing the other ~970 (docs/MAPED_DESIGN.html #run, "Spawns").
 * Kept in walk order, so a rebuilt table merges in the order a boot would.
 */
struct SpawnFileRows
{
    /* Relative to the scripts directory, as the walk built the path. */
    char rel[512];
    struct ToriRSServerMapNpcSpawn* npcs;
    int npc_count;
    struct ToriRSServerMapObjSpawn* objs;
    int obj_count;
    struct ToriRSSpawnSuppression* supps;
    int supp_count;
};
static struct SpawnFileRows* g_spawn_files;
static int g_spawn_file_count;
static int g_spawn_file_capacity;
static char g_spawn_scripts_dir[1024];
/* Where the tables above came from: 1 when the server cache's mapspawns index
 * (ToriRSServer_ContentLoadSpawnsFromCache), whose rows are the build's and
 * hold no suppression rows, so no `.spawn` text may be merged into them. */
static int g_spawns_from_cache;
/* The last ToriRSServer_ContentLoad was over a server cache whose mapspawns
 * index it refused (ToriRSServer_ContentSpawnsRefused). */
static int g_spawns_refused;

static void
spawn_file_rows_clear(struct SpawnFileRows* rows)
{
    ToriMem_Free(ToriMem_ServerContent(), rows->npcs);
    ToriMem_Free(ToriMem_ServerContent(), rows->objs);
    ToriMem_Free(ToriMem_ServerContent(), rows->supps);
    rows->npcs = NULL;
    rows->objs = NULL;
    rows->supps = NULL;
    rows->npc_count = rows->obj_count = rows->supp_count = 0;
}

static void*
spawn_rows_copy(
    const void* from,
    int count,
    size_t element)
{
    void* copy;

    assert(from);
    assert(count > 0);
    copy = ToriMem_Alloc(ToriMem_ServerContent(), (size_t)count * element);
    assert(copy);
    memcpy(copy, from, (size_t)count * element);
    return copy;
}

/* Parse `path` through the one parser and keep what it appended as `rows`'
 * own. The merged tables still hold the appended rows; a reload rebuilds them
 * after (spawn_tables_rebuild), a boot keeps them. */
static void
spawn_file_parse(
    struct SpawnFileRows* rows,
    const char* path)
{
    int npc0 = g_npc_spawn_count;
    int obj0 = g_obj_spawn_count;
    int supp0 = g_spawn_suppression_count;

    load_spawn_config(path);
    rows->npc_count = g_npc_spawn_count - npc0;
    rows->obj_count = g_obj_spawn_count - obj0;
    rows->supp_count = g_spawn_suppression_count - supp0;
    /* A file that appended no rows of a kind owns none. The merged table may
     * still be NULL then, and NULL + 0 is undefined: test before forming the
     * pointer. */
    rows->npcs = rows->npc_count > 0 ? spawn_rows_copy(g_npc_spawns + npc0, rows->npc_count,
                                                        sizeof(*g_npc_spawns))
                                     : NULL;
    rows->objs = rows->obj_count > 0 ? spawn_rows_copy(g_obj_spawns + obj0, rows->obj_count,
                                                        sizeof(*g_obj_spawns))
                                     : NULL;
    rows->supps = rows->supp_count > 0
                      ? spawn_rows_copy(g_spawn_suppressions + supp0, rows->supp_count,
                                        sizeof(*g_spawn_suppressions))
                      : NULL;
}

static struct SpawnFileRows*
spawn_file_add(const char* rel)
{
    struct SpawnFileRows* rows;

    g_spawn_files =
        grow(g_spawn_files, &g_spawn_file_capacity, g_spawn_file_count, sizeof(*g_spawn_files));
    assert(g_spawn_files);
    rows = &g_spawn_files[g_spawn_file_count++];
    memset(rows, 0, sizeof(*rows));
    snprintf(rows->rel, sizeof(rows->rel), "%s", rel);
    return rows;
}

/* The walk's per-file callback at boot. */
static void
load_spawn_config_tracked(
    void* user,
    const char* path)
{
    size_t dir_length = strlen(g_spawn_scripts_dir);
    const char* rel = path;

    (void)user;

    if( dir_length && strncmp(path, g_spawn_scripts_dir, dir_length) == 0 && path[dir_length] == '/' )
        rel = path + dir_length + 1;
    spawn_file_parse(spawn_file_add(rel), path);
}

int
ToriRSServer_ContentLoadSpawns(const char* scripts_dir)
{
    return ToriRSServer_ContentLoadSpawnsWithLanes(scripts_dir, NULL, NULL, 0);
}

int
ToriRSServer_ContentLoadSpawnsWithLanes(
    const char* scripts_dir,
    const char* content_dir,
    const char* const* lanes,
    int lane_count)
{
    assert(scripts_dir);
    assert(lane_count >= 0);

    g_spawns_from_cache = 0;
    snprintf(g_spawn_scripts_dir, sizeof(g_spawn_scripts_dir), "%s", scripts_dir);
    ToriRSSpawnText_Walk(scripts_dir, load_spawn_config_tracked, NULL);
    for( int l = 0; l < lane_count; l++ )
    {
        char path[1024];

        assert(content_dir);
        assert(lanes);
        assert(lanes[l]);
        snprintf(path, sizeof(path), "%s/ported/%s/configs", content_dir, lanes[l]);
        ToriRSSpawnText_Walk(path, load_spawn_config_tracked, NULL);
    }
    return spawn_apply_suppressions();
}

/* ---- the server cache's mapspawns index (ToriRSServer_ContentLoadSpawnsFromCache) */

/* One named group of the server cache, every file: 1, 0 when no index lists
 * it, -1 when it does not load. */
static int
spawn_cache_group(
    struct ToriRSServerCache* cache,
    const char* name,
    struct TorirsPack_GroupFiles* out)
{
    int index = -1;
    int group = -1;

    memset(out, 0, sizeof(*out));
    if( !TorirsPack_FindNamedGroup(cache->disk, name, &index, &group) )
        return 0;
    return TorirsPack_GroupFilesLoad(cache->disk, index, group, out) ? 1 : -1;
}

/* Every spawn table and per-file record, freed; the event names stay. */
static void
spawn_tables_free(void)
{
    ToriMem_Free(ToriMem_ServerContent(), g_npc_spawns);
    g_npc_spawns = NULL;
    g_npc_spawn_count = g_npc_spawn_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_obj_spawns);
    g_obj_spawns = NULL;
    g_obj_spawn_count = g_obj_spawn_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_spawn_suppressions);
    g_spawn_suppressions = NULL;
    g_spawn_suppression_count = g_spawn_suppression_capacity = 0;
    for( int f = 0; f < g_spawn_file_count; f++ )
        spawn_file_rows_clear(&g_spawn_files[f]);
    ToriMem_Free(ToriMem_ServerContent(), g_spawn_files);
    g_spawn_files = NULL;
    g_spawn_file_count = 0;
    g_spawn_file_capacity = 0;
}

/* "`a`, `b`" or "none", for a refusal naming two lane lists. */
static void
spawn_lanes_text(
    const char* const* lanes,
    int lane_count,
    char* out,
    size_t cap)
{
    size_t at = 0;

    snprintf(out, cap, "%s", "none");
    for( int l = 0; l < lane_count && at + 4 < cap; l++ )
        at += (size_t)snprintf(out + at, cap - at, "%s`%s`", l ? ", " : "", lanes[l]);
}

int
ToriRSServer_ContentSpawnsRefused(void)
{
    return g_spawns_refused;
}

/* A server cache's mapspawns index, decoded and held to the lanes, ready to
 * become the spawn tables (spawns_install). */
struct ToriRSServerSpawnsStaged
{
    struct ToriRSMapSpawns spawns;
    int event_slot[TORIRS_SPAWN_EVENT_MAX];
    char content_dir[1024];
    char cache_dir[1024];
};

/* Decode `cache`'s mapspawns index and check its lanes against `lanes`.
 * Interns its event names (additive: a name the running tables do not use is
 * a harmless extra entry). NULL with `why` on any refusal. */
static struct ToriRSServerSpawnsStaged*
spawns_stage(
    struct ToriRSServerCache* cache,
    const char* content_dir,
    const char* const* lanes,
    int lane_count,
    char* why,
    size_t why_cap)
{
    struct ToriRSServerSpawnsStaged* staged;
    struct TorirsPack_GroupFiles info;
    struct TorirsPack_GroupFiles squares;
    int found_info;
    int found_squares;
    int ok;

    why[0] = '\0';
    staged = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*staged));
    assert(staged);
    if( content_dir )
        snprintf(staged->content_dir, sizeof(staged->content_dir), "%s", content_dir);
    snprintf(staged->cache_dir, sizeof(staged->cache_dir), "%s", cache->dir);
    found_info = spawn_cache_group(cache, TORIRS_MAPSPAWNS_GROUP, &info);
    found_squares = spawn_cache_group(cache, TORIRS_MAPSPAWNS_GROUP_SQUARES, &squares);
    if( found_info <= 0 || found_squares <= 0 )
        snprintf(why, why_cap, "group `%s` %s, group `%s` %s", TORIRS_MAPSPAWNS_GROUP,
                 found_info < 0 ? "does not load" : (found_info ? "found" : "is missing"),
                 TORIRS_MAPSPAWNS_GROUP_SQUARES,
                 found_squares < 0 ? "does not load" : (found_squares ? "found" : "is missing"));
    else if( info.count != 1 || info.ids[0] != 0 )
        snprintf(why, why_cap, "group `%s` holds %d file(s), not the one file 0",
                 TORIRS_MAPSPAWNS_GROUP, info.count);
    ok = !why[0] && ToriRSMapSpawns_Decode(info.data[0], info.sizes[0], squares.count,
                                           squares.ids, (const uint8_t* const*)squares.data,
                                           squares.sizes, &staged->spawns, why, why_cap);
    TorirsPack_GroupFilesFree(&info);
    TorirsPack_GroupFilesFree(&squares);
    if( !ok )
    {
        char inner[512];

        snprintf(inner, sizeof(inner), "%s", why);
        snprintf(why, why_cap, "the server cache %s's mapspawns index: %s", cache->dir, inner);
        ToriMem_Free(ToriMem_ServerContent(), staged);
        return NULL;
    }

    /* The lanes the index merged must be the lanes this world loads, in the
     * same order: a lane's rows name the lane's records and stand only in a
     * world built with it. */
    {
        const char* index_lanes[TORIRS_MAPSPAWNS_LANES_MAX];
        int same = staged->spawns.lane_count == lane_count;

        for( int l = 0; l < staged->spawns.lane_count; l++ )
            index_lanes[l] = staged->spawns.lanes[l];
        for( int l = 0; same && l < lane_count; l++ )
        {
            assert(lanes[l]);
            same = strcmp(staged->spawns.lanes[l], lanes[l]) == 0;
        }
        if( !same )
        {
            char built[600];
            char loaded[600];

            spawn_lanes_text(index_lanes, staged->spawns.lane_count, built, sizeof(built));
            spawn_lanes_text(lanes, lane_count, loaded, sizeof(loaded));
            snprintf(why, why_cap,
                     "the server cache %s's mapspawns index was built with lane(s) %s; this "
                     "world loads lane(s) %s. Its rows are refused rather than stood up beside "
                     "records and scripts from another composition: build the cache from a "
                     "pack revconfig whose [sources] lanes matches",
                     cache->dir, built, loaded);
            ToriRSServer_ContentSpawnsStagedFree(staged);
            return NULL;
        }
    }

    /* The build's event index -> this process's: interned in the build's
     * order, so a fresh process gets the same numbers the text would. */
    for( int e = 0; e < staged->spawns.events.count; e++ )
    {
        staged->event_slot[e] =
            ToriRSSpawnText_EventIntern(&g_spawn_events, staged->spawns.events.names[e]);
        if( staged->event_slot[e] < 0 )
        {
            snprintf(why, why_cap,
                     "the server cache's mapspawns index: more than %d world events tag spawns",
                     TORIRS_SPAWN_EVENT_MAX);
            ToriRSServer_ContentSpawnsStagedFree(staged);
            return NULL;
        }
    }
    return staged;
}

/* `staged` becomes the spawn tables (consumed). */
static void
spawns_install(struct ToriRSServerSpawnsStaged* staged)
{
    const struct ToriRSMapSpawns* spawns = &staged->spawns;

    spawn_tables_free();
    if( spawns->npc_count > 0 )
    {
        g_npc_spawns = ToriMem_Alloc(ToriMem_ServerContent(),
                                     (size_t)spawns->npc_count * sizeof(*g_npc_spawns));
        assert(g_npc_spawns);
        for( int i = 0; i < spawns->npc_count; i++ )
        {
            g_npc_spawns[i] = spawns->npcs[i];
            if( g_npc_spawns[i].event >= 0 )
                g_npc_spawns[i].event = staged->event_slot[g_npc_spawns[i].event];
        }
        g_npc_spawn_count = g_npc_spawn_capacity = spawns->npc_count;
    }
    if( spawns->obj_count > 0 )
    {
        g_obj_spawns = ToriMem_Alloc(ToriMem_ServerContent(),
                                     (size_t)spawns->obj_count * sizeof(*g_obj_spawns));
        assert(g_obj_spawns);
        memcpy(g_obj_spawns, spawns->objs, (size_t)spawns->obj_count * sizeof(*g_obj_spawns));
        g_obj_spawn_count = g_obj_spawn_capacity = spawns->obj_count;
    }
    for( int f = 0; f < spawns->file_count; f++ )
    {
        const struct ToriRSMapSpawnsFile* file = &spawns->files[f];
        struct SpawnFileRows* rows;
        char rel[1600];

        if( file->origin == TORIRS_MAPSPAWNS_ORIGIN_LANE && staged->content_dir[0] )
            snprintf(rel, sizeof(rel), "%s/%s", staged->content_dir, file->path);
        else
            snprintf(rel, sizeof(rel), "%s", file->path);
        rows = spawn_file_add(rel);
        rows->npc_count = (int)file->npc_count;
        rows->obj_count = (int)file->obj_count;
        rows->npcs = rows->npc_count > 0 ? spawn_rows_copy(g_npc_spawns + file->npc_first,
                                                            rows->npc_count, sizeof(*g_npc_spawns))
                                         : NULL;
        rows->objs = rows->obj_count > 0 ? spawn_rows_copy(g_obj_spawns + file->obj_first,
                                                            rows->obj_count, sizeof(*g_obj_spawns))
                                         : NULL;
    }
    g_spawns_from_cache = 1;
    fprintf(stderr,
            "torirsserver: spawns from the server cache %s's mapspawns index: %d npc, %d obj in "
            "%d file(s), %d event(s), %d lane(s), %u suppressed at build; no .spawn text is "
            "read\n",
            staged->cache_dir, g_npc_spawn_count, g_obj_spawn_count, spawns->file_count,
            spawns->events.count, spawns->lane_count, spawns->suppressed);
    ToriRSServer_ContentSpawnsStagedFree(staged);
}

struct ToriRSServerSpawnsStaged*
ToriRSServer_ContentSpawnsStage(
    struct ToriRSServerCache* cache,
    const char* content_dir,
    const char* const* lanes,
    int lane_count,
    char* why,
    size_t why_cap)
{
    assert(cache);
    assert(cache->disk);
    assert(why);
    assert(lane_count >= 0);
    if( lane_count > 0 )
        assert(lanes);
    return spawns_stage(cache, content_dir, lanes, lane_count, why, why_cap);
}

void
ToriRSServer_ContentSpawnsInstall(struct ToriRSServerSpawnsStaged* staged)
{
    assert(staged);
    spawns_install(staged);
}

void
ToriRSServer_ContentSpawnsStagedFree(struct ToriRSServerSpawnsStaged* staged)
{
    if( !staged )
        return;
    ToriRSMapSpawns_Free(&staged->spawns);
    ToriMem_Free(ToriMem_ServerContent(), staged);
}

int
ToriRSServer_ContentLoadSpawnsFromCache(
    struct ToriRSServerCache* cache,
    const char* content_dir,
    const char* const* lanes,
    int lane_count)
{
    struct ToriRSServerSpawnsStaged* staged;
    char why[1400];
    int suppressed;

    assert(cache);
    assert(cache->disk);
    assert(lane_count >= 0);
    if( lane_count > 0 )
        assert(lanes);
    spawn_tables_free();
    g_spawns_from_cache = 0;
    staged = spawns_stage(cache, content_dir, lanes, lane_count, why, sizeof(why));
    if( !staged )
    {
        CONTENT_ERROR("%s\n", why);
        return -1;
    }
    suppressed = (int)staged->spawns.suppressed;
    spawns_install(staged);
    return suppressed;
}

/* Merged tables again from every file's rows, in walk order, then the
 * suppressions over them. */
static int
spawn_tables_rebuild(void)
{
    g_npc_spawn_count = 0;
    g_obj_spawn_count = 0;
    g_spawn_suppression_count = 0;
    for( int f = 0; f < g_spawn_file_count; f++ )
    {
        const struct SpawnFileRows* rows = &g_spawn_files[f];

        for( int i = 0; i < rows->npc_count; i++ )
        {
            g_npc_spawns = grow(g_npc_spawns, &g_npc_spawn_capacity, g_npc_spawn_count,
                                sizeof(*g_npc_spawns));
            g_npc_spawns[g_npc_spawn_count++] = rows->npcs[i];
        }
        for( int i = 0; i < rows->obj_count; i++ )
        {
            g_obj_spawns = grow(g_obj_spawns, &g_obj_spawn_capacity, g_obj_spawn_count,
                                sizeof(*g_obj_spawns));
            g_obj_spawns[g_obj_spawn_count++] = rows->objs[i];
        }
        for( int i = 0; i < rows->supp_count; i++ )
        {
            g_spawn_suppressions = grow(g_spawn_suppressions, &g_spawn_suppression_capacity,
                                        g_spawn_suppression_count, sizeof(*g_spawn_suppressions));
            g_spawn_suppressions[g_spawn_suppression_count] = rows->supps[i];
            g_spawn_suppressions[g_spawn_suppression_count].matched = 0;
            g_spawn_suppression_count++;
        }
    }
    return spawn_apply_suppressions();
}

/* A reload names a file relative to the scripts directory, as
 * `server/scripts/...` (relative to the content root), or absolutely. */
static int
spawn_file_rel(
    const char* scripts_dir,
    const char* file,
    char* out,
    size_t cap)
{
    static const char content_prefix[] = "server/scripts/";
    size_t dir_length = strlen(scripts_dir);

    if( strncmp(file, scripts_dir, dir_length) == 0 && file[dir_length] == '/' )
    {
        snprintf(out, cap, "%s", file + dir_length + 1);
        return 1;
    }
    if( file[0] == '/' )
    {
        char real_dir[PATH_MAX];
        size_t real_length;

#if defined(_WIN32)
        if( !_fullpath(real_dir, scripts_dir, sizeof(real_dir)) )
            return 0;
#else
        if( !realpath(scripts_dir, real_dir) )
            return 0;
#endif
        real_length = strlen(real_dir);
        if( strncmp(file, real_dir, real_length) != 0 || file[real_length] != '/' )
            return 0;
        snprintf(out, cap, "%s", file + real_length + 1);
        return 1;
    }
    if( strncmp(file, content_prefix, sizeof(content_prefix) - 1) == 0 )
        file += sizeof(content_prefix) - 1;
    snprintf(out, cap, "%s", file);
    return 1;
}

static void
spawn_reload_restart(
    struct ToriRSServerReloadResult* result,
    const char* rel)
{
    char line[TORIRSSERVER_RELOAD_LINE_MAX];

    snprintf(line, sizeof(line), "%s: the generated spawn lane is boot-only", rel);
    fprintf(stderr, "torirsserver: reload: restart needed: %s\n", line);
    if( result && result->restart_count < TORIRSSERVER_RELOAD_RESTART_MAX )
        snprintf(result->restart[result->restart_count++], TORIRSSERVER_RELOAD_LINE_MAX, "%s",
                 line);
}

int
ToriRSServer_ContentReloadSpawnFiles(
    const char* scripts_dir,
    const char* const* files,
    int file_count,
    struct ToriRSServerReloadResult* result)
{
    static const char generated[] = "areas/world/configs/";
    int reread = 0;

    assert(scripts_dir);
    if( file_count <= 0 )
        return 0;
    assert(files);
    if( g_spawns_from_cache )
    {
        /* The tables are the server cache's index: the build's rows after its
         * suppressions, with no `-name` rows to re-apply. Merging one file's
         * text into them would stand up a world no build describes. */
        fprintf(stderr,
                "torirsserver: reload: spawn text REFUSED: the spawns came from the server "
                "cache's mapspawns index, and they reload from the rebuilt cache, never from "
                "`.spawn` text; %d file(s) not read (rebuild the cache with `torirspack build` "
                "and RELOAD)\n",
                file_count);
        return 0;
    }
    for( int i = 0; i < file_count; i++ )
    {
        char rel[512];
        char path[1600];
        struct SpawnFileRows* rows = NULL;
        FILE* probe;

        assert(files[i]);
        if( !spawn_file_rel(scripts_dir, files[i], rel, sizeof(rel)) )
        {
            fprintf(stderr, "torirsserver: reload: %s is not under %s; not a spawn file of "
                            "this world\n",
                    files[i], scripts_dir);
            continue;
        }
        if( strncmp(rel, generated, sizeof(generated) - 1) == 0 )
        {
            spawn_reload_restart(result, rel);
            continue;
        }
        for( int f = 0; f < g_spawn_file_count && !rows; f++ )
            if( strcmp(g_spawn_files[f].rel, rel) == 0 )
                rows = &g_spawn_files[f];
        if( !rows )
            rows = spawn_file_add(rel);
        spawn_file_rows_clear(rows);
        snprintf(path, sizeof(path), "%s/%s", scripts_dir, rel);
        /* A deleted file is a file with no rows. */
        probe = fopen(path, "rb");
        if( probe )
        {
            fclose(probe);
            spawn_file_parse(rows, path);
        }
        reread++;
    }
    if( !reread )
        return 0;
    spawn_tables_rebuild();
    return 1;
}

/* ------------------------------------------------------------------ */
/* Param types                                                         */
/* ------------------------------------------------------------------ */

/*
 * What each param id's value *is*, from `configs/all.param`.
 *
 * The reason this exists is `oc_param` and its three siblings, which the
 * opcode meta marks `runtime_typed`: the declared type of the param decides
 * whether the result lands on the VM's int stack or its string stack. Without
 * it the opcode cannot be implemented at all, only guessed at — which is why
 * `docs/osrs230_mockserver.md` §3.13d listed the whole family as blocked on
 * data rather than on effort.
 *
 * It also makes `configs/` stop being write-only. `CONTENT_ARCHITECTURE.md`
 * §3.5's complaint was that `configs/all.<type>` is 8.6 MB of text whose only
 * consumer is `cachepack pack`; this is the first runtime reader of any of it.
 *
 * The type is one character, the cache's own code. Only `s` is a string; every
 * other letter is some flavour of integer as far as the stacks are concerned
 * (`i` plain, `d` a coordinate, `o` an obj, `1` a boolean, and so on), and the
 * VM has one int stack for all of them.
 */
static char* g_param_types;
static int g_param_type_count;
/* The `default=` of each param. The reference relies on these: an obj that
 * does not carry the row answers with the param's declared default
 * (LostCity's ObjConfigOps pushes `paramType.defaultInt`), and 365 of the 469
 * declared defaults are -1 — "no id", which no zero can spell because 0 is a
 * real obj. A param that declares no default is 0, matching the cache decode:
 * `RSCache_Dat2ConfigParamInit` leaves `default_int` on the zeroed record.
 * There is deliberately no "undeclared" sentinel — -1 is the most-declared
 * default of all, so any in-band marker would collide with real data. */
static int* g_param_defaults;

/* The two tables above are indexed by SLOT (torirs_server_idslot.h): a
 * client-range param is its own slot, a server-only one folds on after the
 * highest of them. `g_param_type_count` is the slots in use. */
static struct ToriRSServerIdSlots g_param_slots;

int
ToriRSServer_ContentParamDefault(int param_id)
{
    int slot = ToriRSServer_IdSlot(&g_param_slots, param_id);

    if( slot < 0 || slot >= g_param_type_count || !g_param_defaults )
        return 0;
    return g_param_defaults[slot];
}

char
ToriRSServer_ContentParamType(int param_id)
{
    int slot = ToriRSServer_IdSlot(&g_param_slots, param_id);

    if( slot < 0 || slot >= g_param_type_count )
        return 0;
    return g_param_types[slot];
}

/* ------------------------------------------------------------------ */
/* Walking the tree                                                    */
/* ------------------------------------------------------------------ */

static int
has_suffix(
    const char* name,
    const char* suffix)
{
    size_t name_length = strlen(name);
    size_t suffix_length = strlen(suffix);

    return name_length >= suffix_length &&
           strcmp(name + name_length - suffix_length, suffix) == 0;
}

static int
dirent_name_compare(
    const void* a,
    const void* b)
{
    const struct dirent* const* da = a;
    const struct dirent* const* db = b;
    return strcmp((*da)->d_name, (*db)->d_name);
}

/* mingw-w64's dirent.h implements opendir/readdir but not the BSD/glibc
 * scandir/alphasort extensions, so walk the directory by hand and sort the
 * results ourselves -- portable across the unix and win32 builds. */
static int
ToriRSServer_Scandir(
    const char* dir,
    struct dirent*** out_entries)
{
    DIR* d = opendir(dir);
    struct dirent** entries = NULL;
    int count = 0;
    int capacity = 0;
    struct dirent* ent;

    if( !d )
        return -1;

    while( (ent = readdir(d)) != NULL )
    {
        /* `struct dirent` is a variable-length record: `d_name` is declared at
         * the struct's maximum but the entry readdir hands back is only
         * `d_reclen` bytes long, and on macOS that buffer is a heap allocation
         * sized to exactly that. A whole-struct assignment (`*dst = *ent`)
         * therefore reads up to sizeof(struct dirent) - d_reclen bytes past it
         * -- ASan reports it as a 1048-byte heap-buffer-overflow READ at boot.
         * Copy the record's own length into a zeroed full-size slot instead. */
        size_t reclen = (size_t)ent->d_reclen;
        struct dirent* slot;

        if( reclen == 0 || reclen > sizeof(*slot) )
            reclen = sizeof(*slot);
        if( count == capacity )
        {
            int const grown = capacity ? capacity * 2 : 16;
            struct dirent** resized =
                ToriMem_Realloc(ToriMem_ServerContent(), entries, (size_t)grown * sizeof(*entries));
            entries = resized;
            capacity = grown;
        }
        slot = ToriMem_Calloc(ToriMem_ServerContent(), 1, sizeof(*slot));
        assert(slot);
        memcpy(slot, ent, reclen);
        /* A truncated copy must still be a valid C string for the sort. */
        ((char*)slot)[sizeof(*slot) - 1] = '\0';
        entries[count] = slot;
        count++;
    }
    closedir(d);

    if( count > 0 )
        qsort(entries, (size_t)count, sizeof(*entries), dirent_name_compare);
    *out_entries = entries;
    return count;
}

/**
 * Recursively load every matching config in deterministic path order.
 *
 * Sorted via `ToriRSServer_Scandir`, not `readdir` walked as it comes: `readdir` makes no
 * ordering promise at all, it hands back entries in whatever order the
 * filesystem's directory storage happens to hold them. Sorting makes overlay
 * order reproducible; NPCs additionally split generated baselines from authored
 * overlays at the call site below.
 */
static void
walk_configs(
    const char* dir,
    const char* suffix,
    void (*load)(const char*))
{
    struct dirent** entries;
    char path[1024];
    int count = ToriRSServer_Scandir(dir, &entries);

    if( count < 0 )
        return;
    for( int i = 0; i < count; i++ )
    {
        if( entries[i]->d_name[0] != '.' )
        {
            snprintf(path, sizeof(path), "%s/%s", dir, entries[i]->d_name);
            if( ToriRSServer_PathIsDir(path) )
            {
                /* Not a revision's own folder (`server/scripts/osrs1/`): its
                 * constants are that revision's. */
                if( !ContentRegister_IsRevisionDir(path) )
                    walk_configs(path, suffix, load);
            }
            else if( has_suffix(entries[i]->d_name, suffix) )
                load(path);
        }
        ToriMem_Free(ToriMem_ServerContent(), entries[i]);
    }
    ToriMem_Free(ToriMem_ServerContent(), entries);
}

/*
 * The multi-combat zone set, from `maps/multiway.csv`.
 *
 * Where LostCity puts it: `content/maps/multiway.csv`, read by `GameMap.ts`
 * into a `Set<number>` of zone indices and answered by `GameMap.isMulti`. Engine
 * code, content data — so the file ports across and only the reader is written
 * here.
 *
 * A *set of zones*, not a list of rectangles, because that is the shape of the
 * fact: a zone is either multi or it is not, the wilderness edge is ragged, and
 * 4,697 zones do not reduce to a handful of boxes. Kept sorted so a query is a
 * binary search — `player_combat.rs2` asks once per swing, per fighter.
 */
static int* g_multiway;
static int g_multiway_count;
static int g_multiway_capacity;

/*
 * Template squares whose copies are single-way, from
 * `maps/instance_singleway.csv` (one `mapx_mapz` per line).
 *
 * A map instance has no address on the real map, so the zone set above cannot
 * answer for it, and an instance is multi-way by default (see
 * ToriRSServer_TileMultiway). That default is right for the raids and every
 * arena of adds. This set is the exception, square by square, each line backed
 * by a recording whose multi-combat icon (varbit 4605 `multiway_indicator`)
 * stays 0 inside the copy.
 */
static int* g_singleway_squares;
static int g_singleway_square_count;
static int g_singleway_square_capacity;

/*
 * Same packing as `ToriRSServer_ZoneIndex` / the reference's `ZoneMap.zoneIndex`.
 * Kept local so `ToriRSServer_Pack` need not link the zone module.
 */
static int
content_zone_index(
    int x,
    int z,
    int level)
{
    return ((x >> 3) & 0x7ff) | (((z >> 3) & 0x7ff) << 11) | ((level & 3) << 22);
}

static int
compare_zone_index(
    const void* a,
    const void* b)
{
    int left = *(const int*)a;
    int right = *(const int*)b;

    return left < right ? -1 : (left > right ? 1 : 0);
}

static void
load_multiway(const char* path)
{
    FILE* file = fopen(path, "rb");
    char line[256];

    if( !file )
        return;
    while( fgets(line, sizeof(line), file) )
    {
        int level, map_x, map_z, local_x, local_z;

        if( sscanf(line, "%d_%d_%d_%d_%d", &level, &map_x, &map_z, &local_x, &local_z) != 5 )
            continue; /* a comment or a blank line — the reference skips both. */
        /*
         * The reference warns on a line that is not zone-aligned and then files
         * it anyway, which files the *containing* zone. Reproduced by rounding
         * rather than by warning: the zone index shifts the tile down to its
         * zone, so an unaligned line lands where the reference puts it, and a
         * warning nobody can act on in a ported data file is noise.
         */
        if( g_multiway_count == g_multiway_capacity )
        {
            int capacity = g_multiway_capacity ? g_multiway_capacity * 2 : 1024;
            int* grown = ToriMem_Realloc(
                ToriMem_ServerContent(), g_multiway, (size_t)capacity * sizeof(*grown));

            assert(grown);
            g_multiway = grown;
            g_multiway_capacity = capacity;
        }
        g_multiway[g_multiway_count++] =
            content_zone_index((map_x << 6) + local_x, (map_z << 6) + local_z, level);
    }
    fclose(file);
    qsort(g_multiway, (size_t)g_multiway_count, sizeof(*g_multiway), compare_zone_index);
}

static int
singleway_square_key(
    int map_x,
    int map_z)
{
    return (map_x << 10) | (map_z & 0x3ff);
}

static void
load_instance_singleway(const char* path)
{
    FILE* file = fopen(path, "rb");
    char line[256];

    if( !file )
        return;
    while( fgets(line, sizeof(line), file) )
    {
        int map_x, map_z;

        if( sscanf(line, "%d_%d", &map_x, &map_z) != 2 )
            continue; /* a comment or a blank line */
        if( g_singleway_square_count == g_singleway_square_capacity )
        {
            int capacity = g_singleway_square_capacity ? g_singleway_square_capacity * 2 : 64;
            int* grown = ToriMem_Realloc(
                ToriMem_ServerContent(), g_singleway_squares, (size_t)capacity * sizeof(*grown));

            assert(grown);
            g_singleway_squares = grown;
            g_singleway_square_capacity = capacity;
        }
        g_singleway_squares[g_singleway_square_count++] = singleway_square_key(map_x, map_z);
    }
    fclose(file);
    qsort(g_singleway_squares, (size_t)g_singleway_square_count, sizeof(*g_singleway_squares),
          compare_zone_index);
}

int
ToriRSServer_ContentInstanceSingleway(
    int x,
    int z)
{
    int key = singleway_square_key(x >> 6, z >> 6);
    int low = 0;
    int high = g_singleway_square_count - 1;

    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_singleway_squares[mid] == key )
            return 1;
        if( g_singleway_squares[mid] < key )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return 0;
}

int
ToriRSServer_ContentMultiway(
    int x,
    int z,
    int level)
{
    int key = content_zone_index(x, z, level);
    int low = 0;
    int high = g_multiway_count - 1;

    while( low <= high )
    {
        int mid = low + (high - low) / 2;

        if( g_multiway[mid] == key )
            return 1;
        if( g_multiway[mid] < key )
            low = mid + 1;
        else
            high = mid - 1;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Load / free                                                         */
/* ------------------------------------------------------------------ */

/*
 * What an npc is before any content describes it.
 *
 * Numbers only. The four *ids* that used to be here — `human_unarmedpunch`,
 * `human_unarmedblock`, `human_death`, `bones` — were the engine naming content
 * it does not own, and they are now the `[default]` block of a `.npc` config
 * (`server/scripts/general/configs/npc_default.npc`). An engine holding no ids
 * is the whole architecture; four of them hiding in an initialiser is exactly
 * how that erodes.
 *
 * The animation fields start at -1, which is "play nothing", so a tree that
 * declares no `[default]` block degrades to silent npcs rather than to npcs
 * animating with sequence 0.
 */
static void
npc_def_builtin(struct ToriRSServerNpcDef* out)
{
    memset(out, 0, sizeof(*out));
    out->npc_id = -1;
    out->hitpoints = 10;
    out->attack = 1;
    out->strength = 1;
    out->defence = 1;
    out->respawnrate = 25;
    /*
     * How long the corpse lies there once the death animation has *started* —
     * `npc_delay(1)` in `[proc,npc_death]`, which is `tick + 1 + 1` and so two
     * ticks. It used to be 3 and to be measured from the killing blow, which is
     * a different thing: the animation now starts a tick later (and later still
     * if the npc was mid-step), so the same 3 ticks would have been a different
     * death from the reference's.
     *
     * Not 0, which would despawn the corpse on the tick the animation started
     * and eat it entirely. A tree that states `death_delay` overrides it; this
     * is only what a tree stating nothing degrades to.
     */
    out->death_delay = 2;
    out->attackrate = 4;
    out->attackrange = 1;
    /*
     * The reference's NpcType defaults, and the pair that decides how far a
     * monster will roam and follow: 5 tiles of wander from where it spawned,
     * and 7 of leash — `maxrange` defaults to `wanderrange + 2` in LostCity's
     * `NpcType`, which is where both numbers come from.
     *
     * `wanderrange` was missing while `maxrange` was here, and the two are a
     * pair. The consequence was invisible for as long as the roster was the 63
     * hand-authored Lumbridge npcs, because their `.npc` blocks state it: an
     * npc nothing describes got `wanderrange = 0`, which
     * `ToriRSServer_WorldNpcDefaultMode` reads as MODE_NONE and the roam block
     * skips outright. On a world roster of 23,139 npcs, of which 22 files state
     * a wanderrange, that is "most npcs never move".
     */
    out->wanderrange = 5;
    out->maxrange = 7;
    out->givechase = 1;
    /* Everything fights back unless it says otherwise. */
    out->retaliate = 1;
    /* Single-way unless the zone set or the record says otherwise. See the
     * field: the zone set describes 2004, so every post-2004 multi-combat
     * encounter states this. */
    out->forcemulti = 0;
    /* Unstated, so the encoder uses the standard bar — see the field's note. */
    out->healthbar = TORIRSSERVER_NPC_HEALTHBAR_UNSET;
    /* Everything that can be hit shows the number unless it says otherwise. */
    out->hitsplat = 1;
    /* LostCity NpcType defaults: blockwalk=NPC, no sight block, normal move. */
    out->blockwalk = 1;
    out->blocksight = 0;
    out->moverestrict = 0;
    out->nomove = 0;
    out->turnspeed = -1; /* unstated: defer to the cache record */
    out->facing = -1;    /* unstated: spawn facing south */
    out->damagetype = TORIRSSERVER_DAMAGE_CRUSH;
    out->attack_anim = -1;
    out->defend_anim = -1;
    out->death_anim = -1;
    out->death_drop = -1;
    /* Silent unless something states otherwise. Sound effect 0 is a real clip,
     * so this cannot be 0 — see the field comment in torirs_server_content.h. */
    out->attack_sound = -1;
    out->defend_sound = -1;
    out->death_sound = -1;
    out->defend_sound_range = 0;
    out->death_sound_range = 0;
    out->headbar_inverted = 0;
    out->defaultmode = TORIRSSERVER_NPCMODE_NONE;
    /* Unstated, so an npc with no block keeps the radius-derived default. */
    out->defaultmode_stated = 0;
}

static void
init_defaults(void)
{
    npc_def_builtin(&g_npc_default);
}

/*
 * A field register, held to itself and to the server's band bindings.
 *
 * Only a register that declares a band for a type the server binds is held to the
 * bindings: a tree with no `fields/<type>.ini` (or one that declares no server
 * opcodes) has no band for cachepack to write, and the text overlays stand — the
 * documented fallback. A tree that does declare one has made it the contract, and
 * a binding the register does not carry, a member too narrow for its field, or a
 * band field nothing receives is a startup error rather than a value that quietly
 * lands nowhere.
 */
static int band_decode_whole(const char* type_name, const struct RSCache_Register* fields,
                             struct RSCache_BandRecord* record, void* object, const uint8_t* band,
                             uint32_t size, int id);

/* ------------------------------------------------------------------ */
/* Config records from the server pack                                 */
/* ------------------------------------------------------------------ */

/*
 * Everything below reads the pack's client records (the merge of configs/ and
 * server/scripts, encoded by cachepack with the client codec) and the bands beside
 * them. No config text is read at run time: what a `.enum`, `.param`, `.idk`,
 * `.varp` or `.inv` block says reaches the server because cachepack merged it into
 * the record the pack holds.
 */

/** The pack kind a value of type character `ch` names, through the one
 *  ScriptVarType table (rscache_valuetype.h), or TORIRSSERVER_PACK_COUNT. */
static enum ToriRSServerPackKind
pack_kind_for_char(int ch)
{
    const struct RSCache_ValueType* type = RSCache_ValueTypeOfChar(ch);

    return type ? pack_kind_for_type(type->word) : TORIRSSERVER_PACK_COUNT;
}

static int32_t*
symbol_ids(
    enum ToriRSServerPackKind kind,
    int* out_count);

static int
load_param_types_pack(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;

    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_PARAMS, &records) )
        return -1;
    /* Sized to the records and the names together, as before (a param named
     * but not in the pack still answers 0 / its type), through one mapping. */
    {
        int symbol_count = 0;
        int32_t* symbols = symbol_ids(TORIRSSERVER_PACK_PARAM, &symbol_count);
        int32_t* ids = (int32_t*)ToriMem_Alloc(
            ToriMem_ServerContent(),
            (size_t)(records.count + symbol_count + 1) * sizeof(*ids));

        assert(ids);
        memcpy(ids, records.ids, (size_t)records.count * sizeof(*ids));
        memcpy(ids + records.count, symbols, (size_t)symbol_count * sizeof(*ids));
        ToriRSServer_IdSlotsDense(ids, records.count + symbol_count, &g_param_slots);
        ToriMem_Free(ToriMem_ServerContent(), ids);
        ToriMem_Free(ToriMem_ServerContent(), symbols);
    }
    g_param_type_count = ToriRSServer_IdSlotsUsed(&g_param_slots);
    g_param_types =
        (char*)ToriMem_Calloc(ToriMem_ServerContent(), (size_t)g_param_type_count + 1, 1);
    assert(g_param_types);
    g_param_defaults =
        (int*)ToriMem_Calloc(ToriMem_ServerContent(), (size_t)g_param_type_count + 1, sizeof(int));
    assert(g_param_defaults);
    for( int i = 0; i < records.count; i++ )
    {
        struct RSCache_Dat2ConfigParam param;
        int id = records.ids[i];

        memset(&param, 0, sizeof(param));
        RSCache_Dat2ConfigParamDecodeInplace(&param, records.files[i], (int)records.sizes[i]);
        g_param_types[ToriRSServer_IdSlot(&g_param_slots, id)] = param.type;
        g_param_defaults[ToriRSServer_IdSlot(&g_param_slots, id)] = param.default_int;
        RSCache_Dat2ConfigParamFreeInplace(&param);
    }
    ToriRSServer_ServPackKindFree(&records);
    return g_param_type_count;
}

static int
load_enums_pack(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int loaded = 0;

    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_ENUM, &records) )
        return -1;
    for( int i = 0; i < records.count; i++ )
    {
        struct RSCache_Dat2ConfigEnum entry;
        struct ToriRSServerEnumDef* def;
        const char* symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_ENUM, records.ids[i]);
        char fallback[32];

        memset(&entry, 0, sizeof(entry));
        RSCache_Dat2ConfigEnumDecodeInplace(&entry, records.files[i], (int)records.sizes[i]);
        if( !symbol )
        {
            snprintf(fallback, sizeof(fallback), "enum_%d", records.ids[i]);
            symbol = fallback;
        }
        g_enum_defs =
            grow(g_enum_defs, &g_enum_def_capacity, g_enum_def_count, sizeof(*g_enum_defs));
        def = &g_enum_defs[g_enum_def_count++];
        memset(def, 0, sizeof(*def));
        def->symbol = ToriMem_Strdup(ToriMem_ServerContent(), symbol);
        assert(def->symbol);
        def->input_kind = pack_kind_for_char((unsigned char)entry.input_type);
        def->output_kind = pack_kind_for_char((unsigned char)entry.output_type);
        def->input_is_string = entry.input_type == 's';
        def->output_is_string = entry.output_type == 's' || entry.output_is_string;
        def->default_int = entry.default_int;
        def->default_text = "null";
        /* A stated "null" stays the literal: ToriRSServer_ContentFree frees
         * every default but that one, so a copy of it would never be freed. */
        if( def->output_is_string && entry.default_string &&
            strcmp(entry.default_string, "null") != 0 )
        {
            def->default_text = ToriMem_Strdup(ToriMem_ServerContent(), entry.default_string);
            assert(def->default_text);
        }
        if( entry.count > 0 )
        {
            def->values = (struct ToriRSServerEnumValue*)ToriMem_Calloc(
                ToriMem_ServerContent(), (size_t)entry.count, sizeof(*def->values));
            assert(def->values);
            def->capacity = entry.count;
        }
        for( int v = 0; v < entry.count; v++ )
        {
            def->values[v].key = entry.keys[v];
            if( def->output_is_string )
            {
                def->values[v].text = ToriMem_Strdup(
                    ToriMem_ServerContent(),
                    entry.string_values && entry.string_values[v] ? entry.string_values[v] : "");
                assert(def->values[v].text);
            }
            else
                def->values[v].value = entry.int_values ? entry.int_values[v] : 0;
        }
        def->count = entry.count;
        RSCache_Dat2ConfigEnumFreeInplace(&entry);
        loaded++;
    }
    ToriRSServer_ServPackKindFree(&records);
    return loaded;
}

int
ToriRSServer_ContentIdkLoadRecords(const struct ToriRSServerKindRecords* records_in)
{
    struct ToriRSServerKindRecords records;
    int loaded = 0;

    assert(records_in);
    records = *records_in;
    ToriMem_Free(ToriMem_ServerContent(), g_idk_bodypart);
    g_idk_bodypart = NULL;
    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_idk_slots);
    g_idk_count = ToriRSServer_IdSlotsUsed(&g_idk_slots);
    if( g_idk_count <= 0 )
        return 0;
    g_idk_bodypart = (int8_t*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)g_idk_count);
    assert(g_idk_bodypart);
    memset(g_idk_bodypart, -1, (size_t)g_idk_count);
    for( int i = 0; i < records.count; i++ )
    {
        struct RSCache_Dat2ConfigIdk idk;

        memset(&idk, 0, sizeof(idk));
        RSCache_Dat2ConfigIdkDecodeInplace(&idk, (char*)records.files[i], (int)records.sizes[i]);
        if( RSCache_PresenceHas(&idk.present, RSCACHE_IDK_FIELD_BODY_PART) )
        {
            g_idk_bodypart[ToriRSServer_IdSlot(&g_idk_slots, records.ids[i])] =
                (int8_t)idk.body_part_id;
            loaded++;
        }
        RSCache_Dat2ConfigIdkFreeInplace(&idk);
    }
    return loaded;
}

int
ToriRSServer_ContentIdkSlotsUsed(void)
{
    return g_idk_count;
}

static int
load_idk_pack(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int loaded;

    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_IDENTKIT, &records) )
        return -1;
    loaded = ToriRSServer_ContentIdkLoadRecords(&records);
    ToriRSServer_ServPackKindFree(&records);
    return loaded;
}

static void
varp_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerVarpDef* def;
    struct RSCache_BandRecord record;

    g_varp_defs = grow(g_varp_defs, &g_varp_def_capacity, g_varp_def_count, sizeof(*g_varp_defs));
    def = &g_varp_defs[g_varp_def_count++];
    memset(def, 0, sizeof(*def));
    def->varp_id = id;
    def->symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, id);
    def->clientcode = -1;
    if( !band_decode_whole("varp", &g_varp_fields, &record, def, band, size, id) )
        (*failed)++;
    RSCache_BandRecordFree(&record);
}

/** Varp defs: one per varp the band states a server field for, with the client
 *  record's `clientcode`. */
static int
load_varps_pack(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int failed = 0;
    int bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER,
                                              varp_load_band, &failed);

    if( bands < 0 || failed )
        return -1;
    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, &records) )
        return -1;
    for( int r = 0; r < records.count; r++ )
    {
        struct ToriRSServerVarpDef* def =
            (struct ToriRSServerVarpDef*)ToriRSServer_ContentVarp(records.ids[r]);
        struct RSCache_Dat2ConfigVarplayer varp;

        if( !def )
            continue;
        memset(&varp, 0, sizeof(varp));
        RSCache_Dat2ConfigVarplayerDecodeInplace(&varp, records.files[r], (int)records.sizes[r]);
        if( RSCache_PresenceHas(&varp.present, RSCACHE_VARP_FIELD_CLIENTCODE) )
            def->clientcode = varp.clientcode;
    }
    ToriRSServer_ServPackKindFree(&records);
    /*
     * A transmitted varp must be one the client cache declares: the client
     * treats a VARP packet naming any other as a protocol fault and drops it.
     * So a declaration that transmits with no client record (the pack's
     * client half, RSCACHE_SERVERPACK_CLIENT_IDS_GROUP) is refused here, by
     * name, at boot (the process exits), rather than sent and dropped. A
     * server-only varp is never in the client half; it gets its own sentence
     * below, and is refused the same way.
     */
    {
        int32_t* client_ids = NULL;
        int client_count = 0;
        int refused = 0;

        if( !ToriRSServer_ServPackClientIds(pack, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, &client_ids,
                                            &client_count) )
            return -1;
        for( int i = 0; i < g_varp_def_count; i++ )
        {
            int32_t id = g_varp_defs[i].varp_id;
            const char* name = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, id);
            int lo = 0;
            int hi = client_count - 1;
            int found = 0;

            if( !g_varp_defs[i].transmit || TORIRSSERVER_ID_IS_SERVER_ONLY(id) )
                continue;
            while( lo <= hi && !found )
            {
                int mid = lo + (hi - lo) / 2;

                if( client_ids[mid] == id )
                    found = 1;
                else if( client_ids[mid] < id )
                    lo = mid + 1;
                else
                    hi = mid - 1;
            }
            if( found )
                continue;
            fprintf(stderr,
                    "torirsserver: varp %d (%s) says transmit=yes and the client cache has no "
                    "record of it; the client would drop every update -- give it a client "
                    "record or stop transmitting it\n",
                    id, name ? name : "?");
            refused++;
        }
        ToriMem_Free(ToriMem_ServerContent(), client_ids);
        /* A refusal, not a content error: a world that boots anyway sends
         * updates every client drops. */
        if( refused )
            exit(1);
    }
    /* A server-only varp has no client copy to transmit to: the encoder
     * refuses its id (TORIRSSERVER_WIRE_CLIENT_ID), so the declaration is
     * refused here, by name, at boot. */
    for( int i = 0; i < g_varp_def_count; i++ )
    {
        if( g_varp_defs[i].transmit && TORIRSSERVER_ID_IS_SERVER_ONLY(g_varp_defs[i].varp_id) )
        {
            fprintf(stderr,
                    "torirsserver: varp %d (%s) is server-only and says transmit=yes; a "
                    "client cannot hold it\n",
                    g_varp_defs[i].varp_id,
                    ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP, g_varp_defs[i].varp_id)
                        ? ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_VARP,
                                                         g_varp_defs[i].varp_id)
                        : "?");
            exit(1);
        }
    }
    return bands;
}

static void
inv_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerShopDef* def = ToriRSServer_ShopDefBegin(id);
    struct RSCache_BandRecord record;

    if( !band_decode_whole("inv", &g_inv_fields, &record, def, band, size, id) )
        (*failed)++;
    RSCache_BandRecordFree(&record);
}

/** Shop definitions: one per inv the band states a server field for. The size
 *  is the client record's, which the bank table reads from the same pack. */
static int
load_shops_pack(struct RSCache_ServerPack* pack)
{
    int failed = 0;
    int bands;

    ToriRSServer_ShopReset();
    bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_INV, inv_load_band,
                                          &failed);
    return bands < 0 || failed ? -1 : bands;
}

static int
content_fields_check(const struct RSCache_Register* fields)
{
    const struct ToriRSServerBandType* type = ToriRSServer_ServerTypeFor(fields->type);
    int problems;

    if( type && fields->band_count > 0 )
        problems = ToriRSServer_ServerCheck(type, fields);
    else
        problems = RSCache_RegisterCheck(fields);
    if( problems )
        CONTENT_ERROR("fields/%s.ini: %d problem(s) in the field register or between it and "
                      "this server's band bindings; see above\n",
                      fields->type, problems);
    return problems;
}

/*
 * The varn and vars mappings (torirs_server_idslot.h). Identity over the whole
 * array until a content load says otherwise -- the rule before 32-bit ids.
 */
static struct ToriRSServerIdSlots g_varn_slots = {
    TORIRSSERVER_NPC_VAR_MAX, 0, TORIRSSERVER_NPC_VAR_MAX
};
static struct ToriRSServerIdSlots g_vars_slots = {
    TORIRSSERVER_VARS_COUNT, 0, TORIRSSERVER_VARS_COUNT
};

int
ToriRSServer_VarnSlot(int varn)
{
    return ToriRSServer_IdSlot(&g_varn_slots, varn);
}

int
ToriRSServer_VarsSlot(int vars)
{
    return ToriRSServer_IdSlot(&g_vars_slots, vars);
}

int
ToriRSServer_VarnAtSlot(int slot)
{
    return ToriRSServer_IdAtSlot(&g_varn_slots, slot);
}

int
ToriRSServer_VarsAtSlot(int slot)
{
    return ToriRSServer_IdAtSlot(&g_vars_slots, slot);
}

void
ToriRSServer_VarnSlotsSet(const struct ToriRSServerIdSlots* slots)
{
    assert(slots);
    assert(slots->capacity == TORIRSSERVER_NPC_VAR_MAX);
    assert(ToriRSServer_IdSlotsUsed(slots) <= slots->capacity);
    g_varn_slots = *slots;
}

void
ToriRSServer_VarsSlotsSet(const struct ToriRSServerIdSlots* slots)
{
    assert(slots);
    assert(slots->capacity == TORIRSSERVER_VARS_COUNT);
    assert(ToriRSServer_IdSlotsUsed(slots) <= slots->capacity);
    g_vars_slots = *slots;
}

/* Every id one symbol namespace names, in a block the caller frees. */
static int32_t*
symbol_ids(
    enum ToriRSServerPackKind kind,
    int* out_count)
{
    int count = ToriRSServer_ContentSymbolWalk(kind, -1, NULL, NULL);
    int32_t* ids =
        (int32_t*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)(count > 0 ? count : 1) * sizeof(*ids));

    assert(ids);
    assert(out_count);
    for( int i = 0; i < count; i++ )
    {
        int id = -1;

        ToriRSServer_ContentSymbolWalk(kind, i, &id, NULL);
        ids[i] = id;
    }
    *out_count = count;
    return ids;
}

/*
 * The symbol tables alone: the register, every namespace's `id=name` index,
 * the renames, the ported lanes and the components, checked against each
 * other. The first half of ToriRSServer_ContentLoad, and all a reader of
 * names (a save, a probe) needs from a tree. Returns the symbol count.
 */
/* One name of a server cache's `category` or `stat` table, into its pack. */
static void
content_cache_name(
    void* context,
    int id,
    const char* name)
{
    pack_add((struct Pack*)context, name, id, 0);
}

/* A register from the server cache's `fields` group: the bytes the build read
 * as `fields/<type>.ini`, never the tree's own file. */
static void
content_cache_fields(
    struct RSCache_Register* fields,
    const struct ToriRSServerCache* cache,
    int kind,
    const char* type)
{
    const char* text = NULL;
    size_t size = 0;

    ToriRSServer_ServCacheFields(cache, kind, &text, &size);
    ContentFields_FromText(fields, type, text, size);
}

/* `cache`: the server cache this boot reads (torirs_server_servcache.h), or
 * NULL for today's server pack. With one, the six registers and the `category`
 * and `stat` names come from it and not from the tree. */
/*
 * Booted from a server cache, a namespace's first server-only id is the first
 * id the client cache does not hold: the cache's own list of client ids per
 * config kind (`client_ids`, the same bound the varp array is sized by). That
 * is the composed build's answer, which is what the wire is talking to; the
 * text tree, if any is beside the cache, may say more lanes than were packed.
 */
static void
content_cache_server_only_bases(const struct ToriRSServerCache* cache)
{
    static const struct
    {
        enum ToriRSServerPackKind kind;
        int config_kind;
    } k_kinds[] = {
        { TORIRSSERVER_PACK_NPC,      RSCACHE_DAT2_CONFIG_KIND_NPC       },
        { TORIRSSERVER_PACK_OBJ,      RSCACHE_DAT2_CONFIG_KIND_OBJECT    },
        { TORIRSSERVER_PACK_LOC,      RSCACHE_DAT2_CONFIG_KIND_LOCS      },
        { TORIRSSERVER_PACK_SEQ,      RSCACHE_DAT2_CONFIG_KIND_SEQUENCE  },
        { TORIRSSERVER_PACK_SPOTANIM, RSCACHE_DAT2_CONFIG_KIND_SPOTANIM  },
        { TORIRSSERVER_PACK_INV,      RSCACHE_DAT2_CONFIG_KIND_INV       },
        { TORIRSSERVER_PACK_VARP,     RSCACHE_DAT2_CONFIG_KIND_VARPLAYER },
    };

    assert(cache);
    for( size_t i = 0; i < sizeof(k_kinds) / sizeof(k_kinds[0]); i++ )
    {
        int bound = ToriRSServer_ServCacheClientIdBound(cache, k_kinds[i].config_kind);

        if( bound < 0 )
        {
            CONTENT_ERROR("server cache %s: no client id list for %s, so the wire cannot tell "
                          "its server-only ids\n",
                          cache->dir, pack_kind_name(k_kinds[i].kind));
            continue;
        }
        ToriRSServer_ContentSetServerOnlyBase(k_kinds[i].kind, bound);
    }
}

static int
content_load_symbols(
    const char* dir,
    struct ToriRSServerCache* cache)
{
    struct ContentRegister reg;
    char path[1024];
    int symbols = 0;

    /*
     * The register, then one file per namespace.
     *
     * `ContentRegister_Load` overlays the tree's `content.ini` onto the built-in
     * defaults and never fails, so a tree without one still boots. What *does*
     * refuse to boot is a tree whose declaration contradicts itself — a namespace
     * claiming `names = cache` with no gameval archive behind it tells cachepack it
     * may rewrite a hand-written file, and that has already cost this tree
     * `configs/all.param.compack`'s 58-line header once.
     */
    ContentRegister_Load(&reg, dir);
    content_boot_world(dir, cache);
    g_band_sections = cache != NULL;
    g_names_from_cache = cache != NULL;
    snprintf(g_names_rev, sizeof(g_names_rev), "%s", cache ? cache->lanes.names_rev : "");
    if( cache )
    {
        content_cache_fields(&g_npc_fields, cache, RSCACHE_DAT2_CONFIG_KIND_NPC, "npc");
        content_cache_fields(&g_loc_fields, cache, RSCACHE_DAT2_CONFIG_KIND_LOCS, "loc");
        content_cache_fields(&g_obj_fields, cache, RSCACHE_DAT2_CONFIG_KIND_OBJECT, "obj");
        content_cache_fields(&g_varp_fields, cache, RSCACHE_DAT2_CONFIG_KIND_VARPLAYER, "varp");
        content_cache_fields(&g_inv_fields, cache, RSCACHE_DAT2_CONFIG_KIND_INV, "inv");
        content_cache_fields(&g_dbtable_fields, cache, RSCACHE_DAT2_CONFIG_KIND_DBTABLE,
                             "dbtable");
        if( ToriRSServer_ServCacheEngineIds(cache, content_engine_alias, NULL) < 0 )
            CONTENT_ERROR("server cache %s: the `engine_ids` group does not read\n",
                          cache->dir);
    }
    else
    {
        ContentFields_Load(&g_npc_fields, dir, "npc");
        ContentFields_Load(&g_loc_fields, dir, "loc");
        ContentFields_Load(&g_obj_fields, dir, "obj");
        ContentFields_Load(&g_varp_fields, dir, "varp");
        ContentFields_Load(&g_inv_fields, dir, "inv");
        ContentFields_Load(&g_dbtable_fields, dir, "dbtable");
    }
    g_band_register_problems = content_fields_check(&g_npc_fields) +
                               content_fields_check(&g_loc_fields) +
                               content_fields_check(&g_obj_fields) +
                               content_fields_check(&g_varp_fields) +
                               content_fields_check(&g_inv_fields) +
                               content_fields_check(&g_dbtable_fields);
    if( ContentRegister_Validate(&reg) != 0 )
        CONTENT_ERROR("content.ini contradicts the gameval evidence; see above\n");

    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        /*
         * Two levels of index, two places.
         *
         * A config record is a *file* of a config archive — `[swarm_walk]` is file 0
         * of archive 12 — so what binds `0=swarm_walk` is a member index and lives
         * beside the archive it indexes, as `configs/all.seq.compack`. `pack/` holds
         * the other level: one file per cache index, naming that index's archives.
         *
         * Both are `id=name` and used to share a name and a directory, which is why
         * the distinction had to be known rather than read.
         */
        const char* name = pack_kind_name((enum ToriRSServerPackKind)kind);

        if( kind == TORIRSSERVER_PACK_COMPONENT )
            continue; /* composed below, from the interfaces and their compacks */
        if( cache && (kind == TORIRSSERVER_PACK_CATEGORY || kind == TORIRSSERVER_PACK_STAT) )
        {
            /* The server cache's name table, the build's pack/<rev>/<ns>.pack: the
             * tree's file, its `.alloc` and any lane's are not read. */
            int names = ToriRSServer_ServCacheNames(cache, name, content_cache_name,
                                                    &g_packs[kind]);

            /* A world with no categories states so (`feature:categories = -`):
             * a name table cannot be packed empty, so it has none to read. */
            if( names < 0 && kind == TORIRSSERVER_PACK_CATEGORY &&
                ToriRSServer_IdsFeatureAbsent("categories") )
                names = 0;
            if( names < 0 )
                CONTENT_ERROR("server cache %s: no `%s` name table\n", cache->dir, name);
            else
                symbols += names;
            continue;
        }
        {
            char file[256];

            snprintf(file, sizeof(file), pack_kind_is_config((enum ToriRSServerPackKind)kind)
                                             ? "all.%s.compack"
                                             : "%s.pack",
                     name);
            names_path(path, sizeof(path), dir,
                       pack_kind_is_config((enum ToriRSServerPackKind)kind) ? "configs" : "pack",
                       file);
        }
        symbols += pack_load(&g_packs[kind], path, 0);
        /* Our names, layered into the same namespace: `pack/<rev>/<ns>.names`, with
         * the ids the build gives them (rscache_nameids.h). One namespace, two
         * files, so a rename in either is caught by `validate_symbols` exactly
         * as a duplicate inside one file is. Absent for most kinds. A world on
         * a revision's own names (`names <rev>`) has none of the tree's: its
         * names are the cache's, and a table of ours beside them is not read,
         * so it is refused rather than ignored. */
        if( !g_names_rev[0] )
            symbols += pack_load_names(&g_packs[kind], dir, name, NULL);
        else
        {
            char file[256];
            FILE* table;

            snprintf(file, sizeof(file), "%s.names", name);
            names_path(path, sizeof(path), dir, "pack", file);
            table = fopen(path, "rb");
            if( table )
            {
                fclose(table);
                CONTENT_ERROR("%s: a revision's own table of our names is not read "
                              "(names <rev> worlds hold the cache's names only)\n",
                              path);
            }
        }
    }
    /* The rename table (docs/PACK_REVCONFIG.md "Names, not ids, on disk").
     * Not under pack/ or configs/: sscompile reads every .compack in pack/ as
     * an `id=name` table, and everything under pack/ is an input of the server
     * pack's fingerprint. A rename is neither -- the server reads it at boot,
     * and only to resolve a save's names. port/ is where the cache upgrade
     * that writes it keeps its other records. */
    /* Not a revision's: the tree's renames are the tree's. */
    if( !g_names_rev[0] )
    {
        snprintf(path, sizeof(path), "%s/port/renames.compack", dir);
        ToriRSServer_ContentLoadRenames(path);
        /* What our numbers meant before names: the numeric-save path's alone. */
        snprintf(path, sizeof(path), "%s/port/save_old_ids.compack", dir);
        ToriRSServer_ContentLoadSaveOldIds(path);
    }
    if( cache )
        content_cache_server_only_bases(cache);
    /* Same imported namespace layers passed to sscompile in the build. */
    symbols += load_ported_pack_symbols(dir);
    g_names_from_cache = 0;
    /* After the loop: it needs the interface pack to already be loaded. */
    symbols += load_component_symbols_from_root(dir, 0);
    symbols += load_ported_component_symbols(dir);
    /* After the tree's components: the world's interfaces add to them. */
    symbols += load_world_pack_symbols(dir);

    /* Packs are immutable from here through boot and runtime. Keep their
     * insertion-order arrays for walking and diagnostics, and build sorted
     * pointer views for the far more frequent name/id lookups. */
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
        pack_build_indexes(&g_packs[kind]);

    /* A symbol table that answers a name two ways is refused here rather than
     * resolved silently later. */
    validate_symbols(&reg);
    return symbols;
}

int
ToriRSServer_ContentLoadSymbols(const char* dir)
{
    assert(dir);
    ToriRSServer_ContentFree();
    return content_load_symbols(dir, NULL);
}

int
ToriRSServer_ContentLoad(
    const char* dir,
    struct RSCache_ServerPack* pack)
{
    char path[1024];
    DIR* probe;
    int symbols = 0;

    ToriRSServer_ContentFree();

    probe = opendir(dir);
    if( !probe )
    {
        /* Same fallback as the cache loaders: `make` leaves the binary in src/
         * but the tree is addressed from the repo root. Not finding it is not
         * an error — the engine defaults keep the mock running. */
        static char parent[1024];

        snprintf(parent, sizeof(parent), "../%s", dir);
        probe = opendir(parent);
        if( !probe )
        {
            fprintf(stderr, "torirsserver: no content tree at %s — engine defaults only\n", dir);
            init_defaults();
            return 0;
        }
        dir = parent;
    }
    closedir(probe);

    symbols = content_load_symbols(dir, ToriRSServer_ServPackCache(pack));

    /*
     * A varp the per-player array cannot hold, refused at boot.
     *
     * `ToriRSServerPlayer.varps` is a flat array and its size is a constant, so the
     * tree can outgrow it — and it has: the `%com_*` combat block reached
     * 6223 against an array of 6216, and the seven ids over the end were not
     * dropped quietly, they aborted `[proc,player_combat_stat]` on every npc
     * swing. From the outside that is "npcs do not fight back", with the real
     * message buried in a script trace nobody reads during a fight.
     *
     * Allocating a varp is content's to do, so this does not cap it — it says
     * exactly which line of the engine has to move, and it says so once at
     * boot instead of once per swing.
     */
    /*
     * With 32-bit ids it is the varp MAPPING that has to hold each one
     * (ToriRSServer_VarpSlot, set from the server pack by
     * ToriRSServer_VarbitLoad before this runs). With no server-only varp in
     * the pack that is the identity below TORIRSSERVER_VARP_COUNT, which is
     * exactly the check this was.
     */
    {
        int unmapped = -1;
        int count = ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, -1, NULL, NULL);
        int64_t server_need = ToriRSServer_VarpSlots()->server_count;

        /*
         * A server-only varp the tables declare but the pack has no record of
         * -- a lane's own (`ported/<lane>/pack/varp.names`) in a build that
         * composes no lane -- still has its id: the numbering is the whole
         * tree's (rscache_nameids.h). The mapping takes it as long as the
         * server-only slots hold it; only past them is it an error.
         */
        for( int i = 0; i < count; i++ )
        {
            int id = -1;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, i, &id, NULL);
            if( TORIRSSERVER_ID_IS_SERVER_ONLY(id)
                && (int64_t)id - TORIRSSERVER_ID_SERVER_BASE + 1 > server_need )
                server_need = (int64_t)id - TORIRSSERVER_ID_SERVER_BASE + 1;
        }
        if( server_need > ToriRSServer_VarpSlots()->server_count
            && ToriRSServer_VarpSlots()->client_top + server_need
                   <= ToriRSServer_VarpSlots()->capacity )
        {
            struct ToriRSServerIdSlots grown = *ToriRSServer_VarpSlots();

            grown.server_count = (int32_t)server_need;
            ToriRSServer_VarpSlotsSet(&grown);
        }
        for( int i = 0; i < count; i++ )
        {
            int id = -1;

            ToriRSServer_ContentSymbolWalk(TORIRSSERVER_PACK_VARP, i, &id, NULL);
            if( id >= 0 && ToriRSServer_VarpSlot(id) < 0 && id > unmapped )
                unmapped = id;
        }
        if( unmapped >= 0 && ToriRSServer_VarpSlots()->server_count == 0 &&
            unmapped < TORIRSSERVER_ID_SERVER_BASE )
            CONTENT_ERROR(
                "the tree declares varp %d and ToriRSServerPlayer.varps holds %d — raise "
                "TORIRSSERVER_VARP_SERVER_HEADROOM by at least %d (torirs_server.h)\n",
                unmapped,
                TORIRSSERVER_VARP_COUNT,
                unmapped - TORIRSSERVER_VARP_COUNT + 1);
        else if( unmapped >= 0 )
            CONTENT_ERROR(
                "the tree declares varp %d and the server pack's varp mapping does not hold it "
                "(client range 0..%d, %d server-only) -- rebuild the server pack\n",
                unmapped, ToriRSServer_VarpSlots()->client_top - 1,
                ToriRSServer_VarpSlots()->server_count);
    }

    /* Per-NPC and world variables are authored allocation ledgers too. Refuse
     * the tree at boot if either one outgrows the array its bytecode indexes. */
    /* Both namespaces are server-only by nature, so under the pack revconfig's
     * id policy every name in them is `0x01000000 + n`: each is mapped onto
     * its array (torirs_server_idslot.h), and the mapping has to fit it. */
    {
        struct ToriRSServerIdSlots slots;
        int count = 0;
        int32_t* ids = symbol_ids(TORIRSSERVER_PACK_VARN, &count);

        if( !ToriRSServer_IdSlotsFit(ids, count, 0, TORIRSSERVER_NPC_VAR_MAX,
                                     TORIRSSERVER_NPC_VAR_MAX, &slots) )
            CONTENT_ERROR(
                "the tree's varns need %d slots (%d client-range, %d server-only) and "
                "ToriRSServerNpc.script_vars holds %d\n",
                ToriRSServer_IdSlotsUsed(&slots), slots.client_top, slots.server_count,
                TORIRSSERVER_NPC_VAR_MAX);
        else
            ToriRSServer_VarnSlotsSet(&slots);
        ToriMem_Free(ToriMem_ServerContent(), ids);
    }
    {
        struct ToriRSServerIdSlots slots;
        int count = 0;
        int32_t* ids = symbol_ids(TORIRSSERVER_PACK_VARS, &count);

        if( !ToriRSServer_IdSlotsFit(ids, count, 0, TORIRSSERVER_VARS_COUNT,
                                     TORIRSSERVER_VARS_COUNT, &slots) )
            CONTENT_ERROR(
                "the tree's vars need %d slots (%d client-range, %d server-only) and "
                "ToriRSServer.vars holds %d\n",
                ToriRSServer_IdSlotsUsed(&slots), slots.client_top, slots.server_count,
                TORIRSSERVER_VARS_COUNT);
        else
            ToriRSServer_VarsSlotsSet(&slots);
        ToriMem_Free(ToriMem_ServerContent(), ids);
    }

    /* After the packs (a default names its animations by symbol) and before the
     * configs (each block starts from a copy of it). */
    init_defaults();

    /*
     * The config records: param types, enums, identity kits, varps and shops, all
     * from the server pack (merged by cachepack from configs/ and server/scripts),
     * never from config text. An obj's overlays and a struct's are in the pack's
     * client records too (ToriRSServer_ObjInfoLoad, ToriRSServer_StructInfoLoad);
     * an obj's skill requirements are its band (ToriRSServer_ContentLoadPack).
     * Constants are not config records: the scripts' own `^name` table.
     */
    if( g_names_rev[0] )
    {
        /* A revision's constants are the `.constant` lines of the list its
         * scripts were compiled from (pack/<rev>/scripts.sources), nothing
         * else of the tree's. */
        char list[1024];
        char raw[1024];
        FILE* in;

        names_path(list, sizeof(list), dir, "pack", "scripts.sources");
        in = fopen(list, "rb");
        while( in && fgets(raw, sizeof(raw), in) )
        {
            char* line = ToriRSServer_ContentCleanLine(raw);
            size_t length = strlen(line);

            if( line[0] == ';' || length < 9 || strcmp(line + length - 9, ".constant") != 0 )
                continue;
            snprintf(path, sizeof(path), "%s/%s", dir, line);
            load_constant_config(path);
        }
        if( in )
            fclose(in);
    }
    else
    {
        snprintf(path, sizeof(path), "%s/server/scripts", dir);
        walk_configs(path, ".constant", load_constant_config);
        /* A world's own script folders (server/scripts/torirs/, marked
         * `.revision`, so the walk above does not enter them) are the
         * directory lines of its list after the first, as sscompile reads
         * them (pack/<world>/scripts.sources). */
        if( g_boot_world[0] )
        {
            char list[1024];
            char raw[1024];
            int dirs = 0;
            FILE* in;

            snprintf(list, sizeof(list), "%s/pack/%s/scripts.sources", dir, g_boot_world);
            in = fopen(list, "rb");
            while( in && fgets(raw, sizeof(raw), in) )
            {
                char* line = ToriRSServer_ContentCleanLine(raw);
                size_t length = strlen(line);

                if( line[0] == ';' || length == 0 || line[length - 1] != '/' ||
                    strstr(line, " -> ") )
                    continue;
                if( dirs++ == 0 )
                    continue;
                snprintf(path, sizeof(path), "%s/%.*s", dir, (int)(length - 1), line);
                walk_configs(path, ".constant", load_constant_config);
            }
            if( in )
                fclose(in);
        }
    }
    {
        int param_types = load_param_types_pack(pack);
        int enums = load_enums_pack(pack);
        int idks = load_idk_pack(pack);
        int varps = load_varps_pack(pack);
        int shops = load_shops_pack(pack);

        if( param_types < 0 || enums < 0 || idks < 0 || varps < 0 || shops < 0 )
            CONTENT_ERROR("server pack %s: a config archive does not validate — rebuild it with "
                          "`%s`\n",
                          pack->dir, TORIRSSERVER_SERVPACK_FIX);
        fprintf(stderr,
                "torirsserver: from the server pack: %d param types, %d enums, %d idk body "
                "parts, %d varp defs, %d shop defs\n",
                param_types, enums, idks, varps, shops);
    }
    /* After the configs: a spawn names an npc or an obj, and the name has to
     * resolve against the packs the loader has already read. The lanes are the
     * server pack's own (its stamp): a lane's rows stand in a world whose pack
     * holds that lane's records, and in no other.
     *
     * Over a server cache the spawns are its mapspawns index, names resolved
     * and suppressions applied by the build, and no `.spawn` text is read. The
     * lanes are the ones the cache's records were composed with (its `lanes`
     * group): an index merged from any other list is refused, as is a cache
     * with no index: the boot stops (ToriRSServer_ContentSpawnsRefused), it
     * never falls back to the text. */
    if( ToriRSServer_ServPackCache(pack) )
    {
        struct ToriRSServerCache* cache = ToriRSServer_ServPackCache(pack);
        const char* lanes[TORIRSPACK_LANE_LIST_MAX] = { 0 };

        assert(cache->lanes.records.count >= 0);
        assert(cache->lanes.records.count <= TORIRSPACK_LANE_LIST_MAX);
        for( int l = 0; l < cache->lanes.records.count; l++ )
            lanes[l] = cache->lanes.records.names[l];
        if( ToriRSServer_ContentLoadSpawnsFromCache(cache, dir, lanes,
                                                    cache->lanes.records.count) < 0 )
        {
            fprintf(stderr,
                    "torirsserver: REFUSING TO BOOT: the server cache %s gives no spawns this "
                    "world can load (see the line above); `.spawn` text is not read in its "
                    "place. Rebuild it with `torirspack build` from a pack revconfig whose "
                    "server output lists the mapspawns index and names [sources] spawns\n",
                    pack->dir);
            g_spawns_refused = 1;
        }
    }
    else
    {
        struct RSCache_ServerPackStamp stamp;
        const char* lanes[RSCACHE_SERVERPACK_STAMP_LANES] = { 0 };

        memset(&stamp, 0, sizeof(stamp));
        if( !RSCache_ServerPackStampRead(pack->dir, &stamp) )
            stamp.lane_count = 0; /* The boot check has already said so (ToriRSServer_ServPackFresh). */
        assert(stamp.lane_count >= 0);
        assert(stamp.lane_count <= RSCACHE_SERVERPACK_STAMP_LANES);
        for( int l = 0; l < stamp.lane_count; l++ )
            lanes[l] = stamp.lanes[l];
        ToriRSServer_ContentLoadSpawnsWithLanes(path, dir, lanes, stamp.lane_count);
    }

    snprintf(path, sizeof(path), "%s/maps/multiway.csv", dir);
    load_multiway(path);
    snprintf(path, sizeof(path), "%s/maps/instance_singleway.csv", dir);
    load_instance_singleway(path);

    {
        int requires_total = 0;
        int requires_from_cache = 0;

        ToriRSServer_ObjRequireCounts(&requires_total, &requires_from_cache);
        fprintf(stderr,
                "torirsserver: content loaded (%d symbols, %d constants, "
                "%d varp defs, %d equip reqs (%d from the cache), %d npc spawns, "
                "%d obj spawns%s)\n",
                symbols, g_constant_count, g_varp_def_count,
                requires_total, requires_from_cache, g_npc_spawn_count, g_obj_spawn_count,
                g_errors ? ", WITH ERRORS" : "");
    }
    return symbols;
}

/* ------------------------------------------------------------------ */
/* npc and loc definitions, from server/pack                           */
/* ------------------------------------------------------------------ */

/*
 * The server half of an npc or loc record is its band in `server/pack`, and
 * nothing else: no `.npc` or `.loc` text is read at run time.
 *
 * A record's two halves come from one source. The client half — name, ops,
 * category, params, size, the multinpc table — is the pack's client-record
 * archive, decoded into `ToriRSServer_NpcInfo` / `ToriRSServer_LocInfo` by the
 * same client codec a cache read uses (step 1 of the boot). The server half is
 * the band beside it, applied here through the register bindings
 * (`torirs_server_servercodec.c`). cachepack writes both from one merge of the
 * whole tree, so the text-path derivations live in exactly two places now:
 *
 *   - the BINDINGS, for what a stated field means to its own record
 *     (`hitpoints` marks the block a combat block, `moverestrict=nomove`
 *     collapses to `nomove`, `defaultmode` is stated even when it is 0, a
 *     `patrol` list becomes the route), and
 *   - the REGISTER, read here, for what a field means beyond its member: a
 *     `text = param` field is also filed under its param id for `npc_param`,
 *     exactly as a `param=` line was; a `param = <name>` loc field lands in the
 *     loc param table `loc_param` reads.
 *
 * `[default]` is the type's own band at (192, config kind) and seeds every npc
 * def exactly as the text block did: built-in numbers, the `[default]` band over
 * them, the record's cache params over that, and the record's band last.
 *
 * Which ids get a def: every npc with a band archive (a record that states a
 * server field and is named in `pack/npc.server`); every loc with a band archive
 * or a category. An npc with no band reads `ToriRSServer_ContentNpcDefault()`,
 * as one with no text block did.
 */

/** A band that does not decode whole is not this build's to read: the pack was
 *  written from a different register than the one this boot read. */
static int
band_decode_whole(
    const char* type_name,
    const struct RSCache_Register* fields,
    struct RSCache_BandRecord* record,
    void* object,
    const uint8_t* band,
    uint32_t size,
    int id)
{
    const struct ToriRSServerBandType* type = ToriRSServer_ServerTypeFor(type_name);
    int consumed;

    assert(type);
    RSCache_BandRecordReset(record);
    if( g_band_sections )
        consumed = ToriRSServer_ServerDecodeSection(type, fields, record, object, band, (int)size);
    else
        consumed = ToriRSServer_ServerDecode(type, fields, record, object, band, (int)size);
    if( consumed == (int)size )
        return 1;
    CONTENT_ERROR("server pack: %s %d: the band %s — rebuild the pack with `%s`\n", type_name, id,
                  consumed < 0 ? "carries an opcode fields/<type>.ini does not declare"
                               : "has bytes past its terminator",
                  TORIRSSERVER_SERVPACK_FIX);
    return 0;
}

/**
 * File every stated `text = param` int field of an npc band under its param id —
 * what `record_authored_param` did per `param=` line. A field whose name the param
 * pack does not know is filed under no id, as before.
 */
static void
npc_record_band_params(
    struct ToriRSServerNpcDef* def,
    const struct RSCache_BandRecord* record,
    const char* where)
{
    for( int i = 0; i < g_npc_fields.band_count; i++ )
    {
        const struct RSCache_RegisterField* field = &g_npc_fields.entries[i];

        if( field->text != RSCACHE_REGISTER_TEXT_PARAM ||
            !RSCache_PresenceHas(&record->present, i) )
            continue;
        if( field->wire == RSCACHE_REGISTER_WIRE_STRING || field->wire == RSCACHE_REGISTER_WIRE_LIST )
            continue;
        record_authored_param(def, field->name, record->values[i], where);
    }
}

/** Decode one npc band over `def` and finish what the bindings cannot. */
static int
npc_apply_band(
    struct ToriRSServerNpcDef* def,
    const uint8_t* band,
    uint32_t size,
    int id,
    const char* where)
{
    struct RSCache_BandRecord record;
    int patrol = RSCache_BandIndex(&g_npc_fields, "patrol");
    int forcemulti = RSCache_BandIndex(&g_npc_fields, "forcemulti");
    int ok = band_decode_whole("npc", &g_npc_fields, &record, def, band, size, id);

    if( ok )
    {
        npc_record_band_params(def, &record, where);
        /* Mirrored into the script-visible `forcemulti` param (combat.param) so
         * content's splash tests (`~npc_combat_multiway`) ask the same three legs
         * as ToriRSServer_CombatMultiway; undeclared, this records nothing. */
        if( forcemulti >= 0 && RSCache_PresenceHas(&record.present, forcemulti) )
            record_authored_param(def, "forcemulti", def->forcemulti, where);
        if( patrol >= 0 && RSCache_PresenceHas(&record.present, patrol) && record.lists[patrol] &&
            record.lists[patrol]->count > TORIRSSERVER_NPC_PATROL_MAX )
            CONTENT_ERROR("%s: a patrol of %d waypoints; the route holds %d\n", where,
                          record.lists[patrol]->count, TORIRSSERVER_NPC_PATROL_MAX);
    }
    RSCache_BandRecordFree(&record);
    return ok;
}

static void
npc_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerNpcDef* def;
    char where[96];

    g_npc_defs = grow(g_npc_defs, &g_npc_def_capacity, g_npc_def_count, sizeof(*g_npc_defs));
    assert(g_npc_def_count < g_npc_def_capacity);
    def = &g_npc_defs[g_npc_def_count++];
    npc_def_seed_from_cache(def, id);
    def->symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_NPC, id);
    snprintf(where, sizeof(where), "server/pack npc %d (%s)", id, def->symbol ? def->symbol : "?");
    if( !npc_apply_band(def, band, size, id, where) )
        (*failed)++;
}

static struct ToriRSServerLocDef*
loc_def_add(int loc_id)
{
    struct ToriRSServerLocDef* def;

    g_loc_defs = grow(g_loc_defs, &g_loc_def_capacity, g_loc_def_count, sizeof(*g_loc_defs));
    assert(g_loc_def_count < g_loc_def_capacity);
    def = &g_loc_defs[g_loc_def_count++];
    memset(def, 0, sizeof(*def));
    def->loc_id = loc_id;
    def->symbol = ToriRSServer_ContentSymbolName(TORIRSSERVER_PACK_LOC, loc_id);
    def->category = -1;
    def->next_loc_stage = -1;
    return def;
}

static void
loc_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerLocDef* def = loc_def_add(id);
    struct RSCache_BandRecord record;

    if( !band_decode_whole("loc", &g_loc_fields, &record, def, band, size, id) )
    {
        (*failed)++;
        RSCache_BandRecordFree(&record);
        return;
    }
    /*
     * Into the param table, so `loc_param(<name>)` answers what the band states.
     * Which param a field is, is the register's `param = <name>`; which number
     * that param is, is the param pack's — a script asking by name reaches the
     * row this writes.
     */
    for( int i = 0; i < g_loc_fields.band_count; i++ )
    {
        const struct RSCache_RegisterField* field = &g_loc_fields.entries[i];
        int param_id;

        if( !field->param_name[0] || !RSCache_PresenceHas(&record.present, i) )
            continue;
        param_id = ToriRSServer_ContentSymbol(TORIRSSERVER_PACK_PARAM, field->param_name);
        if( param_id < 0 )
        {
            CONTENT_ERROR("fields/loc.ini maps `%s` to param `%s`, which pack/param.pack does "
                          "not name\n",
                          field->name, field->param_name);
            continue;
        }
        ToriRSServer_LocInfoParamOverlay(id, param_id, record.values[i]);
    }
    RSCache_BandRecordFree(&record);
}

static void
obj_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerObjBand obj;
    struct RSCache_BandRecord record;

    memset(&obj, 0, sizeof(obj));
    obj.obj_id = id;
    if( !band_decode_whole("obj", &g_obj_fields, &record, &obj, band, size, id) )
        (*failed)++;
    RSCache_BandRecordFree(&record);
}

static void
dbtable_load_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    int* failed = (int*)context;
    struct ToriRSServerDbTable* table = (struct ToriRSServerDbTable*)ToriRSServer_DbTable(id);
    struct RSCache_BandRecord record;

    if( !table )
    {
        CONTENT_ERROR("server pack: dbtable %d has a band and no record\n", id);
        (*failed)++;
        return;
    }
    if( !band_decode_whole("dbtable", &g_dbtable_fields, &record, table, band, size, id) )
        (*failed)++;
    RSCache_BandRecordFree(&record);
}

static int
compare_loc_def(
    const void* a,
    const void* b)
{
    int left = ((const struct ToriRSServerLocDef*)a)->loc_id;
    int right = ((const struct ToriRSServerLocDef*)b)->loc_id;

    return left < right ? -1 : (left > right ? 1 : 0);
}

/*
 * The category half of a loc def. A loc's category is a client field and the
 * pack's record carries the merged one (`ToriRSServer_LocInfo`), so this is
 * a copy, not a second source: it is here because the def is what the door
 * validator and `ToriRSServer_LocCategoryMembers` walk. Appended unsorted,
 * sorted once below. Run over the banded defs, after ToriRSServer_LocInfoLoad;
 * returns how many defs took a category.
 */
static int
content_loc_categories_merge(void)
{
    int banded = g_loc_def_count;
    int categorised = 0;

    qsort(g_loc_defs, (size_t)g_loc_def_count, sizeof(*g_loc_defs), compare_loc_def);
    for( int i = 0; i < ToriRSServer_LocInfoCategoryCount(); i++ )
    {
        int loc_id;
        int category;
        struct ToriRSServerLocDef* def;

        ToriRSServer_LocInfoCategoryAt(i, &loc_id, &category);
        /* Searched over the banded prefix only: it is sorted, and the
         * category-only defs appended past it are not, until the sort
         * below. Each loc id appears once in the category table, so an
         * appended def is never looked for again. */
        {
            struct ToriRSServerLocDef key;

            key.loc_id = loc_id;
            def = banded > 0 ? (struct ToriRSServerLocDef*)bsearch(
                                   &key, g_loc_defs, (size_t)banded, sizeof(*g_loc_defs),
                                   compare_loc_def)
                             : NULL;
        }
        if( !def )
            def = loc_def_add(loc_id);
        def->category = category;
        categorised++;
    }
    qsort(g_loc_defs, (size_t)g_loc_def_count, sizeof(*g_loc_defs), compare_loc_def);
    return categorised;
}

/*
 * The ops the server answers for, from the pack's records. `ToriRSServer_SceneLocOp`
 * reads the scene's own cache record for anything not laid over it, so every op
 * the pack states is laid over: the pack is the source, and `op3=hidden` (which
 * no client cache states) is how a skilling loop resumes. Returns the op count.
 */
static int
content_loc_ops_overlay(void)
{
    int ops = 0;

    for( int i = 0; i < ToriRSServer_LocInfoOpCount(); i++ )
    {
        int loc_id = ToriRSServer_LocInfoOpLocAt(i);

        for( int op = 1; op <= 5; op++ )
        {
            const char* text = ToriRSServer_LocInfoOp(loc_id, op);

            if( !text )
                continue;
            ToriRSServer_SceneLocOpOverlay(loc_id, op, text);
            ops++;
        }
    }
    return ops;
}

int
ToriRSServer_ContentLoadPack(struct RSCache_ServerPack* pack)
{
    const int errors_before = g_errors;
    int npc_failed = 0;
    int loc_failed = 0;
    int npc_bands;
    int loc_bands;
    int obj_failed = 0;
    int obj_bands;
    int categorised = 0;
    int ops = 0;

    assert(pack);
    /* The registers ContentLoad read are the ones this pack's records were
     * written with: a server cache's sections need its own `fields`. */
    assert(g_band_sections == (ToriRSServer_ServPackCache(pack) != NULL));
    /* A register that disagrees with the bindings was a startup error at content
     * load (content_fields_check); a band read under no contract is not read. */
    if( g_band_register_problems )
    {
        fprintf(stderr, "torirsserver: server pack: refused — the field registers disagree with "
                        "this server's band bindings (see the content errors above)\n");
        return -1;
    }

    /* `[default]`: what every npc def starts from, and what an npc with no def
     * reads. Over the built-in numbers init_defaults left. */
    {
        void* owned = NULL;
        const uint8_t* band = NULL;
        uint32_t size = 0;

        if( !ToriRSServer_ServPackDefaults(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, &owned, &band, &size) )
            return -1;
        if( !npc_apply_band(&g_npc_default, band, size, -1, "server/pack npc [default]") )
        {
            RSCACHE_FREE(owned);
            return -1;
        }
        RSCACHE_FREE(owned);
    }

    npc_bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, npc_load_band,
                                              &npc_failed);
    if( npc_bands < 0 || npc_failed )
        return -1;
    /* The roster is complete and nothing appends after this point, so give back
     * the doubling headroom — the last grow leaves up to half the block empty.
     * Before any World spawn caches a `npc->def` pointer, or the realloc would
     * move the array out from under it. */
    if( g_npc_def_count > 0 )
    {
        g_npc_defs = ToriMem_Realloc(
            ToriMem_ServerContent(), g_npc_defs, (size_t)g_npc_def_count * sizeof(*g_npc_defs));
        assert(g_npc_defs);
        g_npc_def_capacity = g_npc_def_count;
    }

    loc_bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_LOCS, loc_load_band,
                                              &loc_failed);
    if( loc_bands < 0 || loc_failed )
        return -1;

    /* The db: tables and rows from their client records, then each table's
     * column names from its band. */
    {
        int db_failed = 0;

        if( ToriRSServer_DbLoadPack(pack) != 0 ||
            ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_DBTABLE,
                                          dbtable_load_band, &db_failed) < 0 ||
            db_failed )
            return -1;
    }

    /* obj: only the server's half (skill requirements); the record itself is
     * the pack's client record, decoded by ToriRSServer_ObjInfoLoad. */
    obj_bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_load_band,
                                              &obj_failed);
    if( obj_bands < 0 || obj_failed )
        return -1;

    categorised = content_loc_categories_merge();
    ops = content_loc_ops_overlay();

    fprintf(stderr,
            "torirsserver: server pack: %d npc defs from %d band(s) over the [default] band, %d loc "
            "defs (%d banded, %d categorised), %d loc op(s)%s\n",
            g_npc_def_count, npc_bands, g_loc_def_count, loc_bands, categorised, ops,
            g_errors != errors_before ? ", WITH ERRORS" : "");
    return g_errors != errors_before ? -1 : 0;
}

/* ------------------------------------------------------------------ */
/* Live reload of one config kind                                      */
/* ------------------------------------------------------------------ */

/*
 * docs/serverpack.md "The hot-reload contract", section 5: a changed server-pack
 * group replaces its kind's records at the tick boundary. Every reload below is
 * two passes over ONE open pack, held under its shared lock by the caller
 * (ToriRSServer_ServPackReloadGroups), so both passes read the same bytes:
 *
 *   1. check: every client record of the kind decodes with the client codec,
 *      every band decodes whole against this boot's register, and (npc) the
 *      `[default]` band does. Nothing is touched. A pack that fails here is
 *      refused and the running tables stay exactly as they were.
 *   2. replace: the same loaders the boot runs, each of which frees the old
 *      table first. Having passed 1 they cannot refuse the pack (an allocation
 *      failure asserts), so the world never sees half a kind.
 *
 * The whole kind is replaced, not the edited record's fields: the build's unit
 * is the type (cp_incremental.c), and so is this.
 */

struct ContentReloadCheck
{
    struct RSCache profile;
    int kind;
    const struct RSCache_Register* fields;
    int failed;
};

static void
content_reload_check_record(
    void* context,
    int id,
    const uint8_t* body,
    uint32_t size)
{
    struct ContentReloadCheck* check = (struct ContentReloadCheck*)context;

    assert(check);
    (void)id;
    if( size == 0 )
        return;
    if( check->kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
    {
        struct RSCache_Dat2ConfigLoc* loc =
            RSCache_Dat2ConfigLocNewDecodeProfile(&check->profile, (char*)body, (int)size);

        if( !loc )
            check->failed++;
        else
            RSCache_Dat2ConfigLocFree(loc);
    }
    else if( check->kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        struct RSCache_Dat2ConfigNpc* npc =
            RSCache_Dat2ConfigNpcNewDecodeProfile(&check->profile, (char*)body, (int)size);

        if( !npc )
            check->failed++;
        else
            RSCache_Dat2ConfigNpcFree(npc);
    }
    else
    {
        struct RSCache_Dat2ConfigObj* obj =
            RSCache_Dat2ConfigObjNewDecodeProfile(&check->profile, (char*)body, (int)size);

        assert(check->kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT);
        if( !obj )
            check->failed++;
        else
            RSCache_Dat2ConfigObjFree(obj);
    }
}

/* The structure only: RSCache_BandDecode applies no binding, so the check has
 * no side effect (the obj binding writes the requirement table). */
/* A band as the boot reads it, into `record` only: today's pack's band
 * format, or a server cache's server section (g_band_sections). The bytes
 * consumed, -1 when it does not decode. */
static int
content_band_decode_raw(
    const struct RSCache_Register* fields,
    struct RSCache_BandRecord* record,
    const uint8_t* band,
    uint32_t size)
{
    if( g_band_sections )
        return TorirsPack_SectionDecode(fields, record, band, size);
    return RSCache_BandDecode(fields, record, band, (int)size);
}

static void
content_reload_check_band(
    void* context,
    int id,
    const uint8_t* band,
    uint32_t size)
{
    struct ContentReloadCheck* check = (struct ContentReloadCheck*)context;
    struct RSCache_BandRecord record;

    assert(check);
    (void)id;
    RSCache_BandRecordReset(&record);
    if( content_band_decode_raw(check->fields, &record, band, size) != (int)size )
        check->failed++;
    RSCache_BandRecordFree(&record);
}

/* Pass 1. Returns 1 when the kind may be replaced; 0 with the reason. */
static int
content_reload_check(
    struct RSCache_ServerPack* pack,
    int kind,
    const struct RSCache_Register* fields,
    char* why,
    size_t why_size)
{
    struct ContentReloadCheck check;
    int records;
    int bands;

    assert(pack);
    assert(fields);
    assert(why);
    memset(&check, 0, sizeof(check));
    check.profile = ToriRSServer_PackProfile();
    check.kind = kind;
    check.fields = fields;
    if( g_band_register_problems )
    {
        snprintf(why, why_size, "the field registers disagree with this server's band bindings");
        return 0;
    }
    records = ToriRSServer_ServPackEachRecord(pack, kind, content_reload_check_record, &check);
    if( records <= 0 || check.failed > 0 )
    {
        snprintf(why, why_size, "%s", records < 0 ? "a record archive does not validate"
                                      : records == 0 ? "the pack holds no record of it"
                                                     : "a record does not decode");
        return 0;
    }
    bands = ToriRSServer_ServPackEachBand(pack, kind, content_reload_check_band, &check);
    if( bands < 0 || check.failed > 0 )
    {
        snprintf(why, why_size, "%s", bands < 0 ? "a band archive does not validate"
                                                : "a band does not decode against fields/");
        return 0;
    }
    if( kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
    {
        void* owned = NULL;
        const uint8_t* band = NULL;
        uint32_t size = 0;
        struct RSCache_BandRecord record;
        int whole;

        if( !ToriRSServer_ServPackDefaults(pack, kind, &owned, &band, &size) )
        {
            snprintf(why, why_size, "the pack holds no [default] band");
            return 0;
        }
        RSCache_BandRecordReset(&record);
        whole = content_band_decode_raw(fields, &record, band, size) == (int)size;
        RSCache_BandRecordFree(&record);
        RSCACHE_FREE(owned);
        if( !whole )
        {
            snprintf(why, why_size, "the [default] band does not decode against fields/");
            return 0;
        }
    }
    return 1;
}

int
ToriRSServer_ContentReloadCheck(
    struct RSCache_ServerPack* pack,
    int config_kind,
    char* why,
    size_t why_size)
{
    assert(pack);
    assert(why);
    why[0] = '\0';
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_LOCS )
        return content_reload_check(pack, config_kind, &g_loc_fields, why, why_size);
    if( config_kind == RSCACHE_DAT2_CONFIG_KIND_NPC )
        return content_reload_check(pack, config_kind, &g_npc_fields, why, why_size);
    assert(config_kind == RSCACHE_DAT2_CONFIG_KIND_OBJECT);
    return content_reload_check(pack, config_kind, &g_obj_fields, why, why_size);
}

int
ToriRSServer_ContentReloadLocs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size)
{
    int errors_before;
    int failed = 0;
    int bands;

    assert(pack);
    assert(why);
    why[0] = '\0';
    if( !content_reload_check(pack, RSCACHE_DAT2_CONFIG_KIND_LOCS, &g_loc_fields, why, why_size) )
        return 0;

    /* The records: names, footprints, categories, params, ops, and the scene's
     * raw client records (its decoded CLOCK ring goes with them -- no caller
     * keeps a decoded config across a tick, the ring evicts them anyway). */
    {
        int loaded = ToriRSServer_LocInfoLoad(pack);

        assert(loaded);
        ToriRSServer_SceneLocConfigsFree();
        loaded = ToriRSServer_SceneLocConfigsLoad(pack);
        assert(loaded >= 0);
        (void)loaded;
    }

    /* The bands: every loc def, then the categories and op overlays the boot
     * lays over them. Nothing keeps a ToriRSServerLocDef pointer: every reader
     * looks the def up by id (ToriRSServer_ContentLoc). */
    errors_before = g_errors;
    ToriMem_Free(ToriMem_ServerContent(), g_loc_defs);
    g_loc_defs = NULL;
    g_loc_def_count = g_loc_def_capacity = 0;
    bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_LOCS, loc_load_band,
                                          &failed);
    assert(bands >= 0);
    (void)bands;
    content_loc_categories_merge();
    ToriRSServer_SceneLocOpOverlayReset();
    content_loc_ops_overlay();
    if( g_errors != errors_before || failed )
        snprintf(why, why_size, "replaced WITH ERRORS (see the server log)");
    fprintf(stderr, "torirsserver: reload: loc records replaced (%d records, %d defs, %d with ops)%s\n",
            ToriRSServer_LocInfoCount(), g_loc_def_count, ToriRSServer_LocInfoOpCount(),
            why[0] ? ", WITH ERRORS" : "");
    return 1;
}

/* The npc def array a reload replaced, kept until the caller has re-pointed
 * every live npc's `def` (ToriRSServer_ContentNpcRetiredFree). */
static struct ToriRSServerNpcDef* g_npc_defs_retired;
static int g_npc_defs_retired_count;

int
ToriRSServer_ContentReloadNpcs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size)
{
    int errors_before;
    int failed = 0;
    int bands;

    assert(pack);
    assert(why);
    why[0] = '\0';
    /* A reload whose re-point pass did not run would leak the array before. */
    assert(!g_npc_defs_retired);
    if( !content_reload_check(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, &g_npc_fields, why, why_size) )
        return 0;

    /* The records (names, sizes, ops, transforms, params) first: a def is
     * seeded from its record (npc_def_seed_from_cache). */
    {
        int loaded = ToriRSServer_NpcInfoLoad(pack);

        assert(loaded);
        (void)loaded;
    }

    errors_before = g_errors;
    /* `[default]` in place: an npc with no def of its own points at it. */
    {
        void* owned = NULL;
        const uint8_t* band = NULL;
        uint32_t size = 0;
        int have;

        ToriMem_Free(ToriMem_ServerContent(), g_npc_default.params);
        ToriMem_Free(ToriMem_ServerContent(), g_npc_default.patrol);
        npc_def_builtin(&g_npc_default);
        have = ToriRSServer_ServPackDefaults(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, &owned, &band,
                                             &size);
        assert(have);
        (void)have;
        if( !npc_apply_band(&g_npc_default, band, size, -1, "server/pack npc [default]") )
            failed++;
        RSCACHE_FREE(owned);
    }

    /* The defs: a new array; the old one is retired, not freed, because live
     * npcs point into it until the caller's re-point pass. */
    g_npc_defs_retired = g_npc_defs;
    g_npc_defs_retired_count = g_npc_def_count;
    g_npc_defs = NULL;
    g_npc_def_count = g_npc_def_capacity = 0;
    bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_NPC, npc_load_band,
                                          &failed);
    assert(bands >= 0);
    (void)bands;
    if( g_npc_def_count > 0 )
    {
        g_npc_defs = ToriMem_Realloc(ToriMem_ServerContent(), g_npc_defs,
                                     (size_t)g_npc_def_count * sizeof(*g_npc_defs));
        assert(g_npc_defs);
        g_npc_def_capacity = g_npc_def_count;
    }
    if( g_errors != errors_before || failed )
        snprintf(why, why_size, "replaced WITH ERRORS (see the server log)");
    fprintf(stderr, "torirsserver: reload: npc records replaced (%d records, %d defs)%s\n",
            ToriRSServer_NpcInfoCount(), g_npc_def_count, why[0] ? ", WITH ERRORS" : "");
    return 1;
}

void
ToriRSServer_ContentNpcRetiredFree(void)
{
    for( int i = 0; i < g_npc_defs_retired_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), g_npc_defs_retired[i].params);
        ToriMem_Free(ToriMem_ServerContent(), g_npc_defs_retired[i].patrol);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_npc_defs_retired);
    g_npc_defs_retired = NULL;
    g_npc_defs_retired_count = 0;
}

int
ToriRSServer_ContentReloadObjs(
    struct RSCache_ServerPack* pack,
    char* why,
    size_t why_size)
{
    int errors_before;
    int failed = 0;
    int bands;

    assert(pack);
    assert(why);
    why[0] = '\0';
    if( !content_reload_check(pack, RSCACHE_DAT2_CONFIG_KIND_OBJECT, &g_obj_fields, why, why_size) )
        return 0;

    /* The records, then the bands' requirement rows over them (the table the
     * free empties). Objs are ids everywhere the world keeps one (inventories,
     * ground stacks, worn slots). */
    ToriRSServer_ObjInfoFree();
    {
        int loaded = ToriRSServer_ObjInfoLoad(pack);

        assert(loaded > 0);
        (void)loaded;
    }
    errors_before = g_errors;
    bands = ToriRSServer_ServPackEachBand(pack, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj_load_band,
                                          &failed);
    assert(bands >= 0);
    (void)bands;
    if( g_errors != errors_before || failed )
        snprintf(why, why_size, "replaced WITH ERRORS (see the server log)");
    fprintf(stderr, "torirsserver: reload: obj records replaced (%d records)%s\n",
            ToriRSServer_ObjInfoCount(), why[0] ? ", WITH ERRORS" : "");
    return 1;
}

void
ToriRSServer_ContentFree(void)
{
    free(g_engine_aliases);
    g_engine_aliases = NULL;
    g_engine_alias_count = 0;
    ToriRSServer_ParamTableFree(&g_struct_overlay);
    renames_free();
    save_old_ids_free();
    for( int kind = 0; kind < TORIRSSERVER_PACK_COUNT; kind++ )
    {
        pack_names_free(&g_packs[kind]);
        ToriMem_Free(ToriMem_ServerContent(), g_packs[kind].entries);
        ToriMem_Free(ToriMem_ServerContent(), g_packs[kind].by_name);
        ToriMem_Free(ToriMem_ServerContent(), g_packs[kind].by_id);
        ToriMem_Free(ToriMem_ServerContent(), g_packs[kind].by_base);
        g_packs[kind].entries = NULL;
        g_packs[kind].by_name = NULL;
        g_packs[kind].by_id = NULL;
        g_packs[kind].by_base = NULL;
        g_packs[kind].base_count = 0;
        g_packs[kind].count = 0;
        g_packs[kind].capacity = 0;
    }
    for( int i = 0; i < g_npc_def_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), g_npc_defs[i].params);
        ToriMem_Free(ToriMem_ServerContent(), g_npc_defs[i].patrol);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_npc_defs);
    g_npc_defs = NULL;
    g_npc_def_count = g_npc_def_capacity = 0;
    ToriRSServer_ContentNpcRetiredFree();
    ToriMem_Free(ToriMem_ServerContent(), g_npc_default.params);
    g_npc_default.params = NULL;
    g_npc_default.param_count = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_npc_default.patrol);
    g_npc_default.patrol = NULL;
    g_npc_default.patrol_count = 0;
    ToriRSServer_SceneLocOpOverlayReset();
    ToriMem_Free(ToriMem_ServerContent(), g_loc_defs);
    g_loc_defs = NULL;
    g_loc_def_count = g_loc_def_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_varp_defs);
    g_varp_defs = NULL;
    g_varp_def_count = g_varp_def_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_multiway);
    g_multiway = NULL;
    g_multiway_count = g_multiway_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_singleway_squares);
    g_singleway_squares = NULL;
    g_singleway_square_count = g_singleway_square_capacity = 0;
    for( int i = 0; i < g_enum_def_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), (void*)g_enum_defs[i].symbol);
        if( g_enum_defs[i].default_text &&
            strcmp(g_enum_defs[i].default_text, "null") != 0 )
            ToriMem_Free(ToriMem_ServerContent(), (void*)g_enum_defs[i].default_text);
        for( int j = 0; j < g_enum_defs[i].count; j++ )
            ToriMem_Free(ToriMem_ServerContent(), (void*)g_enum_defs[i].values[j].text);
        ToriMem_Free(ToriMem_ServerContent(), g_enum_defs[i].values);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_enum_defs);
    g_enum_defs = NULL;
    g_enum_def_count = g_enum_def_capacity = 0;
    ContentNameIndex_Free(&g_enum_index);
    g_enum_indexed = 0;
    for( int i = 0; i < g_constant_count; i++ )
    {
        ToriMem_Free(ToriMem_ServerContent(), g_constants[i].name);
        ToriMem_Free(ToriMem_ServerContent(), g_constants[i].text);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_constants);
    g_constants = NULL;
    g_constant_count = g_constant_capacity = 0;
    ContentNameIndex_Free(&g_constant_index);
    ToriMem_Free(ToriMem_ServerContent(), g_param_types);
    g_param_types = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_param_defaults);
    g_param_defaults = NULL;
    g_param_type_count = 0;
    memset(&g_param_slots, 0, sizeof(g_param_slots));
    ToriMem_Free(ToriMem_ServerContent(), g_idk_bodypart);
    g_idk_bodypart = NULL;
    g_idk_count = 0;
    memset(&g_idk_slots, 0, sizeof(g_idk_slots));

    ToriMem_Free(ToriMem_ServerContent(), g_npc_spawns);
    g_npc_spawns = NULL;
    g_npc_spawn_count = g_npc_spawn_capacity = 0;
    ToriMem_Free(ToriMem_ServerContent(), g_obj_spawns);
    g_obj_spawns = NULL;
    for( int f = 0; f < g_spawn_file_count; f++ )
        spawn_file_rows_clear(&g_spawn_files[f]);
    ToriMem_Free(ToriMem_ServerContent(), g_spawn_files);
    g_spawn_files = NULL;
    g_spawn_file_count = 0;
    g_spawn_file_capacity = 0;
    g_obj_spawn_count = g_obj_spawn_capacity = 0;
    g_spawns_from_cache = 0;
    g_spawns_refused = 0;
    g_errors = 0;
}
