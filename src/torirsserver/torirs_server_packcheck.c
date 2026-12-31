#include "mem/torirs_mem.h"
#include "mem/torimem_rscache.h"
#include "torirs_server_packcheck.h"

#include "rscache_nameids.h"
#include "rscache_packsources.h"
#include "rscache_serverpack.h"
#include "ssc_hash.h"
#include "torirs_pack_inputs.h"
#include "torirs_server_boot.h"
#include "torirs_server_content.h"
#include "torirs_server_servcache.h"

#include <assert.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/file.h>
#include <unistd.h>
#endif

enum
{
    PACKCHECK_SHOWN = 20,
};


static char*
read_whole(const char* path, size_t* out_length)
{
    FILE* file = fopen(path, "rb");
    char* data;
    long size;

    *out_length = 0;
    if( !file )
        return NULL;
    if( fseek(file, 0, SEEK_END) != 0 || (size = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0 )
    {
        fclose(file);
        return NULL;
    }
    data = (char*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);
    assert(data);
    if( size > 0 && fread(data, 1, (size_t)size, file) != (size_t)size )
    {
        ToriMem_Free(ToriMem_ServerContent(), data);
        fclose(file);
        return NULL;
    }
    data[size] = '\0';
    fclose(file);
    *out_length = (size_t)size;
    return data;
}

struct Entry
{
    const char* rel;
    long long size;
    long long mtime;
    unsigned long long hash;
};

struct Check
{
    const char* label;
    const char* content_dir;
    /* The world's pack folder (pack/<world>/), whose lists name every source
     * of a script pack; empty for a server pack's own manifest. */
    char lists_dir[1200];
    struct Entry* entries;
    int count;
    int capacity;
    /* rel -> entry index, for "is this file one the build saw?" */
    int32_t* slots;
    uint32_t slot_capacity;
    int stale;
    int server_pack;
    /* The server cache's stored copy of sscompile's manifest
     * (TORIRS_SCRIPT_PACK_STORED_HEADER): no mtimes, which `stat` supplies. */
    int stored;
    /* inputs.stat, when the check is a server cache's; NULL for a pack's own
     * manifest, whose lines carry their mtimes. */
    struct TorirsPackInputsStat* stat;
    /* The paths reported so far, when more than one manifest feeds one banner
     * (ToriRSServer_ServCacheInputsCheck: a name table both the cache's own
     * manifest and sscompile's list is one stale file, said once). Open
     * addressing over copies; NULL until the first report. */
    int dedupe;
    char** reported;
    uint32_t reported_capacity;
    uint32_t reported_count;
};

static uint32_t
rel_hash(const char* rel)
{
    uint32_t h = 2166136261u;

    for( ; *rel; rel++ )
        h = (h ^ (uint8_t)*rel) * 16777619u;
    return h;
}

static int
known(const struct Check* check, const char* rel)
{
    uint32_t slot = rel_hash(rel) & (check->slot_capacity - 1);

    while( check->slots[slot] >= 0 )
    {
        if( strcmp(check->entries[check->slots[slot]].rel, rel) == 0 )
            return 1;
        slot = (slot + 1) & (check->slot_capacity - 1);
    }
    return 0;
}

/** Which unit of the server pack a file feeds, for the report. */
static void
server_unit_of(const char* rel, char* out, size_t capacity)
{
    const char* base = strrchr(rel, '/');
    const char* dot;

    base = base ? base + 1 : rel;
    dot = strrchr(base, '.');
    if( dot && strcmp(dot, ".constant") == 0 )
        snprintf(out, capacity, "the types that read it");
    else if( dot && strcmp(dot, ".pack") == 0 )
        /* A world's id table, `pack/<world>/<type>.pack`, or an index's. */
        snprintf(out, capacity, "%.*s (names)", (int)(dot - base), base);
    else if( dot && strcmp(dot, ".compack") != 0 && strncmp(rel, "fields/", 7) != 0 &&
             strcmp(base, "meta.ini") != 0 && strcmp(base, "content.ini") != 0 )
        snprintf(out, capacity, "%s", dot + 1);
    else
        snprintf(out, capacity, "every type");
}

/* 1 the first time `rel` is reported in this check; 0 after. */
static int
first_report(struct Check* check, const char* rel)
{
    uint32_t slot;

    if( (check->reported_count + 1) * 2 > check->reported_capacity )
    {
        uint32_t capacity = check->reported_capacity ? check->reported_capacity * 2 : 64;
        char** grown =
            (char**)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)capacity * sizeof(char*));

        assert(grown);
        memset(grown, 0, (size_t)capacity * sizeof(char*));
        for( uint32_t i = 0; i < check->reported_capacity; i++ )
        {
            char* old = check->reported[i];

            if( !old )
                continue;
            slot = rel_hash(old) & (capacity - 1);
            while( grown[slot] )
                slot = (slot + 1) & (capacity - 1);
            grown[slot] = old;
        }
        ToriMem_Free(ToriMem_ServerContent(), check->reported);
        check->reported = grown;
        check->reported_capacity = capacity;
    }
    slot = rel_hash(rel) & (check->reported_capacity - 1);
    while( check->reported[slot] )
    {
        if( strcmp(check->reported[slot], rel) == 0 )
            return 0;
        slot = (slot + 1) & (check->reported_capacity - 1);
    }
    {
        size_t length = strlen(rel);
        char* copy = (char*)ToriMem_Alloc(ToriMem_ServerContent(), length + 1);

        assert(copy);
        memcpy(copy, rel, length + 1);
        check->reported[slot] = copy;
        check->reported_count++;
    }
    return 1;
}

