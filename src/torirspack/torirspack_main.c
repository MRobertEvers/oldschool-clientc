/*
 * torirspack: the game server's packer (docs/PACK_REVCONFIG.md).
 *
 *   torirspack check  <pack_revconfig> [--state FILE]
 *       Load the layout with this server's id policy, read the carried lines,
 *       check pinned client ids against the client's field widths. Prints
 *       every error and, per config type, its records by class.
 *
 *   torirspack client <pack_revconfig> --out DIR [--base DIR] [--rev NAME]
 *                     [--state FILE]
 *       The same load, then the client output written in this process by
 *       cachepack's source (cp_revconfig.c) through RSCache_PackBuild: one
 *       load, one policy and one build state for every output. `--state`
 *       reads the previous build state when the file exists and writes the
 *       new one after a build.
 *
 *   torirspack server <pack_revconfig> --out DIR [--client DIR] [--rev NAME]
 *                     [--base DIR] [--state FILE]
 *       The server output (torirspack_server.h): config records in two
 *       sections, the client-id lists, the registers, the server-only name
 *       tables, the scripts (when the layout's `[sources] scripts` names
 *       sscompile's output) and the stamp, through RSCache_PackBuild. The stamp's master CRC is that of
 *       the client cache `--client` names; without one it is 0 and matches
 *       no client cache.
 *
 *   torirspack build <pack_revconfig> --client-out DIR --server-out DIR
 *                    [--base DIR | --exact] [--rev NAME] [--state FILE]
 *       `--exact`: the client output is the revision's own cache. No base is
 *       read: the build starts from an empty stand-in and cachepack's exact
 *       finish re-states every group and reference table from the statements
 *       beside the pack revconfig (pack/<rev>/<stem>.groups, ...); the stamp's
 *       master CRC is read back from the finished cache on disk.
 *       Both outputs from one load, one policy and one build state, stamped
 *       alike: the layout hash, the client output's master-index CRC and the
 *       wide set; the server cache holds it in its `stamp` group, the client
 *       cache beside its files as pack.stamp.
 *
 *   `--scripts-dir DIR` (any command that loads a layout): sscompile's
 *   output is read from DIR instead of the `[sources] scripts` directory the
 *   layout states (RSCache_PackRevLoadOptions.scripts_dir). The editor
 *   compiles a world's scripts into its session folder, so the content tree
 *   holds no build output while its committed layout keeps naming
 *   server/scripts/build_<world>.
 *
 *   `client`, `server` and `build` replace each output directory whole
 *   (torirs_pack_lock.h, ToriRSServer_PackStage*): the outputs are written
 *   into staging directories beside the targets, `.<name>.pack-tmp.<pid>`,
 *   and only when every output was written are they swapped into place, all
 *   together, under the targets' build locks `<dir>/.pack.lock` taken
 *   exclusive (server before client). A server reading a directory
 *   (TORIRSSERVER_SERVER_CACHE) holds its lock shared, so it sees the old
 *   pair or the new pair, never half of one; a failed or interrupted build
 *   leaves the old caches untouched, and what an interrupted one left beside
 *   them is removed by the next build. On Windows (no rename of a directory
 *   with open files) the outputs are written in place and a directory that
 *   already holds a cache is refused, as before.
 *
 *   torirspack stamp-check <client cache dir> <server cache dir>
 *       Exit 0 when the two belong to one build: the stamps match and the
 *       client cache's own master index is the one stamped. 1 otherwise.
 *
 *   torirspack dump-reads <state>.reads
 *       What a build noted it read (cachepack/cp_prevbuild.h), as text: one
 *       unit a line, one read a line under it. The file is binary.
 *
 *   torirspack compare-server <today's server pack dir> <server cache dir>
 *                             --content DIR
 *       The phase 5 gate: every record, `[default]`, client-id set and name
 *       table of today's server pack (cachepack pack --server-only) against
 *       the server cache (torirspack_compare.c). Exit 0 when nothing differs.
 *       The new side is read with the registers the cache carries (`fields`).
 *
 *   torirspack compare-scripts <sscompile output dir> <server cache dir>
 *       The scripts gate: script.dat / script.idx / script.dbg against the
 *       server cache's scripts index and `scripts` group. Exit 0 when nothing
 *       differs.
 *
 *   torirspack compare-spawns <pack_revconfig> <server cache dir>
 *       The map spawns gate: the layout's `.spawn` composition read again
 *       through the server's parser (torirspack_mapspawns.h) against the
 *       server cache's mapspawns index: every npc and obj row in roster
 *       order, the event names, the per-file ranges and the
 *       suppression counts. Prints the totals; exit 0 when nothing differs.
 */
#include "torirspack_clientids.h"
#include "torirspack_compare.h"
#include "torirspack_devstore.h"
#include "torirspack_gen.h"
#include "torirspack_mapspawns.h"
#include "rscache_packsources.h"
#include "torirspack_policy.h"
#include "cp_organize.h"
#include "torirspack_seed.h"
#include "torirspack_server.h"
#include "torirspack_submit.h"

#include "../devstore/devstore_write.h"
#include "../torirsserver/torirs_pack_inputs.h"
#include "../torirsserver/torirs_pack_lock.h"

#include "archive.h"
#include "checksum.h"
#include "cp_exact.h"
#include "cp_incremental.h"
#include "cp_prevbuild.h"
#include "cp_records.h"
#include "cp_revconfig.h"
#include "dat2disk.h"
#include "rscache_alloc.h"
#include "rscache_packrevconfig.h"
#include "xtea_config.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#include <dirent.h>

#if defined(_WIN32)
#include <direct.h>
#define torirspack_mkdir(p) _mkdir(p)
/* kernel32's, declared alone: windows.h's macros collide with this file. */
__declspec(dllimport) int __stdcall CreateHardLinkA(const char* link, const char* existing,
                                                    void* security);
__declspec(dllimport) void __stdcall GetSystemTimeAsFileTime(void* file_time);
#else
#include <unistd.h>
#define torirspack_mkdir(p) mkdir(p, 0755)
#endif

/* The empty stand-in an exact build starts from: the dat2, its indexes, the
 * directory. A previous run's goes first (tool_dat2_create keeps a cache). */
static void
exact_empty_remove(const char* dir)
{
    char path[1300];

    assert(dir);
    /* The writer may still hold the stand-in's files open (dat2disk.h): on
     * Windows they would not delete. */
    RSCache_Dat2DiskWriteFlush();
    snprintf(path, sizeof(path), "%s/main_file_cache.dat2", dir);
    remove(path);
    for( int i = 0; i <= 255; i++ )
    {
        snprintf(path, sizeof(path), "%s/main_file_cache.idx%d", dir, i);
        remove(path);
    }
    /* rmdir, not remove(): msvcrt's remove() deletes no folder, and every
     * Windows pair kept an empty client.exact-empty beside its client. */
#if defined(_WIN32)
    _rmdir(dir);
#else
    rmdir(dir);
#endif
}

/* The master-index CRC of the cache in `dir`, from its own reference tables. */
static int
disk_master_crc(
    const char* dir,
    uint32_t* out_crc)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(dir);
    char why[512] = "";
    uint8_t* master = NULL;
    size_t size = 0;

    if( disk )
        master = RSCache_MasterIndexBuild(disk, &size, out_crc, why, sizeof(why));
    RSCache_MasterIndexFree(master);
    RSCache_Dat2DiskFree(disk);
    if( !master )
        fprintf(stderr, "torirspack: %s: no master index %s\n", dir, why);
    return master != NULL;
}

/* --scripts-dir: where sscompile wrote, read instead of the layout's own
 * `[sources] scripts` (NULL: as stated). */
static const char* g_scripts_dir;

static void
usage(void)
{
    fprintf(stderr,
            "usage: torirspack check  <pack_revconfig> [--state FILE]\n"
            "       torirspack client <pack_revconfig> --out DIR [--base DIR | --exact] [--rev NAME]\n"
            "                         [--state FILE]\n"
            "       torirspack server <pack_revconfig> --out DIR [--client DIR] [--base DIR]\n"
            "                         [--rev NAME] [--state FILE]\n"
            "       torirspack build  <pack_revconfig> --client-out DIR --server-out DIR\n"
            "                         [--base DIR | --exact] [--rev NAME] [--state FILE]\n"
            "                         [--previous-client DIR --previous-state FILE]\n"
            "                         [--previous-server DIR] [--verify-content]\n"
            "                         [--seed] [--official DIR]\n"
            "       (check, client, server, build: [--scripts-dir DIR] reads the compiled scripts\n"
            "        from DIR instead of the layout's [sources] scripts)\n"
            "       torirspack stamp-check <client cache dir> <server cache dir>\n"
            "       torirspack seed-check <dir> <pack_revconfig>\n"
            "       torirspack dump-reads <state>.reads\n"
            "       torirspack submit --content DIR --world NAME --pair-out DIR [--pair-previous DIR]\n"
            "                         --repo DIR --cache-base DIR [--session DIR] [--scripts DIR]\n"
            "                         [--sscompile EXE] [--python EXE] [--seed DIR]   (torirspack_submit.h)\n"
            "       torirspack compare-server <server pack dir> <server cache dir> --content DIR\n"
            "       torirspack compare-scripts <sscompile output dir> <server cache dir>\n"
            "       torirspack compare-spawns <pack_revconfig> <server cache dir>\n"
            "       torirspack client-ids <client cache dir> <content root> [revision]\n");
}

static void
print_error(const struct RSCache_PackRevError* error)
{
    if( error->line > 0 )
        fprintf(stderr, "%s:%d: %s\n", error->file, error->line, error->message);
    else if( error->file[0] )
        fprintf(stderr, "%s: %s\n", error->file, error->message);
    else
        fprintf(stderr, "torirspack: %s\n", error->message);
}

static char*
read_all(
    const char* path,
    size_t* out_length)
{
    FILE* in = fopen(path, "rb");
    long size;
    char* text;

    *out_length = 0;
    if( !in )
        return NULL;
    fseek(in, 0, SEEK_END);
    size = ftell(in);
    fseek(in, 0, SEEK_SET);
    text = malloc(size > 0 ? (size_t)size : 1);
    assert(text);
    if( size > 0 && fread(text, 1, (size_t)size, in) != (size_t)size )
    {
        free(text);
        fclose(in);
        return NULL;
    }
    fclose(in);
    *out_length = size > 0 ? (size_t)size : 0;
    return text;
}

struct Session
{
    struct TorirsPack_Policy policy;
    struct RSCache_PackRevPolicy rs_policy;
    struct RSCache_PackRevConfig config;
    struct TorirsPack_Carried carried;
    struct TorirsPack_Errors errors;
    char* state;
    int loaded;
    /* --previous-server: the previous build's server cache, whose input
     * manifest and inputs.stat vouch for the inputs that did not move. */
    const char* previous_server;
    /* What the build reads (NULL: not kept), and where the server's gathering
     * is read back from (the previous build's) and written for the next
     * (`<state>.gathered`, renamed in from `.new` when the build succeeds). */
    struct CP_PrevBuild* prevbuild;
    char gathered_in[1200];
    char gathered_out[1200];
    /* The development store's partial build (--generation with a previous
     * generation): what the trusted changed list says did not move. The
     * scripts (no rs2 file listed, no name block moved: --scripts-unchanged)
     * carry the previous server's input manifest and scripts index; the
     * spawns (no .spawn listed) their index. */
    int gen_partial;
    int gen_scripts_unchanged;
    int gen_spawns_unchanged;
    /* The build service's build (g_res). */
    int resident;
};

/* One load, with this server's policy; then the carried lines and the pin
 * check. Prints every error; returns 1 when there were none. */
static int
session_load(
    struct Session* s,
    const char* path,
    const char* state_path)
{
    struct RSCache_PackRevLoadOptions options;
    struct RSCache_PackRevError err;
    enum RSCache_PackRevResult result;
    size_t state_length = 0;

    memset(s, 0, sizeof(*s));
    TorirsPack_PolicyInit(&s->policy, &s->rs_policy);
    if( state_path )
        s->state = read_all(state_path, &state_length);
    memset(&options, 0, sizeof(options));
    options.policy = &s->rs_policy;
    options.state = s->state;
    options.state_length = state_length;
    options.scripts_dir = g_scripts_dir;
    result = RSCache_PackRevLoad(path, &options, &s->config, &err);
    if( result != RSCACHE_PACKREV_OK )
    {
        /* The wide lines the policy could not read may be why; after a good
         * load TorirsPack_CarriedRead reports them again, so only here. */
        for( int e = 0; e < s->policy.wide_errors.count; e++ )
            print_error(&s->policy.wide_errors.list[e]);
        print_error(&err);
        if( result == RSCACHE_PACKREV_RESTART )
            fprintf(stderr, "torirspack: the build state cannot be honoured: a restart is "
                            "needed (a clean build reissues ids)\n");
        return 0;
    }
    s->loaded = 1;
    TorirsPack_CarriedRead(&s->config, &s->carried, &s->errors);
    TorirsPack_CheckPinned(&s->config, &s->carried.wide, &s->errors);
    for( int e = 0; e < s->errors.count; e++ )
        print_error(&s->errors.list[e]);
    return s->policy.wide_errors.count == 0 && s->errors.count == 0;
}

static void
session_free(struct Session* s)
{
    RSCache_PackRevFree(&s->config);
    TorirsPack_CarriedFree(&s->carried);
    TorirsPack_ErrorsFree(&s->errors);
    TorirsPack_PolicyFree(&s->policy);
    free(s->state);
}

