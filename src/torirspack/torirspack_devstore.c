/*
 * torirspack's development-store commands (torirspack_devstore.h).
 */
#include "mem/torirs_mem.h"
#include "torirspack_devstore.h"

#include "../devstore/devstore_write.h"

#include "cp_prevbuild.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif

static const char*
ds_arg(
    int argc,
    char** argv,
    const char* name)
{
    for( int i = 2; i + 1 < argc; i++ )
        if( strcmp(argv[i], name) == 0 )
            return argv[i + 1];
    return NULL;
}

static double
ds_now_ms(void)
{
#ifdef _WIN32
    LARGE_INTEGER f;
    LARGE_INTEGER n;

    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&n);
    return (double)n.QuadPart * 1000.0 / (double)f.QuadPart;
#else
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

static int
ds_mkdir(const char* path)
{
#ifdef _WIN32
    return _mkdir(path) == 0;
#else
    return mkdir(path, 0777) == 0;
#endif
}

int
TorirsPack_DevStoreIsCommand(const char* command)
{
    return strcmp(command, "gen-import") == 0 || strcmp(command, "materialize") == 0 ||
           strcmp(command, "materialize-half") == 0 || strcmp(command, "tools-stamp") == 0 ||
           strcmp(command, "tools-check") == 0 || strcmp(command, "scripts-manifest") == 0;
}

/* ---- the tools' freshness ---------------------------------------------------
 *
 * `make maped-world-tools` is the one way the session's tools are built; a
 * no-op of it costs 0.85 s on Linux and 7.5-10 s on Windows (a make's parse
 * of src/makefile), which an open of a world must not sit in. So the make
 * leaves a stamp beside the binaries: every source they are built from, its
 * size and full-resolution mtime, written after a successful build:
 *
 *   torirspack tools-stamp <stamp> <list file>     (one source path a line)
 *
 * and the open asks the stamp instead of make:
 *
 *   torirspack tools-check [<stamp>]               (default: beside this exe)
 *
 * exit 0 when every source is as stamped and none was racy when stamped (its
 * mtime not 2 s older than the stamp: then make is asked), 1 with the first
 * source that moved, 2 when there is no stamp. One stat per source (Windows:
 * each folder listed once, side by side), no make.
 *
 *   torirspack-tools-stamp 1
 *   stamped <ns>
 *   F <size> <mtime ns> <absolute path>
 */
#define TOOLS_STAMP_HEADER "torirspack-tools-stamp 1"
#define TOOLS_STAMP_FILE "torirspack.tools.stamp"
#define TOOLS_RACY_NS 2000000000ll

static int64_t
ds_now_ns(void)
{
    /* Seconds are enough: the racy margin is 2 s. */
    return (int64_t)time(NULL) * 1000000000ll;
}

static int
ds_tools_stamp(
    const char* stamp,
    const char* list)
{
    FILE* in = fopen(list, "rb");
    char line[4096];
    char** paths = NULL;
    int count = 0;
    int capacity = 0;
    FILE* out;
    char tmp[1300];
    int ok = 1;

    if( !in )
    {
        fprintf(stderr, "torirspack tools-stamp: %s does not read\n", list);
        return 1;
    }
    while( fgets(line, sizeof(line), in) )
    {
        char canon[4096];
        size_t n = strcspn(line, "\r\n");

        line[n] = '\0';
        /* make's $(file) writes the list space-separated on one line. */
        for( char* tok = strtok(line, " "); tok; tok = strtok(NULL, " ") )
        {
            if( !cp_path_canonical(tok, canon, sizeof(canon)) )
                continue;
            if( count == capacity )
            {
                capacity = capacity ? capacity * 2 : 256;
                paths = ToriMem_Realloc(ToriMem_ServerContent(), paths, (size_t)capacity * sizeof(*paths));
            }
            paths[count++] = ToriMem_Strdup(ToriMem_ServerContent(), canon);
        }
    }
    fclose(in);
    cp_files_prefetch((const char* const*)paths, count);
    snprintf(tmp, sizeof(tmp), "%s.tmp", stamp);
    out = fopen(tmp, "wb");
    if( !out )
        ok = 0;
    if( ok )
        fprintf(out, "%s\nstamped %lld\n", TOOLS_STAMP_HEADER, (long long)ds_now_ns());
    for( int i = 0; ok && i < count; i++ )
    {
        int found = 0;
        int64_t size = -1;
        int64_t mtime = -1;

        cp_file_now(paths[i], &found, &size, &mtime);
        if( found != 1 )
            size = mtime = -1;
        fprintf(out, "F %lld %lld %s\n", (long long)size, (long long)mtime, paths[i]);
    }
    if( out && fclose(out) != 0 )
        ok = 0;
    remove(stamp);
    if( ok && rename(tmp, stamp) != 0 )
        ok = 0;
    for( int i = 0; i < count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), paths[i]);
    ToriMem_Free(ToriMem_ServerContent(), paths);
    if( !ok )
    {
        fprintf(stderr, "torirspack tools-stamp: %s did not write\n", stamp);
        return 1;
    }
    printf("torirspack tools-stamp: %d source(s) stamped in %s\n", count, stamp);
    return 0;
}