static void
reported_free(struct Check* check)
{
    for( uint32_t i = 0; i < check->reported_capacity; i++ )
        ToriMem_Free(ToriMem_ServerContent(), check->reported[i]);
    ToriMem_Free(ToriMem_ServerContent(), check->reported);
    check->reported = NULL;
    check->reported_capacity = 0;
    check->reported_count = 0;
}

static void
report(struct Check* check, const char* what, const char* rel)
{
    if( check->dedupe && !first_report(check, rel) )
        return;
    if( check->stale == 0 )
    {
        fprintf(stderr,
                "torirsserver: ------------------------------------------------------------\n"
                "torirsserver: the %s was built before these change(s) to its sources:\n",
                check->label);
    }
    check->stale++;
    if( check->stale > PACKCHECK_SHOWN )
        return;
    if( check->server_pack )
    {
        char unit[128];

        server_unit_of(rel, unit, sizeof(unit));
        fprintf(stderr, "torirsserver:   %-8s %s  [%s]\n", what, rel, unit);
    }
    else
    {
        fprintf(stderr, "torirsserver:   %-8s %s\n", what, rel);
    }
}

static void
check_entry(struct Check* check, const struct Entry* entry)
{
    char path[2048];
    struct stat info;

    if( entry->rel[0] == '/' )
        snprintf(path, sizeof(path), "%s", entry->rel);
    else
        snprintf(path, sizeof(path), "%s/%s", check->content_dir, entry->rel);
    if( stat(path, &info) != 0 )
    {
        report(check, "removed", entry->rel);
        return;
    }
    if( check->stat )
        check->stat->checked++;
    /* The builders' mtime, at full resolution (TorirsPackInputs_FileMtime). */
    if( (long long)info.st_size == entry->size &&
        TorirsPackInputs_FileMtime(path, &info) == entry->mtime )
        return;
    if( check->stat && (long long)info.st_size == entry->size )
    {
        check->stat->hashed++;
        check->stat->hashed_bytes += entry->size;
    }
    {
        size_t length;
        char* data = read_whole(path, &length);
        uint64_t hash = data ? ssc_hash_bytes(data, length, SSC_HASH_SEED) : 0;

        ToriMem_Free(ToriMem_ServerContent(), data);
        /* Touched, not changed: the same bytes the build compiled. */
        if( data && hash == entry->hash )
            return;
    }
    report(check, "edited", entry->rel);
}

/*
 * The files the world's lists name that the build never saw: new since it.
 * The script list (script.packsources: the .rs2 and .constant files) and the
 * record lists sscompile reads beside it, in the world's pack folder. The
 * lists decide; nothing is walked. A list that does not read is said, and
 * the check goes on without it.
 */
