/*
 * Who built a pair, and a pair a session may start from (torirspack_seed.h).
 *
 * Its reads run before a build begins noting what it reads (the builder's
 * hash, a seed's check) or after it has written its state (the seed file), so
 * none of them is one of the build's reads.
 */
#include "mem/torirs_mem.h"
#include "torirspack_seed.h"

#include <assert.h>
#include <limits.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#else
#include <unistd.h>
#endif

#define SEED_HEADER "torirspack-seed 1"
#define BUILDER_HEADER "torirspack-builder 1"
#define SEED_PATH_MAX 4096

static uint64_t
seed_fnv64(
    uint64_t hash,
    const void* data,
    size_t size)
{
    const uint8_t* bytes = data;

    for( size_t i = 0; i < size; i++ )
    {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

/* The size and hash of a file's bytes; 0 when it does not read. */
static int
seed_hash_file(
    const char* path,
    long long* out_size,
    uint64_t* out_hash)
{
    static uint8_t buffer[1 << 20];
    uint64_t hash = 1469598103934665603ull;
    long long size = 0;
    size_t got;
    FILE* f = fopen(path, "rb");

    if( !f )
        return 0;
    while( (got = fread(buffer, 1, sizeof(buffer), f)) > 0 )
    {
        hash = seed_fnv64(hash, buffer, got);
        size += (long long)got;
    }
    if( ferror(f) )
    {
        fclose(f);
        return 0;
    }
    fclose(f);
    *out_size = size;
    *out_hash = hash;
    return 1;
}

static int
seed_self_path(
    char* out,
    size_t out_size)
{
#ifdef _WIN32
    DWORD n = GetModuleFileNameA(NULL, out, (DWORD)out_size);
    return n > 0 && n < out_size;
#elif defined(__APPLE__)
    uint32_t size = (uint32_t)out_size;
    return _NSGetExecutablePath(out, &size) == 0;
#else
    ssize_t n = readlink("/proc/self/exe", out, out_size - 1);
    if( n <= 0 )
        return 0;
    out[n] = '\0';
    return 1;
#endif
}

uint64_t
TorirsPack_BuilderId(void)
{
    static int known;
    static uint64_t id;

    if( !known )
    {
        char self[SEED_PATH_MAX];
        long long size;

        known = 1;
        id = 0;
        if( !seed_self_path(self, sizeof(self)) || !seed_hash_file(self, &size, &id) )
            id = 0;
    }
    return id;
}

int
TorirsPack_BuilderWrite(const char* state_path)
{
    char path[SEED_PATH_MAX];
    FILE* out;
    uint64_t const id = TorirsPack_BuilderId();

    assert(state_path);
    if( id == 0 )
        return 0;
    snprintf(path, sizeof(path), "%s.builder", state_path);
    out = fopen(path, "wb");
    if( !out )
        return 0;
    fprintf(out, "%s %016llx\n", BUILDER_HEADER, (unsigned long long)id);
    return fclose(out) == 0;
}

void
TorirsPack_BuilderForget(const char* state_path)
{
    char path[SEED_PATH_MAX];

    assert(state_path);
    snprintf(path, sizeof(path), "%s.builder", state_path);
    remove(path);
    snprintf(path, sizeof(path), "%s.seed", state_path);
    remove(path);
}

/* The builder a `<state>.builder` or a seed's `builder` line names; 0 when
 * none. */
static uint64_t
seed_read_builder(const char* path)
{
    char line[256];
    unsigned long long id = 0;
    FILE* in = fopen(path, "rb");

    if( !in )
        return 0;
    if( !fgets(line, sizeof(line), in) || strncmp(line, BUILDER_HEADER " ", strlen(BUILDER_HEADER) + 1) != 0
        || sscanf(line + strlen(BUILDER_HEADER) + 1, "%llx", &id) != 1 )
        id = 0;
    fclose(in);
    return (uint64_t)id;
}

int
TorirsPack_BuilderSame(
    const char* state_path,
    char* why,
    size_t why_size)
{
    char path[SEED_PATH_MAX];
    uint64_t theirs;
    uint64_t const mine = TorirsPack_BuilderId();

    assert(state_path);
    assert(why);
    snprintf(path, sizeof(path), "%s.builder", state_path);
    theirs = seed_read_builder(path);
    if( mine == 0 )
    {
        snprintf(why, why_size, "this torirspack cannot read its own executable to name itself");
        return 0;
    }
    if( theirs == 0 )
    {
        snprintf(why, why_size, "%s names no builder", path);
        return 0;
    }
    if( theirs != mine )
    {
        snprintf(why, why_size, "it was built by another torirspack (builder %016llx, this one %016llx)",
            (unsigned long long)theirs, (unsigned long long)mine);
        return 0;
    }
    return 1;
}

/* ---- the files of a seed ------------------------------------------------- */

struct seed_files
{
    char** names;
    int count;
    int capacity;
};

static void
seed_files_add(
    struct seed_files* files,
    const char* name)
{
    if( files->count == files->capacity )
    {
        files->capacity = files->capacity ? files->capacity * 2 : 256;
        files->names = ToriMem_Realloc(
            ToriMem_ServerContent(), files->names, (size_t)files->capacity * sizeof(*files->names));
        assert(files->names);
    }
    files->names[files->count] = ToriMem_Strdup(ToriMem_ServerContent(), name);
    assert(files->names[files->count]);
    files->count++;
}

static void
seed_files_free(struct seed_files* files)
{
    for( int i = 0; i < files->count; i++ )
        ToriMem_Free(ToriMem_ServerContent(), files->names[i]);
    ToriMem_Free(ToriMem_ServerContent(), files->names);
    memset(files, 0, sizeof(*files));
}

static int
seed_name_order(
    const void* a,
    const void* b)
{
    return strcmp(*(char* const*)a, *(char* const*)b);
}

/* Every file under `root`/`rel` (a folder), as `rel/...` names. 0 when the
 * folder does not list. */
static int
seed_walk(
    const char* root,
    const char* rel,
    struct seed_files* files)
{
    char path[SEED_PATH_MAX];
    DIR* dir;
    struct dirent* entry;
    int ok = 1;

    snprintf(path, sizeof(path), "%s/%s", root, rel);
    dir = opendir(path);
    if( !dir )
        return 0;
    while( ok && (entry = readdir(dir)) != NULL )
    {
        char child[SEED_PATH_MAX];
        char whole[SEED_PATH_MAX];
        struct stat st;

        /* A lock is the writer's, not the pair's (it comes and goes). */
        if( strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0
            || strcmp(entry->d_name, ".pack.lock") == 0 )
            continue;
        snprintf(child, sizeof(child), "%s/%s", rel, entry->d_name);
        snprintf(whole, sizeof(whole), "%s/%s", root, child);
        if( stat(whole, &st) != 0 )
            ok = 0;
        else if( S_ISDIR(st.st_mode) )
            ok = seed_walk(root, child, files);
        else
            seed_files_add(files, child);
    }
    closedir(dir);
    return ok;
}

/* The seed's files: client/..., server/... and pack.state* (the seed file
 * itself aside), sorted. `state_name` is the state's file name in `root`. */
static int
seed_list(
    const char* root,
    const char* state_name,
    struct seed_files* files)
{
    DIR* dir;
    struct dirent* entry;
    char seed_name[512];
    size_t const n = strlen(state_name);

    if( !seed_walk(root, "client", files) || !seed_walk(root, "server", files) )
        return 0;
    snprintf(seed_name, sizeof(seed_name), "%s.seed", state_name);
    dir = opendir(root);
    if( !dir )
        return 0;
    while( (entry = readdir(dir)) != NULL )
    {
        if( strncmp(entry->d_name, state_name, n) == 0 && (entry->d_name[n] == '\0' || entry->d_name[n] == '.')
            && strcmp(entry->d_name, seed_name) != 0 )
            seed_files_add(files, entry->d_name);
    }
    closedir(dir);
    qsort(files->names, (size_t)files->count, sizeof(*files->names), seed_name_order);
    return 1;
}

/* `dir/name` -> dir and name, when `path` is `<dir>/<name>`. */
static int
seed_split(
    const char* path,
    char* dir,
    size_t dir_size,
    const char** name)
{
    const char* slash = strrchr(path, '/');
#ifdef _WIN32
    const char* back = strrchr(path, '\\');
    if( back && (!slash || back > slash) )
        slash = back;
#endif
    if( !slash || slash == path )
        return 0;
    snprintf(dir, dir_size, "%.*s", (int)(slash - path), path);
    *name = slash + 1;
    return 1;
}

/* The same folder, spelled two ways: `a` against `b`/`leaf`. */
static int
seed_same_dir(
    const char* a,
    const char* b,
    const char* leaf)
{
    char want[SEED_PATH_MAX];
    struct stat sa;
    struct stat sb;

    snprintf(want, sizeof(want), "%s/%s", b, leaf);
    if( stat(a, &sa) != 0 || stat(want, &sb) != 0 )
        return 0;
#ifdef _WIN32
    {
        char fa[SEED_PATH_MAX];
        char fb[SEED_PATH_MAX];
        if( !GetFullPathNameA(a, sizeof(fa), fa, NULL) || !GetFullPathNameA(want, sizeof(fb), fb, NULL) )
            return 0;
        for( char* p = fa; *p; p++ )
            if( *p == '\\' )
                *p = '/';
        for( char* p = fb; *p; p++ )
            if( *p == '\\' )
                *p = '/';
        return _stricmp(fa, fb) == 0;
    }
#else
    return sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino;
#endif
}

/* A pack revconfig's path as the seed file states it: absolute, forward
 * slashes. */
static void
seed_canonical(
    const char* path,
    char* out,
    size_t out_size)
{
#ifdef _WIN32
    if( !GetFullPathNameA(path, (DWORD)out_size, out, NULL) )
        snprintf(out, out_size, "%s", path);
    for( char* p = out; *p; p++ )
        if( *p == '\\' )
            *p = '/';
#else
    char real[PATH_MAX];
    snprintf(out, out_size, "%s", realpath(path, real) ? real : path);
#endif
}

int
TorirsPack_SeedWrite(
    const char* state_path,
    const char* revconfig,
    const char* client_dir,
    const char* server_dir)
{
    char root[SEED_PATH_MAX];
    char path[SEED_PATH_MAX];
    char tmp[SEED_PATH_MAX];
    char canonical[SEED_PATH_MAX];
    const char* state_name;
    struct seed_files files;
    FILE* out;
    int ok = 1;
    uint64_t const id = TorirsPack_BuilderId();

    assert(state_path);
    assert(revconfig);
    assert(client_dir);
    assert(server_dir);
    /* A seed is one folder: <dir>/client, <dir>/server, <dir>/<state>. */
    if( id == 0 || !seed_split(state_path, root, sizeof(root), &state_name)
        || !seed_same_dir(client_dir, root, "client") || !seed_same_dir(server_dir, root, "server") )
    {
        fprintf(stderr, "torirspack: --seed: %s, %s and %s are not one folder's client/, server/ and state "
                        "(or this torirspack cannot name itself): no seed written\n",
            client_dir, server_dir, state_path);
        return 0;
    }
    memset(&files, 0, sizeof(files));
    if( !seed_list(root, state_name, &files) )
    {
        seed_files_free(&files);
        fprintf(stderr, "torirspack: --seed: %s does not list: no seed written\n", root);
        return 0;
    }
    seed_canonical(revconfig, canonical, sizeof(canonical));
    snprintf(path, sizeof(path), "%s.seed", state_path);
    snprintf(tmp, sizeof(tmp), "%s.seed.tmp", state_path);
    out = fopen(tmp, "wb");
    if( !out )
    {
        seed_files_free(&files);
        return 0;
    }
    fprintf(out, "%s\n", SEED_HEADER);
    fprintf(out, "%s %016llx\n", BUILDER_HEADER, (unsigned long long)id);
    fprintf(out, "revconfig %s\n", canonical);
    for( int i = 0; ok && i < files.count; i++ )
    {
        char whole[SEED_PATH_MAX];
        long long size;
        uint64_t hash;

        snprintf(whole, sizeof(whole), "%s/%s", root, files.names[i]);
        ok = seed_hash_file(whole, &size, &hash);
        if( ok )
            fprintf(out, "F %lld %016llx %s\n", size, (unsigned long long)hash, files.names[i]);
    }
    fprintf(out, "end %d\n", files.count);
    if( fclose(out) != 0 )
        ok = 0;
    if( ok )
    {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    if( !ok )
        remove(tmp);
    else
        printf("torirspack: seed: %s states %d file(s) of the pair and its state\n", path, files.count);
    seed_files_free(&files);
    return ok;
}

int
TorirsPack_SeedCheck(
    const char* dir,
    const char* revconfig,
    char* why,
    size_t why_size)
{
    char path[SEED_PATH_MAX];
    char line[SEED_PATH_MAX + 128];
    char canonical[SEED_PATH_MAX];
    struct seed_files files;
    struct stat st;
    FILE* in;
    int stated = 0;
    int ended = 0;
    int ok = 1;

    assert(dir);
    assert(revconfig);
    assert(why);
    why[0] = '\0';
    if( stat(dir, &st) != 0 || !S_ISDIR(st.st_mode) )
    {
        snprintf(why, why_size, "%s is not there", dir);
        return 0;
    }
    snprintf(path, sizeof(path), "%s/pack.state.seed", dir);
    in = fopen(path, "rb");
    if( !in )
    {
        snprintf(why, why_size, "%s has no pack.state.seed (not built as a seed, or its build has not finished)",
            dir);
        return 0;
    }
    if( !fgets(line, sizeof(line), in) || strcmp(line, SEED_HEADER "\n") != 0 )
    {
        fclose(in);
        snprintf(why, why_size, "%s is not a seed file this torirspack reads", path);
        return 0;
    }
    {
        unsigned long long theirs = 0;
        uint64_t const mine = TorirsPack_BuilderId();
        if( !fgets(line, sizeof(line), in) || strncmp(line, BUILDER_HEADER " ", strlen(BUILDER_HEADER) + 1) != 0
            || sscanf(line + strlen(BUILDER_HEADER) + 1, "%llx", &theirs) != 1 || mine == 0
            || (uint64_t)theirs != mine )
        {
            fclose(in);
            snprintf(why, why_size, "%s was built by another torirspack (builder %016llx, this one %016llx)", dir,
                theirs, (unsigned long long)mine);
            return 0;
        }
    }
    seed_canonical(revconfig, canonical, sizeof(canonical));
    if( !fgets(line, sizeof(line), in) || strncmp(line, "revconfig ", 10) != 0 )
    {
        fclose(in);
        snprintf(why, why_size, "%s names no pack revconfig", path);
        return 0;
    }
    line[strcspn(line, "\r\n")] = '\0';
    if( strcmp(line + 10, canonical) != 0 )
    {
        fclose(in);
        snprintf(why, why_size, "%s is a build of %s, not of %s", dir, line + 10, canonical);
        return 0;
    }
    memset(&files, 0, sizeof(files));
    if( !seed_list(dir, "pack.state", &files) )
    {
        fclose(in);
        seed_files_free(&files);
        snprintf(why, why_size, "%s has no client/ or server/", dir);
        return 0;
    }
    while( ok && fgets(line, sizeof(line), in) )
    {
        long long size;
        unsigned long long hash;
        int at = 0;
        char whole[SEED_PATH_MAX];
        long long now_size;
        uint64_t now_hash;

        line[strcspn(line, "\r\n")] = '\0';
        if( strncmp(line, "end ", 4) == 0 )
        {
            ended = atoi(line + 4) == stated;
            break;
        }
        if( sscanf(line, "F %lld %llx %n", &size, &hash, &at) != 2 || at == 0 )
        {
            snprintf(why, why_size, "%s: a line that does not read: %.200s", path, line);
            ok = 0;
            break;
        }
        if( stated >= files.count || strcmp(files.names[stated], line + at) != 0 )
        {
            snprintf(why, why_size, "%s: the folder's files are not the ones the seed states (%s)", dir,
                stated < files.count ? files.names[stated] : line + at);
            ok = 0;
            break;
        }
        snprintf(whole, sizeof(whole), "%s/%s", dir, line + at);
        if( !seed_hash_file(whole, &now_size, &now_hash) || now_size != size || now_hash != (uint64_t)hash )
        {
            snprintf(why, why_size, "%s/%s is not the bytes the seed states", dir, line + at);
            ok = 0;
            break;
        }
        stated++;
    }
    fclose(in);
    if( ok && !ended )
    {
        snprintf(why, why_size, "%s ends early", path);
        ok = 0;
    }
    if( ok && stated != files.count )
    {
        snprintf(why, why_size, "%s holds %d file(s) the seed does not state (%s)", dir, files.count - stated,
            files.names[stated]);
        ok = 0;
    }
    seed_files_free(&files);
    return ok;
}