static void
print_counts(const struct Session* s)
{
    struct TorirsPack_TypeCounts* counts =
        calloc((size_t)s->config.type_count + 1, sizeof(*counts));
    int groups = 0;

    assert(counts);
    for( int i = 0; i < s->config.index_count; i++ )
        groups += s->config.indexes[i].group_count;
    printf("%s: %d output(s), %d index(es), %d group(s), %d config type(s); layout hash "
           "%016llx\n",
           s->config.path, s->config.output_count, s->config.index_count, groups,
           s->config.type_count, (unsigned long long)s->config.hash);
    printf("  wide: %s", s->carried.wide.all ? "all" : (s->carried.wide.count ? "" : "none"));
    for( int w = 0; w < s->carried.wide.count; w++ )
        printf("%s%s", w ? " " : "", s->carried.wide.types[w]);
    printf("\n  sources: content %s, %d root(s)%s%s\n", s->carried.sources.content,
           s->carried.sources.root_count,
           s->carried.sources.base[0] ? ", base " : "", s->carried.sources.base);
    printf("  renames: %s (%d)\n",
           s->carried.renames.path[0] ? s->carried.renames.path : "none",
           s->carried.renames.count);
    printf("  %-12s %8s %8s %8s %10s   %8s %8s %10s\n", "type", "limit", "c.pinned", "c.new",
           "c.highest", "s.pinned", "s.new", "s.highest");
    TorirsPack_CountTypes(&s->config, &s->carried.wide, counts);
    for( int t = 0; t < s->config.type_count; t++ )
    {
        const struct TorirsPack_TypeCounts* c = &counts[t];

        printf("  %-12s %8u %8d %8d %10u   %8d %8d %10u\n", c->type, c->client_limit,
               c->pinned[TORIRSPACK_CLASS_CLIENT], c->assigned[TORIRSPACK_CLASS_CLIENT],
               c->highest[TORIRSPACK_CLASS_CLIENT], c->pinned[TORIRSPACK_CLASS_SERVER],
               c->assigned[TORIRSPACK_CLASS_SERVER], c->highest[TORIRSPACK_CLASS_SERVER]);
    }
    free(counts);
}

static int
write_state(
    const struct Session* s,
    const char* state_path)
{
    size_t length = 0;
    char* text = RSCache_PackRevStateWrite(&s->config, &length);
    FILE* out;
    int ok;

    assert(text);
    out = fopen(state_path, "wb");
    ok = out && fwrite(text, 1, length, out) == length;
    if( out && fclose(out) != 0 )
        ok = 0;
    RSCache_PackRevStateFree(text);
    if( !ok )
        fprintf(stderr, "torirspack: cannot write %s\n", state_path);
    return ok;
}

static int
make_dir(const char* dir)
{
    if( torirspack_mkdir(dir) != 0 && errno != EEXIST )
    {
        fprintf(stderr, "torirspack: cannot create %s\n", dir);
        return 0;
    }
    return 1;
}

/*
 * The previous build's client output into `dir`, when every read that made it
 * is the same (cp_prevbuild_all_same): the cache files hard-linked (a copy
 * where the volume has no links), the rest copied, pack.stamp and the lock
 * left for this build to write. A published pair is never modified, so a
 * link is the bytes this build would have written, for nothing.
 */
static int
link_or_copy(
    const char* from,
    const char* to,
    int link_it)
{
    FILE* in;
    FILE* out;
    char buffer[1 << 16];
    size_t n;
    int ok = 1;

#ifdef _WIN32
    if( link_it && CreateHardLinkA(to, from, NULL) )
        return 1;
#else
    if( link_it && link(from, to) == 0 )
        return 1;
#endif
    in = fopen(from, "rb");
    out = in ? fopen(to, "wb") : NULL;
    ok = in && out;
    while( ok && (n = fread(buffer, 1, sizeof(buffer), in)) > 0 )
        ok = fwrite(buffer, 1, n, out) == n;
    if( in )
        fclose(in);
    if( out && fclose(out) != 0 )
        ok = 0;
    return ok;
}

static int
reuse_client(
    const char* previous_client,
    const char* dir,
    int* out_linked)
{
    DIR* handle = opendir(previous_client);
    struct dirent* entry;
    int ok = handle != NULL;

    *out_linked = 0;
    while( ok && (entry = readdir(handle)) != NULL )
    {
        char from[1400];
        char to[1400];
        struct stat info;
        int cache_file = strncmp(entry->d_name, "main_file_cache.", 16) == 0;

        if( entry->d_name[0] == '.' || strcmp(entry->d_name, "pack.stamp") == 0 )
            continue;
        snprintf(from, sizeof(from), "%s/%s", previous_client, entry->d_name);
        snprintf(to, sizeof(to), "%s/%s", dir, entry->d_name);
        if( stat(from, &info) != 0 || !S_ISREG(info.st_mode) )
            continue;
        ok = link_or_copy(from, to, cache_file);
        if( ok && cache_file )
            (*out_linked)++;
    }
    if( handle )
        closedir(handle);
    if( !ok )
        fprintf(stderr, "torirspack: %s did not link into %s\n", previous_client, dir);
    return ok;
}

static int
copy_file_whole(
    const char* from,
    const char* to)
{
    return link_or_copy(from, to, 0);
}

/* `[sources] keys` into the client output as xteas.json, where the server's
 * REBUILD keys (torirs_server_mapkeys.c) and the client's map reads look. */
static int
copy_keys(
    const char* keys,
    const char* dir)
{
    char path[1200];
    size_t length = 0;
    char* text = read_all(keys, &length);
    FILE* out;
    int ok;

    if( !text )
    {
        fprintf(stderr, "torirspack: %s does not read\n", keys);
        return 0;
    }
    snprintf(path, sizeof(path), "%s/xteas.json", dir);
    out = fopen(path, "wb");
    ok = out && fwrite(text, 1, length, out) == length;
    if( out && fclose(out) != 0 )
        ok = 0;
    free(text);
    if( !ok )
        fprintf(stderr, "torirspack: cannot write %s\n", path);
    return ok;
}

/* The stamp of this build: the layout hash, `master_crc`, the wide set. */
static void
build_stamp(
    const struct Session* s,
    uint32_t master_crc,
    struct RSCache_PackStamp* stamp)
{
    char tag[RSCACHE_PACKSTAMP_TAG_MAX + 1];
    char name[RSCACHE_PACKSTAMP_NAME_MAX];
    uint32_t length = TorirsPack_StampTag(&s->carried.wide, tag, sizeof(tag));
    /* The pack revconfig's stem: what a client revconfig's [pack] revconfig
     * names. One past RSCACHE_PACKSTAMP_NAME_MAX is a file named to be
     * refused. */
    int named = RSCache_PackStampNameOf(s->config.path, name, sizeof(name));

    assert(named);
    (void)named;
    RSCache_PackStampInit(stamp, name, s->config.hash, master_crc, tag, length);
}

static int
layout_lists_group(
    const struct RSCache_PackRevConfig* config,
    int output,
    const char* name);

/* What the server output's `names` and `inputs` groups hold; borrowed by the
 * build (TorirsPack_ServerGroup) until it returns. */
struct BuildRecord
{
    uint8_t* names;
    uint32_t names_size;
    char* manifest;
    size_t manifest_size;
    char* scripts_manifest;
    size_t scripts_manifest_size;
    /* inputs.stat, written beside the server output (not a group). */
    char* stat_text;
    size_t stat_size;
    uint32_t zero;
    char* engine_ids;
    uint32_t engine_ids_size;
    uint32_t engine_ids_file;
    uint32_t input_ids[2];
    const uint8_t* input_data[2];
    /* The input manifest's builder, kept for what it vouched for. */
    struct TorirsPackInputs* inputs;
    uint32_t input_sizes[2];
    int input_count;
};

static void
build_record_free(struct BuildRecord* record)
{
    free(record->names);
    free(record->manifest);
    free(record->scripts_manifest);
    free(record->stat_text);
    free(record->engine_ids);
    TorirsPackInputs_Free(record->inputs);
    memset(record, 0, sizeof(*record));
}

/*
 * sscompile's pack.manifest beside the scripts the layout packs, as read
 * (malloc'd, `*out_size` bytes). NULL, having said why, when it does not read.
 */
static char*
read_scripts_manifest(
    const struct Session* s,
    size_t* out_size)
{
    char path[1200];
    char* text;

    snprintf(path, sizeof(path), "%s/%s", s->carried.sources.scripts,
             TORIRSPACK_SCRIPTS_MANIFEST);
    text = read_all(path, out_size);
    if( !text )
        fprintf(stderr, "torirspack: %s does not read (sscompile writes it beside script.dat)\n",
                path);
    return text;
}

/* The previous server cache's input manifest, handed to `inputs`
 * (TorirsPackInputs_SetPrevious). A previous cache that has none, or does not
 * read, vouches for nothing: every input is read, as without one. */
static void
previous_manifest(
    struct TorirsPackInputs* inputs,
    const char* previous_server)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(previous_server);
    struct TorirsPack_GroupFiles files;
    int index = 0;
    int group = 0;
    int manifest;

    if( !disk )
    {
        printf("torirspack: --previous-server %s is not a dat2 cache: every input is read\n",
               previous_server);
        return;
    }
    if( TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_INPUTS, &index, &group) &&
        TorirsPack_GroupFilesLoad(disk, index, group, &files) )
    {
        manifest = TorirsPack_GroupFilesFind(&files, TORIRSPACK_INPUTS_FILE_MANIFEST);
        if( manifest >= 0 )
            TorirsPackInputs_SetPrevious(inputs, (const char*)files.data[manifest],
                                         files.sizes[manifest], previous_server);
        TorirsPack_GroupFilesFree(&files);
    }
    RSCache_Dat2DiskFree(disk);
}

/*
 * The input manifest (torirs_pack_inputs.h): every file this build reads,
 * hashed before the records are gathered, so an edit made while the build
 * runs reads as stale at the next boot rather than as fresh.
 */
/* The lists beside the layout (script.packsources, <type>.packsources) and
 * every file each names, into `inputs`; the registers (fields/<type>.ini) and
 * the export's stored opcode orders, which the packer opens by name. */
static int
build_inputs_listed(
    struct Session* s,
    struct TorirsPackInputs* inputs)
{
    const struct TorirsPack_Sources* sources = &s->carried.sources;
    const char* slash = strrchr(s->config.path, '/');
    const char* back = strrchr(s->config.path, '\\');
    char dir[1100];
    char path[1400];
    int ok = 1;

    if( back && (!slash || back > slash) )
        slash = back;
    snprintf(dir, sizeof(dir), "%.*s", slash ? (int)(slash - s->config.path) : 1, slash ? s->config.path : ".");
    for( int t = -1; t < CP_TYPE_COUNT; t++ )
    {
        const char* name = t < 0 ? "script" : cp_type((enum CP_TypeId)t)->name;
        const char* tails[2];
        struct RSCache_PackSources listed;
        char why[1400];
        char tail[64];

        snprintf(tail, sizeof(tail), ".%s", name);
        tails[0] = t < 0 ? ".rs2" : tail;
        tails[1] = ".constant";
        snprintf(path, sizeof(path), "%s/%s.packsources", dir, name);
        if( !TorirsPackInputs_AddFile(inputs, path) ||
            !RSCache_PackSourcesRead(path, tails, t < 0 ? 2 : 1, &listed, why, sizeof(why)) )
        {
            fprintf(stderr, "torirspack: %s does not read\n", path);
            ok = 0;
            continue;
        }
        for( int i = 0; i < listed.count; i++ )
        {
            /* A script's source is the compile's input, held by the stored
             * script manifest (the `inputs` group's file 1), not here. */
            if( t < 0 && listed.kinds[i] == 0 )
                continue;
            snprintf(path, sizeof(path), "%s/%s", sources->content, listed.paths[i]);
            if( !TorirsPackInputs_AddFile(inputs, path) )
            {
                fprintf(stderr, "%s/%s.packsources:%d: %s does not read\n", dir, name, listed.lines[i], path);
                ok = 0;
            }
        }
        RSCache_PackSourcesFree(&listed);
        if( t < 0 )
            continue;
        snprintf(path, sizeof(path), "%s/fields/%s.ini", sources->content, name);
        TorirsPackInputs_AddFile(inputs, path); /* only the registers the tree has */
        snprintf(path, sizeof(path), "%s/configs/%s/all.%s.order", sources->content, sources->rev, name);
        TorirsPackInputs_AddFile(inputs, path); /* only the types the export orders */
        snprintf(path, sizeof(path), "%s/configs/%s/all.%s.compack", sources->content, sources->rev, name);
        TorirsPackInputs_AddFile(inputs, path); /* the cache's member index of the type */
    }
    /* The revision's own description (`names = revision`: pack/<rev>/meta.ini,
     * names.ini, configs/<rev>/groups.pack), when it has one. */
    {
        static const char* const own[] = { "pack/%s/meta.ini", "pack/%s/names.ini", "configs/%s/groups.pack" };
        char rel[300];

        for( size_t o = 0; o < sizeof(own) / sizeof(own[0]); o++ )
        {
            snprintf(rel, sizeof(rel), own[o], sources->rev);
            snprintf(path, sizeof(path), "%s/%s", sources->content, rel);
            TorirsPackInputs_AddFile(inputs, path);
        }
    }
    /* What the build reads by name beside the lists: the revision's
     * statements of each index it restates (`<statements>/<n>_<kind>.groups`,
     * the sprite encodings, the long script vars, the client keys), and the
     * undecoded config groups (`configs/<rev>/config_<g>.bin`, `.memberpack`). */
    {
        int at = RSCache_PackRevValueNext(&s->config, "sources", "statements", -1);
        char statedir[1100];
        static const char* const extras[] = { "8_sprites.encoding", "12_clientscripts.long.vars",
                                              "server_client_keys.txt" };

        if( at >= 0 && s->config.values[at].value[0] )
        {
            const struct RSCache_PackRevValue* value = &s->config.values[at];

            if( value->value[0] == '/' || (value->value[0] && value->value[1] == ':') )
                snprintf(statedir, sizeof(statedir), "%s", value->value);
            else
                snprintf(statedir, sizeof(statedir), "%s/%s", value->dir, value->value);
        }
        else
            snprintf(statedir, sizeof(statedir), "%s", dir);
        for( int i = 0; i < s->config.index_count; i++ )
        {
            const struct RSCache_PackRevIndex* index = &s->config.indexes[i];

            for( int p = 0; p < index->pack_count; p++ )
            {
                const char* base = strrchr(index->packs[p].path, '/');
                const char* dot;

                base = base ? base + 1 : index->packs[p].path;
                dot = strchr(base, '.');
                if( !dot )
                    continue;
                snprintf(path, sizeof(path), "%s/%.*s.groups", statedir, (int)(dot - base), base);
                TorirsPackInputs_AddFile(inputs, path); /* only the indexes it states */
            }
            /* An interface's component names (interfaces/<rev>/<name>.compack). */
            for( int g = 0; index->id == 3 && g < index->group_count; g++ )
            {
                if( !index->groups[g].name )
                    continue;
                snprintf(path, sizeof(path), "%s/interfaces/%s/%s.compack", sources->content, sources->rev,
                         index->groups[g].name);
                TorirsPackInputs_AddFile(inputs, path);
            }
            if( index->id != 2 )
                continue;
            for( int g = 0; g < index->group_count; g++ )
            {
                const char* name = index->groups[g].name;

                if( !name || strncmp(name, "config_", 7) != 0 )
                    continue;
                snprintf(path, sizeof(path), "%s/configs/%s/%s.bin", sources->content, sources->rev, name);
                TorirsPackInputs_AddFile(inputs, path);
                snprintf(path, sizeof(path), "%s/configs/%s/%s.memberpack", sources->content, sources->rev,
                         name);
                TorirsPackInputs_AddFile(inputs, path);
            }
        }
        for( size_t e = 0; e < sizeof(extras) / sizeof(extras[0]); e++ )
        {
            snprintf(path, sizeof(path), "%s/%s", statedir, extras[e]);
            TorirsPackInputs_AddFile(inputs, path);
        }
    }
    return ok;
}