static void
report_listed_new(struct Check* check)
{
    static const char* const script_tails[] = { ".rs2", ".constant" };
    static const char* const dbtable_tails[] = { ".dbtable" };
    static const char* const varp_tails[] = { ".varp" };
    static const char* const varbit_tails[] = { ".varbit" };
    static const struct
    {
        const char* name;
        const char* const* tails;
        int tail_count;
    } k_lists[] = {
        { "script.packsources", script_tails, 2 },
        { "dbtable.packsources", dbtable_tails, 1 },
        { "varp.packsources", varp_tails, 1 },
        { "varbit.packsources", varbit_tails, 1 },
    };

    if( !check->lists_dir[0] )
    {
        fprintf(stderr, "torirsserver: the %s's world is not known: a source its lists add "
                        "cannot be told\n",
                check->label);
        return;
    }
    for( size_t l = 0; l < sizeof(k_lists) / sizeof(k_lists[0]); l++ )
    {
        struct RSCache_PackSources sources;
        char list[1400];
        char why[1600];

        snprintf(list, sizeof(list), "%s/%s", check->lists_dir, k_lists[l].name);
        if( !RSCache_PackSourcesRead(list, k_lists[l].tails, k_lists[l].tail_count, &sources, why,
                                     sizeof(why)) )
        {
            fprintf(stderr, "torirsserver: the %s's sources: %s\n", check->label, why);
            continue;
        }
        for( int i = 0; i < sources.count; i++ )
        {
            if( !known(check, sources.paths[i]) )
                report(check, "new", sources.paths[i]);
        }
        RSCache_PackSourcesFree(&sources);
    }
}

/*
 * One manifest's text (modified in place: it is tokenised) into `check`, which
 * keeps counting across calls: every entry checked, then the files the build
 * never saw. The banner's first line is printed by report(); the footer is the
 * caller's.
 */
static void
check_manifest_text(
    struct Check* check,
    char* text)
{
    char* line;
    const char* content_dir = check->content_dir;

    check->entries = NULL;
    check->count = 0;
    check->capacity = 0;
    check->server_pack = strncmp(text, "torirs-server-pack ", 19) == 0;
    check->stored = strncmp(text, TORIRS_SCRIPT_PACK_STORED_HEADER "\n",
                            strlen(TORIRS_SCRIPT_PACK_STORED_HEADER) + 1) == 0;
    for( line = strtok(text, "\n"); line; line = strtok(NULL, "\n") )
    {
        struct Entry entry;
        char* rel = NULL;
        int fields = 0;

        /* `input <size> <mtime> <hash> <rel>` in both manifests, and the script
         * pack's `unit` line, which adds a revision before the path. */
        memset(&entry, 0, sizeof(entry));
        if( check->stored && (strncmp(line, "input ", 6) == 0 || strncmp(line, "unit ", 5) == 0) )
        {
            /* `<kind> <size> <hash> <rel>`; the mtime is inputs.stat's, and
             * -1 (no file has it) where that does not vouch. */
            int skip = line[0] == 'i' ? 6 : 5;
            int at = 0;

            fields = sscanf(line + skip, "%lld %llx %n", &entry.size, &entry.hash, &at);
            rel = fields == 2 ? line + skip + at : NULL;
            entry.mtime = -1;
            if( rel && *rel )
            {
                assert(check->stat);
                TorirsPackInputsStat_Hint(check->stat, rel, entry.size, &entry.mtime);
            }
        }
        else if( strncmp(line, "input ", 6) == 0 )
        {
            int at = 0;

            fields = sscanf(line + 6, "%lld %lld %llx %n", &entry.size, &entry.mtime, &entry.hash,
                            &at);
            rel = fields == 3 ? line + 6 + at : NULL;
        }
        else if( !check->server_pack && strncmp(line, "unit ", 5) == 0 )
        {
            unsigned rev;
            int at = 0;

            fields = sscanf(line + 5, "%lld %lld %llx %u %n", &entry.size, &entry.mtime,
                            &entry.hash, &rev, &at);
            rel = fields == 4 ? line + 5 + at : NULL;
        }
        if( !rel || !*rel )
            continue;
        entry.rel = rel;
        if( check->count == check->capacity )
        {
            check->capacity = check->capacity ? check->capacity * 2 : 4096;
            check->entries = (struct Entry*)ToriMem_Realloc(
                ToriMem_ServerContent(),
                check->entries,
                (size_t)check->capacity * sizeof(*check->entries));
            assert(check->entries);
        }
        check->entries[check->count++] = entry;
    }

    check->slot_capacity = 1024;
    while( check->slot_capacity < (uint32_t)check->count * 2 + 16 )
        check->slot_capacity *= 2;
    check->slots =
        (int32_t*)ToriMem_Alloc(ToriMem_ServerContent(), check->slot_capacity * sizeof(int32_t));
    assert(check->slots);
    memset(check->slots, -1, check->slot_capacity * sizeof(int32_t));
    for( int i = 0; i < check->count; i++ )
    {
        uint32_t slot = rel_hash(check->entries[i].rel) & (check->slot_capacity - 1);

        while( check->slots[slot] >= 0 )
            slot = (slot + 1) & (check->slot_capacity - 1);
        check->slots[slot] = i;
    }

    for( int i = 0; i < check->count; i++ )
        check_entry(check, &check->entries[i]);
    if( check->server_pack )
    {
        char** inputs = NULL;
        int input_count = RSCache_ServerPackInputs(content_dir, &inputs);

        for( int i = 0; i < input_count; i++ )
        {
            if( !known(check, inputs[i]) )
                report(check, "new", inputs[i]);
            RSCACHE_FREE(inputs[i]); /* RSCache_ServerPackInputs' */
        }
        RSCACHE_FREE(inputs);
    }
    else
        report_listed_new(check);
    ToriMem_Free(ToriMem_ServerContent(), check->slots);
    ToriMem_Free(ToriMem_ServerContent(), check->entries);
    check->slots = NULL;
    check->entries = NULL;
    check->count = 0;
    check->capacity = 0;
}

