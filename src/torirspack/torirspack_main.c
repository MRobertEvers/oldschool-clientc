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
 *                    [--base DIR] [--rev NAME] [--state FILE]
 *       Both outputs from one load, one policy and one build state, stamped
 *       alike: the layout hash, the client output's master-index CRC and the
 *       wide set; the server cache holds it in its `stamp` group, the client
 *       cache beside its files as pack.stamp.
 *
 *   `client`, `server` and `build` hold each output directory's build lock,
 *   `<dir>/.pack.lock` (torirs_pack_lock.h), exclusive while they write it:
 *   a server reading the directory (TORIRSSERVER_SERVER_CACHE) holds it
 *   shared, and each waits for the other, saying so. A directory that already
 *   holds a cache is still refused: every build writes a fresh one.
 *
 *   torirspack stamp-check <client cache dir> <server cache dir>
 *       Exit 0 when the two belong to one build: the stamps match and the
 *       client cache's own master index is the one stamped. 1 otherwise.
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
 *       order, the event names, the lanes, the per-file ranges and the
 *       suppression counts. Prints the totals; exit 0 when nothing differs.
 */
#include "torirspack_compare.h"
#include "torirspack_mapspawns.h"
#include "torirspack_policy.h"
#include "torirspack_server.h"

#include "../torirsserver/torirs_pack_lock.h"

#include "cp_revconfig.h"
#include "dat2disk.h"
#include "rscache_packrevconfig.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <direct.h>
#define torirspack_mkdir(p) _mkdir(p)
#else
#define torirspack_mkdir(p) mkdir(p, 0755)
#endif