static char*
build_inputs(
    const struct Session* s,
    size_t* out_size,
    const char* script_manifest,
    size_t script_size,
    char** out_stat,
    size_t* out_stat_size,
    struct TorirsPackInputs** out_inputs)
{
    const struct TorirsPack_Sources* sources = &s->carried.sources;
    struct TorirsPackInputs* inputs = TorirsPackInputs_New(sources->content);
    char path[1200];
    int walked;
    int ok = 1;
    char* text;

    /* A content root inside the tree that holds the registers (a revision's
     * unpack, assets/<rev>): the tree's files are spelled through it, so the
     * server cache stays fresh wherever the tree is unpacked. */
    if( sources->registers[0] && TorirsPackInputs_IsAncestor(sources->registers, sources->content) )
        TorirsPackInputs_SetRoot(inputs, sources->registers);
    /* --scripts-dir: the compiled scripts sit outside the tree on purpose. */
    if( g_scripts_dir )
        TorirsPackInputs_SetOutside(inputs, g_scripts_dir);

    /* Nothing of the tree is walked: the inputs are the files the world's
     * lists name, the lists, and what the layout reached (below). */
    TorirsPackInputs_SetListed(inputs);
    if( sources->scripts[0] )
    {
        snprintf(path, sizeof(path), "%s/%s", sources->scripts, TORIRSPACK_SCRIPTS_BLOBS);
        TorirsPackInputs_SetBlobs(inputs, path);
    }
    if( s->previous_server )
        previous_manifest(inputs, s->previous_server);
    walked = TorirsPackInputs_AddWalks(inputs);
    /* The layout: every revconfig, pack file and name table it reached
     * (sscompile's scripts.pack among them). */
    for( int f = 0; f < s->config.file_count; f++ )
    {
        if( !TorirsPackInputs_AddFile(inputs, s->config.files[f]) )
        {
            fprintf(stderr, "torirspack: %s does not read\n", s->config.files[f]);
            ok = 0;
        }
    }
    /* The registers and the keys, when the layout names them outside the
     * content tree's own (an asset tree unpacked from a cache). */
    if( sources->registers[0] )
    {
        static const char* const types[] = { "npc", "loc", "obj", "varp", "inv", "enum",
                                             "param", "dbrow", "dbtable", NULL };

        for( int t = 0; types[t]; t++ )
        {
            snprintf(path, sizeof(path), "%s/fields/%s.ini", sources->registers, types[t]);
            TorirsPackInputs_AddFile(inputs, path); /* only those the tree has */
        }
    }
    /* Every list beside the layout and every file it names: a new file is
     * built only when a list names it, and the lists are inputs. */
    if( !build_inputs_listed(s, inputs) )
        ok = 0;
    /* The spawn list and every file it names: a new spawn file is built only
     * when the list names it, and the list is an input, so nothing is walked. */
    if( sources->spawns[0] )
    {
        static const char* const tails[] = { ".spawn" };
        struct RSCache_PackSources listed;
        char why[1400];

        if( !TorirsPackInputs_AddFile(inputs, sources->spawns) ||
            !RSCache_PackSourcesRead(sources->spawns, tails, 1, &listed, why, sizeof(why)) )
        {
            fprintf(stderr, "torirspack: %s does not read\n", sources->spawns);
            ok = 0;
        }
        else
        {
            for( int i = 0; i < listed.count; i++ )
            {
                snprintf(path, sizeof(path), "%s/%s", sources->content, listed.paths[i]);
                if( !TorirsPackInputs_AddFile(inputs, path) )
                {
                    fprintf(stderr, "%s:%d: %s does not read\n", sources->spawns, listed.lines[i], path);
                    ok = 0;
                }
            }
            RSCache_PackSourcesFree(&listed);
        }
    }
    if( sources->keys[0] && !TorirsPackInputs_AddFile(inputs, sources->keys) )
    {
        fprintf(stderr, "torirspack: %s does not read\n", sources->keys);
        ok = 0;
    }
    if( sources->ids[0] && !TorirsPackInputs_AddFile(inputs, sources->ids) )
    {
        fprintf(stderr, "torirspack: %s does not read\n", sources->ids);
        ok = 0;
    }
    if( sources->scripts[0] )
    {
        snprintf(path, sizeof(path), "%s/%s", sources->scripts, TORIRSPACK_SCRIPTS_INFO);
        if( !TorirsPackInputs_AddFile(inputs, path) )
        {
            fprintf(stderr, "torirspack: %s does not read\n", path);
            ok = 0;
        }
        snprintf(path, sizeof(path), "%s/script.dbg", sources->scripts);
        TorirsPackInputs_AddFile(inputs, path); /* only when the compile wrote one */
    }
    text = TorirsPackInputs_Text(inputs, out_size);
    *out_stat = text ? TorirsPackInputs_StatText(inputs, script_manifest, script_size, out_stat_size)
                     : NULL;
    /* Kept for the server output: the inputs the previous build vouched for
     * are the script blobs whose compressed groups it can reuse. */
    if( ok && text && out_inputs )
        *out_inputs = inputs;
    else
        TorirsPackInputs_Free(inputs);
    if( !ok || !text )
    {
        free(text);
        free(*out_stat);
        *out_stat = NULL;
        return NULL;
    }
    printf("torirspack: inputs: %d file(s) from the walks, %d layout file(s); manifest %zu "
           "bytes\n",
           walked, s->config.file_count, *out_size);
    return text;
}

/*
 * `[sources] ids` read and checked: every line blank, a `;` comment, or
 * `<engine name> = <world name>` with two non-empty names and no engine name
 * stated twice. The server parses the same text (torirs_server_servcache.c
 * ToriRSServer_ServCacheEngineIds); refusing a bad line here keeps a typo
 * from reaching a boot. Returns the text (the caller frees it), or NULL
 * having said why.
 */
static char*
read_engine_ids(
    const char* path,
    uint32_t* out_size)
{
    size_t length = 0;
    char* text = read_all(path, &length);
    int line = 0;
    int ok = 1;
    size_t at = 0;
    char seen[256][128];
    int seen_count = 0;

    if( !text )
    {
        fprintf(stderr, "torirspack: [sources] ids: %s does not read\n", path);
        return NULL;
    }
    while( at < length )
    {
        size_t end = at;
        char buf[512];
        char* eq;
        char* left;
        char* right;
        char* p;

        while( end < length && text[end] != '\n' )
            end++;
        line++;
        snprintf(buf, sizeof(buf), "%.*s", (int)(end - at), text + at);
        at = end + 1;
        for( p = buf; *p == ' ' || *p == '\t'; p++ )
            ;
        if( *p == '\0' || *p == '\r' || *p == ';' || *p == '#' )
            continue;
        eq = strchr(p, '=');
        left = p;
        right = eq ? eq + 1 : NULL;
        if( eq )
        {
            *eq = '\0';
            for( char* q = eq - 1; q >= left && (*q == ' ' || *q == '\t'); q-- )
                *q = '\0';
            while( *right == ' ' || *right == '\t' )
                right++;
            for( char* q = right + strlen(right) - 1;
                 q >= right && (*q == ' ' || *q == '\t' || *q == '\r'); q-- )
                *q = '\0';
        }
        if( !eq || !left[0] || !right[0] || strpbrk(left, " \t") || strpbrk(right, " \t") )
        {
            fprintf(stderr, "torirspack: %s:%d: not `<engine name> = <world name>`\n", path,
                    line);
            ok = 0;
            continue;
        }
        for( int i = 0; i < seen_count; i++ )
        {
            if( strcmp(seen[i], left) == 0 )
            {
                fprintf(stderr, "torirspack: %s:%d: `%s` is stated twice\n", path, line, left);
                ok = 0;
            }
        }
        if( seen_count < (int)(sizeof(seen) / sizeof(seen[0])) )
            snprintf(seen[seen_count++], sizeof(seen[0]), "%.127s", left);
    }
    if( !ok )
    {
        free(text);
        return NULL;
    }
    *out_size = (uint32_t)length;
    return text;
}

/* The `names` and `inputs` groups into `server`. 1, or 0 having said why. */
/* TORIRSPACK_TIMES=1: how long each step of a build took, one line each (where
 * a following build's seconds go on a machine with no profiler at hand). */
static void
build_phase(const char* what)
{
    static int on = -1;
    static double last;
    double t;

    if( on < 0 )
        on = getenv("TORIRSPACK_TIMES") != NULL;
    if( !on )
        return;
#ifdef _WIN32
    {
        uint64_t now = 0; /* a FILETIME: 100 ns since 1601 */

        GetSystemTimeAsFileTime(&now);
        t = (double)now / 1e7;
    }
#else
    {
        struct timespec now;

        clock_gettime(CLOCK_MONOTONIC, &now);
        t = (double)now.tv_sec + (double)now.tv_nsec / 1e9;
    }
#endif
    if( what && last > 0 )
        printf("torirspack: time: %s %.3f s\n", what, t - last);
    fflush(stdout);
    last = t;
}

/* The previous server's `inputs` group files into `record` (its manifest and
 * its scripts manifest, as stored). 1, or 0 when it has none. */
static int
carry_inputs(
    const char* previous_server,
    struct BuildRecord* record)
{
    struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(previous_server);
    struct TorirsPack_GroupFiles files;
    int index = 0;
    int group = 0;
    int ok = 0;

    if( !disk )
        return 0;
    if( TorirsPack_FindNamedGroup(disk, TORIRSPACK_GROUP_INPUTS, &index, &group) &&
        TorirsPack_GroupFilesLoad(disk, index, group, &files) )
    {
        int manifest = TorirsPack_GroupFilesFind(&files, TORIRSPACK_INPUTS_FILE_MANIFEST);
        int scripts = TorirsPack_GroupFilesFind(&files, TORIRSPACK_INPUTS_FILE_SCRIPTS);

        if( manifest >= 0 )
        {
            free(record->scripts_manifest);
            record->scripts_manifest = NULL;
            record->manifest = malloc(files.sizes[manifest] + 1);
            assert(record->manifest);
            memcpy(record->manifest, files.data[manifest], files.sizes[manifest]);
            record->manifest_size = files.sizes[manifest];
            if( scripts >= 0 )
            {
                record->scripts_manifest = malloc(files.sizes[scripts] + 1);
                assert(record->scripts_manifest);
                memcpy(record->scripts_manifest, files.data[scripts], files.sizes[scripts]);
                record->scripts_manifest_size = files.sizes[scripts];
            }
            ok = 1;
        }
        TorirsPack_GroupFilesFree(&files);
    }
    RSCache_Dat2DiskFree(disk);
    return ok;
}

static int
write_server_record(
    struct Session* s,
    struct TorirsPack_Server* server,
    int output,
    struct BuildRecord* record)
{
    struct TorirsPack_Names names;

    memset(record, 0, sizeof(*record));
    if( !layout_lists_group(&s->config, output, TORIRSPACK_GROUP_NAMES) ||
        !layout_lists_group(&s->config, output, TORIRSPACK_GROUP_INPUTS) )
    {
        fprintf(stderr,
                "torirspack: the server output lists no `%s` or no `%s` group: a server cache "
                "records whose names its records are under and every input it read, and the "
                "server refuses one without them. Regenerate the pack revconfig "
                "(tools/pack_revconfig_init.py)\n",
                TORIRSPACK_GROUP_NAMES, TORIRSPACK_GROUP_INPUTS);
        return 0;
    }
    if( s->carried.sources.scripts[0] )
    {
        record->scripts_manifest = read_scripts_manifest(s, &record->scripts_manifest_size);
        if( !record->scripts_manifest )
            return 0;
    }
    /* Nothing the scripts read moved and the store's build trusts that: the
     * previous generation's input manifest stands (a generation is checked
     * by the verifier, not by its inputs; devstore.h), and is not walked. */
    if( s->gen_partial && s->previous_server && carry_inputs(s->previous_server, record) )
    {
        /* A script moved: the scripts manifest (what the debugger checks a
         * source against) is sscompile's new one; the input manifest stays.
         * The service's generation keeps it in an index of its own instead
         * (devstore.h, DEVSTORE_SCRIPTS_MANIFEST_INDEX): the group is carried. */
        if( !s->gen_scripts_unchanged && s->carried.sources.scripts[0] && !s->resident )
        {
            size_t size = 0;
            char* text = read_scripts_manifest(s, &size);
            size_t stored_size = 0;
            char* stored = text ? TorirsPackInputs_ScriptManifestStored(text, size, &stored_size) : NULL;

            free(text);
            if( !stored )
                return 0;
            free(record->scripts_manifest);
            record->scripts_manifest = stored;
            record->scripts_manifest_size = stored_size;
        }
        goto names;
    }
    record->manifest = build_inputs(s, &record->manifest_size, record->scripts_manifest,
                                    record->scripts_manifest ? record->scripts_manifest_size : 0,
                                    &record->stat_text, &record->stat_size, &record->inputs);
    if( !record->manifest )
        return 0;
    /* The cache keeps what the boot check reads of sscompile's manifest and
     * nothing that moves from build to build; the mtimes went to inputs.stat
     * above (torirs_pack_inputs.h, TORIRS_SCRIPT_PACK_STORED_HEADER). */
    if( record->scripts_manifest )
    {
        size_t stored_size = 0;
        char* stored = TorirsPackInputs_ScriptManifestStored(
            record->scripts_manifest, record->scripts_manifest_size, &stored_size);

        if( !stored )
        {
            fprintf(stderr, "torirspack: %s/pack.manifest is not a script pack manifest\n",
                    s->carried.sources.scripts);
            return 0;
        }
        free(record->scripts_manifest);
        record->scripts_manifest = stored;
        record->scripts_manifest_size = stored_size;
    }
names:
    memset(&names, 0, sizeof(names));
    if( s->carried.sources.names_revision )
        snprintf(names.rev, sizeof(names.rev), "%s", s->carried.sources.rev);
    record->names = TorirsPack_NamesEncode(&names, &record->names_size);