/* 0 fresh, 1 stale (why in `why`), 2 no stamp. */
int
TorirsPack_ToolsFresh(
    const char* stamp,
    char* why,
    size_t why_size)
{
    FILE* in = fopen(stamp, "rb");
    char line[4200];
    long long stamped = 0;
    char** paths = NULL;
    long long* sizes = NULL;
    long long* mtimes = NULL;
    int count = 0;
    int capacity = 0;
    int rc = 0;

    if( !in )
    {
        snprintf(why, why_size, "no tools stamp at %s (make maped-world-tools writes it)", stamp);
        return 2;
    }
    if( !fgets(line, sizeof(line), in) || strncmp(line, TOOLS_STAMP_HEADER, strlen(TOOLS_STAMP_HEADER)) != 0 ||
        !fgets(line, sizeof(line), in) || sscanf(line, "stamped %lld", &stamped) != 1 )
    {
        fclose(in);
        snprintf(why, why_size, "%s is not a tools stamp", stamp);
        return 2;
    }
    while( fgets(line, sizeof(line), in) )
    {
        long long size;
        long long mtime;
        int consumed = 0;

        line[strcspn(line, "\r\n")] = '\0';
        if( sscanf(line, "F %lld %lld %n", &size, &mtime, &consumed) != 2 || consumed == 0 )
            continue;
        if( count == capacity )
        {
            capacity = capacity ? capacity * 2 : 256;
            paths = ToriMem_Realloc(ToriMem_ServerContent(), paths, (size_t)capacity * sizeof(*paths));
            sizes = ToriMem_Realloc(ToriMem_ServerContent(), sizes, (size_t)capacity * sizeof(*sizes));
            mtimes = ToriMem_Realloc(ToriMem_ServerContent(), mtimes, (size_t)capacity * sizeof(*mtimes));
        }
        paths[count] = ToriMem_Strdup(ToriMem_ServerContent(), line + consumed);
        sizes[count] = size;
        mtimes[count] = mtime;
        count++;
    }
    fclose(in);
    cp_files_prefetch((const char* const*)paths, count);
    for( int i = 0; i < count && rc == 0; i++ )
    {
        int found = 0;
        int64_t size = -1;
        int64_t mtime = -1;

        cp_file_now(paths[i], &found, &size, &mtime);
        if( found != 1 )
            size = mtime = -1;
        if( size != sizes[i] || mtime != mtimes[i] )
        {
            snprintf(why, why_size, "%s moved since the tools were built", paths[i]);
            rc = 1;
        }
        else if( mtime >= 0 && mtime > stamped - TOOLS_RACY_NS )
        {
            snprintf(why, why_size, "%s was written within 2 s of the tools' build (racy)", paths[i]);
            rc = 1;
        }
    }
    for( int i = 0; i < count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), paths[i]);
    ToriMem_Free(ToriMem_ServerContent(), paths);
    ToriMem_Free(ToriMem_ServerContent(), sizes);
    ToriMem_Free(ToriMem_ServerContent(), mtimes);
    if( rc == 0 )
        snprintf(why, why_size, "%d source(s) as built", count);
    return rc;
}

static int
ds_tools_check(
    int argc,
    char** argv,
    const char* exe)
{
    char stamp[1300];
    char why[1400];
    double t0 = ds_now_ms();
    int rc;

    if( argc >= 3 )
        snprintf(stamp, sizeof(stamp), "%s", argv[2]);
    else
    {
        const char* slash = strrchr(exe, '/');
        const char* back = strrchr(exe, '\\');

        if( back && (!slash || back > slash) )
            slash = back;
        snprintf(stamp, sizeof(stamp), "%.*s%s", slash ? (int)(slash - exe + 1) : 0, exe, TOOLS_STAMP_FILE);
    }
    rc = TorirsPack_ToolsFresh(stamp, why, sizeof(why));
    printf("torirspack tools-check: %s: %s (%.0f ms)\n", rc == 0 ? "fresh" : rc == 1 ? "stale" : "unknown", why,
           ds_now_ms() - t0);
    return rc;
}