static void
usage(void)
{
    fprintf(stderr,
            "usage: torirspack check  <pack_revconfig> [--state FILE]\n"
            "       torirspack client <pack_revconfig> --out DIR [--base DIR] [--rev NAME]\n"
            "                         [--state FILE]\n"
            "       torirspack server <pack_revconfig> --out DIR [--client DIR] [--base DIR]\n"
            "                         [--rev NAME] [--state FILE]\n"
            "       torirspack build  <pack_revconfig> --client-out DIR --server-out DIR\n"
            "                         [--base DIR] [--rev NAME] [--state FILE]\n"
            "       torirspack stamp-check <client cache dir> <server cache dir>\n"
            "       torirspack compare-server <server pack dir> <server cache dir> --content DIR\n"
            "       torirspack compare-scripts <sscompile output dir> <server cache dir>\n"
            "       torirspack compare-spawns <pack_revconfig> <server cache dir>\n");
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
    printf("\n  sources: content %s, %d root(s), %d lane(s)%s%s\n", s->carried.sources.content,
           s->carried.sources.root_count, s->carried.sources.lane_count,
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

/* The stamp of this build: the layout hash, `master_crc`, the wide set. */
static void
build_stamp(
    const struct Session* s,
    uint32_t master_crc,
    struct RSCache_PackStamp* stamp)
{
    char tag[RSCACHE_PACKSTAMP_TAG_MAX + 1];
    uint32_t length = TorirsPack_StampTag(&s->carried.wide, tag, sizeof(tag));

    RSCache_PackStampInit(stamp, s->config.hash, master_crc, tag, length);
}

static int
layout_lists_group(
    const struct RSCache_PackRevConfig* config,
    int output,
    const char* name);

/* The server output of `s` into `out_dir`, stamped with `stamp`. */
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
    uint32_t crc = 0;
    int ok;

    if( output < 0 )
    {
        fprintf(stderr, "torirspack: %s has no [dat2_pack:server]\n", s->config.path);
        return 0;
    }
    if( !make_dir(out_dir) )
        return 0;
    memset(&spawns, 0, sizeof(spawns));
    server = TorirsPack_ServerNew(&s->config, output);
    ok = !s->carried.sources.scripts[0] ||
         TorirsPack_ServerScripts(server, s->carried.sources.scripts);
    if( ok && s->carried.sources.spawns[0] )
        ok = TorirsPack_MapSpawnsAdd(server, &s->config, output, &s->carried.sources, &spawns);
    else if( ok && layout_lists_group(&s->config, output, TORIRS_MAPSPAWNS_GROUP) )
    {
        fprintf(stderr, "torirspack: the server output lists a `%s` group, and the layout names "
                        "no [sources] spawns directory to fill it from\n",
                TORIRS_MAPSPAWNS_GROUP);
        ok = 0;
    }
    ok = ok && TorirsPack_ServerCollect(server, ctx);
    if( !ok )
        fprintf(stderr, "torirspack: the server records did not gather (see above)\n");
    if( ok )
    {
        ok = TorirsPack_ServerBuild(server, stamp, out_dir, &crc, &err);
        if( ok )
            printf("torirspack: wrote the server output into %s: master index CRC %08x\n",
                   out_dir, crc);
        else
            print_error(&err);
    }
    TorirsPack_ServerFree(server);
    ToriRSMapSpawns_EncodedFree(&spawns);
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
                output < 0 ? "no [dat2_pack:server]" : "no [sources] spawns");
        ok = 0;
    }
    if( ok )
    {
        ok = TorirsPack_MapSpawnsCollect(&session.config, output, session.carried.sources.content,
                                         session.carried.sources.spawns,
                                         session.carried.sources.lanes,
                                         session.carried.sources.lane_count, &text, &stats,
                                         &errors);
        for( int e = 0; e < errors.count; e++ )
            print_error(&errors.list[e]);
    }
    ok = ok && TorirsPack_MapSpawnsRead(server_dir, &index, &squares);
    if( ok )
    {
        differences = TorirsPack_MapSpawnsCompare(&text, &index, stdout);
        printf("torirspack: spawns: %d file(s), %d lane(s); text %d npc row(s) and %d obj "
               "row(s), %d suppression row(s) removing %d (%d matched nothing); index %d npc and "
               "%d obj in %d square(s), %d event(s), %u suppressed at build; %d difference(s)\n",
               stats.files, text.lane_count, stats.npc_rows, stats.obj_rows,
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

int
main(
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
    const char* rev = NULL;
    const char* state_path = NULL;
    struct Session session;
    int ok;
    int is_client;
    int is_server;
    int is_build;

    setvbuf(stdout, NULL, _IOLBF, 0);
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
    if( ((is_client || is_server) && !out_dir) || (is_build && (!client_out || !server_out)) ||
        (client_dir && !is_server) )
    {
        usage();
        return 2;
    }

    ok = session_load(&session, path, state_path);
    if( session.loaded )
        print_counts(&session);
    if( !ok )
    {
        fprintf(stderr, "torirspack: %s does not check\n", path);
        session_free(&session);
        return 1;
    }

    if( is_client || is_server || is_build )
    {
        struct CP_Ctx ctx;
        struct RSCache_PackRevError err;
        struct RSCache_PackStamp stamp;
        uint32_t master_crc = 0;
        /* Each output directory's build lock (torirs_pack_lock.h), exclusive
         * from before the first byte is written until the last: a server
         * reading the directory holds it shared, so it never sees half a
         * cache, and a build never writes under a server that is reading. In
         * order client then server, the same order every build takes them. */
        const char* lock_dirs[2] = { is_build ? client_out : (is_client ? out_dir : NULL),
                                     is_build ? server_out : (is_server ? out_dir : NULL) };
        long locks[2] = { -1, -1 };

        for( int l = 0; l < 2; l++ )
        {
            if( !lock_dirs[l] )
                continue;
            if( !make_dir(lock_dirs[l]) )
            {
                for( int k = 0; k < l; k++ )
                    ToriRSServer_PackUnlock(locks[k]);
                session_free(&session);
                return 1;
            }
            locks[l] = ToriRSServer_PackLockExclusive(lock_dirs[l], "torirspack");
            if( locks[l] < 0 )
            {
                fprintf(stderr, "torirspack: cannot lock %s/.pack.lock; nothing written\n",
                        lock_dirs[l]);
                for( int k = 0; k < l; k++ )
                    ToriRSServer_PackUnlock(locks[k]);
                session_free(&session);
                return 1;
            }
        }

        memset(&ctx, 0, sizeof(ctx));
        ctx.warn_limit = 20;
        ok = cp_rev_open(&ctx, &session.config, base, rev, &err);
        if( !ok )
            print_error(&err);
        if( ok && (is_client || is_build) )
        {
            const char* dir = is_build ? client_out : out_dir;

            ok = make_dir(dir) && cp_rev_build(&ctx, &session.config, "client", dir, &master_crc,
                                               &err);
            if( ok )
                printf("torirspack: wrote the client output into %s: master index CRC %08x\n",
                       dir, master_crc);
            else if( err.message[0] )
                print_error(&err);
            if( ok && is_build )
            {
                build_stamp(&session, master_crc, &stamp);
                ok = TorirsPack_StampWriteClient(dir, &stamp);
            }
        }
        if( ok && is_server )
        {
            if( client_dir )
            {
                /* The master CRC of the client cache named, from its own
                 * reference tables (it need not carry a pack.stamp). */
                struct RSCache_Dat2Disk* disk = RSCache_Dat2DiskNewReadOnlyFromDirectory(client_dir);
                char why[512] = "";
                uint8_t* master = NULL;
                size_t size = 0;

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
            build_stamp(&session, master_crc, &stamp);
        }
        if( ok && (is_server || is_build) )
            ok = write_server(&session, &ctx, &stamp, is_build ? server_out : out_dir);
        cp_rev_close(&ctx);
        for( int l = 1; l >= 0; l-- )
            ToriRSServer_PackUnlock(locks[l]);
        if( ok && state_path )
            ok = write_state(&session, state_path);
    }
    else
        printf("torirspack: %s checks\n", path);
    session_free(&session);
    return ok ? 0 : 1;
}