    record->zero = 0;
    record->input_ids[0] = TORIRSPACK_INPUTS_FILE_MANIFEST;
    record->input_data[0] = (const uint8_t*)record->manifest;
    record->input_sizes[0] = (uint32_t)record->manifest_size;
    record->input_count = 1;
    if( record->scripts_manifest )
    {
        record->input_ids[1] = TORIRSPACK_INPUTS_FILE_SCRIPTS;
        record->input_data[1] = (const uint8_t*)record->scripts_manifest;
        record->input_sizes[1] = (uint32_t)record->scripts_manifest_size;
        record->input_count = 2;
    }
    /* `engine_ids`: stated by `[sources] ids`, and listed by the layout, or
     * neither. */
    if( s->carried.sources.ids[0] != 0 ||
        layout_lists_group(&s->config, output, TORIRSPACK_GROUP_ENGINE_IDS) )
    {
        if( !s->carried.sources.ids[0] ||
            !layout_lists_group(&s->config, output, TORIRSPACK_GROUP_ENGINE_IDS) )
        {
            fprintf(stderr,
                    "torirspack: [sources] ids and the server output's `%s` group come "
                    "together: %s\n",
                    TORIRSPACK_GROUP_ENGINE_IDS,
                    s->carried.sources.ids[0] ? "the layout lists no such group"
                                              : "the layout names no [sources] ids file");
            return 0;
        }
        record->engine_ids = read_engine_ids(s->carried.sources.ids, &record->engine_ids_size);
        if( !record->engine_ids )
            return 0;
        record->engine_ids_file = TORIRSPACK_ENGINE_IDS_FILE;
        if( !TorirsPack_ServerGroup(server, TORIRSPACK_GROUP_ENGINE_IDS, 1,
                                    &record->engine_ids_file,
                                    (const uint8_t* const*)&record->engine_ids,
                                    &record->engine_ids_size) )
            return 0;
    }
    /* TorirsPack_ServerGroup borrows the arrays: they live in `record`. */
    return TorirsPack_ServerGroup(server, TORIRSPACK_GROUP_NAMES, 1, &record->zero,
                                  (const uint8_t* const*)&record->names, &record->names_size) &&
           TorirsPack_ServerGroup(server, TORIRSPACK_GROUP_INPUTS, record->input_count,
                                  record->input_ids, record->input_data, record->input_sizes);
}

/* The server output of `s` into `out_dir`, stamped with `stamp`. */
/* ---- the server's containers, kept for the next build ------------------------ */

#define SERVER_MEMO_MAGIC "TRPSMEM1"

struct server_memo_entry
{
    uint64_t hash;
    uint32_t size;
    uint32_t crc;
    int32_t compression;
    uint32_t container_size;
    uint8_t* container;
};

struct server_memo
{
    struct server_memo_entry* entries;
    int count;
    int capacity;
    int32_t* slots;
    uint32_t mask;
    int hits;
    /* memo_out: the one read back; memo_in: 1 when it was read. */
    struct server_memo* previous_memo;
    int previous;
};

static uint64_t
server_memo_hash(
    const uint8_t* data,
    uint32_t size)
{
    uint64_t h = 1469598103934665603ull;

    for( uint32_t i = 0; i < size; i++ )
    {
        h ^= data[i];
        h *= 1099511628211ull;
    }
    return h;
}

static void
server_memo_index(struct server_memo* memo)
{
    uint32_t capacity = 64;

    while( capacity < (uint32_t)memo->count * 2u + 16u )
        capacity *= 2u;
    free(memo->slots);
    memo->slots = calloc(capacity, sizeof(*memo->slots));
    assert(memo->slots);
    memo->mask = capacity - 1u;
    for( int i = 0; i < memo->count; i++ )
    {
        uint32_t slot = (uint32_t)memo->entries[i].hash & memo->mask;

        while( memo->slots[slot] )
            slot = (slot + 1u) & memo->mask;
        memo->slots[slot] = i + 1;
    }
}

static void
server_memo_add(
    struct server_memo* memo,
    const struct server_memo_entry* entry)
{
    if( memo->count == memo->capacity )
    {
        memo->capacity = memo->capacity ? memo->capacity * 2 : 256;
        memo->entries = realloc(memo->entries, (size_t)memo->capacity * sizeof(*memo->entries));
        assert(memo->entries);
    }
    memo->entries[memo->count] = *entry;
    memo->entries[memo->count].container = malloc(entry->container_size ? entry->container_size : 1);
    assert(memo->entries[memo->count].container);
    memcpy(memo->entries[memo->count].container, entry->container, entry->container_size);
    memo->count++;
}

static const struct server_memo_entry*
server_memo_find(
    const struct server_memo* memo,
    uint64_t hash,
    uint32_t size,
    uint32_t crc,
    int compression)
{
    if( !memo->slots )
        return NULL;
    for( uint32_t slot = (uint32_t)hash & memo->mask; memo->slots[slot]; slot = (slot + 1u) & memo->mask )
    {
        const struct server_memo_entry* e = &memo->entries[memo->slots[slot] - 1];

        if( e->hash == hash && e->size == size && e->crc == crc && e->compression == compression )
            return e;
    }
    return NULL;
}

/* RSCache_PackBuildEncodeHook: the previous build's container for the same
 * payload (by two hashes and its size), else RSCache_ArchiveEncode's. */
static uint8_t*
server_memo_encode(
    void* user,
    const uint8_t* data,
    uint32_t size,
    int compression,
    uint32_t* out_size)
{
    struct server_memo* memo = user;
    struct server_memo_entry entry;
    const struct server_memo_entry* hit;
    uint8_t* container;

    memset(&entry, 0, sizeof(entry));
    entry.hash = server_memo_hash(data, size);
    entry.size = size;
    entry.crc = (uint32_t)RSCache_Crc32Buffer(data, size);
    entry.compression = compression;
    hit = memo->previous_memo ? server_memo_find(memo->previous_memo, entry.hash, size, entry.crc,
                                                 compression)
                              : NULL;
    if( hit )
    {
        container = RSCACHE_MALLOC((size_t)hit->container_size + 1);
        assert(container);
        memcpy(container, hit->container, hit->container_size);
        *out_size = hit->container_size;
        memo->hits++;
    }
    else
    {
        uint32_t bound = RSCache_ArchiveEncodeBound(size, compression);

        container = RSCACHE_MALLOC((size_t)bound + 1);
        assert(container);
        *out_size = RSCache_ArchiveEncode(container, bound, data, size, compression, NULL);
        if( *out_size == 0 )
        {
            RSCACHE_FREE(container);
            return NULL;
        }
    }
    entry.container = container;
    entry.container_size = *out_size;
    server_memo_add(memo, &entry);
    return container;
}

/* `<state>.gathered` names the build; its containers are `<state>.servermemo`. */
static void
server_memo_path(
    const char* gathered,
    char* out,
    size_t capacity)
{
    size_t length = strlen(gathered);
    const char* suffix = ".gathered";

    if( length > strlen(suffix) && strcmp(gathered + length - strlen(suffix), suffix) == 0 )
        length -= strlen(suffix);
    snprintf(out, capacity, "%.*s.servermemo", (int)length, gathered);
}

static int
server_memo_read(
    const char* gathered,
    struct server_memo* memo)
{
    char path[1300];
    char magic[8];
    int32_t count = 0;
    FILE* f;
    int ok;

    server_memo_path(gathered, path, sizeof(path));
    cp_track_suspend();
    f = fopen(path, "rb");
    ok = f && fread(magic, 1, 8, f) == 8 && memcmp(magic, SERVER_MEMO_MAGIC, 8) == 0 &&
         fread(&count, sizeof(count), 1, f) == 1 && count >= 0 && count < 0x1000000;
    for( int i = 0; ok && i < count; i++ )
    {
        struct server_memo_entry e;

        memset(&e, 0, sizeof(e));
        ok = fread(&e.hash, sizeof(e.hash), 1, f) == 1 && fread(&e.size, sizeof(e.size), 1, f) == 1 &&
             fread(&e.crc, sizeof(e.crc), 1, f) == 1 &&
             fread(&e.compression, sizeof(e.compression), 1, f) == 1 &&
             fread(&e.container_size, sizeof(e.container_size), 1, f) == 1 &&
             e.container_size < 0x10000000u;
        if( !ok )
            break;
        e.container = malloc(e.container_size ? e.container_size : 1);
        assert(e.container);
        ok = fread(e.container, 1, e.container_size, f) == e.container_size;
        if( ok )
            server_memo_add(memo, &e);
        free(e.container);
    }
    if( f )
        fclose(f);
    cp_track_resume();
    if( ok )
        server_memo_index(memo);
    return ok;
}

static int
server_memo_write(
    const char* gathered,
    const struct server_memo* memo)
{
    char path[1300];
    char fresh[1320];
    int32_t count = memo->count;
    FILE* f;
    int ok;

    server_memo_path(gathered, path, sizeof(path));
    snprintf(fresh, sizeof(fresh), "%s.new", path);
    cp_track_suspend();
    f = fopen(fresh, "wb");
    ok = f && fwrite(SERVER_MEMO_MAGIC, 1, 8, f) == 8 && fwrite(&count, sizeof(count), 1, f) == 1;
    for( int i = 0; ok && i < memo->count; i++ )
    {
        const struct server_memo_entry* e = &memo->entries[i];

        ok = fwrite(&e->hash, sizeof(e->hash), 1, f) == 1 && fwrite(&e->size, sizeof(e->size), 1, f) == 1 &&
             fwrite(&e->crc, sizeof(e->crc), 1, f) == 1 &&
             fwrite(&e->compression, sizeof(e->compression), 1, f) == 1 &&
             fwrite(&e->container_size, sizeof(e->container_size), 1, f) == 1 &&
             fwrite(e->container, 1, e->container_size, f) == e->container_size;
    }
    if( f && fclose(f) != 0 )
        ok = 0;
    cp_track_resume();
    if( !ok )
        remove(fresh);
    return ok;
}

static void
server_memo_free(struct server_memo* memo)
{
    for( int i = 0; i < memo->count; i++ )
        free(memo->entries[i].container);
    free(memo->entries);
    free(memo->slots);
    memset(memo, 0, sizeof(*memo));
}

/*
 * The build service's hand-offs (`torirspack serve` runs `build --resident`):
 * what a build leaves the next one -- the units it read, its gathering, the
 * server's containers (and, in their own modules, the record index and the
 * exact memo) -- stays in this process instead of being written beside its
 * state and read back (~140 MB a build). A build that fails leaves the
 * previous build's. A `--snapshot` build writes the files as well: they are
 * what the next process starts from.
 */
static struct
{
    /* This build's options. */
    int resident;
    int snapshot;
    /* The previous build's hand-offs are held here. */
    int have;
    struct CP_Units units;
    uint8_t* gathered;
    size_t gathered_size;
    struct server_memo memo;
    /* This build's, until it is known good. */
    uint8_t* next_gathered;
    size_t next_gathered_size;
    struct server_memo next_memo;
    int next_memo_set;
    /* The layout, its names and the stand-in cache stay loaded and open
     * between builds (`open`): a build loads them again only when a file
     * they were made from moved (cp_prevbuild_session_replay) or a layout
     * file's bytes did (layout_moved). */
    int open;
    char layout[1200];
    struct Session session;
    struct CP_Ctx ctx;
    /* The server output's builder, its gathered lists and laid-out files
     * kept (TorirsPack_ServerReset); NULL until a build makes one. */
    struct TorirsPack_Server* server;
    /* Its lists across a load of the layout (TorirsPack_ServerRelease). */
    struct TorirsPack_Held* held;
    int layout_count;
    char** layout_paths;
    int64_t* layout_sizes;
    int64_t* layout_mtimes;
    uint64_t* layout_hashes;
} g_res;

static uint64_t
layout_file_hash(
    const char* path,
    int64_t* out_size)
{
    FILE* f = fopen(path, "rb");
    uint8_t buffer[1 << 16];
    uint64_t h = 1469598103934665603ull;
    size_t n;

    *out_size = -1;
    if( !f )
        return 0;
    *out_size = 0;
    while( (n = fread(buffer, 1, sizeof(buffer), f)) > 0 )
    {
        for( size_t i = 0; i < n; i++ )
            h = (h ^ buffer[i]) * 1099511628211ull;
        *out_size += (int64_t)n;
    }
    fclose(f);
    return h;
}