int
ToriRSServer_PackCheck(
    const char* label,
    const char* pack_dir,
    const char* content_dir)
{
    char path[1200];
    size_t length;
    char* text;
    struct Check check;

    assert(label);
    assert(pack_dir);
    assert(content_dir);
    snprintf(path, sizeof(path), "%s/pack.manifest", pack_dir);
    text = read_whole(path, &length);
    if( !text )
        return TORIRSSERVER_PACKCHECK_NO_MANIFEST;

    memset(&check, 0, sizeof(check));
    check.label = label;
    check.content_dir = content_dir;
    {
        /* A script pack is the boot world's: its lists are in the folder of
         * that world's pack revconfig. */
        char revconfig[1200];
        char* slash;

        if( ToriRSServer_BootWorldRevconfig(content_dir, revconfig, sizeof(revconfig)) &&
            (slash = strrchr(revconfig, '/')) != NULL )
            snprintf(check.lists_dir, sizeof(check.lists_dir), "%.*s", (int)(slash - revconfig),
                     revconfig);
    }
    check_manifest_text(&check, text);

    if( check.stale )
    {
        if( check.stale > PACKCHECK_SHOWN )
            fprintf(stderr, "torirsserver:   ... and %d more\n", check.stale - PACKCHECK_SHOWN);
        fprintf(stderr,
                "torirsserver: %d stale; the pack at %s runs as it was built.\n"
                "torirsserver: Rebuild (incremental, seconds): make -C src torirsserver-packs\n"
                "torirsserver: Why is a file stale?  sscompile ... --explain <file>\n"
                "torirsserver: TORIRSSERVER_STALE=refuse makes this a refusal.\n"
                "torirsserver: ------------------------------------------------------------\n",
                check.stale, pack_dir);
    }
    ToriMem_Free(ToriMem_ServerContent(), text);
    return check.stale;
}

/* The sum of RSCache_NameIdMix over the server-only names of `kind` this
 * server has, up to id `last`. */