static int
ds_import(
    int argc,
    char** argv)
{
    const char* session = ds_arg(argc, argv, "--session");
    const char* pair = ds_arg(argc, argv, "--pair");
    const char* client_base = ds_arg(argc, argv, "--cache-base");
    const char* server_base = ds_arg(argc, argv, "--server-base");
    char why[1024] = "";
    uint32_t generation = 0;
    double t0 = ds_now_ms();

    if( !session || !pair || !client_base )
    {
        fprintf(stderr, "usage: torirspack gen-import --session <S> --pair <dir> --cache-base <dir> "
                        "[--server-base <dir>]\n");
        return 2;
    }
    if( !DevStore_ImportPair(session, pair, client_base, server_base ? server_base : "", &generation,
                             why, sizeof(why)) )
    {
        fprintf(stderr, "torirspack gen-import: %s\n", why);
        return 1;
    }
    printf("torirspack gen-import: generation %u of %s from %s in %.0f ms\n", (unsigned)generation,
           session, pair, ds_now_ms() - t0);
    return 0;
}

static int
ds_materialize_half(
    const char* half_dir,
    const char* out_dir)
{
    char why[1024] = "";
    double t0 = ds_now_ms();

    ds_mkdir(out_dir);
    if( !DevStore_Materialize(half_dir, out_dir, why, sizeof(why)) )
    {
        fprintf(stderr, "torirspack materialize: %s\n", why);
        return 0;
    }
    printf("torirspack materialize: %s -> %s in %.0f ms\n", half_dir, out_dir, ds_now_ms() - t0);
    return 1;
}

static int
ds_materialize(
    int argc,
    char** argv)
{
    const char* session = ds_arg(argc, argv, "--session");
    const char* gen = ds_arg(argc, argv, "--generation");
    const char* out = ds_arg(argc, argv, "--out");
    char half[1200];
    char out_half[1200];
    uint32_t generation;

    if( !session || !out )
    {
        fprintf(stderr, "usage: torirspack materialize --session <S> [--generation <n>] --out <dir>\n");
        return 2;
    }
    generation = gen ? (uint32_t)strtoul(gen, NULL, 10) : DevStore_Current(session);
    if( generation == DEVSTORE_GEN_NONE )
    {
        fprintf(stderr, "torirspack materialize: %s has no generation\n", session);
        return 1;
    }
    ds_mkdir(out);
    for( int k = 0; k < 2; k++ )
    {
        DevStore_HalfDir(session, generation, (enum DevStore_Half)k, half, sizeof(half));
        snprintf(out_half, sizeof(out_half), "%s/%s", out, k == 0 ? "client" : "server");
        if( !ds_materialize_half(half, out_half) )
            return 1;
    }
    return 0;
}

int
TorirsPack_DevStoreCommand(
    int argc,
    char** argv)
{
    if( strcmp(argv[1], "gen-import") == 0 )
        return ds_import(argc, argv);
    if( strcmp(argv[1], "materialize") == 0 )
        return ds_materialize(argc, argv);
    if( strcmp(argv[1], "tools-stamp") == 0 )
    {
        if( argc < 4 )
        {
            fprintf(stderr, "usage: torirspack tools-stamp <stamp> <list file>\n");
            return 2;
        }
        return ds_tools_stamp(argv[2], argv[3]);
    }
    if( strcmp(argv[1], "tools-check") == 0 )
        return ds_tools_check(argc, argv, argv[0]);
    if( strcmp(argv[1], "materialize-half") == 0 )
    {
        const char* half = ds_arg(argc, argv, "--half");
        const char* out = ds_arg(argc, argv, "--out");

        if( !half || !out )
        {
            fprintf(stderr, "usage: torirspack materialize-half --half <dir> --out <dir>\n");
            return 2;
        }
        return ds_materialize_half(half, out) ? 0 : 1;
    }
    /* `scripts-manifest <server half>`: the generation's scripts manifest
     * (devstore.h, its index of its own) as one text on stdout, byte for
     * byte sscompile's pack.manifest. */
    if( strcmp(argv[1], "scripts-manifest") == 0 )
    {
        char* text = NULL;
        size_t size = 0;

        if( argc != 3 )
        {
            fprintf(stderr, "usage: torirspack scripts-manifest <generation server half>\n");
            return 2;
        }
        if( !DevStore_ScriptsManifestText(argv[2], &text, &size) )
        {
            fprintf(stderr, "torirspack: %s holds no scripts manifest\n", argv[2]);
            return 1;
        }
        fwrite(text, 1, size, stdout);
        ToriMem_Free(ToriMem_ServerContent(), text);
        return 0;
    }
    fprintf(stderr, "torirspack: %s is not a store command\n", argv[1]);
    return 2;
}