static int64_t
layout_file_mtime(const char* path)
{
    struct stat info;

    if( stat(path, &info) != 0 )
        return -1;
#if defined(_WIN32)
    return (int64_t)info.st_mtime;
#else
    return (int64_t)info.st_mtim.tv_sec * 1000000000ll + info.st_mtim.tv_nsec;
#endif
}

/* The layout's files as loaded (the revconfigs, the pack files, sscompile's
 * scripts.pack): a later build asks each its size and mtime, and hashes one
 * that moved; the generator and the compile rewrite them whole, mostly with
 * the same bytes. */
static void
layout_remember(const struct Session* s)
{
    for( int i = 0; i < g_res.layout_count; i++ )
        free(g_res.layout_paths[i]);
    free(g_res.layout_paths);
    free(g_res.layout_sizes);
    free(g_res.layout_mtimes);
    free(g_res.layout_hashes);
    g_res.layout_count = s->config.file_count;
    g_res.layout_paths = calloc((size_t)g_res.layout_count + 1, sizeof(char*));
    g_res.layout_sizes = calloc((size_t)g_res.layout_count + 1, sizeof(int64_t));
    g_res.layout_mtimes = calloc((size_t)g_res.layout_count + 1, sizeof(int64_t));
    g_res.layout_hashes = calloc((size_t)g_res.layout_count + 1, sizeof(uint64_t));
    assert(g_res.layout_paths);
    assert(g_res.layout_sizes);
    assert(g_res.layout_mtimes);
    assert(g_res.layout_hashes);
    cp_track_suspend();
    for( int i = 0; i < g_res.layout_count; i++ )
    {
        g_res.layout_paths[i] = strdup(s->config.files[i]);
        assert(g_res.layout_paths[i]);
        g_res.layout_mtimes[i] = layout_file_mtime(s->config.files[i]);
        g_res.layout_hashes[i] = layout_file_hash(s->config.files[i], &g_res.layout_sizes[i]);
    }
    cp_track_resume();
}

/* 1 (and which, in `why`) when a layout file's bytes are not the loaded ones. */
static int
layout_moved(
    char* why,
    size_t why_size)
{
    int moved = 0;

    cp_track_suspend();
    for( int i = 0; i < g_res.layout_count && !moved; i++ )
    {
        int64_t size;
        uint64_t hash;

        if( layout_file_mtime(g_res.layout_paths[i]) == g_res.layout_mtimes[i] )
            continue;
        hash = layout_file_hash(g_res.layout_paths[i], &size);
        if( size != g_res.layout_sizes[i] || hash != g_res.layout_hashes[i] )
        {
            snprintf(why, why_size, "%s changed", g_res.layout_paths[i]);
            moved = 1;
        }
        else
            g_res.layout_mtimes[i] = layout_file_mtime(g_res.layout_paths[i]);
    }
    cp_track_resume();
    return moved;
}

/* The server's types point into the session's layout: its lists are held
 * apart before any session_free of the resident session. */
static void
resident_server_hold(void)
{
    if( !g_res.server )
        return;
    TorirsPack_HeldFree(g_res.held);
    g_res.held = TorirsPack_ServerRelease(g_res.server);
    g_res.server = NULL;
}

static void
resident_close(void)
{
    if( !g_res.open )
        return;
    resident_server_hold();
    cp_rev_close(&g_res.ctx);
    exact_empty_remove(g_res.ctx.rev_empty_base);
    session_free(&g_res.session);
    memset(&g_res.ctx, 0, sizeof(g_res.ctx));
    memset(&g_res.session, 0, sizeof(g_res.session));
    g_res.open = 0;
}

static void
resident_settle(int ok)
{
    if( ok )
    {
        if( g_res.next_gathered )
        {
            free(g_res.gathered);
            g_res.gathered = g_res.next_gathered;
            g_res.gathered_size = g_res.next_gathered_size;
        }
        if( g_res.next_memo_set )
        {
            server_memo_free(&g_res.memo);
            g_res.memo = g_res.next_memo;
            memset(&g_res.next_memo, 0, sizeof(g_res.next_memo));
        }
        g_res.have = 1;
    }
    else
    {
        free(g_res.next_gathered);
        server_memo_free(&g_res.next_memo);
    }
    g_res.next_gathered = NULL;
    g_res.next_gathered_size = 0;
    g_res.next_memo_set = 0;
}

int
TorirsPack_ResidentSnapshot(
    const char* state_path,
    uint32_t generation)
{
    char path[1300];
    int ok;

    assert(state_path);
    if( !g_res.have || !g_res.server )
        return 0;
    snprintf(path, sizeof(path), "%s.reads", state_path);
    ok = cp_units_write(&g_res.units, path);
    snprintf(path, sizeof(path), "%s.records", state_path);
    ok = ok && cp_records_write_held(path);
    snprintf(path, sizeof(path), "%s.gathered", state_path);
    ok = ok && TorirsPack_ServerGatheredWrite(g_res.server, path);
    if( ok )
    {
        char fresh[1320];
        char memo[1300];

        /* server_memo_write writes `.new` beside the memo's own name. */
        ok = server_memo_write(path, &g_res.memo);
        server_memo_path(path, memo, sizeof(memo));
        snprintf(fresh, sizeof(fresh), "%s.new", memo);
        remove(memo);
        ok = ok && rename(fresh, memo) == 0;
    }
    snprintf(path, sizeof(path), "%s.memo", state_path);
    ok = ok && cp_exact_memo_write_held(path, generation);
    return ok;
}

static int
write_server(
    struct Session* s,
    struct CP_Ctx* ctx,
    const struct RSCache_PackStamp* stamp,
    const char* out_dir)
{
    int output = RSCache_PackRevOutputNamed(&s->config, "server");
    struct TorirsPack_Server* server;
    struct RSCache_PackRevError err;
    struct ToriRSMapSpawnsEncoded spawns;
    struct BuildRecord record;
    uint32_t crc = 0;
    int collected = 0;
    int ok;

    memset(&record, 0, sizeof(record));
    if( output < 0 )
    {
        fprintf(stderr, "torirspack: %s has no [dat2_pack:server]\n", s->config.path);
        return 0;
    }
    if( !make_dir(out_dir) )
        return 0;
    memset(&spawns, 0, sizeof(spawns));
    if( g_res.resident && g_res.server )
    {
        server = g_res.server;
        TorirsPack_ServerReset(server);
    }
    else
    {
        server = TorirsPack_ServerNew(&s->config, output);
        if( g_res.resident && g_res.held )
        {
            TorirsPack_ServerTake(server, g_res.held);
            g_res.held = NULL;
        }
        /* The service with its units and no lists: the gathering on disk is
         * an older build's, not the one the units describe. Gathered afresh. */
        else if( g_res.resident && g_res.have )
            s->gathered_in[0] = '\0';
    }
    if( g_res.resident )
        g_res.server = server;
    ok = write_server_record(s, server, output, &record);
    build_phase("server: the input manifest");
    ok = ok && (!s->carried.sources.scripts[0] ||
                TorirsPack_ServerScripts(server, s->carried.sources.scripts));
    /* The service's compiler said which scripts moved: the scripts index
     * packs those and inherits the rest. */
    if( ok && g_res.resident && s->gen_partial )
    {
        const int32_t* ids = NULL;
        int count = 0;

        if( TorirsPack_SubmitScriptsMoved(&ids, &count) )
            TorirsPack_ServerScriptsMoved(server, ids, count);
    }
    if( ok && s->carried.sources.spawns[0] )
        ok = TorirsPack_MapSpawnsAdd(server, &s->config, output, &s->carried.sources, &spawns);
    else if( ok && layout_lists_group(&s->config, output, TORIRS_MAPSPAWNS_GROUP) )
    {
        fprintf(stderr, "torirspack: the server output lists a `%s` group, and the layout names "
                        "no spawn.packsources beside the layout to fill it from\n",
                TORIRS_MAPSPAWNS_GROUP);
        ok = 0;
    }
    build_phase("server: scripts and spawns");
    /* The gathering (~15 s of the torirs pair on Linux) is read back from the
     * previous build when nothing it read has moved. */
    if( ok )
    {
        struct CP_ReadSet reads;

        memset(&reads, 0, sizeof(reads));
        if( s->prevbuild && s->gathered_in[0] && cp_prevbuild_unit_same(s->prevbuild, -2) )
            TorirsPack_ServerGathered(server, s->gathered_in);
        else if( s->prevbuild )
        {
            /* Moved (a record edited, a name added): type by type, when what
             * the gathering read that no type owns is the same. */
            const struct CP_Unit* previous =
                cp_prevbuild_previous_unit(s->prevbuild, CP_UNIT_INDEX, -2, 0);
            int common = s->gathered_in[0] && s->prevbuild->session_same && previous &&
                         cp_read_set_same(&previous->reads);

            TorirsPack_ServerGatheredTypes(server, s->gathered_in[0] ? s->gathered_in : NULL,
                                           common, &reads);
        }
        if( s->prevbuild )
            cp_track_open(&reads);
        ok = TorirsPack_ServerCollect(server, ctx);
        collected = ok;
        if( s->prevbuild )
        {
            cp_track_close(&reads);
            if( TorirsPack_ServerGatheredReused(server) )
                cp_prevbuild_unit_carry(s->prevbuild, -2);
            else
            {
                const struct CP_Unit* previous =
                    cp_prevbuild_previous_unit(s->prevbuild, CP_UNIT_INDEX, -2, 0);

                cp_prevbuild_unit_keep(s->prevbuild, -2, &reads);
                /* A taken type read nothing this time: what it read on first
                 * use the last time stays the gathering's. */
                if( TorirsPack_ServerGatheredTaken(server) && previous )
                    cp_prevbuild_unit_keep(s->prevbuild, -2, &previous->reads);
            }
        }
        cp_read_set_free(&reads);
    }
    if( ok && s->gathered_out[0] && (!g_res.resident || g_res.snapshot) )
    {
        char path[1300];

        snprintf(path, sizeof(path), "%s.new", s->gathered_out);
        if( !TorirsPack_ServerGatheredWrite(server, path) )
            fprintf(stderr, "torirspack: cannot write %s (the next build gathers)\n", path);
    }
    if( !ok )
        fprintf(stderr, "torirspack: the server records did not gather (see above)\n");
    build_phase("server: the gathering");
    if( ok && s->previous_server && record.inputs )
        TorirsPack_ServerReuseScripts(server, record.inputs, s->previous_server);
    if( ok )
    {
        struct server_memo memo_in;
        struct server_memo memo_out;

        /* The containers the previous build compressed, by payload: a group
         * whose payload is the same is not compressed again (a Submit's
         * server output is mostly the gathered records, unchanged). */
        memset(&memo_in, 0, sizeof(memo_in));
        memset(&memo_out, 0, sizeof(memo_out));
        /* The service's held containers are read in place (a copy each
         * build would be the world's 25 MB). */
        if( g_res.resident && g_res.have && s->gathered_in[0] )
        {
            memo_out.previous_memo = &g_res.memo;
            memo_in.previous = 1;
        }
        else
        {
            memo_in.previous = s->gathered_in[0] ? server_memo_read(s->gathered_in, &memo_in) : 0;
            memo_out.previous_memo = memo_in.previous ? &memo_in : NULL;
        }
        if( s->gathered_out[0] )
            RSCache_PackBuildEncodeHook(server_memo_encode, &memo_out);
        build_phase("server: scripts reused, memo read");
        /* The store's partial build writes the indexes that moved alone. */
        if( s->gen_partial )
        {
            uint64_t skip = 0;

            if( s->gen_scripts_unchanged )
                skip |= (uint64_t)1 << 33;
            if( s->gen_spawns_unchanged )
                skip |= (uint64_t)1 << 34;
            if( TorirsPack_ServerGatheredReused(server) )
                skip |= (uint64_t)1 << 2;
            TorirsPack_ServerSkipIndexes(server, skip);
            if( s->previous_server )
                TorirsPack_ServerPrevious(server, s->previous_server);
        }
        ok = TorirsPack_ServerBuild(server, stamp, out_dir, &crc, &err);
        RSCache_PackBuildEncodeHook(NULL, NULL);
        /* An index the partial build did not write keeps its containers for
         * the next build that does: the previous memo's entries carry over. */
        if( ok && s->gen_partial && memo_in.previous && s->gathered_out[0] )
        {
            const struct server_memo* before = memo_out.previous_memo;
            int encoded = memo_out.count;

            if( !memo_out.slots )
                server_memo_index(&memo_out);
            for( int e = 0; e < before->count; e++ )
            {
                const struct server_memo_entry* in = &before->entries[e];

                if( !server_memo_find(&memo_out, in->hash, in->size, in->crc, in->compression) )
                    server_memo_add(&memo_out, in);
            }
            printf("torirspack: %d server container(s) kept for the indexes not written\n",
                   memo_out.count - encoded);
        }
        build_phase("server: the cache built");
        if( ok && s->gathered_out[0] && (!g_res.resident || g_res.snapshot) &&
            !server_memo_write(s->gathered_out, &memo_out) )
            fprintf(stderr, "torirspack: cannot keep the server's containers (the next build "
                            "compresses them)\n");
        if( memo_in.previous )
            printf("torirspack: %d of %d server container(s) taken from the previous build\n",
                   memo_out.hits, memo_out.count);
        server_memo_free(&memo_in);
        if( ok && g_res.resident && s->gathered_out[0] )
        {
            server_memo_free(&g_res.next_memo);
            g_res.next_memo = memo_out;
            g_res.next_memo.previous_memo = NULL;
            g_res.next_memo_set = 1;
        }
        else
            server_memo_free(&memo_out);
        if( ok )
            printf("torirspack: wrote the server output into %s: master index CRC %08x\n",
                   out_dir, crc);
        if( ok && record.stat_text )
        {
            char path[1200];
            FILE* out;

            snprintf(path, sizeof(path), "%s/%s", out_dir, TORIRS_PACK_INPUTS_STAT_FILE);
            out = fopen(path, "wb");
            ok = out && fwrite(record.stat_text, 1, record.stat_size, out) == record.stat_size;
            if( out && fclose(out) != 0 )
                ok = 0;
            if( !ok )
                fprintf(stderr, "torirspack: %s did not write\n", path);
        }
        else
            print_error(&err);
    }
    /* The service keeps it. A build that failed after the gathering leaves
     * lists newer than the units it gives back: not trusted again. */
    if( g_res.resident && (ok || !collected) )
        TorirsPack_ServerReset(server);
    else
    {
        TorirsPack_ServerFree(server);
        if( g_res.resident )
            g_res.server = NULL;
    }
    ToriRSMapSpawns_EncodedFree(&spawns);
    build_record_free(&record);
    return ok;
}