static uint64_t
loaded_ids_sum(
    enum ToriRSServerPackKind kind,
    const char* ns,
    uint32_t last)
{
    uint64_t sum = 0;

    for( uint32_t id = RSCache_ServerOnlyIdBase(ns); id <= last; id++ )
    {
        const char* name = ToriRSServer_ContentSymbolName(kind, (int)id);

        if( name && name[0] )
            sum += RSCache_NameIdMix(name, id);
    }
    return sum;
}

int
ToriRSServer_PackIdsCheck(
    const char* label,
    const char* pack_dir)
{
    char path[1200];
    size_t length;
    char* text;
    int rows = 0;
    int moved = 0;

    assert(label);
    assert(pack_dir);
    snprintf(path, sizeof(path), "%s/pack.manifest", pack_dir);
    text = read_whole(path, &length);
    if( !text )
        return 1;
    for( char* line = strtok(text, "\n"); line; line = strtok(NULL, "\n") )
    {
        char ns[64];
        unsigned last;
        unsigned long long sum;
        int at = 0;

        if( sscanf(line, "ids %63s %u %llx %n", ns, &last, &sum, &at) != 3 || at <= 0 )
            continue;
        rows++;
        for( int k = 0; k < TORIRSSERVER_PACK_COUNT; k++ )
        {
            if( strcmp(ToriRSServer_ContentPackName((enum ToriRSServerPackKind)k), ns) != 0 )
                continue;
            if( loaded_ids_sum((enum ToriRSServerPackKind)k, ns, last) == sum )
                continue;
            if( moved++ == 0 )
                fprintf(stderr,
                        "torirsserver: ------------------------------------------------------------\n"
                        "torirsserver: the %s at %s was built with other ids than this server has:\n",
                        label, pack_dir);
            fprintf(stderr, "torirsserver:   %s: a name of ours left it, moved or changed since\n",
                    line + at);
        }
    }
    ToriMem_Free(ToriMem_ServerContent(), text);
    if( moved )
        fprintf(stderr,
                "torirsserver: REFUSED: its ids mean something else here, and players' saves are "
                "written by them.\n"
                "torirsserver: Rebuild (incremental, seconds): make -C src torirsserver-packs\n"
                "torirsserver: ------------------------------------------------------------\n");
    else if( !rows )
        fprintf(stderr,
                "torirsserver: the %s at %s does not say which ids it was built with; rebuild it "
                "to have them checked\n",
                label, pack_dir);
    return moved == 0;
}

/* TorirsPackInputs_Check's report, into the banner. */
static void
inputs_report(
    void* user,
    const char* what,
    const char* path)
{
    report((struct Check*)user, what, path);
}

