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
 *       new one after a build. (The server output is a later phase.)
 */
#include "torirspack_policy.h"

#include "cp_revconfig.h"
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
            "                         [--state FILE]\n");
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

int
main(
    int argc,
    char** argv)
{
    const char* command;
    const char* path;
    const char* out_dir = NULL;
    const char* base = NULL;
    const char* rev = NULL;
    const char* state_path = NULL;
    struct Session session;
    int ok;

    setvbuf(stdout, NULL, _IOLBF, 0);
    if( argc < 3 )
    {
        usage();
        return 2;
    }
    command = argv[1];
    path = argv[2];
    for( int i = 3; i < argc; i++ )
    {
        if( strcmp(argv[i], "--out") == 0 && i + 1 < argc )
            out_dir = argv[++i];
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
    if( strcmp(command, "check") != 0 && strcmp(command, "client") != 0 )
    {
        usage();
        return 2;
    }
    if( strcmp(command, "client") == 0 && !out_dir )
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

    if( strcmp(command, "client") == 0 )
    {
        struct CP_Ctx ctx;
        struct RSCache_PackRevError err;
        uint32_t master_crc = 0;

        if( torirspack_mkdir(out_dir) != 0 && errno != EEXIST )
        {
            fprintf(stderr, "torirspack: cannot create %s\n", out_dir);
            session_free(&session);
            return 1;
        }
        memset(&ctx, 0, sizeof(ctx));
        ctx.warn_limit = 20;
        ok = cp_rev_open(&ctx, &session.config, base, rev, &err) &&
             cp_rev_build(&ctx, &session.config, "client", out_dir, &master_crc, &err);
        if( ok )
            printf("torirspack: wrote the client output into %s: master index CRC %08x\n",
                   out_dir, master_crc);
        else
            print_error(&err);
        cp_rev_close(&ctx);
        if( ok && state_path )
            ok = write_state(&session, state_path);
    }
    else
        printf("torirspack: %s checks\n", path);
    session_free(&session);
    return ok ? 0 : 1;
}