/* Does output `output` list a group named `name`, in any index? */
static int
layout_lists_group(
    const struct RSCache_PackRevConfig* config,
    int output,
    const char* name)
{
    for( int i = 0; i < config->index_count; i++ )
    {
        const struct RSCache_PackRevIndex* index = &config->indexes[i];

        for( int g = 0; g < index->group_count; g++ )
        {
            if( (index->groups[g].outputs & (1u << output)) && index->groups[g].name &&
                strcmp(index->groups[g].name, name) == 0 )
                return 1;
        }
    }
    return 0;
}

/* compare-spawns: the text through the server's parser against the index. */
static int
compare_spawns(
    const char* revconfig,
    const char* server_dir)
{
    struct Session session;
    struct ToriRSMapSpawns text;
    struct ToriRSMapSpawns index;
    struct TorirsPack_MapSpawnsStats stats;
    struct TorirsPack_Errors errors;
    int output;
    int squares = 0;
    int differences;
    int ok = session_load(&session, revconfig, NULL);

    memset(&text, 0, sizeof(text));
    memset(&index, 0, sizeof(index));
    memset(&errors, 0, sizeof(errors));
    output = session.loaded ? RSCache_PackRevOutputNamed(&session.config, "server") : -1;
    if( ok && (output < 0 || !session.carried.sources.spawns[0]) )
    {
        fprintf(stderr, "torirspack: %s: %s\n", revconfig,
                output < 0 ? "no [dat2_pack:server]" : "no spawn.packsources beside it");
        ok = 0;
    }
    if( ok )
    {
        ok = TorirsPack_MapSpawnsCollect(&session.config, output, session.carried.sources.content,
                                         session.carried.sources.spawns, &text, &stats,
                                         &errors);
        for( int e = 0; e < errors.count; e++ )
            print_error(&errors.list[e]);
    }
    ok = ok && TorirsPack_MapSpawnsRead(server_dir, &index, &squares);
    if( ok )
    {
        differences = TorirsPack_MapSpawnsCompare(&text, &index, stdout);
        printf("torirspack: spawns: %d file(s); text %d npc row(s) and %d obj "
               "row(s), %d suppression row(s) removing %d (%d matched nothing); index %d npc and "
               "%d obj in %d square(s), %d event(s), %u suppressed at build; %d difference(s)\n",
               stats.files, stats.npc_rows, stats.obj_rows,
               stats.suppression_rows, stats.suppressed, stats.unmatched, index.npc_count,
               index.obj_count, squares, index.events.count, index.suppressed, differences);
        ok = differences == 0;
    }
    TorirsPack_ErrorsFree(&errors);
    ToriRSMapSpawns_Free(&text);
    ToriRSMapSpawns_Free(&index);
    session_free(&session);
    return ok;
}

static int
stamp_check(
    const char* client_dir,
    const char* server_dir)
{
    struct RSCache_PackStamp client;
    struct RSCache_PackStamp server;
    uint32_t actual = 0;
    int ok = 1;

    if( !TorirsPack_StampReadClient(client_dir, &client, &actual) ||
        !TorirsPack_StampReadServer(server_dir, &server) )
        return 0;
    if( actual != client.master_crc )
    {
        printf("torirspack: %s's master index is %08x, its pack.stamp says %08x: the cache was "
               "changed after it was stamped\n",
               client_dir, actual, client.master_crc);
        ok = 0;
    }
    if( client.layout_hash != server.layout_hash )
    {
        printf("torirspack: layout hash: client %016llx, server %016llx\n",
               (unsigned long long)client.layout_hash, (unsigned long long)server.layout_hash);
        ok = 0;
    }
    if( client.master_crc != server.master_crc )
    {
        printf("torirspack: master index CRC: client %08x, server stamped %08x\n",
               client.master_crc, server.master_crc);
        ok = 0;
    }
    if( client.tag_length != server.tag_length ||
        memcmp(client.tag, server.tag, client.tag_length) != 0 )
    {
        printf("torirspack: tag: client `%.*s`, server `%.*s`\n", (int)client.tag_length,
               (const char*)client.tag, (int)server.tag_length, (const char*)server.tag);
        ok = 0;
    }
    /* The library's own verdict on the same two stamps must agree. */
    ok = ok && RSCache_PackStampMatch(&client, &server);
    printf("torirspack: %s and %s %s\n", client_dir, server_dir,
           ok ? "are one build" : "do not match");
    return ok;
}