int
ToriRSServer_ServCacheInputsCheck(
    const struct ToriRSServerCache* cache,
    const char* content_dir)
{
    struct Check check;
    char why[256] = "";
    int manifest;
    int scripts;
    int differences;
    struct TorirsPackInputsStat stat;
    struct timespec started;
    struct timespec ended;
    long long elapsed_ms;

    assert(cache);
    assert(content_dir);
    /* A generation never changes once published: its number is a complete
     * stamp, and the store's verifier, not a walk of the inputs, checks it
     * against its content (src/devstore/devstore.h). */
    if( cache->generation )
    {
        fprintf(stderr, "torirsserver: server cache %s is generation %u of a development store: fresh as "
                        "published (its verifier checks it)\n",
                cache->dir, (unsigned)cache->generation);
        return 0;
    }
    manifest = TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_MANIFEST);
    scripts = TorirsPack_GroupFilesFind(&cache->inputs, TORIRSPACK_INPUTS_FILE_SCRIPTS);
    if( manifest < 0 || (cache->has_scripts && scripts < 0) )
    {
        fprintf(stderr,
                "torirsserver: the server cache %s's `%s` group has no %s: whether the cache "
                "is fresh against %s cannot be told\n",
                cache->dir, TORIRSPACK_GROUP_INPUTS,
                manifest < 0 ? "input manifest (file 0)" : "script manifest (file 1)",
                content_dir);
        return -1;
    }

    memset(&check, 0, sizeof(check));
    check.label = "server cache";
    check.content_dir = content_dir;
    check.dedupe = 1;
    {
        /* The scripts are the cache's world's: its lists are pack/<world>/. */
        char world[64];

        if( ToriRSServer_ServCacheWorld(cache, world, sizeof(world)) )
            snprintf(check.lists_dir, sizeof(check.lists_dir), "%s/pack/%s", content_dir, world);
    }
    TorirsPackInputsStat_Load(&stat, cache->dir);
    check.stat = &stat;
    clock_gettime(CLOCK_MONOTONIC, &started);
    /* The records, name tables, layout, spawns and the scripts' blobs. */
    differences = TorirsPackInputs_Check((const char*)cache->inputs.data[manifest],
                                         cache->inputs.sizes[manifest], content_dir, &stat,
                                         inputs_report, &check, why, sizeof(why));
    if( differences < 0 )
    {
        fprintf(stderr, "torirsserver: the server cache %s's input manifest does not read: %s\n",
                cache->dir, why);
        TorirsPackInputsStat_Free(&stat);
        return -1;
    }
    /* The script sources, against sscompile's own manifest of the compile the
     * cache's scripts came from: the check today's script pack gets. */
    if( scripts >= 0 )
    {
        uint32_t size = cache->inputs.sizes[scripts];
        char* text = (char*)ToriMem_Alloc(ToriMem_ServerContent(), (size_t)size + 1);

        assert(text);
        memcpy(text, cache->inputs.data[scripts], size);
        text[size] = '\0';
        check_manifest_text(&check, text);
        ToriMem_Free(ToriMem_ServerContent(), text);
    }
    reported_free(&check);
    clock_gettime(CLOCK_MONOTONIC, &ended);
    elapsed_ms = (long long)(ended.tv_sec - started.tv_sec) * 1000 +
                 (ended.tv_nsec - started.tv_nsec) / 1000000;
    /* The mtimes are a hint the cache's bytes do not carry (inputs.stat):
     * when they are missing or no longer hold, the check reads the files,
     * and says so rather than being slow without a word. */
    if( !stat.present )
        fprintf(stderr,
                "torirsserver: the server cache %s has %s: every input was hashed (%d files, "
                "%lld MB, %lld ms)\n",
                cache->dir, stat.why, stat.hashed, stat.hashed_bytes / 1000000, elapsed_ms);
    else if( stat.hashed > 0 )
        fprintf(stderr,
                "torirsserver: the server cache %s's %s no longer vouches for %d of %d inputs "
                "(their mtimes moved): those were hashed (%lld MB, %lld ms)\n",
                cache->dir, TORIRS_PACK_INPUTS_STAT_FILE, stat.hashed, stat.checked,
                stat.hashed_bytes / 1000000, elapsed_ms);
    else
        fprintf(stderr,
                "torirsserver: the server cache %s's %s vouches for all %d inputs (%lld ms)\n",
                cache->dir, TORIRS_PACK_INPUTS_STAT_FILE, stat.checked, elapsed_ms);
    TorirsPackInputsStat_Free(&stat);

    if( check.stale )
    {
        if( check.stale > PACKCHECK_SHOWN )
            fprintf(stderr, "torirsserver:   ... and %d more\n", check.stale - PACKCHECK_SHOWN);
        fprintf(stderr,
                "torirsserver: %d stale; the server cache at %s runs as it was built.\n"
                "torirsserver: Rebuild: compile the scripts (sscompile), then `torirspack build` "
                "into a fresh directory\n"
                "torirsserver: TORIRSSERVER_STALE=refuse makes this a refusal.\n"
                "torirsserver: ------------------------------------------------------------\n",
                check.stale, cache->dir);
    }
    else
        fprintf(stderr,
                "torirsserver: the server cache %s is fresh against %s: no input it was built "
                "from has changed, none is gone and none is new%s\n",
                cache->dir, content_dir,
                scripts >= 0 ? " (records, layout, spawns, blobs and script sources)" : "");
    return check.stale;
}

int
ToriRSServer_PackStaleRefuses(void)
{
    const char* policy = getenv("TORIRSSERVER_STALE");

    return policy && strcmp(policy, "refuse") == 0;
}
