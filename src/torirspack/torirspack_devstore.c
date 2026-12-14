/*
 * torirspack's development-store commands (torirspack_devstore.h).
 */
#include "torirspack_devstore.h"

#include "../devstore/devstore_write.h"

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
           strcmp(command, "materialize-half") == 0;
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
    fprintf(stderr, "torirspack: %s is not a store command\n", argv[1]);
    return 2;
}
