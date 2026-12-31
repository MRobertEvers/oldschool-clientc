/*
 * SSC_CompileDir (ssc.h): a TEST helper. A test writes a small fixture folder
 * of `.rs2` files and compiles all of them; this lists them (recursively,
 * dot-names skipped) and hands the list to SSC_CompileFiles, which sorts it.
 *
 * Only test programs link this file. The compiler itself never walks a folder
 * for sources: a world's scripts are what its pack/<world>/script.packsources
 * names (sscompile --sources).
 */

#include "ssc.h"

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct FixtureFiles
{
    char** paths;
    int count;
    int capacity;
};

static void
fixture_collect(
    const char* dir,
    struct FixtureFiles* files)
{
    DIR* handle = opendir(dir);
    struct dirent* entry;

    assert(handle);
    while( (entry = readdir(handle)) != NULL )
    {
        char path[1024];
        struct stat info;
        size_t length = strlen(entry->d_name);

        if( entry->d_name[0] == '.' )
            continue;
        snprintf(path, sizeof(path), "%s/%s", dir, entry->d_name);
        if( stat(path, &info) != 0 )
            continue;
        if( S_ISDIR(info.st_mode) )
        {
            fixture_collect(path, files);
            continue;
        }
        if( length < 4 || strcmp(entry->d_name + length - 4, ".rs2") != 0 )
            continue;
        if( files->count == files->capacity )
        {
            files->capacity = files->capacity ? files->capacity * 2 : 16;
            files->paths = (char**)realloc(files->paths, (size_t)files->capacity * sizeof(char*));
            assert(files->paths);
        }
        files->paths[files->count] = strdup(path);
        assert(files->paths[files->count]);
        files->count++;
    }
    closedir(handle);
}

int
SSC_CompileDir(
    struct SSC_Compiler* compiler,
    const char* dir,
    struct SSC_Diag* diag)
{
    struct FixtureFiles files;
    int ok = 1;

    assert(compiler);
    assert(dir);
    memset(&files, 0, sizeof(files));
    fixture_collect(dir, &files);
    if( files.count > 0 )
        ok = SSC_CompileFiles(compiler, (const char* const*)files.paths, files.count, diag);
    for( int i = 0; i < files.count; i++ )
        free(files.paths[i]);
    free(files.paths);
    return ok;
}