static int
torirspack_command(
    int argc,
    char** argv)
{
    const char* command;
    const char* path;
    const char* out_dir = NULL;
    const char* client_out = NULL;
    const char* server_out = NULL;
    const char* client_dir = NULL;
    const char* base = NULL;
    int exact = 0;
    int verify_content = 0;
    /* `--seed`: the pair is one a session may start from (torirspack_seed.h):
     * `<state>.seed` is written last. */
    int seed = 0;
    const char* rev = NULL;
    const char* state_path = NULL;
    const char* previous_client = NULL;
    const char* previous_state = NULL;
    const char* previous_server = NULL;
    /* The previous state the ids are carried over from: --previous-state,
     * also when nothing else of a previous pair is followed (another
     * torirspack built it). */
    const char* ids_state = NULL;
    /* `--generation <session>`: the development store's build (devstore.h):
     * the outputs are scratch, and what moved becomes the session's next
     * generation, over `--client-base` (the revision's cache). With
     * --previous-* (the current generation's halves) the build is partial:
     * an index nothing changed is not written at all. */
    const char* gen_session = NULL;
    const char* gen_client_base = "";
    int gen_scripts_unchanged = 0;
    /* `--resident`: the service's build (g_res); `--snapshot`: and its
     * hand-offs written beside the state as well. */
    int resident = 0;
    int snapshot = 0;
    struct DevStore_Writer* gen_writer = NULL;
    struct DevStore_Delta gen_delta;
    struct Session session_local;
    struct Session* S = &session_local;
    int ok;
    int is_client;
    int is_server;
    int is_build;

    if( argc < 3 )
    {
        usage();
        return 2;
    }
    command = argv[1];
    path = argv[2];
    if( strcmp(command, "stamp-check") == 0 )
    {
        if( argc != 4 )
        {
            usage();
            return 2;
        }
        return stamp_check(argv[2], argv[3]) ? 0 : 1;
    }
    /* `seed-check <dir> <pack_revconfig>`: would a session's first
     * generation follow <dir> (torirspack_seed.h)? 0 yes; 1, and why. */
    if( strcmp(command, "seed-check") == 0 )
    {
        char why[1200];

        if( argc != 4 )
        {
            usage();
            return 2;
        }
        if( TorirsPack_SeedCheck(argv[2], argv[3], why, sizeof(why)) )
        {
            printf("torirspack: seed %s: whole, a build of %s may follow it\n", argv[2], argv[3]);
            return 0;
        }
        printf("torirspack: seed %s: not followed: %s\n", argv[2], why);
        return 1;
    }
    if( strcmp(command, "dump-reads") == 0 )
    {
        if( argc != 3 )
        {
            usage();
            return 2;
        }
        if( cp_units_dump(argv[2], stdout) )
            return 0;
        fprintf(stderr, "torirspack: %s is not a units file this build reads\n", argv[2]);
        return 1;
    }
    if( strcmp(command, "client-ids") == 0 )
    {
        if( argc != 4 && argc != 5 )
        {
            usage();
            return 2;
        }
        return TorirsPack_ClientIdsCheck(argv[2], argv[3], argc == 5 ? atoi(argv[4]) : 243,
                                         stdout) == 0
                   ? 0
                   : 1;
    }
    if( strcmp(command, "compare-server") == 0 )
    {
        if( argc != 6 || strcmp(argv[4], "--content") != 0 )
        {
            usage();
            return 2;
        }
        return TorirsPack_CompareServer(argv[2], argv[3], argv[5], stdout) ? 0 : 1;
    }
    if( strcmp(command, "compare-scripts") == 0 )
    {
        if( argc != 4 )
        {
            usage();
            return 2;
        }
        return TorirsPack_CompareScripts(argv[2], argv[3], stdout) ? 0 : 1;
    }
    if( strcmp(command, "compare-spawns") == 0 )
    {
        if( argc != 4 )
        {
            usage();
            return 2;
        }
        return compare_spawns(argv[2], argv[3]) ? 0 : 1;
    }
    for( int i = 3; i < argc; i++ )
    {
        if( strcmp(argv[i], "--out") == 0 && i + 1 < argc )
            out_dir = argv[++i];
        else if( strcmp(argv[i], "--client-out") == 0 && i + 1 < argc )
            client_out = argv[++i];
        else if( strcmp(argv[i], "--server-out") == 0 && i + 1 < argc )
            server_out = argv[++i];
        else if( strcmp(argv[i], "--client") == 0 && i + 1 < argc )
            client_dir = argv[++i];
        else if( strcmp(argv[i], "--base") == 0 && i + 1 < argc )
            base = argv[++i];
        else if( strcmp(argv[i], "--rev") == 0 && i + 1 < argc )
            rev = argv[++i];
        else if( strcmp(argv[i], "--state") == 0 && i + 1 < argc )
            state_path = argv[++i];
        else if( strcmp(argv[i], "--previous-client") == 0 && i + 1 < argc )
            previous_client = argv[++i];
        else if( strcmp(argv[i], "--previous-state") == 0 && i + 1 < argc )
            previous_state = argv[++i];
        else if( strcmp(argv[i], "--previous-server") == 0 && i + 1 < argc )
            previous_server = argv[++i];
        else if( strcmp(argv[i], "--exact") == 0 )
            exact = 1;
        else if( strcmp(argv[i], "--verify-content") == 0 )
            verify_content = 1;
        else if( strcmp(argv[i], "--seed") == 0 )
            seed = 1;
        /* The labelled revision's own cache: a group its build refuses
         * (client.crcs) is read back from it to name the records and keys
         * that differ (cp_client_crcs_official). */
        else if( strcmp(argv[i], "--official") == 0 && i + 1 < argc )
            cp_client_crcs_official(argv[++i]);
        else if( strcmp(argv[i], "--scripts-dir") == 0 && i + 1 < argc )
            g_scripts_dir = argv[++i];
        else if( strcmp(argv[i], "--generation") == 0 && i + 1 < argc )
            gen_session = argv[++i];
        else if( strcmp(argv[i], "--client-base") == 0 && i + 1 < argc )
            gen_client_base = argv[++i];
        else if( strcmp(argv[i], "--scripts-unchanged") == 0 )
            gen_scripts_unchanged = 1;
        else if( strcmp(argv[i], "--resident") == 0 )
            resident = 1;
        else if( strcmp(argv[i], "--snapshot") == 0 )
            snapshot = 1;
        else
        {
            usage();
            return 2;
        }
    }
    is_client = strcmp(command, "client") == 0;
    is_server = strcmp(command, "server") == 0;
    is_build = strcmp(command, "build") == 0;
    if( strcmp(command, "check") != 0 && !is_client && !is_server && !is_build )
    {
        usage();
        return 2;
    }
    /* `--exact`: the client output is the revision's own cache, every group and
     * reference table re-stated from the statements beside the pack revconfig
     * (cp_exact.h). It reads no base cache, so --base is refused. */
    if( (previous_client || previous_state || previous_server) && !(exact && is_build) )
    {
        fprintf(stderr, "torirspack: --previous-client, --previous-server and --previous-state "
                        "are for `build --exact`\n");
        return 2;
    }
    if( !previous_client != !previous_state )
    {
        fprintf(stderr, "torirspack: --previous-client and --previous-state go together\n");
        return 2;
    }
    if( exact && (base || !(is_client || is_build)) )
    {
        fprintf(stderr, "torirspack: --exact is for `client` and `build`, and reads no base: "
                        "drop --base\n");
        return 2;
    }
    if( ((is_client || is_server) && !out_dir) || (is_build && (!client_out || !server_out)) ||
        (client_dir && !is_server) )
    {
        usage();
        return 2;
    }
    if( seed && !(exact && is_build && state_path && !gen_session) )
    {
        fprintf(stderr, "torirspack: --seed is for `build --exact --state FILE` into folders of its own "
                        "(not a generation)\n");
        return 2;
    }

    /* Who builds (torirspack_seed.h): named before any read is noted. A
     * state this build writes loses its builder and seed files now, so a
     * build that dies leaves neither. A previous pair another torirspack
     * built is not followed: only its ids are carried over. */
    (void)TorirsPack_BuilderId();
    if( state_path && is_build )
        TorirsPack_BuilderForget(state_path);
    ids_state = previous_state;
    if( previous_state )
    {
        char why[600];

        if( !TorirsPack_BuilderSame(previous_state, why, sizeof(why)) )
        {
            printf("torirspack: the previous build is not followed: %s; only its ids are carried over\n", why);
            previous_client = NULL;
            previous_server = NULL;
            previous_state = NULL;
        }
    }

    /* What the build reads, kept beside its state (`<state>.reads`) for the
     * next build, and checked against the previous build's record of it
     * (--previous-*): cp_prevbuild.h. Only a full `build --exact` keeps it.
     * The outputs and the state are the build's own, never what it read. */
    struct CP_PrevBuild prevbuild;
    int tracking = exact && is_build && state_path;
    char units_path[1200] = "";
    char previous_units[1200] = "";

    memset(&prevbuild, 0, sizeof(prevbuild));
    /* --verify-content: nothing of the previous pair is trusted by size and
     * mtime (its reads, its server output's input manifest, its gathering):
     * every input is read, as a build from nothing reads it. The previous
     * state still carries the ids, and the exact finish's memo is keyed by
     * content hashes, so the pair is the one the following build writes. */
    if( verify_content && previous_state )
        printf("torirspack: --verify-content: every input is read; the previous pair is "
               "trusted for nothing\n");
    if( verify_content )
        previous_server = NULL;
    if( tracking )
    {
        cp_track_begin_time();
        const char* ignored[6] = { client_out, server_out, state_path, previous_client,
                                   previous_server, previous_state };

        for( int i = 0; i < 6; i++ )
        {
            if( ignored[i] )
                cp_track_ignore(ignored[i]);
        }
        /* The development store's own files (its current generation, its
         * state, the generations) are this build's outputs and inputs of the
         * store, never of the content. */
        if( gen_session )
        {
            char store[1200];

            snprintf(store, sizeof(store), "%s/%s", gen_session, DEVSTORE_DIR);
            cp_track_ignore(store);
        }
        /* The previous pair is published: read, linked from, never written. */
        if( previous_client )
            cp_track_protect(previous_client);
        if( previous_server )
            cp_track_protect(previous_server);
        snprintf(units_path, sizeof(units_path), "%s.reads", state_path);
        if( previous_state && !verify_content )
            snprintf(previous_units, sizeof(previous_units), "%s.reads", previous_state);
        g_res.resident = resident;
        g_res.snapshot = snapshot;
        cp_exact_memo_hold(resident, snapshot);
        if( resident && g_res.have && previous_units[0] )
            cp_prevbuild_start_units(&prevbuild, &g_res.units);
        else
            cp_prevbuild_start(&prevbuild, previous_units[0] ? previous_units : NULL);
        tracking = prevbuild.tracking;
        /* Each config type's files and records as this build read them
         * (`<state>.records`), so the next packs only the records that moved
         * (cachepack/cp_records.h). */
        if( tracking )
        {
            char previous_records[1200];

            snprintf(previous_records, sizeof(previous_records), "%s.records",
                     previous_state ? previous_state : "");
            if( resident && g_res.have && previous_state )
                cp_records_start_held();
            else
                cp_records_start(previous_state && !verify_content ? previous_records : NULL);
        }
        if( !tracking )
            printf("torirspack: this build cannot see what it reads (no --wrap at link): "
                   "nothing is taken from a previous build\n");
    }
    /* The service's layout, names and stand-in, kept from its previous
     * build when nothing they were made from moved. */
    int reused = 0;

    if( resident && g_res.open )
    {
        char why[1400] = "";

        if( strcmp(g_res.layout, path) != 0 || !tracking || !g_res.have )
            snprintf(why, sizeof(why), "no build of this layout is held");
        else if( layout_moved(why, sizeof(why)) )
            ;
        else if( !cp_prevbuild_session_replay(&prevbuild) )
            snprintf(why, sizeof(why), "a file the layout or the names were read from moved");
        else
            reused = 1;
        if( !reused )
        {
            printf("torirspack: the layout is loaded again: %s\n", why);
            TorirsPack_Progress("the layout is loaded again: %s", why);
            resident_close();
        }
    }
    if( resident )
        S = &g_res.session;
    /* The layout, the names and the walk are the previous build's: a read
     * set is asked only of its reads that bear a listed name. */
    cp_prevbuild_fast_same(reused);
    if( reused )
        ok = 1;
    else
    {
        /* A build into a fresh folder (a RUN's next generation) carries the ids
         * over from the previous build's state when its own is not there yet. */
        const char* state_in = state_path;
        struct stat info;

        if( state_path && ids_state && stat(state_path, &info) != 0 )
            state_in = ids_state;
        ok = session_load(S, path, state_in);
        if( resident && ok )
            layout_remember(S);
    }
    S->previous_server = previous_server;
    if( tracking )
    {
        S->prevbuild = &prevbuild;
        snprintf(S->gathered_out, sizeof(S->gathered_out), "%s.gathered", state_path);
        if( previous_state )
            snprintf(S->gathered_in, sizeof(S->gathered_in), "%s.gathered",
                     previous_state);
        /* The ids decide records and names: the next build compares the ids
         * in effect (the state this build will write), not the file it read.
         * A first build reads none and a second reads what the first wrote,
         * and both have the same ids. */
        /* The compiled scripts (the layout's [sources] scripts, or
         * --scripts-dir) feed the server output only, which reuses a script
         * group by the input manifest's hash of its blob: no unit's reuse
         * hangs on them. A new script (scripts.pack one line longer) rebuilt
         * the whole pair (2026-12-13, maped-live-e2e-extras). */
        if( S->loaded && (g_scripts_dir || S->carried.sources.scripts[0]) )
        {
            const char* scripts = g_scripts_dir ? g_scripts_dir : S->carried.sources.scripts;

            cp_track_ignore(scripts);
            cp_prevbuild_forget_under(&prevbuild, scripts);
        }
        /* The spawn list likewise: the layout only asks whether it is there
         * (torirspack_policy.c), and its lines feed the server's spawns index
         * alone, built from them every build. Kept as a read of the layout, a
         * spawn file added (the list one line longer) packed every index
         * again (2026-12-14, maped-live-e2e "RUN (spawn) follows the previous
         * generation"). */
        if( S->loaded && S->carried.sources.spawns[0] )
            cp_prevbuild_forget_under(&prevbuild, S->carried.sources.spawns);
        /* Each type's name tables are read for its own index (the configs
         * index): a record's new name moves that index, not the S-> */
        if( S->loaded )
        {
            for( int t = 0; t < S->config.type_count; t++ )
            {
                const struct RSCache_PackRevType* type = S->config.types[t];

                for( int k = 0; k < type->table_count; k++ )
                    cp_prevbuild_layout_table(&prevbuild, type->tables[k].path,
                                              (int32_t)type->index);
            }
            /* And each type's list beside the layout (<type>.packsources, and
             * script.packsources for the .constant files the records read):
             * a line added or taken out (a record file the editor made, a
             * cache record's world copy) moves the configs index and the
             * types whose files changed, not the session. As reads of the
             * session, a world copy of one floor packed every index again
             * (2026-12-14, maped-live-e2e "RUN (loc)"). */
            if( S->config.type_count > 0 )
            {
                const char* slash = strrchr(S->config.path, '/');
                const char* back = strrchr(S->config.path, '\\');
                char list[1400];
                int const dir_length = (int)((back && (!slash || back > slash) ? back : slash) - S->config.path);

                assert(slash || back);
                for( int t = 0; t < S->config.type_count; t++ )
                {
                    snprintf(list, sizeof(list), "%.*s/%s.packsources", dir_length, S->config.path,
                             S->config.types[t]->name);
                    cp_prevbuild_layout_table(&prevbuild, list, (int32_t)S->config.types[t]->index);
                }
                snprintf(list, sizeof(list), "%.*s/script.packsources", dir_length, S->config.path);
                cp_prevbuild_layout_table(&prevbuild, list, (int32_t)S->config.types[0]->index);
            }
            /* And every folder of the records: a record file made there (Copy
             * to new), or a name table probed and then made (a world's first
             * underlay), moves the configs index alone. */
            if( S->config.type_count > 0 )
            {
                for( int r = 0; r < S->carried.sources.root_count; r++ )
                {
                    char root[1600];

                    snprintf(root, sizeof(root), "%s/%s", S->carried.sources.content,
                             S->carried.sources.roots[r]);
                    cp_prevbuild_layout_root(&prevbuild, root,
                                             (int32_t)S->config.types[0]->index);
                }
            }
        }
        if( S->loaded )
        {
            size_t length = 0;
            char* text = RSCache_PackRevStateWrite(&S->config, &length);

            assert(text);
            cp_prevbuild_note_bytes(&prevbuild, "@state", text, length);
            RSCache_PackRevStateFree(text);
        }
        /* A content tree under an output folder would be read untracked. */
        if( S->loaded && cp_track_ignored(S->carried.sources.content) )
        {
            printf("torirspack: the content tree is inside an output folder: nothing is taken "
                   "from a previous build\n");
            cp_records_end(NULL);
            cp_prevbuild_end(&prevbuild, NULL);
            tracking = 0;
            S->prevbuild = NULL;
            S->gathered_in[0] = '\0';
            S->gathered_out[0] = '\0';
        }
    }
    if( S->loaded && !reused )
        print_counts(S);
    if( !ok )
    {
        fprintf(stderr, "torirspack: %s does not check\n", path);
        session_free(S);
        if( resident )
            memset(S, 0, sizeof(*S));
        return 1;
    }

    if( is_client || is_server || is_build )
    {
        struct CP_Ctx ctx_local;
        struct CP_Ctx* C = &ctx_local;
        struct RSCache_PackRevError err;
        struct RSCache_PackStamp stamp;
        uint32_t master_crc = 0;
        /* Each output directory is replaced whole (torirs_pack_lock.h): the
         * build writes a staging directory beside it, holding that one's lock
         * exclusive, and only a build that succeeded is swapped into place,
         * under the targets' locks, server before client (the order a
         * reading server takes them). Until then the old cache stays whole
         * and readable; a failed or interrupted build leaves it untouched. */
        const char* targets[2] = { is_build ? server_out : (is_server ? out_dir : NULL),
                                   is_build ? client_out : (is_client ? out_dir : NULL) };
        struct ToriRSServerPackStage stages[2];
        int stage_count = 0;
        int server_stage = -1;
        int client_stage = -1;

        memset(stages, 0, sizeof(stages));
        for( int t = 0; t < 2; t++ )
        {
            int begun;

            if( !targets[t] )
                continue;
            cp_track_suspend();
            begun = ToriRSServer_PackStageBegin(&stages[stage_count], targets[t], "torirspack");
            cp_track_resume();
            if( !begun )
            {
                fprintf(stderr, "torirspack: nothing written; %s is as it was\n", targets[t]);
                for( int k = 0; k < stage_count; k++ )
                    ToriRSServer_PackStageAbort(&stages[k]);
                session_free(S);
                return 1;
            }
            if( t == 0 )
                server_stage = stage_count;
            else
                client_stage = stage_count;
            stage_count++;
        }

        if( resident )
            C = &g_res.ctx;
        if( reused )
        {
            /* The open context: this build's own fields set again below. */
            C->gen_partial = 0;
            C->gen_skipped = 0;
            C->gen_number = 0;
            C->prevbuild = NULL;
            C->exact_previous[0] = '\0';
            C->exact_memo_in[0] = '\0';
            C->exact_memo_out[0] = '\0';
        }
        else
        {
            memset(C, 0, sizeof(*C));
            C->warn_limit = 20;
        }
        C->resident = resident;
        memset(&gen_delta, 0, sizeof(gen_delta));
        if( gen_session )
        {
            char why[512] = "";
            uint32_t current = DevStore_Current(gen_session);

            gen_writer = DevStore_WriterBegin(gen_session, current, gen_client_base, "", why, sizeof(why));
            if( !gen_writer )
            {
                fprintf(stderr, "torirspack: the generation does not begin: %s\n", why);
                for( int k = 0; k < stage_count; k++ )
                    ToriRSServer_PackStageAbort(&stages[k]);
                session_free(S);
                return 1;
            }
            C->gen_partial = previous_client && current != DEVSTORE_GEN_NONE;
            C->gen_number = DevStore_WriterGeneration(gen_writer);
            S->gen_partial = C->gen_partial && previous_server;
            S->gen_scripts_unchanged = gen_scripts_unchanged;
            S->resident = resident;
            /* No spawn file and no spawn.packsources in the trusted list: the
             * spawns index stands. */
            {
                int count = 0;
                const char* const* listed = cp_prevbuild_trusted_paths(&count);

                S->gen_spawns_unchanged = listed != NULL;
                for( int k = 0; k < count; k++ )
                {
                    size_t n = strlen(listed[k]);

                    if( (n >= 6 && strcmp(listed[k] + n - 6, ".spawn") == 0) ||
                        (n >= 17 && strcmp(listed[k] + n - 17, "spawn.packsources") == 0) )
                        S->gen_spawns_unchanged = 0;
                }
            }
        }
        if( tracking )
        {
            for( int k = 0; k < stage_count; k++ )
                cp_track_ignore(stages[k].staged);
            C->prevbuild = &prevbuild;
        }
        /* An exact build starts from an empty stand-in beside the staged client
         * output, never from a base cache (cachepack pack --revconfig --exact). */
        if( exact )
        {
            /* The service's stand-in stays open between builds, in the
             * session's state (no build's scratch folder). */
            if( resident && gen_session )
                snprintf(C->rev_empty_base, sizeof(C->rev_empty_base), "%s/%s/state/stand-in", gen_session,
                         DEVSTORE_DIR);
            else
                snprintf(C->rev_empty_base, sizeof(C->rev_empty_base), "%s.exact-empty",
                         stages[client_stage].staged);
            if( !reused )
                exact_empty_remove(C->rev_empty_base);
            if( tracking )
                cp_track_stand_in(C->rev_empty_base);
            /* The previous build of this layout (a RUN's last pair): what its
             * exact finish compressed, and how (`<state>.memo` beside each
             * state file). Only its outputs are read; it is never changed. */
            if( state_path )
                snprintf(C->exact_memo_out, sizeof(C->exact_memo_out), "%s.memo", state_path);
            if( previous_client && previous_state )
            {
                snprintf(C->exact_previous, sizeof(C->exact_previous), "%s", previous_client);
                snprintf(C->exact_memo_in, sizeof(C->exact_memo_in), "%s.memo",
                         previous_state);
            }
        }
        build_phase(NULL);
        if( !reused )
        {
            ok = cp_rev_open(C, &S->config, base, rev, &err);
            if( !ok )
                print_error(&err);
        }
        build_phase("open");
        /* A config type's unit notes what it asked of the names loaded here
         * (cp_incremental.h, CP_TypeRecord); asked again against them. */
        if( ok && tracking )
            cp_prevbuild_pseudo_checker(cp_type_unit_same, C);
        /* The layout's own keys win over any beside the base cache: they are
         * the ones the client output carries. */
        if( ok && !reused && S->carried.sources.keys[0] )
        {
            int count = RSCache_XteaConfigLoadKeys(S->carried.sources.keys);

            ok = count > 0;
            if( ok )
                printf("torirspack: %d map key(s) from %s\n", count,
                       S->carried.sources.keys);
            else
                fprintf(stderr, "torirspack: %s holds no keys\n", S->carried.sources.keys);
        }
        int client_reused = 0;

        /* Again: a read of the compiled scripts after the layout's (spelled
         * straight, not through pack/<w>/../..) is no session read either. */
        if( tracking && S->loaded && (g_scripts_dir || S->carried.sources.scripts[0]) )
            cp_prevbuild_forget_under(&prevbuild, g_scripts_dir ? g_scripts_dir
                                                                : S->carried.sources.scripts);
        if( tracking )
            cp_prevbuild_session_end(&prevbuild);
        if( ok && (is_client || is_build) )
        {
            const char* dir = stages[client_stage].staged;

            /* Nothing the client output was made from moved: it is the previous
             * one, linked, with its memo; no index is built and no group
             * compressed. The server output is built as always. */
            if( tracking && previous_client && !gen_session && cp_prevbuild_all_same(&prevbuild) )
            {
                int linked = 0;

                cp_track_suspend();
                client_reused = make_dir(dir) && reuse_client(previous_client, dir, &linked) &&
                                linked > 0 &&
                                copy_file_whole(C->exact_memo_in, C->exact_memo_out) &&
                                disk_master_crc(dir, &master_crc);
                cp_track_resume();
                /* A half-linked folder is unlinked before the build writes into it:
                 * a write through a link would change the published pair. */
                if( !client_reused && linked > 0 )
                {
                    exact_empty_remove(dir);
                    make_dir(dir);
                }
                if( client_reused )
                {
                    cp_prevbuild_carry_all(&prevbuild);
                    printf("torirspack: nothing the client output reads moved: %d cache "
                           "file(s) linked from %s\n",
                           linked, previous_client);
                }
            }
            build_phase("client folder check");
            if( !client_reused )
                ok = make_dir(dir) && cp_rev_build(C, &S->config, "client", dir,
                                                   &master_crc, &err);
            build_phase("client indexes");
            if( ok && S->carried.sources.keys[0] )
                ok = copy_keys(S->carried.sources.keys, dir);
            /* The exact finish rewrites every container and reference table, so
             * the stamp's master CRC is read back from the bytes on disk after
             * it: a pre-finish value could never match the cache served. */
            if( ok && exact && !client_reused )
            {
                if( !cp_exact_tree_states(C) )
                {
                    fprintf(stderr, "torirspack: --exact: the layout states no tables (no "
                                    "<index>.groups beside %s)\n", path);
                    ok = 0;
                }
                else if( !cp_exact_finish(C, dir) )
                {
                    fprintf(stderr, "torirspack: the exact finish of the client output failed "
                                    "(see above)\n");
                    ok = 0;
                }
                /* A partial folder's master index is no cache's: the
                 * generation's is read from the writer below. */
                else if( !C->gen_partial )
                    ok = disk_master_crc(dir, &master_crc);
                build_phase("exact finish");
            }
            if( ok )
                printf("torirspack: wrote the client output for %s: master index CRC %08x%s\n",
                       stages[client_stage].target, master_crc, exact ? " (exact)" : "");
            else if( err.message[0] )
                print_error(&err);
            /* The generation's client half is what moved, over the current
             * one: its master index is the generation's, not this folder's. */
            if( ok && gen_writer )
            {
                char why[512] = "";
                char master_why[256] = "";
                struct RSCache_Dat2Disk* view;
                uint8_t* master = NULL;
                size_t master_size = 0;

                ok = DevStore_WriterTakeHalf(gen_writer, DEVSTORE_HALF_CLIENT, dir, C->gen_partial, &gen_delta,
                                             why, sizeof(why));
                if( !ok )
                    fprintf(stderr, "torirspack: the generation's client half: %s\n", why);
                view = ok ? DevStore_WriterView(gen_writer, DEVSTORE_HALF_CLIENT) : NULL;
                if( view )
                    master = RSCache_MasterIndexBuild(view, &master_size, &master_crc, master_why,
                                                      sizeof(master_why));
                if( ok && !master )
                {
                    fprintf(stderr, "torirspack: the generation's master index: %s\n", master_why);
                    ok = 0;
                }
                RSCache_MasterIndexFree(master);
                RSCache_Dat2DiskFree(view);
                build_phase("generation: client half");
            }
            if( ok && is_build )
            {
                build_stamp(S, master_crc, &stamp);
                ok = TorirsPack_StampWriteClient(dir, &stamp);
            }
            if( ok && gen_writer )
            {
                char path[1300];
                size_t size = 0;
                char* bytes;

                snprintf(path, sizeof(path), "%s/%s", dir, TORIRSPACK_STAMP_FILE);
                bytes = read_all(path, &size);
                ok = bytes != NULL;
                if( ok )
                    DevStore_WriterSideFile(gen_writer, DEVSTORE_HALF_CLIENT, TORIRSPACK_STAMP_FILE,
                                            (const uint8_t*)bytes, size);
                free(bytes);
            }
        }
        if( ok && is_server )
        {
            if( client_dir )
            {
                /* The master CRC of the client cache named, from its own
                 * reference tables (it need not carry a pack.stamp). */
                long client_lock = ToriRSServer_PackLockShared(client_dir);
                struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(client_dir);
                char why[512] = "";
                uint8_t* master = NULL;
                size_t size = 0;

                ToriRSServer_PackUnlock(client_lock);
                if( disk )
                    master = RSCache_MasterIndexBuild(disk, &size, &master_crc, why, sizeof(why));
                ok = master != NULL;
                RSCache_MasterIndexFree(master);
                RSCache_Dat2DiskFree(disk);
                if( !ok )
                    fprintf(stderr, "torirspack: %s: no master index %s\n", client_dir, why);
            }
            else
                printf("torirspack: no --client: the stamp's master CRC is 0, which matches no "
                       "client cache\n");
            build_stamp(S, master_crc, &stamp);
        }
        if( ok && (is_server || is_build) )
            ok = write_server(S, C, &stamp, stages[server_stage].staged);
        build_phase("server output");
        if( resident && ok )
        {
            /* Kept open for the next build; what one build hands the
             * server's gathering is not. */
            cp_merge_stash_free();
            snprintf(g_res.layout, sizeof(g_res.layout), "%s", path);
            g_res.open = 1;
        }
        else
        {
            cp_rev_close(C);
            if( C->rev_empty_base[0] )
                exact_empty_remove(C->rev_empty_base);
            if( resident )
            {
                resident_server_hold();
                session_free(S);
                memset(S, 0, sizeof(*S));
                memset(C, 0, sizeof(*C));
                g_res.open = 0;
            }
        }
        if( ok )
        {
            char why[1024];

            ok = ToriRSServer_PackStageCommit(stages, stage_count, "torirspack", why, sizeof(why));
            if( ok )
                for( int k = 0; k < stage_count; k++ )
                    printf("torirspack: %s replaced\n", stages[k].target);
            else
                fprintf(stderr, "torirspack: not swapped into place: %s; every output is as it "
                                "was\n",
                        why);
        }
        else
        {
            for( int k = 0; k < stage_count; k++ )
            {
                ToriRSServer_PackStageAbort(&stages[k]);
                fprintf(stderr, "torirspack: the build failed; %s is as it was\n",
                        stages[k].target);
            }
        }
        build_phase("close and swap");
        if( gen_writer )
        {
            char why[512] = "";

            if( ok )
            {
                ok = DevStore_WriterTakeHalf(gen_writer, DEVSTORE_HALF_SERVER, server_out, S->gen_partial,
                                             &gen_delta, why, sizeof(why));
                if( !ok )
                    fprintf(stderr, "torirspack: the generation's server half: %s\n", why);
            }
            /* The service's scripts manifest: the units its compiler moved. */
            if( ok && resident )
            {
                ok = TorirsPack_SubmitScriptsPublish(gen_writer, &gen_delta, why, sizeof(why));
                if( !ok )
                    fprintf(stderr, "torirspack: %s\n", why);
            }
            /* An added server record's name, from the layout this build
             * loaded: a live world takes it into its symbol table. */
            for( int r = 0; ok && r < gen_delta.server_record_count; r++ )
            {
                struct DevStore_DeltaRecord* rec = &gen_delta.server_records[r];

                if( rec->change != DEVSTORE_ADDED || rec->name )
                    continue;
                for( int i = 0; i < S->config.index_count && !rec->name; i++ )
                {
                    const struct RSCache_PackRevIndex* index = &S->config.indexes[i];

                    if( index->id != 2 )
                        continue;
                    for( int g = 0; g < index->group_count; g++ )
                    {
                        const struct RSCache_PackRevRecord* found;

                        if( !index->groups[g].type || (int)index->groups[g].id != rec->type )
                            continue;
                        found = RSCache_PackRevRecordFind(index->groups[g].type, (uint32_t)rec->id);
                        if( found && found->name )
                        {
                            rec->name = strdup(found->name);
                            assert(rec->name);
                        }
                        break;
                    }
                }
            }
            if( ok && gen_delta.client_group_count == 0 && gen_delta.server_group_count == 0 )
            {
                DevStore_WriterAbort(gen_writer);
                printf("torirspack: no group of either half differs: no generation is published\n");
            }
            else if( ok && TorirsPack_GenCancelled() )
            {
                DevStore_WriterAbort(gen_writer);
                printf("torirspack: cancelled: no generation is published\n");
                ok = 0;
            }
            else if( ok )
            {
                uint32_t made = DevStore_WriterGeneration(gen_writer);

                ok = DevStore_WriterCommit(gen_writer, &gen_delta, why, sizeof(why));
                if( ok )
                    printf("torirspack: generation %u published\n", (unsigned)made);
                else
                    fprintf(stderr, "torirspack: the generation did not publish: %s\n", why);
            }
            else
                DevStore_WriterAbort(gen_writer);
            gen_writer = NULL;
            DevStore_DeltaFree(&gen_delta);
            build_phase("generation: server half and publish");
        }
        if( ok && state_path )
            ok = write_state(S, state_path);
        build_phase("state: the ids");
        if( tracking )
        {
            printf("torirspack: %ld asset group(s) taken from the previous build, %ld built\n",
                   prevbuild.reused, prevbuild.built);
            {
                char records[1300];

                snprintf(records, sizeof(records), "%s.records", state_path);
                if( !cp_records_end_keep(ok && (!resident || snapshot) ? records : NULL,
                                         resident ? (ok ? 1 : 2) : 0) )
                {
                    fprintf(stderr, "torirspack: cannot write %s\n", records);
                    ok = 0;
                }
            }
            build_phase("state: the record index");
            if( !cp_prevbuild_end_units(&prevbuild, ok && (!resident || snapshot) ? units_path : NULL,
                                        resident ? &g_res.units : NULL, !ok) )
            {
                fprintf(stderr, "torirspack: cannot write %s\n", units_path);
                ok = 0;
            }
            build_phase("state: the units");
            /* The gathering goes in with the units it was checked against. */
            {
                char fresh[1300];

                snprintf(fresh, sizeof(fresh), "%s.new", S->gathered_out);
                remove(S->gathered_out);
                if( !ok || rename(fresh, S->gathered_out) != 0 )
                    remove(fresh);
                /* And the server's containers (server_memo_write). */
                {
                    char memo[1300];

                    server_memo_path(S->gathered_out, memo, sizeof(memo));
                    snprintf(fresh, sizeof(fresh), "%s.new", memo);
                    remove(memo);
                    if( !ok || rename(fresh, memo) != 0 )
                        remove(fresh);
                }
            }
            if( resident )
                resident_settle(ok);
            cp_exact_memo_settle(ok);
            S->prevbuild = NULL;
            tracking = 0;
            build_phase("state, records and reads written");
        }
    }
    if( tracking )
    {
        cp_records_end(NULL);
        cp_prevbuild_end(&prevbuild, NULL);
    }
    else
        printf("torirspack: %s checks\n", path);
    /* Who built it, and (--seed) the seed file: last, after the pair and
     * every file of its state are in place. */
    if( ok && is_build && state_path )
    {
        if( !TorirsPack_BuilderWrite(state_path) )
            printf("torirspack: %s.builder not written: no later build follows this one\n", state_path);
        if( seed && !TorirsPack_SeedWrite(state_path, path, client_out, server_out) )
            ok = 0;
    }
    if( !resident || !g_res.open )
        session_free(S);
    if( resident && !g_res.open )
        memset(S, 0, sizeof(*S));
    if( resident && !ok )
        resident_close();
    cp_prevbuild_fast_same(0);
    return ok ? 0 : 1;
}

int
main(
    int argc,
    char** argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    /* The editor's Submit build: the scripts, the generators and this
     * build, in one program (torirspack_submit.h). */
    if( argc >= 2 && strcmp(argv[1], "submit") == 0 )
        return TorirsPack_Submit(argc, argv, torirspack_command);
    if( argc >= 2 && (strcmp(argv[1], "stamp-unchanged") == 0 || strcmp(argv[1], "reads-unchanged") == 0 ||
                      strcmp(argv[1], "world-args") == 0) )
        return TorirsPack_SubmitTool(argc, argv);
    /* The development store's build and its service (torirspack_gen.h). */
    if( argc >= 2 && strcmp(argv[1], "gen") == 0 )
        return TorirsPack_Gen(argc, argv, torirspack_command);
    if( argc >= 2 && strcmp(argv[1], "verify") == 0 )
        return TorirsPack_Verify(argc, argv, torirspack_command);
    if( argc >= 2 && strcmp(argv[1], "serve") == 0 )
        return TorirsPack_Serve(argc, argv, torirspack_command);
    /* The development store's commands (torirspack_devstore.h). */
    if( argc >= 2 && TorirsPack_DevStoreIsCommand(argv[1]) )
        return TorirsPack_DevStoreCommand(argc, argv);
    return torirspack_command(argc, argv);
}
